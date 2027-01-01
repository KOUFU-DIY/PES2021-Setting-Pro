#include "diag.h"
#include "coop.h"
#include "forward.h"
#include "mapping.h"
#include "rumble.h"
#include <initguid.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <algorithm>
#include <cwctype>

namespace {

typedef LONG(WINAPI* RtlGetVersionFn)(OSVERSIONINFOW*);

bool Elevated()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION e = {};
    DWORD size = 0;
    bool ok = GetTokenInformation(token, TokenElevation, &e, sizeof e, &size) && e.TokenIsElevated;
    CloseHandle(token);
    return ok;
}

std::wstring NodeString(DEVINST node, ULONG property)
{
    wchar_t buf[512] = L"";
    ULONG size = sizeof buf, type = 0;
    if (CM_Get_DevNode_Registry_PropertyW(node, property, &type, buf, &size, 0) != CR_SUCCESS) return L"";
    return buf;
}

// The device node of a pad and its ancestors: which driver/bus it hangs on and which physical unit it belongs to.
std::wstring DescribeNodeChain(const std::wstring& path)
{
    if (path.empty()) return L"      (没有设备路径)\r\n";
    std::wstring id = PathToInstanceId(path);
    DEVINST node = 0;
    if (CM_Locate_DevNodeW(&node, const_cast<DEVINSTID_W>(id.c_str()), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        return L"      (找不到设备节点 " + id + L")\r\n";
    std::wstring out;
    for (int depth = 0; depth < 6; depth++) {
        wchar_t devId[MAX_DEVICE_ID_LEN] = L"";
        CM_Get_Device_IDW(node, devId, _countof(devId), 0);
        std::wstring container;
        GUID cid = {};
        DEVPROPTYPE type = 0;
        ULONG size = sizeof cid;
        if (CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_ContainerId, &type, (PBYTE)&cid, &size, 0) == CR_SUCCESS)
            container = GuidStr(cid);
        out += Fmt(L"      %s%s | %s | 厂商=%s | 驱动=%s | 容器=%s\r\n", depth ? L"└ " : L"", devId, NodeString(node, CM_DRP_DEVICEDESC).c_str(),
            NodeString(node, CM_DRP_MFG).c_str(), NodeString(node, CM_DRP_SERVICE).c_str(), container.c_str());
        DEVINST parent = 0;
        if (CM_Get_Parent(&parent, node, 0) != CR_SUCCESS) break;
        node = parent;
        if (_wcsnicmp(devId, L"ROOT\\", 5) == 0 || _wcsnicmp(devId, L"HTREE\\", 6) == 0) break;
    }
    return out;
}

// The part of a HID path that tells device instances of one model apart: "...&ig_03#3&3ae2e794&0&0000#{...}" -> "ig_03#3&3ae2e794&0&0000"
std::wstring PathInstance(const std::wstring& path)
{
    size_t brace = path.rfind(L"#{");
    std::wstring s = brace == std::wstring::npos ? path : path.substr(0, brace);
    size_t ig = s.find(L"&ig_");
    if (ig == std::wstring::npos) ig = s.find(L"&IG_");
    if (ig != std::wstring::npos) return s.substr(ig + 1);
    size_t hash = s.rfind(L'#');
    return hash == std::wstring::npos ? s : s.substr(hash + 1);
}

void AddModel(std::vector<std::pair<uint16_t, uint16_t>>& models, uint16_t vid, uint16_t pid)
{
    if (!vid && !pid) return;
    for (const auto& m : models)
        if (m.first == vid && m.second == pid) return;
    models.emplace_back(vid, pid);
}

std::wstring RulesText(const HidRule r[24])
{
    std::wstring s;
    for (int i = 0; i < 24; i++) s += Fmt(L"%02X%02X%s", (unsigned)r[i].type, (unsigned)r[i].index, i == 11 ? L" | " : L" ");
    return s;
}

} // namespace

