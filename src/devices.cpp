#include "devices.h"
#include "rumble.h"
#include "log.h"
#include "mapping.h"
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <initguid.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <algorithm>
#include <cwctype>

namespace {

const long kAxisThreshold = 12000;  // of a 0..65535 range

std::wstring ConfigPath() { return AppDataDir() + L"\\config.ini"; }
std::wstring RosterPath() { return AppDataDir() + L"\\devices.ini"; }

// WritePrivateProfileString only keeps Unicode when the file already starts with a UTF-16 byte order mark.
void EnsureUnicodeIni(const std::wstring& path)
{
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    const wchar_t bom = 0xFEFF;
    DWORD put = 0;
    WriteFile(h, &bom, sizeof bom, &put, nullptr);
    CloseHandle(h);
}

std::wstring IniGet(const std::wstring& path, const wchar_t* section, const wchar_t* key, const wchar_t* def = L"")
{
    wchar_t buf[512];
    GetPrivateProfileStringW(section, key, def, buf, _countof(buf), path.c_str());
    return buf;
}

BOOL CALLBACK EnumCallback(const DIDEVICEINSTANCEW* inst, void* ctx)
{
    static_cast<std::vector<DIDEVICEINSTANCEW>*>(ctx)->push_back(*inst);
    return DIENUM_CONTINUE;
}

uint64_t NowFileTime()
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

// When Windows last saw the device behind a HID path arrive. This is what "plugged in earlier" is judged by,
// also for pads that were connected before the tool was started.
uint64_t ArrivalTime(const std::wstring& path)
{
    if (path.empty()) return 0;
    std::wstring id = PathToInstanceId(path);
    DEVINST node = 0;
    if (CM_Locate_DevNodeW(&node, const_cast<DEVINSTID_W>(id.c_str()), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return 0;
    FILETIME ft = {};
    DEVPROPTYPE type = 0;
    ULONG size = sizeof ft;
    if (CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_LastArrivalDate, &type, (PBYTE)&ft, &size, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_FILETIME)
        return 0;
    return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

} // namespace

std::wstring PathToInstanceId(const std::wstring& path)
{
    std::wstring id = path;
    if (id.compare(0, 4, L"\\\\?\\") == 0) id.erase(0, 4);
    size_t brace = id.rfind(L"#{");
    if (brace != std::wstring::npos) id.erase(brace);
    for (wchar_t& c : id) c = c == L'#' ? L'\\' : (wchar_t)towupper(c);
    return id;
}

std::wstring PortOf(const std::wstring& path)
{
    const std::wstring id = PathToInstanceId(path);
    DEVINST node = 0;
    if (id.empty() || CM_Locate_DevNodeW(&node, const_cast<DEVINSTID_W>(id.c_str()), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return L"";
    // "VID_045E&PID_028E", as it appears in the ids of the devices the pad is made of.
    const size_t vid = id.find(L"VID_");
    if (vid == std::wstring::npos || id.size() < vid + 17) return L"";
    const std::wstring model = id.substr(vid, 17);

    // Devices of the pad's own model only: further up come hubs, receivers and buses, which other pads share.
    std::wstring port;
    for (int level = 0; level < 3; level++) {
        DEVINST parent = 0;
        wchar_t deviceId[MAX_DEVICE_ID_LEN] = L"";
        if (CM_Get_Parent(&parent, node, 0) != CR_SUCCESS || CM_Get_Device_IDW(parent, deviceId, _countof(deviceId), 0) != CR_SUCCESS) break;
        std::wstring upper = deviceId;
        for (wchar_t& c : upper) c = (wchar_t)towupper(c);
        if (upper.find(model) == std::wstring::npos) break;
        port = upper;
        node = parent;
    }
    return port;
}

// ---------------------------------------------------------------- Config

void Config::Load()
{
    std::wstring path = ConfigPath();
    keyboardFirst = GetPrivateProfileIntW(L"Options", L"KeyboardFirst", 0, path.c_str()) != 0;
    live = GetPrivateProfileIntW(L"Options", L"Live", 1, path.c_str()) != 0;
    // Earlier versions wrote 0 or 1 here.
    const std::wstring shake = IniGet(path, L"Options", L"Rumble", L"normal");
    vibration = (_wcsicmp(shake.c_str(), L"off") == 0 || shake == L"0") ? VibrationOff
              : (_wcsicmp(shake.c_str(), L"strong") == 0 || shake == L"2") ? VibrationStrong : VibrationGame;
    triggerPercent = (int)GetPrivateProfileIntW(L"Options", L"TriggerRumble", 20, path.c_str());
    triggerPercent = std::min(std::max(triggerPercent, 0), 100);
    const std::wstring look = IniGet(path, L"Options", L"Theme", L"auto");
    theme = _wcsicmp(look.c_str(), L"dark") == 0 ? Dark : _wcsicmp(look.c_str(), L"light") == 0 ? Light : Auto;
    checkRelease = GetPrivateProfileIntW(L"Options", L"CheckUpdate", 1, path.c_str()) != 0;
    holdRefresh = GetPrivateProfileIntW(L"Options", L"HoldRefresh", 1, path.c_str()) != 0;
    holdSeconds = (int)GetPrivateProfileIntW(L"Options", L"HoldRefreshSeconds", 2, path.c_str());
    holdSeconds = std::min(std::max(holdSeconds, 1), 30);
    newerSeen = IniGet(path, L"Update", L"Latest");
    // On unless the file says otherwise: on a computer that never had this option it is on. (The file says so
    // from the first time anything is saved.)
    radarReset = GetPrivateProfileIntW(L"Options", L"RadarReset", 1, path.c_str()) != 0;
    gameFolder = IniGet(path, L"Game", L"Folder");

    // "vid:pid" pairs in hex separated by blanks or commas; "*" matches any pid.
    // 5045 is the vendor id of the virtual pads created by the older PES 2021 Setting Pro tool.
    std::wstring text = IniGet(path, L"Options", L"Ignore", L"5045:*");
    ignore.clear();
    const wchar_t* p = text.c_str();
    while (*p) {
        while (*p == L' ' || *p == L',' || *p == L';') ++p;
        if (!*p) break;
        wchar_t* end = nullptr;
        unsigned long vid = wcstoul(p, &end, 16);
        if (end == p) break;
        unsigned long pid = 0xFFFF;
        p = end;
        if (*p == L':') {
            ++p;
            if (*p == L'*') {
                ++p;
            } else {
                pid = wcstoul(p, &end, 16);
                p = end;
            }
        }
        ignore.emplace_back((uint16_t)vid, (uint16_t)pid);
    }
}

void Config::Save() const
{
    std::wstring path = ConfigPath();
    EnsureUnicodeIni(path);
    WritePrivateProfileStringW(L"Options", L"KeyboardFirst", keyboardFirst ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Options", L"Prereg", nullptr, path.c_str());   // an option of earlier versions
    WritePrivateProfileStringW(L"Options", L"Live", live ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Options", L"Rumble", vibration == VibrationOff ? L"off" : vibration == VibrationStrong ? L"strong" : L"normal",
        path.c_str());
    WritePrivateProfileStringW(L"Options", L"TriggerRumble", Fmt(L"%d", triggerPercent).c_str(), path.c_str());
    WritePrivateProfileStringW(L"Options", L"Theme", theme == Dark ? L"dark" : theme == Light ? L"light" : L"auto", path.c_str());
    WritePrivateProfileStringW(L"Options", L"CheckUpdate", checkRelease ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Update", L"Latest", newerSeen.empty() ? nullptr : newerSeen.c_str(), path.c_str());
    WritePrivateProfileStringW(L"Options", L"RadarReset", radarReset ? L"1" : L"0", path.c_str());
    WritePrivateProfileStringW(L"Game", L"Folder", gameFolder.empty() ? nullptr : gameFolder.c_str(), path.c_str());
    std::wstring text;
    for (const auto& e : ignore) {
        if (!text.empty()) text += L" ";
        text += e.second == 0xFFFF ? Fmt(L"%04X:*", e.first) : Fmt(L"%04X:%04X", e.first, e.second);
    }
    WritePrivateProfileStringW(L"Options", L"Ignore", text.c_str(), path.c_str());
}

bool Config::Ignored(uint16_t vid, uint16_t pid) const
{
    for (const auto& e : ignore)
        if (e.first == vid && (e.second == 0xFFFF || e.second == pid)) return true;
    return false;
}

// ---------------------------------------------------------------- PadInput

PadInput::~PadInput() { Shutdown(); }

bool PadInput::Init(HWND hwnd, std::wstring& err)
{
    hwnd_ = hwnd;
    HRESULT hr = DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, (void**)&di_, nullptr);
    if (FAILED(hr)) {
        di_ = nullptr;
        err = Fmt(L"DirectInput 初始化失败 (0x%08lX)", (unsigned long)hr);
        return false;
    }
    return true;
}

void PadInput::Release(Handle& h)
{
    if (h.dev) {
        h.dev->Unacquire();
        h.dev->Release();
    }
    if (h.xusb != INVALID_HANDLE_VALUE) CloseHandle(h.xusb);
    h = Handle();
}

void PadInput::Shutdown()
{
    for (Handle& h : handles_) Release(h);
    handles_.clear();
    devices_.clear();
    if (di_) {
        di_->Release();
        di_ = nullptr;
    }
}

void PadInput::Refresh(const Config& cfg)
{
    if (!di_) return;
    // Where the time goes; written to the log when all of it took long (Windows can be slow to answer while
    // devices are arriving).
    const ULONGLONG started = GetTickCount64();
    ULONGLONG openMs = 0, systemMs = 0, releaseMs = 0;
    std::vector<DIDEVICEINSTANCEW> found;
    di_->EnumDevices(DI8DEVCLASS_GAMECTRL, EnumCallback, &found, DIEDFL_ATTACHEDONLY);
    const ULONGLONG enumMs = GetTickCount64() - started;

    // Every device is opened afresh. DirectInput hands out instance GUIDs per model and position, so after
    // a pad comes or goes a GUID can point at a different pad than before; an old handle would then read the wrong one.
    std::vector<PadDevice> devices;
    std::vector<Handle> handles;
    bool changed = found.size() != devices_.size();
    for (const DIDEVICEINSTANCEW& inst : found) {
        PadDevice d;
        Handle h;
        d.instance = inst.guidInstance;
        d.product = inst.guidProduct;
        d.name = inst.tszProductName;
        d.instanceName = inst.tszInstanceName;
        d.devType = inst.dwDevType;
        d.usagePage = inst.wUsagePage;
        d.usage = inst.wUsage;
        // HID devices carry their ids in the product GUID: {pidvid-0000-0000-0000-504944564944}.
        if (memcmp(&inst.guidProduct.Data4[2], "PIDVID", 6) == 0) {
            d.vid = LOWORD(inst.guidProduct.Data1);
            d.pid = HIWORD(inst.guidProduct.Data1);
        }
        d.ignored = cfg.Ignored(d.vid, d.pid);

        const ULONGLONG opening = GetTickCount64();
        const bool opened = SUCCEEDED(di_->CreateDevice(inst.guidInstance, &h.dev, nullptr)) && h.dev;
        openMs += GetTickCount64() - opening;
        if (opened) {
            DIPROPGUIDANDPATH gp = {};
            gp.diph.dwSize = sizeof gp;
            gp.diph.dwHeaderSize = sizeof(DIPROPHEADER);
            gp.diph.dwHow = DIPH_DEVICE;
            if (SUCCEEDED(h.dev->GetProperty(DIPROP_GUIDANDPATH, &gp.diph))) d.path = gp.wszPath;
            const ULONGLONG asking = GetTickCount64();
            d.arrival = ArrivalTime(d.path);
            d.port = PortOf(d.path);
            h.xusb = XusbOpen(XusbInterfaceOf(d.path));
            systemMs += GetTickCount64() - asking;

            DIPROPDWORD id = {};
            id.diph.dwSize = sizeof id;
            id.diph.dwHeaderSize = sizeof(DIPROPHEADER);
            id.diph.dwHow = DIPH_DEVICE;
            if (SUCCEEDED(h.dev->GetProperty(DIPROP_JOYSTICKID, &id.diph))) d.joystickId = (int)id.dwData;

            DIDEVCAPS caps = {};
            caps.dwSize = sizeof caps;
            if (SUCCEEDED(h.dev->GetCapabilities(&caps))) {
                d.axes = (int)caps.dwAxes;
                d.buttons = (int)caps.dwButtons;
                d.povs = (int)caps.dwPOVs;
                d.capsFlags = caps.dwFlags;
            }

            h.formatSet = SUCCEEDED(h.dev->SetDataFormat(&c_dfDIJoystick2));
            if (h.formatSet) {
                // Which axes exist decides the axis numbers in the game's mapping (X Y Rx Ry Slider0 Slider1 Z Rz).
                // `place` is the axis' position in that order.
                static const struct { DWORD offset; const wchar_t* name; int place; } kAxes[] = {
                    { DIJOFS_X, L"X", 0 }, { DIJOFS_Y, L"Y", 1 }, { DIJOFS_Z, L"Z", 6 }, { DIJOFS_RX, L"Rx", 2 },
                    { DIJOFS_RY, L"Ry", 3 }, { DIJOFS_RZ, L"Rz", 7 }, { DIJOFS_SLIDER(0), L"S0", 4 }, { DIJOFS_SLIDER(1), L"S1", 5 },
                };
                for (const auto& a : kAxes) {
                    DIDEVICEOBJECTINSTANCEW obj = {};
                    obj.dwSize = sizeof obj;
                    if (SUCCEEDED(h.dev->GetObjectInfo(&obj, a.offset, DIPH_BYOFFSET))) {
                        if (!d.axisNames.empty()) d.axisNames += L" ";
                        d.axisNames += a.name;
                        d.hasAxis[a.place] = true;
                    }
                }
            }
        }

        // Keep the input state of a pad that is still the same device. That is told by its path: pads of one
        // model swap GUIDs when one of them comes or goes.
        const PadDevice* old = nullptr;     // what this GUID stood for
        const PadDevice* same = nullptr;    // this device before
        for (const PadDevice& o : devices_) {
            if (GuidEq(o.instance, d.instance)) old = &o;
            if (!d.path.empty() && _wcsicmp(o.path.c_str(), d.path.c_str()) == 0) same = &o;
        }
        if (!same && old && old->path == d.path) same = old;        // a device without a path
        if (same) {
            d.active = same->active;
            d.presses = same->presses;
        }
        if (!(old && old->path == d.path)) {
            changed = true;
            if (old) Log(L"注意: GUID %s 现在指向另一台设备: %s -> %s", GuidStr(d.instance).c_str(), old->path.c_str(), d.path.c_str());
        }
        devices.push_back(d);
        handles.push_back(h);
    }
    const ULONGLONG releasing = GetTickCount64();
    for (Handle& h : handles_) Release(h);
    releaseMs = GetTickCount64() - releasing;
    devices_.swap(devices);
    handles_.swap(handles);
    const ULONGLONG totalMs = GetTickCount64() - started;
    if (totalMs >= 500)
        Log(L"手柄枚举用了 %llu ms: 列出 %llu，打开设备 %llu，向系统查接入时间和端口 %llu，关闭旧的 %llu，其余 %llu", totalMs, enumMs, openMs,
            systemMs, releaseMs, totalMs - enumMs - openMs - systemMs - releaseMs);

    if (changed || !listLogged_) {
        listLogged_ = true;
        std::wstring text;
        int i = 0;
        for (const PadDevice& d : devices_) {
            text += Fmt(L"[%d] %s | %04X:%04X | %s | JoyId=%d | 轴%d(%s) 键%d 帽%d | 类型0x%08X 标志0x%X 用途%04X:%04X%s\r\n", i++,
                d.name.c_str(), d.vid, d.pid, GuidStr(d.instance).c_str(), d.joystickId, d.axes, d.axisNames.c_str(), d.buttons, d.povs,
                d.devType, d.capsFlags, d.usagePage, d.usage, d.ignored ? L" | 已忽略" : L"");
            SYSTEMTIME at = {};
            FILETIME utc = { (DWORD)d.arrival, (DWORD)(d.arrival >> 32) }, local = {};
            if (d.arrival && FileTimeToLocalFileTime(&utc, &local)) FileTimeToSystemTime(&local, &at);
            text += Fmt(L"      接入时间=%02d:%02d:%02d.%03d | 实例名=%s | 路径=%s | 端口=%s\r\n", at.wHour, at.wMinute, at.wSecond, at.wMilliseconds,
                d.instanceName.c_str(), d.path.c_str(), d.port.empty() ? L"(无)" : d.port.c_str());
        }
        LogText(Fmt(L"DirectInput 枚举到 %d 个游戏控制器:", (int)devices_.size()), text);
    }
}

namespace {

// What the driver of an Xbox-type pad reports, as DirectInput shows the same pad: buttons 0..9 are A B X Y LB RB
// back start and the two sticks pressed; the sticks are the axes X Y and Rx Ry with "up" at the low end; the two
// triggers share the Z axis, the left one pushing it up; the d-pad is the hat.
PadState FromXusb(const XusbState& x)
{
    static const uint16_t kButton[10] = { 0x1000, 0x2000, 0x4000, 0x8000, 0x0100, 0x0200, 0x0020, 0x0010, 0x0040, 0x0080 };
    PadState st;
    for (int b = 0; b < 10; b++) st.button[b] = (x.buttons & kButton[b]) != 0;
    st.axis[0] = x.leftX + 32768;
    st.axis[1] = 32767 - x.leftY;
    st.axis[2] = x.rightX + 32768;
    st.axis[3] = 32767 - x.rightY;
    st.axis[4] = st.axis[5] = st.axis[7] = 32767;
    st.axis[6] = 32767 + ((long)x.leftTrigger - (long)x.rightTrigger) * 32767 / 255;
    switch (x.buttons & 0x000F) {
    case 0x1: st.hat = 0; break;
    case 0x8: st.hat = 1; break;
    case 0x2: st.hat = 2; break;
    case 0x4: st.hat = 3; break;
    }
    st.hatWays = ((x.buttons & 0x1) ? 1 : 0) | ((x.buttons & 0x8) ? 2 : 0) | ((x.buttons & 0x2) ? 4 : 0) | ((x.buttons & 0x4) ? 8 : 0);
    return st;
}

// What DirectInput reports about a pad, in the form the rest of the program looks at.
PadState ToState(const DIJOYSTATE2& raw, int povs)
{
    PadState st;
    const long axis[8] = { raw.lX, raw.lY, raw.lRx, raw.lRy, raw.rglSlider[0], raw.rglSlider[1], raw.lZ, raw.lRz };
    memcpy(st.axis, axis, sizeof axis);
    for (int b = 0; b < 128; b++) st.button[b] = (raw.rgbButtons[b] & 0x80) != 0;
    // A hat reports its direction in hundredths of a degree, clockwise from "up"; only the four straight ones count.
    const DWORD pov = raw.rgdwPOV[0];
    if (povs > 0 && LOWORD(pov) != 0xFFFF) {
        if (pov % 9000 == 0) st.hat = (int)(pov / 9000) % 4;
        // The eight ways a hat can be pushed, 45 degrees apart; one that reports finer steps counts for the nearest.
        static const int kWays[8] = { 1, 1 | 2, 2, 2 | 4, 4, 4 | 8, 8, 8 | 1 };
        st.hatWays = kWays[((pov + 2250) / 4500) % 8];
    }
    return st;
}

} // namespace

void PadInput::Poll()
{
    if (!hwnd_) return;
    const ULONGLONG now = GetTickCount64();
    for (size_t i = 0; i < devices_.size(); i++) {
        Handle& h = handles_[i];
        PadDevice& d = devices_[i];
        bool active = false;
        std::wstring cause;
        XusbState x;
        if (XusbRead(h.xusb, x)) {
            // An Xbox-type pad, as its driver reports it.
            h.hasLast = true;
            h.last = FromXusb(x);
            const int stick = 8000, trigger = 30;       // XInput's own dead zones, about
            const bool pushed = x.leftX > stick || x.leftX < -stick || x.leftY > stick || x.leftY < -stick || x.rightX > stick ||
                                x.rightX < -stick || x.rightY > stick || x.rightY < -stick;
            const unsigned buttons = x.buttons & 0xF3FFu;       // not the guide button: it belongs to Windows
            active = buttons || x.leftTrigger > trigger || x.rightTrigger > trigger || pushed;
            if (active && !d.active)
                cause = buttons ? Fmt(L"按键 0x%04X", buttons) : pushed ? L"摇杆" : Fmt(L"扳机 %u/%u", x.leftTrigger, x.rightTrigger);
        } else if (h.dev) {
            if (!h.ready) h.ready = h.formatSet && SUCCEEDED(h.dev->SetCooperativeLevel(hwnd_, DISCL_BACKGROUND | DISCL_NONEXCLUSIVE));
            DIJOYSTATE2 st = {};
            HRESULT hr = E_FAIL;
            if (h.ready) {
                h.dev->Poll();
                hr = h.dev->GetDeviceState(sizeof st, &st);
                if (FAILED(hr) && SUCCEEDED(h.dev->Acquire())) {
                    h.dev->Poll();
                    hr = h.dev->GetDeviceState(sizeof st, &st);
                }
            }
            h.hasLast = SUCCEEDED(hr);
            if (h.hasLast) h.last = ToState(st, d.povs);
            if (SUCCEEDED(hr)) {
                static const wchar_t* kAxisName[8] = { L"X", L"Y", L"Z", L"Rx", L"Ry", L"Rz", L"S0", L"S1" };
                const long axis[8] = { st.lX, st.lY, st.lZ, st.lRx, st.lRy, st.lRz, st.rglSlider[0], st.rglSlider[1] };
                if (!h.hasBase) {
                    memcpy(h.base, axis, sizeof axis);
                    h.hasBase = true;
                }
                for (int b = 0; b < 128 && !active; b++) {
                    if (st.rgbButtons[b] & 0x80) {
                        active = true;
                        if (!d.active) cause = Fmt(L"按钮 %d", b);
                    }
                }
                for (int p = 0; p < 4 && !active; p++) {
                    if (p < d.povs && LOWORD(st.rgdwPOV[p]) != 0xFFFF) {
                        active = true;
                        if (!d.active) cause = Fmt(L"方向帽 %d = %lu", p, st.rgdwPOV[p]);
                    }
                }
                for (int a = 0; a < 8 && !active; a++) {
                    long delta = axis[a] - h.base[a];
                    if (delta > kAxisThreshold || delta < -kAxisThreshold) {
                        active = true;
                        if (!d.active) cause = Fmt(L"轴 %s %+ld", kAxisName[a], delta);
                    }
                }
            }
        }
        if (active && !d.active) {
            d.presses++;
            h.edgeTick = now;
            // The log gets at most a few lines per second and pad, however fast the buttons are pressed.
            if (now - h.loggedTick >= 400) {
                std::wstring also;
                for (size_t k = 0; k < devices_.size(); k++) {
                    if (k != i && handles_[k].edgeTick && now - handles_[k].edgeTick <= 100)
                        also += Fmt(L" [%d]%s", (int)k, GuidStr(devices_[k].instance).substr(0, 8).c_str());
                }
                Log(L"输入: [%d] %s %s (%04X:%04X) %s%s%s%s", (int)i, GuidStr(d.instance).substr(0, 8).c_str(), d.name.c_str(), d.vid, d.pid,
                    cause.c_str(), h.unlogged ? Fmt(L"（此前 %u 次未记录）", h.unlogged).c_str() : L"",
                    also.empty() ? L"" : L"  <-- 同时有输入的还有:", also.c_str());
                h.loggedTick = now;
                h.unlogged = 0;
            } else {
                h.unlogged++;
            }
        }
        d.active = active;
    }
}

const PadDevice* PadInput::Find(const GUID& instance) const
{
    for (const PadDevice& d : devices_)
        if (GuidEq(d.instance, instance)) return &d;
    return nullptr;
}

bool PadInput::Read(const GUID& instance, PadState& st)
{
    st = PadState();
    if (!hwnd_) return false;
    for (size_t i = 0; i < devices_.size(); i++) {
        if (!GuidEq(devices_[i].instance, instance)) continue;
        Handle& h = handles_[i];
        if (!h.dev) return false;
        if (!h.ready) h.ready = h.formatSet && SUCCEEDED(h.dev->SetCooperativeLevel(hwnd_, DISCL_BACKGROUND | DISCL_NONEXCLUSIVE));
        if (!h.ready) return false;
        DIJOYSTATE2 raw = {};
        h.dev->Poll();
        HRESULT hr = h.dev->GetDeviceState(sizeof raw, &raw);
        if (FAILED(hr) && SUCCEEDED(h.dev->Acquire())) {
            h.dev->Poll();
            hr = h.dev->GetDeviceState(sizeof raw, &raw);
        }
        if (FAILED(hr)) return false;
        st = ToState(raw, devices_[i].povs);
        return true;
    }
    return false;
}

bool PadInput::Last(const GUID& instance, PadState& st) const
{
    for (size_t i = 0; i < devices_.size(); i++) {
        if (!GuidEq(devices_[i].instance, instance)) continue;
        if (!handles_[i].hasLast) return false;
        st = handles_[i].last;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- Roster

void Roster::Load()
{
    items_.clear();
    dirty_ = false;
    std::wstring path = RosterPath();
    std::vector<wchar_t> names(32768);
    DWORD n = GetPrivateProfileSectionNamesW(names.data(), (DWORD)names.size(), path.c_str());
    if (n == 0) return;
    for (const wchar_t* p = names.data(); *p; p += wcslen(p) + 1) {
        KnownPad k;
        if (!GuidParse(p, k.instance)) continue;
        k.name = IniGet(path, p, L"Name");
        k.vid = (uint16_t)wcstoul(IniGet(path, p, L"Vid", L"0").c_str(), nullptr, 16);
        k.pid = (uint16_t)wcstoul(IniGet(path, p, L"Pid", L"0").c_str(), nullptr, 16);
        k.lastSeen = _wcstoui64(IniGet(path, p, L"LastSeen", L"0").c_str(), nullptr, 10);
        k.hasRules = RulesFromHex(IniGet(path, p, L"Rules"), k.rules);
        items_.push_back(k);
    }
}

void Roster::Save()
{
    if (!dirty_) return;
    std::wstring path = RosterPath();
    EnsureUnicodeIni(path);
    for (const KnownPad& k : items_) {
        std::wstring sec = GuidStr(k.instance);
        WritePrivateProfileStringW(sec.c_str(), L"Name", k.name.c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"Vid", Fmt(L"%04X", k.vid).c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"Pid", Fmt(L"%04X", k.pid).c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"LastSeen", Fmt(L"%llu", (unsigned long long)k.lastSeen).c_str(), path.c_str());
        WritePrivateProfileStringW(sec.c_str(), L"Rules", k.hasRules ? RulesToHex(k.rules).c_str() : nullptr, path.c_str());
    }
    dirty_ = false;
}

KnownPad* Roster::FindMutable(const GUID& instance)
{
    for (KnownPad& k : items_)
        if (GuidEq(k.instance, instance)) return &k;
    return nullptr;
}

const KnownPad* Roster::Find(const GUID& instance) const
{
    return const_cast<Roster*>(this)->FindMutable(instance);
}

void Roster::Seen(const PadDevice& d)
{
    if (d.ignored) return;
    KnownPad* k = FindMutable(d.instance);
    if (!k) {
        items_.emplace_back();
        k = &items_.back();
        k->instance = d.instance;
    }
    k->name = d.name;
    k->vid = d.vid;
    k->pid = d.pid;
    k->lastSeen = NowFileTime();
    dirty_ = true;
}

void Roster::RememberRules(const GUID& instance, const HidRule rules[24])
{
    if (GuidIsNull(instance) || RulesBlank(rules)) return;
    KnownPad* k = FindMutable(instance);
    if (!k) return;     // only pads this tool has actually seen are kept
    if (k->hasRules && memcmp(k->rules, rules, sizeof k->rules) == 0) return;
    memcpy(k->rules, rules, sizeof k->rules);
    k->hasRules = true;
    dirty_ = true;
}

// ---------------------------------------------------------------- registry

bool RegistryFindPad(const GUID& instance, uint16_t& vid, uint16_t& pid, std::wstring& name)
{
    static const wchar_t kRoot[] = L"System\\CurrentControlSet\\Control\\MediaProperties\\PrivateProperties";
    HKEY di = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, (std::wstring(kRoot) + L"\\DirectInput").c_str(), 0, KEY_READ, &di) != ERROR_SUCCESS)
        return false;
    bool found = false;
    wchar_t model[128];
    for (DWORD i = 0; !found; i++) {
        DWORD len = _countof(model);
        if (RegEnumKeyExW(di, i, model, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        unsigned v = 0, p = 0;
        if (swscanf(model, L"VID_%4x&PID_%4x", &v, &p) != 2) continue;
        HKEY cal = nullptr;
        if (RegOpenKeyExW(di, (std::wstring(model) + L"\\Calibration").c_str(), 0, KEY_READ, &cal) != ERROR_SUCCESS) continue;
        wchar_t index[32];
        for (DWORD j = 0; !found; j++) {
            len = _countof(index);
            if (RegEnumKeyExW(cal, j, index, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            GUID g = {};
            DWORD size = sizeof g, type = 0;
            if (RegGetValueW(cal, index, L"GUID", RRF_RT_REG_BINARY, &type, &g, &size) == ERROR_SUCCESS &&
                size == sizeof g && GuidEq(g, instance)) {
                found = true;
                vid = (uint16_t)v;
                pid = (uint16_t)p;
            }
        }
        RegCloseKey(cal);
    }
    RegCloseKey(di);
    if (!found) return false;

    wchar_t buf[256] = L"";
    DWORD size = sizeof buf;
    std::wstring oem = std::wstring(kRoot) + Fmt(L"\\Joystick\\OEM\\VID_%04X&PID_%04X", vid, pid);
    if (RegGetValueW(HKEY_CURRENT_USER, oem.c_str(), L"OEMName", RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) {
        size = sizeof buf;
        if (RegGetValueW(HKEY_LOCAL_MACHINE, oem.c_str(), L"OEMName", RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
            buf[0] = 0;
    }
    name = buf;
    return true;
}

int RegistryModelCount(const GUID& instance)
{
    static const wchar_t kRoot[] = L"System\\CurrentControlSet\\Control\\MediaProperties\\PrivateProperties\\DirectInput";
    HKEY di = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRoot, 0, KEY_READ, &di) != ERROR_SUCCESS) return 0;
    int result = 0;
    wchar_t model[128];
    for (DWORD i = 0; !result; i++) {
        DWORD len = _countof(model);
        if (RegEnumKeyExW(di, i, model, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        HKEY cal = nullptr;
        if (RegOpenKeyExW(di, (std::wstring(model) + L"\\Calibration").c_str(), 0, KEY_READ, &cal) != ERROR_SUCCESS) continue;
        int count = 0;
        bool here = false;
        wchar_t index[32];
        for (DWORD j = 0;; j++) {
            len = _countof(index);
            if (RegEnumKeyExW(cal, j, index, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            GUID g = {};
            DWORD size = sizeof g, type = 0;
            if (RegGetValueW(cal, index, L"GUID", RRF_RT_REG_BINARY, &type, &g, &size) != ERROR_SUCCESS || size != sizeof g) continue;
            count++;
            here = here || GuidEq(g, instance);
        }
        RegCloseKey(cal);
        if (here) result = count;
    }
    RegCloseKey(di);
    return result;
}
