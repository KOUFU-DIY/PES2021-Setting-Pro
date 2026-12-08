// Entry point. Without arguments the window opens; with a command the tool does one thing and exits,
// which is what the .bat shortcuts use.
#include "app.h"
#include "diag.h"
#include "log.h"
#include "mapping.h"
#include "release.h"
#include "rumble.h"
#include <algorithm>
#include <shellapi.h>

namespace {

HANDLE g_out = nullptr;
bool g_outIsConsole = false;

// The program is a GUI application, so it has no console of its own: write to the redirected
// output when there is one, otherwise to the console of whoever started it (cmd, a .bat file).
void OutInit()
{
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD type = (h && h != INVALID_HANDLE_VALUE) ? GetFileType(h) : FILE_TYPE_UNKNOWN;
    if (type == FILE_TYPE_DISK || type == FILE_TYPE_PIPE) {
        g_out = h;
        return;
    }
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        g_out = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (g_out == INVALID_HANDLE_VALUE) g_out = nullptr;
        g_outIsConsole = g_out != nullptr;
    }
}

void Out(const std::wstring& line)
{
    if (line.find(L'\n') == std::wstring::npos) Log(L"输出: %s", line.c_str());
    if (!g_out) return;
    std::wstring s = line + L"\r\n";
    DWORD put = 0;
    if (g_outIsConsole) {
        WriteConsoleW(g_out, s.c_str(), (DWORD)s.size(), &put, nullptr);
    } else {
        int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
        std::string utf8(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &utf8[0], n, nullptr, nullptr);
        WriteFile(g_out, utf8.data(), (DWORD)utf8.size(), &put, nullptr);
    }
}

const wchar_t kHelp[] =
    L"PES2021 Settings Pro - eFootball PES 2021 手柄快速设置\r\n"
    L"\r\n"
    L"用法: PES2021SettingsPro.exe [命令] [选项]\r\n"
    L"  (无命令)    打开窗口\r\n"
    L"  update      更新所有手柄：已连接的手柄按插入先后依次入座（--kbd：1 号控制器留空）\r\n"
    L"  add         新手柄补位：已入座的不动，新手柄进空位\r\n"
    L"  join        打开「按键入座」：每人按一下手柄，按先后顺序入座\r\n"
    L"  apply       把 settings.dat 的手柄表应用到运行中的游戏；已经一致时让游戏重新匹配所有手柄（--full：总是这样做）\r\n"
    L"  clear       清空控制器 1~8\r\n"
    L"  restore     用 settings.dat.bak 还原\r\n"
    L"  xinput on|off   切换 XInput 模式（重启游戏后生效）\r\n"
    L"  list        列出手柄和当前分配\r\n"
    L"  status      显示设置文件和游戏状态（--deep 输出更多诊断信息）\r\n"
    L"  diag        把完整的诊断快照写进日志，并把日志导出到桌面\r\n"
    L"  rumble test 让每只已连接的手柄依次震一下（左马达、右马达各 0.25 秒；有扳机马达的手柄接着震一下扳机），看哪些手柄能由本工具驱动震动\r\n"
    L"  rumble [秒] 在本进程里运行震动转发并显示状态（默认 120 秒；平时由窗口在后台做）\r\n"
    L"  version     显示本程序的版本，并到 GitHub 上看有没有新版本\r\n"
    L"\r\n"
    L"选项:\r\n"
    L"  --kbd           1 号控制器留空（键盘玩家占位）\r\n"
    L"  --no-live       只写文件，不应用到运行中的游戏\r\n"
    L"  --full          apply：让游戏把所有手柄重新接入一次（会重置阵营选择、打断比赛）\r\n"
    L"  --light         apply：只做不影响其他手柄的更新，做不到就不动游戏\r\n"
    L"  --dry-run       只显示将要写入的结果，不写文件\r\n"
    L"  --no-gui        update 放不下所有手柄时直接报错，不弹出「按键入座」\r\n"
    L"  --settings <文件>   操作指定的 settings.dat（不会触碰游戏）\r\n";

