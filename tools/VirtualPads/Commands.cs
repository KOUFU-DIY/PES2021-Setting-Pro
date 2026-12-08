// What can be done with the pads, in one place: the window's buttons call these operations directly and
// commands from another start of the program ("VirtualPads.exe add 2", see Program.cs) arrive as text.
// Always runs on the window's thread; the waits (between two plug-ins, while a key is down) do not block it.
using System.Text;

namespace VirtualPads;

/// <summary>The answer to a command: the exit code for the caller and the text to show.</summary>
internal readonly record struct CommandResult(int Code, string Text)
{
    public static CommandResult Ok(string text) => new(0, text);
    public static CommandResult Fail(string text) => new(1, text);
}

internal sealed class Commands(PadManager pads, Action show, Action exit)
{
    public const string Help = """
        VirtualPads - 虚拟 Xbox 360 手柄，做游戏测试用（和远程同玩软件创建的是同一种）

        用法: VirtualPads.exe [命令]
          (无命令)                    打开窗口
          add [数量] [间隔毫秒]       添加手柄并插入（默认 1 只；写了间隔就隔这么久插一只）
          unplug <手柄>               拔出（留在列表里，可以再插入）
          plug <手柄>                 插入
          replug <手柄> [停顿毫秒]    拔出，停一下再插入（默认停 1000 毫秒）
          remove <手柄>               拔出并从列表里删除
          press <手柄> <按键> [毫秒]  按一下按键（默认按 150 毫秒）
          hold <手柄> <按键>          按住按键
          release <手柄> [按键]       松开按键（不写按键就全部松开）
          list                        列出手柄：状态、XInput 位置、收到的震动、按住的键
          log [行数]                  显示最近的记录（默认 50 行）
          show                        打开窗口，或把已打开的窗口调到前面
          exit                        拔出所有手柄并关闭程序

        <手柄> 是列表里的编号；可以写 all，也可以写 1,3 这样的几个编号。
        按键: A B X Y LB RB LT RT BACK START GUIDE LS RS UP DOWN LEFT RIGHT

        命令由打开着的窗口执行，结果显示在这里。窗口没有打开时，add 和 show 会先把它打开。
        需要 ViGEmBus 驱动。
        """;

    const int DefaultPause = 1000;
    const int DefaultPress = 150;
    const int MaxWait = 60000;

    static readonly string[] Names = ["add", "plug", "unplug", "replug", "remove", "press", "hold", "release", "list", "log", "show", "exit"];

    public static bool Knows(string name) => Array.IndexOf(Names, name) >= 0;

    public async Task<CommandResult> Execute(string[] args)
    {
        string name = args.Length > 0 ? args[0].ToLowerInvariant() : "";
        string? Arg(int i) => args.Length > i ? args[i] : null;
        List<VirtualPad> chosen;
        PadButton button;
        string problem;

        switch (name)
        {
            case "add":
            {
                int count = 1, interval = 0;
                if (Arg(1) is string c && !(int.TryParse(c, out count) && count >= 1 && count <= PadManager.MaxPads))
                    return CommandResult.Fail($"数量要写 1 到 {PadManager.MaxPads} 的数字");
                if (Arg(2) is string w && !TryWait(w, out interval)) return CommandResult.Fail(WaitProblem("间隔"));
                return await Add(count, interval);
            }
            case "plug":
                return Select(Arg(1), out chosen, out problem) ? Plug(chosen) : CommandResult.Fail(problem);
            case "unplug":
                return Select(Arg(1), out chosen, out problem) ? Unplug(chosen) : CommandResult.Fail(problem);
            case "replug":
            {
                int pause = DefaultPause;
                if (!Select(Arg(1), out chosen, out problem)) return CommandResult.Fail(problem);
                if (Arg(2) is string w && !TryWait(w, out pause)) return CommandResult.Fail(WaitProblem("停顿"));
                return await Replug(chosen, pause);
            }
            case "remove":
                return Select(Arg(1), out chosen, out problem) ? Remove(chosen) : CommandResult.Fail(problem);
            case "press":
            {
                int time = DefaultPress;
                if (!Select(Arg(1), out chosen, out problem)) return CommandResult.Fail(problem);
                if (!Key(Arg(2), out button, out problem)) return CommandResult.Fail(problem);
                if (Arg(3) is string w && !(TryWait(w, out time) && time > 0)) return CommandResult.Fail(WaitProblem("按住的时间"));
                return await Press(chosen, button, time);
            }
            case "hold":
                if (!Select(Arg(1), out chosen, out problem)) return CommandResult.Fail(problem);
                if (!Key(Arg(2), out button, out problem)) return CommandResult.Fail(problem);
                return Hold(chosen, button);
            case "release":
                if (!Select(Arg(1), out chosen, out problem)) return CommandResult.Fail(problem);
                if (Arg(2) is null or "all") return Release(chosen, null);
                return Key(Arg(2), out button, out problem) ? Release(chosen, button) : CommandResult.Fail(problem);
            case "list":
                return CommandResult.Ok(List());
            case "log":
            {
                int count = 50;
                if (Arg(1) is string c && !(int.TryParse(c, out count) && count >= 1)) return CommandResult.Fail("行数要写大于 0 的数字");
                string[] lines = pads.Log.Last(count);
                return CommandResult.Ok(lines.Length == 0 ? "（还没有记录）" : string.Join('\n', lines));
            }
            case "show":
                show();
                return CommandResult.Ok("");
            case "exit":
                exit();
                return CommandResult.Ok("已关闭 VirtualPads，虚拟手柄都拔出了。");
            default:
                return CommandResult.Fail($"不认识的命令：{name}");
        }
    }