std::wstring DiagEnvironment(const std::wstring& settingsPath, const Config& cfg)
{
    std::wstring out;
    OSVERSIONINFOW os = {};
    os.dwOSVersionInfoSize = sizeof os;
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll"))
        if (RtlGetVersionFn fn = (RtlGetVersionFn)GetProcAddress(ntdll, "RtlGetVersion")) fn(&os);
    wchar_t exe[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, exe, _countof(exe));
    out += Fmt(L"工具版本 %s  Windows %lu.%lu.%lu  管理员=%d\r\n", APP_VERSION, os.dwMajorVersion, os.dwMinorVersion, os.dwBuildNumber,
        (int)Elevated());
    out += Fmt(L"程序: %s\r\n", exe);
    out += Fmt(L"设置文件: %s\r\n", settingsPath.c_str());
    std::wstring ignore;
    for (const auto& e : cfg.ignore) ignore += e.second == 0xFFFF ? Fmt(L"%04X:* ", e.first) : Fmt(L"%04X:%04X ", e.first, e.second);
    out += Fmt(L"选项: 1号控制器留空=%d 自动应用=%d 震动=%s（扳机 %d%%） 忽略=%s\r\n", (int)cfg.keyboardFirst, (int)cfg.live,
        cfg.vibration == Config::VibrationOff ? L"不震动" : cfg.vibration == Config::VibrationStrong ? L"加强" : L"原版",
        cfg.triggerPercent, ignore.c_str());
    out += Fmt(L"合作模式的设置: 计算机搭档=%d 光标切换=%s 每方人数=%s\r\n", cfg.coopPartners, cfg.coopFriendly ? L"同友谊赛" : L"原版",
        cfg.coopNoLimit ? L"不限" : L"最多 3 人");
    return out;
}

std::wstring DiagSettings(const SettingsData& s, const std::vector<PadDevice>& attached, const Roster& roster, const Config& cfg)
{
    std::wstring out = Fmt(L"标志位 0x%X（%s）  %ux%u\r\n", s.flags, (s.flags & F_XINPUT) ? L"XInput" : L"DirectInput", s.width, s.height);
    out += L"  键盘  " + RulesText(s.hid[0].rule) + L"\r\n";
    for (int n = 1; n <= 8; n++) {
        const GUID& g = s.hid[n].guid;
        if (GuidIsNull(g)) {
            out += Fmt(L"  控制器%d  (空)\r\n", n);
            continue;
        }
        PadLabel label = DescribePad(g, attached, roster, cfg);
        out += Fmt(L"  控制器%d  %s | %s | %04X:%04X | %s%s\r\n", n, GuidStr(g).c_str(), label.name.c_str(), label.vid, label.pid,
            label.attached ? L"已连接" : (label.known ? L"未连接" : L"未连接·未知"), label.ignored ? L" | 已忽略" : L"");
        out += L"           " + RulesText(s.hid[n].rule) + L"\r\n";
    }
    return out;
}

std::wstring DiagDevices(const std::vector<PadDevice>& attached)
{
    if (attached.empty()) return L"(没有检测到游戏控制器)\r\n";
    std::wstring out;
    int i = 0;
    for (const PadDevice& d : attached) {
        HidRule rules[24];
        DefaultPadRules(d.name, rules);
        out += Fmt(L"[%d] %s | 实例名=%s\r\n", i++, d.name.c_str(), d.instanceName.c_str());
        out += Fmt(L"    实例GUID=%s  产品GUID=%s  %04X:%04X  JoyId=%d%s\r\n", GuidStr(d.instance).c_str(), GuidStr(d.product).c_str(), d.vid,
            d.pid, d.joystickId, d.ignored ? L"  已忽略" : L"");
        out += Fmt(L"    轴%d(%s) 键%d 帽%d  类型0x%08X 标志0x%X 用途%04X:%04X  XInput设备=%d\r\n", d.axes, d.axisNames.c_str(), d.buttons, d.povs,
            d.devType, d.capsFlags, d.usagePage, d.usage, (int)(d.path.find(L"ig_") != std::wstring::npos || d.path.find(L"IG_") != std::wstring::npos));
        out += L"    默认映射 " + RulesText(rules) + L"\r\n";
        out += L"    路径=" + d.path + L"\r\n";
        const std::wstring vibration = XusbInterfaceOf(d.path);
        if (!vibration.empty()) {
            out += L"    震动接口=" + vibration + L"\r\n";
            out += std::wstring(L"    扳机马达=") + (XusbHasTriggerMotors(vibration) ? L"有（Xbox One 类手柄，「加强」会带上扳机）" : L"无（Xbox 360 类或虚拟手柄，只有两个主马达）") + L"\r\n";
        } else if (d.playStation) {
            // (What the forwarding would find is only read: neither the pad nor the game is touched.)
            out += d.link == PadLink::Bluetooth
                       ? L"    震动=蓝牙连接的 PS5 手柄：「蓝牙完整功能」开着才震动、亮灯（「高级设置」窗口的「PS 手柄」页）。现在查到：" + forward::Check(d.path) + L"\r\n"
                       : std::wstring(L"    震动=PS5 手柄（数据线）：本工具直接给它发震动和灯光\r\n");
        } else {
            out += L"    震动接口=无（不是 Xbox 类手柄，也不是 PS5 手柄，本工具不能让它震动）\r\n";
        }
        const std::wstring battery = d.battery.kind == PadBattery::Percent ? Fmt(L"%d%%%s", d.battery.value, d.battery.full ? L"（已充满）" : d.battery.charging ? L"（充电中）" : L"") :
            d.battery.kind == PadBattery::Steps ? Fmt(L"%d/3", d.battery.value) : L"没有读到";
        out += Fmt(L"    连接=%s  电量=%s%s\r\n", *LinkName(d.link) ? LinkName(d.link) : L"不知道", battery.c_str(),
            d.firmware ? Fmt(L"  固件=%02X.%02X", d.firmware >> 8, d.firmware & 0xFF).c_str() : L"");
        out += DescribeNodeChain(d.path);
    }
    return out;
}