struct Cli {
    std::wstring command;
    std::wstring argument;
    std::wstring path;
    bool customPath = false;
    bool kbd = false, noLive = false, dryRun = false, noGui = false, deep = false, full = false, light = false;
};

std::wstring ModeText(const SettingsData& s)
{
    return (s.flags & F_XINPUT) ? L"XInput（最多 4 个手柄，下面的分配不生效）" : L"DirectInput";
}

void PrintSlots(const SettingsData& s, const std::vector<PadDevice>& attached, const Roster& roster, const Config& cfg)
{
    for (int n = 1; n <= 8; n++) {
        const GUID& g = s.hid[n].guid;
        if (GuidIsNull(g)) {
            Out(Fmt(L"  控制器 %d  (空)", n));
            continue;
        }
        PadLabel label = DescribePad(g, attached, roster, cfg);
        const wchar_t* state = label.attached ? (label.ignored ? L"已连接·虚拟手柄" : L"已连接")
                             : label.ignored ? L"未连接·虚拟手柄"
                             : label.known ? L"未连接·预登记" : L"未连接·未知设备";
        Out(Fmt(L"  控制器 %d  %-40s [%s]  %04X:%04X  %s", n, label.name.c_str(), state, label.vid, label.pid, GuidStr(g).c_str()));
    }
}

void PrintDevices(const std::vector<PadDevice>& attached)
{
    if (attached.empty()) {
        Out(L"  (没有检测到手柄)");
        return;
    }
    int i = 0;
    for (const PadDevice& d : attached) {
        Out(Fmt(L"  [%d] %-40s %04X:%04X  %s  轴%d 键%d 帽%d  JoyId=%d%s", i++, d.name.c_str(), d.vid, d.pid, GuidStr(d.instance).c_str(),
            d.axes, d.buttons, d.povs, d.joystickId, d.ignored ? L"  (已忽略)" : L""));
    }
}

