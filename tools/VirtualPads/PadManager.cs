// The virtual pads and the connection to the ViGEmBus driver that makes them appear in Windows.
// Everything here is called on the window's thread, except the vibration notifications: the ViGEm library
// delivers those on a thread of its own, so the values they touch are guarded by a lock.
using System.Runtime.CompilerServices;
using Nefarius.ViGEm.Client;
using Nefarius.ViGEm.Client.Exceptions;
using Nefarius.ViGEm.Client.Targets;
using Nefarius.ViGEm.Client.Targets.Xbox360;

namespace VirtualPads;

/// <summary>The keys of a pad that can be pressed from the window or by a command.</summary>
internal enum PadButton { Up, Down, Left, Right, A, B, X, Y, LB, RB, LT, RT, Back, Start, Guide, LS, RS }

/// <summary>Something went wrong; the message is meant for the person using the program.</summary>
internal sealed class PadException(string message) : Exception(message);

/// <summary>The vibration a pad was told to do: now, and the last time it was told to move at all.</summary>
internal readonly record struct RumbleState(byte Large, byte Small, byte LastLarge, byte LastSmall, DateTime LastAt, long Commands);

/// <summary>One row of the list: a pad that is plugged in or waiting to be plugged in again.</summary>
internal sealed class VirtualPad(int number)
{
    readonly object sync = new();
    object? device;   // the driver's pad while plugged in (see PadManager.Driver)
    byte large, small, lastLarge, lastSmall;
    DateTime lastAt;
    long commands;

    public int Number { get; } = number;

    public bool Plugged => device != null;

    /// <summary>
    /// XInput slot 0..3, or -1 while the pad has none. Windows hands a slot out when a program that uses
    /// XInput looks for pads, and only four pads can have one at a time.
    /// </summary>
    public int XInputSlot { get; internal set; } = -1;

    /// <summary>Plugged in a moment ago: too early to say that it has no XInput slot.</summary>
    public bool SlotPending => Plugged && XInputSlot < 0 && Environment.TickCount64 - PluggedAt < 2000;

    /// <summary>Keys that are down right now.</summary>
    public SortedSet<PadButton> Held { get; } = [];

    public RumbleState Rumble
    {
        get { lock (sync) return new RumbleState(large, small, lastLarge, lastSmall, lastAt, commands); }
    }

    internal object? Device => device;
    internal long PluggedAt;
    internal long SlotCheckedAt;
    internal volatile bool SlotStale;   // the driver was told something new, the slot may be one of the news

    internal void Attach(object target)
    {
        lock (sync)
        {
            device = target;
            large = small = lastLarge = lastSmall = 0;
            lastAt = default;
            commands = 0;
        }
        Held.Clear();
        XInputSlot = -1;
        PluggedAt = Environment.TickCount64;
        SlotCheckedAt = 0;
        SlotStale = true;
    }

    internal object? Detach()
    {
        object? target;
        lock (sync)
        {
            target = device;
            device = null;
            large = small = 0;
        }
        Held.Clear();
        XInputSlot = -1;
        return target;
    }

    /// <summary>
    /// Takes a vibration command. Null when it comes from a pad that has been unplugged since, otherwise
    /// whether the values differ from the command before.
    /// </summary>
    internal bool? Feed(object source, byte newLarge, byte newSmall)
    {
        lock (sync)
        {
            if (!ReferenceEquals(device, source)) return null;
            SlotStale = true;
            bool changed = newLarge != large || newSmall != small;
            large = newLarge;
            small = newSmall;
            commands++;
            if (newLarge != 0 || newSmall != 0)
            {
                lastLarge = newLarge;
                lastSmall = newSmall;
                lastAt = DateTime.Now;
            }
            return changed;
        }
    }
}

/// <summary>What happened, line by line, for the record in the window and the "log" command.</summary>
internal sealed class EventLog
{
    const int Capacity = 2000;

    readonly object sync = new();
    readonly Queue<string> lines = new();
    long total;