    /// <summary>Adds pads one after the other; <paramref name="added"/> receives them (also when it stops half-way).</summary>
    public async Task<CommandResult> Add(int count, int intervalMs, List<VirtualPad>? added = null)
    {
        added ??= [];
        try
        {
            for (int i = 0; i < count; i++)
            {
                if (i > 0 && intervalMs > 0) await Task.Delay(intervalMs);
                added.Add(pads.Add());
            }
        }
        catch (PadException ex)
        {
            return CommandResult.Fail(added.Count == 0 ? ex.Message : $"{ex.Message}（在这之前已经添加了手柄 {Numbers(added)}）");
        }
        return CommandResult.Ok($"已添加并插入：手柄 {Numbers(added)}");
    }

    public CommandResult Plug(IReadOnlyList<VirtualPad> chosen)
    {
        var done = new List<VirtualPad>();
        try
        {
            foreach (VirtualPad pad in chosen)
            {
                if (pad.Plugged) continue;
                pads.Plug(pad);
                done.Add(pad);
            }
        }
        catch (PadException ex)
        {
            return CommandResult.Fail(ex.Message);
        }
        return CommandResult.Ok(done.Count == 0 ? "选中的手柄本来就插着。" : $"已插入：手柄 {Numbers(done)}");
    }

    public CommandResult Unplug(IReadOnlyList<VirtualPad> chosen)
    {
        List<VirtualPad> done = chosen.Where(p => p.Plugged).ToList();
        foreach (VirtualPad pad in done) pads.Unplug(pad);
        return CommandResult.Ok(done.Count == 0 ? "选中的手柄本来就没有插着。" : $"已拔出：手柄 {Numbers(done)}");
    }

    /// <summary>Unplugs, waits and plugs in again: a pad that dropped out, or a wireless pad that slept and woke up.</summary>
    public async Task<CommandResult> Replug(IReadOnlyList<VirtualPad> chosen, int pauseMs)
    {
        foreach (VirtualPad pad in chosen) pads.Unplug(pad);
        await Task.Delay(pauseMs);
        var back = new List<VirtualPad>();
        try
        {
            foreach (VirtualPad pad in chosen)
            {
                // removed from the list or plugged in by hand during the pause
                if (!pads.Contains(pad) || pad.Plugged) continue;
                pads.Plug(pad);
                back.Add(pad);
            }
        }
        catch (PadException ex)
        {
            return CommandResult.Fail(ex.Message);
        }
        return CommandResult.Ok(back.Count == 0 ? "没有需要重新插入的手柄。" : $"已重新插入：手柄 {Numbers(back)}（中间停了 {pauseMs} 毫秒）");
    }

    public CommandResult Remove(IReadOnlyList<VirtualPad> chosen)
    {
        foreach (VirtualPad pad in chosen) pads.Remove(pad);
        return CommandResult.Ok($"已移除：手柄 {Numbers(chosen)}");
    }

