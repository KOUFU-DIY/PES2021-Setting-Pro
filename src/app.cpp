#include "app.h"
#include "diag.h"
#include "log.h"

std::wstring DescribeLive(const LiveGame::ApplyResult& r, const SettingsData& s, const std::vector<PadDevice>& attached,
                          const Roster& roster, const Config& cfg)
{
    std::wstring text = r.note;
    if (r.state != LiveGame::Ready || r.xinput) return text;
    // The game's pads were changing while this was done and it is looked at again in a moment: too early to say
    // that a pad is missing and to send somebody re-plugging it.
    if (r.retryLater) return text;

    // Pads the game does not hold, whatever else happened.
    std::wstring conflicts, lost;
    for (int n = 1; n <= 8; n++) {
        if (!r.missing[n - 1]) continue;
        PadLabel label = DescribePad(s.hid[n].guid, attached, roster, cfg);
        if (!r.conflictWith[n - 1].empty()) {
            std::wstring holder = L"另一只同型号手柄";
            for (const PadDevice& d : attached)
                if (_wcsicmp(d.path.c_str(), r.conflictWith[n - 1].c_str()) == 0)
                    holder = L"「" + DescribePad(d.instance, attached, roster, cfg).name + L"」";
            conflicts += Fmt(L"控制器 %d（%s）在游戏里的编号被%s占着；", n, label.name.c_str(), holder.c_str());
        } else {
            if (!lost.empty()) lost += L"、";
            lost += Fmt(L"控制器 %d（%s）", n, label.name.c_str());
        }
    }
    if (!conflicts.empty())
        text += L"同型号手柄编号冲突：" + conflicts + L"把占着编号的那只手柄重新插拔一次，或重启游戏。";
    if (!lost.empty()) text += L"游戏没有识别到这些已连接的手柄：" + lost + L"，重新插拔一次试试。";

    if (!(r.applied || r.pending) || r.unchanged) return text;
    std::wstring names;
    if (r.rematched || r.light) {
        // The game was given every connected pad of the table; name the ones that still have no device.
        if (!r.applied) return text;
        for (int n = 1; n <= 8; n++) {
            if (GuidIsNull(s.hid[n].guid) || r.bound[n - 1] || r.missing[n - 1]) continue;
            PadLabel label = DescribePad(s.hid[n].guid, attached, roster, cfg);
            if (!label.attached) continue;      // a pad that is not connected binds by itself when it is plugged in
            if (!names.empty()) names += L"、";
            names += Fmt(L"控制器 %d（%s）", n, label.name.c_str());
        }
        if (!names.empty()) text += L"这些手柄已连接但游戏里还没有绑定上，重新插拔一次即可：" + names + L"。";
        return text;
    }
    for (const GUID& g : r.rebind) {
        PadLabel label = DescribePad(g, attached, roster, cfg);
        if (!label.attached) continue;
        if (!names.empty()) names += L"、";
        names += label.name;
    }
    if (!names.empty()) text += L"这些已连接的手柄换了位置，需要重新插拔一次才会生效：" + names + L"。";
    return text;
}

void LogLive(const LiveGame::ApplyResult& r, ULONGLONG elapsedMs, const std::wstring& message, LiveGame& live, const SettingsData& s,
             const std::vector<PadDevice>& attached)
{
    if (r.state == LiveGame::NotRunning) {
        Log(L"热更新: 游戏未运行");
        return;
    }
    std::wstring bound, detail;
    for (int n = 0; n < 8; n++) bound += r.bound[n] ? L'1' : L'0';
    Log(L"热更新: 状态=%s 已套用=%d 未变化=%d 待处理=%d 局部=%d 全量=%d 需要全量=%d%s 稍后重试=%d 改名=%d XInput=%d 控制器1~8有设备=%s 用时=%llums 提示=%s",
        LiveGame::StateText(r.state), (int)r.applied, (int)r.unchanged, (int)r.pending, (int)r.light, (int)r.rematched, (int)r.needsFull,
        r.whyFull.empty() ? L"" : (L"（" + r.whyFull + L"）").c_str(), (int)r.retryLater, r.renamed, (int)r.xinput, bound.c_str(),
        (unsigned long long)elapsedMs, message.c_str());
    if (r.state != LiveGame::Ready) return;
    for (int n = 1; n <= 8; n++) {
        if (GuidIsNull(s.hid[n].guid)) continue;
        detail += Fmt(L"控制器%d 文件GUID=%s 给游戏的GUID=%s%s%s%s%s\r\n", n, GuidStr(s.hid[n].guid).c_str(), GuidStr(r.want.hid[n].guid).c_str(),
            r.translated[n - 1] ? L" [换成了游戏自己的编号]" : L"", r.missing[n - 1] ? L" [游戏没有这只手柄]" : L"",
            r.announced[n - 1] ? L" [已补发接入通知]" : L"",
            r.conflictWith[n - 1].empty() ? L"" : (L" [编号被占用: " + r.conflictWith[n - 1] + L"]").c_str());
    }
    LogText(L"热更新明细:", detail);
    LogText(L"热更新后游戏内的状态:", live.Diagnostics(false) + DiagGameDevices(live, attached, s));
}

CommitResult CommitSettings(const std::wstring& path, const SettingsData& before, const SettingsData& after, bool makeBackup,
                            bool pushLive, LiveGame::ApplyMode liveMode, LiveGame& live, Roster& roster,
                            const std::vector<PadDevice>& attached, const Config& cfg)
{
    CommitResult c;
    // Keep the mapping of every pad that is in the file now, so it comes back if the pad returns later.
    for (int n = 1; n <= 8; n++) roster.RememberRules(before.hid[n].guid, before.hid[n].rule);
    roster.Save();

    if (memcmp(&before, &after, sizeof before) == 0 && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        c.ok = true;
        Log(L"写入: 内容没有变化，未写文件");
    } else {
        std::wstring err;
        if (!SaveSettings(path, after, makeBackup, err)) {
            c.message = err;
            Log(L"写入失败: %s", err.c_str());
            return c;
        }
        c.ok = c.written = true;
        LogText(Fmt(L"已写入 %s", path.c_str()), DiagSettings(after, attached, roster, cfg));
    }
    if (pushLive) {
        const ULONGLONG start = GetTickCount64();
        c.live = live.Apply(after, liveMode, attached);
        c.message = DescribeLive(c.live, after, attached, roster, cfg);
        LogLive(c.live, GetTickCount64() - start, c.message, live, after, attached);
    }
    return c;
}