std::wstring DiagRegistry(const std::vector<PadDevice>& attached, const SettingsData& s, const Roster& roster, const Config& cfg)
{
    std::vector<std::pair<uint16_t, uint16_t>> models;
    for (const PadDevice& d : attached) AddModel(models, d.vid, d.pid);
    for (int n = 1; n <= 8; n++) {
        if (GuidIsNull(s.hid[n].guid)) continue;
        PadLabel label = DescribePad(s.hid[n].guid, attached, roster, cfg);
        AddModel(models, label.vid, label.pid);
    }
    if (models.empty()) return L"(没有相关型号)\r\n";

    static const wchar_t kRoot[] = L"System\\CurrentControlSet\\Control\\MediaProperties\\PrivateProperties\\DirectInput";
    std::wstring out;
    for (const auto& m : models) {
        std::wstring model = Fmt(L"VID_%04X&PID_%04X", m.first, m.second);
        out += model + L":\r\n";
        HKEY cal = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, (std::wstring(kRoot) + L"\\" + model + L"\\Calibration").c_str(), 0, KEY_READ, &cal) == ERROR_SUCCESS) {
            wchar_t index[32];
            for (DWORD i = 0;; i++) {
                DWORD len = _countof(index);
                if (RegEnumKeyExW(cal, i, index, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
                GUID g = {};
                DWORD size = sizeof g, joyId = 0xFFFFFFFF, idSize = sizeof joyId;
                bool hasGuid = RegGetValueW(cal, index, L"GUID", RRF_RT_REG_BINARY, nullptr, &g, &size) == ERROR_SUCCESS;
                RegGetValueW(cal, index, L"Joystick Id", RRF_RT_REG_BINARY | RRF_RT_REG_DWORD, nullptr, &joyId, &idSize);
                out += Fmt(L"    序号 %s: GUID=%s  JoyId=%ld\r\n", index, hasGuid ? GuidStr(g).c_str() : L"(无)", (long)joyId);
            }
            RegCloseKey(cal);
        } else {
            out += L"    (没有 Calibration 记录)\r\n";
        }
        HKEY inst = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, (std::wstring(kRoot) + L"\\" + model + L"\\DeviceInstances").c_str(), 0, KEY_READ, &inst) == ERROR_SUCCESS) {
            wchar_t name[256];
            std::wstring list;
            for (DWORD i = 0;; i++) {
                DWORD len = _countof(name);
                if (RegEnumValueW(inst, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
                list += std::wstring(L" ") + name;
            }
            RegCloseKey(inst);
            out += L"    见过的设备实例:" + list + L"\r\n";
        }
    }
    return out;
}