    public async Task<CommandResult> Press(IReadOnlyList<VirtualPad> chosen, PadButton button, int timeMs)
    {
        List<VirtualPad> plugged = chosen.Where(p => p.Plugged).ToList();
        if (plugged.Count == 0) return CommandResult.Fail("选中的手柄都没有插着。");
        foreach (VirtualPad pad in plugged) pads.SetButton(pad, button, true);
        await Task.Delay(timeMs);
        foreach (VirtualPad pad in plugged) pads.SetButton(pad, button, false);
        return CommandResult.Ok($"手柄 {Numbers(plugged)} 按了 {PadManager.Name(button)}（{timeMs} 毫秒）");
    }

    public CommandResult Hold(IReadOnlyList<VirtualPad> chosen, PadButton button)
    {
        List<VirtualPad> plugged = chosen.Where(p => p.Plugged).ToList();
        if (plugged.Count == 0) return CommandResult.Fail("选中的手柄都没有插着。");
        foreach (VirtualPad pad in plugged) pads.SetButton(pad, button, true);
        return CommandResult.Ok($"手柄 {Numbers(plugged)} 按住了 {PadManager.Name(button)}");
    }

    /// <summary>Lets go of one key, or of every key when <paramref name="button"/> is null.</summary>
    public CommandResult Release(IReadOnlyList<VirtualPad> chosen, PadButton? button)
    {
        foreach (VirtualPad pad in chosen)
        {
            if (button is PadButton one) pads.SetButton(pad, one, false);
            else pads.ReleaseAll(pad);
        }
        return CommandResult.Ok($"手柄 {Numbers(chosen)} 松开了{(button is PadButton b ? " " + PadManager.Name(b) : "所有按键")}");
    }

    string List()
    {
        if (pads.Pads.Count == 0) return "没有虚拟手柄。";
        var text = new StringBuilder();
        foreach (VirtualPad pad in pads.Pads)
        {
            if (text.Length > 0) text.Append('\n');
            if (!pad.Plugged)
            {
                text.Append($"手柄 {pad.Number}  已拔出");
                continue;
            }
            RumbleState r = pad.Rumble;
            string slot = pad.XInputSlot >= 0 ? (pad.XInputSlot + 1).ToString() : "无";
            string last = r.LastAt == default ? "无" : $"{r.LastLarge}/{r.LastSmall}@{r.LastAt:HH:mm:ss.fff}";
            string held = pad.Held.Count == 0 ? "无" : string.Join(",", pad.Held.Select(PadManager.Name));
            text.Append($"手柄 {pad.Number}  已插入  XInput={slot}  震动={r.Large}/{r.Small}  上次震动={last}  收到命令={r.Commands}  按住={held}");
        }
        return text.ToString();
    }

    // "all", one number or several separated by commas.
    bool Select(string? text, out List<VirtualPad> chosen, out string problem)
    {
        chosen = [];
        problem = "";
        if (string.IsNullOrEmpty(text))
        {
            problem = "要写上手柄的编号，或者 all。";
            return false;
        }
        if (pads.Pads.Count == 0)
        {
            problem = "没有虚拟手柄。";
            return false;
        }
        if (text.Equals("all", StringComparison.OrdinalIgnoreCase) || text == "*")
        {
            chosen.AddRange(pads.Pads);
            return true;
        }
        foreach (string part in text.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            VirtualPad? pad = int.TryParse(part, out int number) ? pads.Pads.FirstOrDefault(p => p.Number == number) : null;
            if (pad == null)
            {
                problem = $"没有编号是 {part} 的手柄（现有：{Numbers(pads.Pads)}）。";
                return false;
            }
            if (!chosen.Contains(pad)) chosen.Add(pad);
        }
        if (chosen.Count > 0) return true;
        problem = "要写上手柄的编号，或者 all。";
        return false;
    }

    static bool Key(string? text, out PadButton button, out string problem)
    {
        problem = "";
        if (text != null && PadManager.TryParseButton(text, out button)) return true;
        button = default;
        problem = (text == null ? "要写上按键。" : $"不认识的按键：{text}。") + "可以用的按键: A B X Y LB RB LT RT BACK START GUIDE LS RS UP DOWN LEFT RIGHT";
        return false;
    }

    static bool TryWait(string text, out int ms) => int.TryParse(text, out ms) && ms >= 0 && ms <= MaxWait;

    static string WaitProblem(string what) => $"{what}要写 0 到 {MaxWait} 的毫秒数";

    static string Numbers(IEnumerable<VirtualPad> list) => string.Join("、", list.Select(p => p.Number));
}