    public void Add(string text)
    {
        string line = $"{DateTime.Now:HH:mm:ss.fff}  {text}";
        lock (sync)
        {
            lines.Enqueue(line);
            if (lines.Count > Capacity) lines.Dequeue();
            total++;
        }
    }

    /// <summary>The lines added since the caller last asked; <paramref name="seen"/> keeps its place.</summary>
    public string[] Since(ref long seen)
    {
        lock (sync)
        {
            int fresh = (int)Math.Min(total - seen, lines.Count);
            seen = total;
            return fresh <= 0 ? [] : lines.Skip(lines.Count - fresh).ToArray();
        }
    }

    public string[] Last(int count)
    {
        lock (sync) return lines.Skip(Math.Max(0, lines.Count - count)).ToArray();
    }

    public void Clear()
    {
        lock (sync) lines.Clear();
    }
}

internal sealed class PadManager : IDisposable
{
    public const int MaxPads = 16;

    readonly List<VirtualPad> pads = [];
    object? client;   // the connection to the driver (see Driver)
    bool disposed;

    public EventLog Log { get; } = new();

    /// <summary>The pads in the order of their numbers.</summary>
    public IReadOnlyList<VirtualPad> Pads => pads;

    /// <summary>Why the driver cannot be used; null when it can.</summary>
    public string? DriverProblem { get; private set; }

    /// <summary>What the person can do about <see cref="DriverProblem"/>.</summary>
    public string DriverAdvice { get; private set; } = "";

    /// <summary>The problem will not go away while the program runs: trying again is pointless.</summary>
    public bool DriverProblemLasts { get; private set; }

    public static string Name(PadButton button) => button switch
    {
        PadButton.Up => "↑",
        PadButton.Down => "↓",
        PadButton.Left => "←",
        PadButton.Right => "→",
        _ => button.ToString(),
    };

    public static bool TryParseButton(string text, out PadButton button) =>
        Enum.TryParse(text, true, out button) && Enum.IsDefined(button) && text.Length > 0 && !char.IsAsciiDigit(text[0]);

    public bool ConnectDriver()
    {
        if (disposed) return false;
        if (client != null) return true;
        string problem;
        try
        {
            client = Driver.Open();
            DriverProblem = null;
            DriverAdvice = "";
            Log.Add("已连接 ViGEmBus 驱动");
            return true;
        }
        catch (Exception ex) when (ex is TypeInitializationException or DllNotFoundException or BadImageFormatException
                                       or EntryPointNotFoundException or FileNotFoundException or FileLoadException)
        {
            // The library itself did not load, so nothing of it can be asked what the matter is. .NET does
            // not try to load it a second time either.
            problem = $"ViGEm 的库加载失败（{ex.GetBaseException().Message}）";
            DriverAdvice = "这个库第一次使用时要解压到临时文件夹再加载。请检查临时文件夹能不能写、文件有没有被安全软件拦下，然后重新打开本程序。";
            DriverProblemLasts = true;
        }
        catch (Exception ex)
        {
            problem = Driver.Describe(ex);
            DriverAdvice = Driver.IsMissing(ex) ? "虚拟手柄要靠这个驱动，装好以后点「重试」。" : "点「重试」再试一次。";
        }
        if (problem != DriverProblem) Log.Add(problem);
        DriverProblem = problem;
        return false;
    }

    public bool Contains(VirtualPad pad) => pads.Contains(pad);

    /// <summary>A new pad under the lowest free number, plugged in.</summary>
    public VirtualPad Add()
    {
        if (disposed) throw new PadException("程序正在关闭");
        if (pads.Count >= MaxPads) throw new PadException($"最多 {MaxPads} 只虚拟手柄");
        int number = 1;
        while (pads.Any(p => p.Number == number)) number++;
        var pad = new VirtualPad(number);
        Plug(pad);
        pads.Add(pad);
        pads.Sort((a, b) => a.Number.CompareTo(b.Number));
        return pad;
    }