int RunCli(HINSTANCE inst, const Cli& cli)
{
    OutInit();
    if (cli.command == L"help" || cli.command == L"--help" || cli.command == L"-h" || cli.command == L"/?") {
        Out(kHelp);
        return 0;
    }

    LogOpen(L"命令 " + cli.command + (cli.argument.empty() ? L"" : L" " + cli.argument) + (cli.kbd ? L" --kbd" : L"") +
        (cli.noLive ? L" --no-live" : L"") + (cli.dryRun ? L" --dry-run" : L"") + (cli.customPath ? L" --settings " + cli.path : L""));
    Config cfg;
    cfg.Load();
    if (cli.command == L"version") {
        // Exit code: 0 = this is the latest, 1 = a newer release is out, 2 = GitHub gave no answer.
        Out(std::wstring(L"PES2021 Settings Pro ") + APP_VERSION);
        const ReleaseCheck r = CheckRelease();
        if (r.result == ReleaseCheck::Failed) {
            Out(L"没有查到新版本的信息：" + r.error + L"。");
            return 2;
        }
        if (r.result == ReleaseCheck::Newer) {
            Out(L"有新版本 " + VersionText(r.latest) + L"，下载页: " + kReleasePage);
            return 1;
        }
        Out(L"已经是最新版本（GitHub 上最新的是 " + VersionText(r.latest) + L"）。");
        return 0;
    }
    if (cli.command == L"join") {
        if (cli.kbd) {
            cfg.keyboardFirst = true;
            cfg.Save();
        }
        GuiOptions opt;
        opt.settingsPath = cli.path;
        opt.customPath = cli.customPath;
        opt.startJoin = true;
        return RunGui(inst, opt);
    }

    Roster roster;
    roster.Load();
    PadInput input;
    std::wstring err;
    if (!input.Init(nullptr, err)) {
        Out(err);
        return 1;
    }
    input.Refresh(cfg);
    const std::vector<PadDevice>& attached = input.Devices();
    for (const PadDevice& d : attached) roster.Seen(d);

    if (cli.command == L"rumble") {
        roster.Save();
        if (cli.argument == L"test") {
            // One short pulse per pad, to see which pads this tool can make vibrate. No game needed.
            if (attached.empty()) Out(L"  (没有检测到手柄)");
            int n = 0;
            for (const PadDevice& d : attached) {
                const std::wstring face = XusbInterfaceOf(d.path);
                HANDLE h = XusbOpen(face);
                if (h == INVALID_HANDLE_VALUE) {
                    Out(Fmt(L"  [%d] %s: %s", n++, d.name.c_str(), face.empty() ? L"没有 Xbox 类的驱动接口，不能震动" : L"驱动接口打不开"));
                    continue;
                }
                bool ok = XusbVibrate(h, 160, 0);
                Sleep(250);
                ok = XusbVibrate(h, 0, 160) && ok;
                Sleep(250);
                ok = XusbVibrate(h, 0, 0) && ok;
                // The trigger motors, with the command the strong mode uses. Only Xbox One type pads have it.
                std::wstring triggers = L"没有扳机马达（Xbox 360 类或虚拟手柄）";
                if (XusbHasTriggerMotors(face)) {
                    Sleep(200);
                    const uint8_t level = (uint8_t)cfg.triggerPercent;
                    const bool sent = XusbVibrate4(h, 0, 0, level, level);
                    Sleep(400);
                    XusbVibrate4(h, 0, 0, 0, 0);
                    triggers = sent ? Fmt(L"再两个扳机 0.4 秒（强度 %d%%）", cfg.triggerPercent) : L"扳机马达的命令被驱动拒绝";
                }
                CloseHandle(h);
                Out(Fmt(L"  [%d] %s: %s；%s", n++, d.name.c_str(), ok ? L"已发送（左马达 0.25 秒，再右马达 0.25 秒）" : L"驱动拒绝了命令", triggers.c_str()));
                Out(L"       " + face);
            }
            return 0;
        }
        // The forwarding itself, in this process, saying what it does.
        const int seconds = cli.argument.empty() ? 120 : std::max(1, _wtoi(cli.argument.c_str()));
        const bool strong = cfg.vibration == Config::VibrationStrong;
        RumbleBridge bridge;
        bridge.Start(strong ? RumbleBridge::Strong : RumbleBridge::Game, cfg.triggerPercent);
        Out(Fmt(L"震动转发运行 %d 秒（%s）；明细在日志里。", seconds, strong ? L"加强：带扳机马达" : L"原版"));
        RumbleBridge::Status last;
        for (int tick = 0; tick < seconds * 2; tick++) {
            Sleep(500);
            const RumbleBridge::Status s = bridge.GetStatus();
            if (tick == 1 || s.watching != last.watching || s.bound != last.bound || s.pads != last.pads || s.gameOff != last.gameOff ||
                s.commands != last.commands || s.triggerPads != last.triggerPads)
                Out(Fmt(L"  读取游戏=%s  有手柄的控制器=%d  其中可震动=%d  带扳机=%d  游戏内震动选项=%s  已发送命令=%llu", s.watching ? L"是" : L"否",
                    s.bound, s.pads, s.triggerPads, !s.watching ? L"-" : s.gameOff ? L"关" : L"开", s.commands));
            last = s;
        }
        bridge.Stop();
        return 0;
    }

    SettingsData cur;
    LoadResult loaded = LoadSettings(cli.path, cur);
    LiveGame live;
    const bool pushLive = !cli.noLive && !cli.customPath;

    if (cli.command == L"diag") {
        if (loaded != LoadResult::Ok) InitDefaultSettings(cur);
        std::wstring text = DiagFull(cli.path, loaded == LoadResult::Ok, cur, attached, roster, cfg, live);
        LogText(L"诊断快照（diag 命令）:", text);
        Out(text);
        std::wstring file = ExportLog();
        Out(file.empty() ? L"导出失败，日志原件在: " + LogFilePath() : L"日志已导出: " + file);
        roster.Save();
        return file.empty() ? 1 : 0;
    }

    if (cli.command == L"list" || cli.command == L"status") {
        Out(L"设置文件: " + cli.path);
        if (loaded != LoadResult::Ok) {
            Out(loaded == LoadResult::Missing ? L"  文件不存在。" : L"  文件无法读取或内容无效。");
        } else {
            Out(Fmt(L"  模式: %s   标志位: 0x%X   分辨率: %ux%u", ModeText(cur).c_str(), cur.flags, cur.width, cur.height));
            PrintSlots(cur, attached, roster, cfg);
        }
        Out(L"已连接的手柄:");
        PrintDevices(attached);
        if (cli.command == L"status") {
            Out(live.Diagnostics(cli.deep));
            if (loaded == LoadResult::Ok) Out(DiagGameDevices(live, attached, cur));
        }
        roster.Save();
        return loaded == LoadResult::Ok ? 0 : 1;
    }

    if (cli.command == L"restore") {
        SettingsData bak;
        if (LoadSettings(cli.path + L".bak", bak) != LoadResult::Ok) {
            Out(L"没有可用的备份文件: " + cli.path + L".bak");
            return 1;
        }
        if (loaded != LoadResult::Ok) InitDefaultSettings(cur);
        CommitResult c = CommitSettings(cli.path, cur, bak, false, pushLive, LiveGame::Auto, live, roster, attached, cfg);
        if (c.ok) {
            Seats restored;
            restored.Load();
            restored.Remember(bak, attached, false);
            restored.Save();
        }
        Out(c.ok ? L"已用备份还原。" + c.message : c.message);
        return c.ok ? 0 : 1;
    }

    if (loaded == LoadResult::IoError) {
        Out(L"无法读取设置文件: " + cli.path);
        return 1;
    }
    const bool applyOnly = cli.command == L"apply" || cli.command == L"live";
    if (loaded != LoadResult::Ok) {
        if (applyOnly) {
            Out(L"没有有效的设置文件: " + cli.path);
            return 1;
        }
        Out(L"没有找到有效的 settings.dat，将按游戏的默认值新建。");
        InitDefaultSettings(cur);
    }

    // Pads of one model swap GUIDs when one of them comes or goes: first put every seated pad back on its controller.
    const SettingsData onDisk = cur;
    Seats seats;
    seats.Load();
    const bool followed = seats.Reconcile(cur, attached);
    if (followed) Out(L"同型号手柄的编号变了，已按原来的座位调整。");

    if (applyOnly) {
        if (cli.customPath) {
            Out(L"指定了 --settings 时不会触碰游戏。");
            return 1;
        }
        if (followed) {
            CommitResult c = CommitSettings(cli.path, onDisk, cur, true, false, LiveGame::Auto, live, roster, attached, cfg);
            if (!c.ok) {
                Out(c.message);
                return 1;
            }
        }
        seats.Remember(cur, attached, true);
        seats.Save();
        // Something is not applied yet: the least disturbing way. Already in line (or --full): match all pads again.
        const bool full = cli.full || (!cli.light && live.Open() == LiveGame::Ready && live.InSync(cur, attached));
        const ULONGLONG start = GetTickCount64();
        LiveGame::ApplyResult r = live.Apply(cur, full ? LiveGame::Full : cli.light ? LiveGame::LightOnly : LiveGame::Auto, attached);
        if (r.state == LiveGame::NotRunning) {
            Out(L"游戏没有在运行。");
            return 1;
        }
        std::wstring message = DescribeLive(r, cur, attached, roster, cfg);
        LogLive(r, GetTickCount64() - start, message, live, cur, attached);
        Out(message);
        return (r.applied || r.pending) ? 0 : 1;
    }

    SettingsData next = cur;
    std::wstring summary;
    bool keepVacant = true;     // only a fresh layout forgets where disconnected pads sat
    if (cli.command == L"xinput") {
        if (cli.argument == L"on") next.flags |= F_XINPUT;
        else if (cli.argument == L"off") next.flags &= ~(uint32_t)F_XINPUT;
        else {
            Out(L"用法: xinput on|off");
            return 1;
        }
        summary = Fmt(L"已切换为 %s 模式，重启游戏后生效。", (next.flags & F_XINPUT) ? L"XInput" : L"DirectInput");
    } else {
        AssignRequest rq;
        rq.seats = &seats;
        rq.from = (cli.kbd || cfg.keyboardFirst) ? 2 : 1;
        if (cli.command == L"update") {
            rq.op = AssignRequest::Update;
        } else if (cli.command == L"add") {
            rq.op = AssignRequest::Add;
        } else if (cli.command == L"clear") {
            rq.op = AssignRequest::Clear;
        } else {
            Out(L"未知命令: " + cli.command);
            Out(kHelp);
            return 1;
        }
        AssignResult r = BuildAssignment(cur, attached, roster, cfg, rq, next);
        if (!r.ok) {
            Out(r.message);
            if (r.leftOut && !cli.noGui && !cli.dryRun) {
                // More pads than seats: let the players pick by pressing a button.
                cfg.keyboardFirst = rq.from == 2;
                cfg.Save();
                roster.Save();
                input.Shutdown();
                GuiOptions opt;
                opt.settingsPath = cli.path;
                opt.customPath = cli.customPath;
                opt.startJoin = true;
                return RunGui(inst, opt);
            }
            return 2;
        }
        summary = r.message;
        keepVacant = rq.op == AssignRequest::Add;
        if (cli.kbd && !cfg.keyboardFirst) {
            cfg.keyboardFirst = true;       // the window shows the same choice
            cfg.Save();
        }
    }

    if (cli.dryRun) {
        Out(L"[试运行，未写入] " + summary);
        Out(Fmt(L"  模式: %s", ModeText(next).c_str()));
        PrintSlots(next, attached, roster, cfg);
        return 0;
    }
    CommitResult c = CommitSettings(cli.path, onDisk, next, true, pushLive, LiveGame::Auto, live, roster, attached, cfg);
    if (!c.ok) {
        Out(c.message);
        return 1;
    }
    seats.Remember(next, attached, keepVacant);
    seats.Save();
    Out(summary + c.message);
    Out(Fmt(L"  模式: %s", ModeText(next).c_str()));
    PrintSlots(next, attached, roster, cfg);
    return 0;
}

} // namespace

int APIENTRY wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int)
{
    Cli cli;
    cli.path = DefaultSettingsPath();
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; i++) {
        std::wstring a = argv[i];
        if (a == L"--kbd") cli.kbd = true;
        else if (a == L"--no-live") cli.noLive = true;
        else if (a == L"--dry-run") cli.dryRun = true;
        else if (a == L"--no-gui") cli.noGui = true;
        else if (a == L"--deep") cli.deep = true;
        else if (a == L"--full") cli.full = true;
        else if (a == L"--light") cli.light = true;
        else if (a == L"--settings" && i + 1 < argc) {
            cli.path = argv[++i];
            cli.customPath = true;
        } else if (cli.command.empty()) cli.command = a;
        else if (cli.argument.empty()) cli.argument = a;
    }
    if (argv) LocalFree(argv);

    if (cli.command.empty()) {
        GuiOptions opt;
        opt.settingsPath = cli.path;
        opt.customPath = cli.customPath;
        return RunGui(inst, opt);
    }
    return RunCli(inst, cli);
}