std::wstring DiagXInput()
{
    struct State { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
    typedef DWORD(WINAPI* GetStateFn)(DWORD, State*);
    HMODULE dll = LoadLibraryW(L"xinput1_4.dll");
    if (!dll) dll = LoadLibraryW(L"xinput9_1_0.dll");
    GetStateFn getState = dll ? (GetStateFn)GetProcAddress(dll, "XInputGetState") : nullptr;
    if (!getState) return L"(XInput 不可用)\r\n";
    std::wstring out;
    for (DWORD i = 0; i < 4; i++) {
        State st = {};
        DWORD rc = getState(i, &st);
        out += rc == ERROR_SUCCESS ? Fmt(L"XInput %lu: 已连接 按钮=0x%04X LT=%u RT=%u\r\n", i, st.buttons, st.lt, st.rt)
                                   : Fmt(L"XInput %lu: 未连接\r\n", i);
    }
    FreeLibrary(dll);
    return out;
}

std::wstring DiagGameDevices(LiveGame& live, const std::vector<PadDevice>& attached, const SettingsData& s)
{
    std::vector<LiveGame::GameDevice> game;
    if (!live.ReadDevices(game)) return L"";
    // The same physical pad is recognised on both sides by its device path; the GUIDs may differ.
    std::wstring out = Fmt(L"游戏持有 %d 个设备（按设备路径与工具侧对照）:\r\n", (int)game.size());
    for (const auto& g : game) {
        const PadDevice* mine = nullptr;
        for (const PadDevice& d : attached)
            if (!g.path.empty() && _wcsicmp(d.path.c_str(), g.path.c_str()) == 0) mine = &d;
        int wanted = 0;
        for (int n = 1; n <= 8; n++)
            if (mine && GuidEq(s.hid[n].guid, mine->instance)) wanted = n;
        std::wstring tool = L"【工具没有枚举到这只设备】";
        if (mine) {
            tool = Fmt(L"%s GUID=%s", mine->name.c_str(), GuidStr(mine->instance).substr(0, 8).c_str());
            if (g.hasGuid && !GuidEq(mine->instance, g.guid)) tool += L"【两边 GUID 不同】";
        }
        // A GUID that does not end the way DirectInput's do is one this tool gave the pad inside the game.
        const bool renamed = g.hasGuid && memcmp(&g.guid.Data4[2], "DEST\0", 6) != 0;
        // (A spare: the game holds the pad twice, and this is not the device its controller reads - LiveGame::MarkSpares.)
        out += Fmt(L"  游戏设备[%d] GUID=%s%s 实例=%s 已连接=%d 绑定到控制器=%d | 工具侧: %s | 设置里在控制器=%d%s\r\n", g.index,
            g.hasGuid ? GuidStr(g.guid).substr(0, 8).c_str() : L"(读不到)", renamed ? L"（改过名）" : L"", PathInstance(g.path).c_str(), (int)g.connected,
            g.slot >= 0 ? g.slot + 1 : 0, tool.c_str(), wanted,
            g.spare ? L"  【同一只手柄的第二个设备，没有在用】" : (g.slot + 1 != wanted) ? L"  【绑定与设置不一致】" : L"");
    }
    for (const PadDevice& d : attached) {
        bool seen = false;
        for (const auto& g : game) seen = seen || _wcsicmp(g.path.c_str(), d.path.c_str()) == 0;
        if (!seen)
            out += Fmt(L"  【游戏没有持有这只手柄】 %s GUID=%s 实例=%s (%04X:%04X)\r\n", d.name.c_str(), GuidStr(d.instance).substr(0, 8).c_str(),
                PathInstance(d.path).c_str(), d.vid, d.pid);
    }
    return out;
}

// The six bytes of the game's code that co-op mode's settings change (coop.h), as they are now. Only reads.
std::wstring DiagCoop(LiveGame& live)
{
    if (live.Open() != LiveGame::Ready) return L"";
    std::wstring out = L"合作模式改的六处代码:\r\n";
    coop::GameCode code(live.Process(), live.Base());
    for (const std::wstring& line : coop::Describe(code)) out += L"    " + line + L"\r\n";
    return out;
}

std::wstring DiagFull(const std::wstring& settingsPath, bool settingsOk, const SettingsData& s, const std::vector<PadDevice>& attached,
                      const Roster& roster, const Config& cfg, LiveGame& live)
{
    std::wstring out;
    out += L"---- 环境 ----\r\n" + DiagEnvironment(settingsPath, cfg);
    out += L"---- 设置文件 ----\r\n";
    out += settingsOk ? DiagSettings(s, attached, roster, cfg) : std::wstring(L"(文件不存在或无效)\r\n");
    out += L"---- 已连接的游戏控制器（DirectInput）----\r\n" + DiagDevices(attached);
    out += L"---- DirectInput 注册表记录 ----\r\n" + DiagRegistry(attached, s, roster, cfg);
    out += L"---- XInput ----\r\n" + DiagXInput();
    out += L"---- 游戏 ----\r\n" + live.Diagnostics(false);
    out += DiagGameDevices(live, attached, s);
    out += DiagCoop(live);
    return out;
}