    public void Plug(VirtualPad pad)
    {
        if (disposed) throw new PadException("程序正在关闭");
        if (pad.Plugged) return;
        if (!ConnectDriver()) throw new PadException(DriverProblem ?? "ViGEmBus 驱动不可用");

        // A fresh device every time, the way a real pad is a new device to Windows after each plug-in.
        object target;
        try
        {
            target = Driver.Create(client!, (source, large, small) => OnFeedback(pad, source, large, small));
        }
        catch (Exception ex)
        {
            throw new PadException($"手柄 {pad.Number} 插入失败：{Driver.Describe(ex)}");
        }
        pad.Attach(target);
        try
        {
            Driver.Plug(target);
        }
        catch (Exception ex)
        {
            pad.Detach();
            Free(target);
            throw new PadException($"手柄 {pad.Number} 插入失败：{Driver.Describe(ex)}");
        }
        Log.Add($"手柄 {pad.Number} 已插入");
    }

    public void Unplug(VirtualPad pad)
    {
        object? target = pad.Detach();
        if (target == null) return;
        try
        {
            Driver.Unplug(target);
        }
        catch (Exception ex)
        {
            Log.Add($"手柄 {pad.Number} 拔出时出错：{Driver.Describe(ex)}");
        }
        Free(target);
        Log.Add($"手柄 {pad.Number} 已拔出");
    }

    public void Remove(VirtualPad pad)
    {
        if (!pads.Remove(pad)) return;
        Unplug(pad);
        Log.Add($"手柄 {pad.Number} 已从列表移除");
    }

    public void SetButton(VirtualPad pad, PadButton button, bool down)
    {
        object? target = pad.Device;
        if (target == null) return;
        if (down ? !pad.Held.Add(button) : !pad.Held.Remove(button)) return;
        try
        {
            Driver.Press(target, button, down);
            Log.Add($"手柄 {pad.Number} {(down ? "按下" : "松开")} {Name(button)}");
        }
        catch (Exception ex)
        {
            Log.Add($"手柄 {pad.Number} 的按键 {Name(button)} 没有送到：{Driver.Describe(ex)}");
        }
    }

    public void ReleaseAll(VirtualPad pad)
    {
        foreach (PadButton button in pad.Held.ToArray()) SetButton(pad, button, false);
    }

    /// <summary>
    /// Asks the driver which XInput slot each pad has. The slot is given whenever a program that uses XInput
    /// looks for pads - a moment after the plug-in or much later - and the pad learns it as a command to its
    /// light, so this asks after every command and, for a pad without a slot, every two seconds.
    /// </summary>
    public void RefreshSlots()
    {
        long now = Environment.TickCount64;
        foreach (VirtualPad pad in pads)
        {
            object? target = pad.Device;
            if (target == null) continue;
            long since = now - pad.SlotCheckedAt;
            if (pad.SlotStale ? since < 200 : pad.XInputSlot >= 0 || since < 2000) continue;
            pad.SlotCheckedAt = now;
            pad.SlotStale = false;
            int slot = -1;
            try
            {
                slot = Driver.Slot(target);
            }
            catch (Exception)
            {
                // no slot (yet)
            }
            pad.XInputSlot = slot is >= 0 and <= 3 ? slot : -1;
        }
    }

    public void Dispose()
    {
        if (disposed) return;
        foreach (VirtualPad pad in pads.ToArray()) Unplug(pad);
        pads.Clear();
        disposed = true;
        if (client == null) return;
        try
        {
            Driver.Close(client);
        }
        catch (Exception)
        {
            // the connection goes away with the process anyway
        }
        client = null;
    }

    // Called on a thread of the ViGEm library whenever a program sets the pad's motors (or Windows its light).
    void OnFeedback(VirtualPad pad, object source, byte large, byte small)
    {
        if (pad.Feed(source, large, small) != true) return;
        Log.Add(large == 0 && small == 0 ? $"手柄 {pad.Number} 震动停止" : $"手柄 {pad.Number} 震动：大马达 {large}，小马达 {small}");
    }

    static void Free(object target)
    {
        try
        {
            (target as IDisposable)?.Dispose();
        }
        catch (Exception)
        {
            // nothing more to do with a device that is gone
        }
    }

    /// <summary>
    /// Every use of the ViGEm library is in this class and nowhere else; the rest of the program holds the
    /// library's objects as plain objects. The library unpacks its native part into the temporary folder
    /// the first time anything of it is touched. When that fails, the failure has to come out of
    /// ConnectDriver, which reports it - not out of whichever method mentions one of the library's types
    /// first (.NET prepares a whole method before running it, so it would escape that method's own catch).
    /// </summary>
    static class Driver
    {
        [MethodImpl(MethodImplOptions.NoInlining)]
        public static object Open() => new ViGEmClient();

        [MethodImpl(MethodImplOptions.NoInlining)]
        public static void Close(object client) => ((ViGEmClient)client).Dispose();

        /// <summary>A new Xbox 360 pad, not plugged in yet. <paramref name="feedback"/> gets the commands to its motors: the pad, large motor, small motor.</summary>
        [MethodImpl(MethodImplOptions.NoInlining)]
        public static object Create(object client, Action<object, byte, byte> feedback)
        {
            IXbox360Controller target = ((ViGEmClient)client).CreateXbox360Controller();
            target.FeedbackReceived += (_, e) => feedback(target, e.LargeMotor, e.SmallMotor);
            return target;
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        public static void Plug(object target) => ((IXbox360Controller)target).Connect();

        [MethodImpl(MethodImplOptions.NoInlining)]
        public static void Unplug(object target) => ((IXbox360Controller)target).Disconnect();

        [MethodImpl(MethodImplOptions.NoInlining)]
        public static int Slot(object target) => ((IXbox360Controller)target).UserIndex;

        [MethodImpl(MethodImplOptions.NoInlining)]
        public static void Press(object target, PadButton button, bool down)
        {
            var pad = (IXbox360Controller)target;
            switch (button)
            {
                case PadButton.LT: pad.SetSliderValue(Xbox360Slider.LeftTrigger, (byte)(down ? 255 : 0)); break;
                case PadButton.RT: pad.SetSliderValue(Xbox360Slider.RightTrigger, (byte)(down ? 255 : 0)); break;
                default: pad.SetButtonState(Map(button), down); break;
            }
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        public static bool IsMissing(Exception ex) => ex is VigemBusNotFoundException;

        [MethodImpl(MethodImplOptions.NoInlining)]
        public static string Describe(Exception ex) => ex switch
        {
            VigemBusNotFoundException => "没有找到 ViGEmBus 驱动",
            VigemBusVersionMismatchException => "ViGEmBus 驱动的版本和本程序用的库对不上",
            VigemBusAccessFailedException => "打不开 ViGEmBus 驱动",
            VigemNoFreeSlotException => "ViGEmBus 驱动里没有空位了",
            VigemAlreadyConnectedException => "这只手柄已经插着了",
            _ => $"{ex.GetType().Name}：{ex.Message}",
        };

        static Xbox360Button Map(PadButton button) => button switch
        {
            PadButton.Up => Xbox360Button.Up,
            PadButton.Down => Xbox360Button.Down,
            PadButton.Left => Xbox360Button.Left,
            PadButton.Right => Xbox360Button.Right,
            PadButton.A => Xbox360Button.A,
            PadButton.B => Xbox360Button.B,
            PadButton.X => Xbox360Button.X,
            PadButton.Y => Xbox360Button.Y,
            PadButton.LB => Xbox360Button.LeftShoulder,
            PadButton.RB => Xbox360Button.RightShoulder,
            PadButton.Back => Xbox360Button.Back,
            PadButton.Start => Xbox360Button.Start,
            PadButton.Guide => Xbox360Button.Guide,
            PadButton.LS => Xbox360Button.LeftThumb,
            PadButton.RS => Xbox360Button.RightThumb,
            _ => throw new ArgumentOutOfRangeException(nameof(button)),
        };
    }
}
