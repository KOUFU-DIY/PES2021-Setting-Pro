// Entry point. Without arguments the window opens. With a command the program hands it to the window that
// is open already (starting one for "add" and "show"), prints the answer and exits - that is what scripts
// and .bat files use.
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

namespace VirtualPads;

internal static class Program
{
    // Given to the window process that a command starts: that window opens without taking the focus.
    const string BackgroundSwitch = "--background";
    const string InstanceName = @"Local\VirtualPads.Window";

    [STAThread]
    static int Main(string[] args)
    {
        bool background = args.Length == 1 && args[0] == BackgroundSwitch;
        return args.Length == 0 || background ? RunWindow(background) : RunCommand(args);
    }

    static int RunWindow(bool background)
    {
        using var instance = new Mutex(true, InstanceName, out bool first);
        if (!first)
        {
            // The window is open already: bring it to the front instead of opening a second one.
            if (!background)
            {
                AllowSetForegroundWindow(-1);
                ControlClient.Send(["show"], 3000);
            }
            return 0;
        }
        ApplicationConfiguration.Initialize();
        Application.Run(new MainForm(background));
        instance.ReleaseMutex();
        return 0;
    }

    static int RunCommand(string[] args)
    {
        Output.Init();
        string name = args[0].ToLowerInvariant();
        if (name is "help" or "--help" or "-h" or "-?" or "/?")
        {
            Output.Write(Commands.Help);
            return 0;
        }
        if (!Commands.Knows(name))
        {
            Output.Write($"不认识的命令：{args[0]}\n\n{Commands.Help}");
            return 1;
        }

        if (name == "show") AllowSetForegroundWindow(-1);
        CommandResult? reply = ControlClient.Send(args, 200);
        if (reply == null)
        {
            if (name is not ("add" or "show"))
            {
                Output.Write("VirtualPads 的窗口没有打开。");
                return name == "exit" ? 0 : 1;
            }
            reply = StartWindowAndSend(args);
            if (reply == null)
            {
                Output.Write("VirtualPads 的窗口没有启动起来。");
                return 1;
            }
        }
        if (reply.Value.Text.Length > 0) Output.Write(reply.Value.Text);
        return reply.Value.Code;
    }

    static CommandResult? StartWindowAndSend(string[] args)
    {
        string? exe = Environment.ProcessPath;
        if (exe == null) return null;
        try
        {
            // Through the shell, so that the window does not inherit this process's output: whoever waits
            // for the output of the command would otherwise wait until the window is closed.
            using Process? window = Process.Start(new ProcessStartInfo(exe, BackgroundSwitch) { UseShellExecute = true });
        }
        catch (Exception)
        {
            return null;
        }
        var limit = Stopwatch.StartNew();
        while (limit.ElapsedMilliseconds < 15000)
        {
            CommandResult? reply = ControlClient.Send(args, 500);
            if (reply != null) return reply;
            Thread.Sleep(50);
        }
        return null;
    }

    [DllImport("user32.dll")]
    static extern bool AllowSetForegroundWindow(int processId);
}

/// <summary>
/// Text for whoever ran the command. The program is a window application without a console of its own, so
/// it writes to the redirected output when there is one and otherwise to the console of whoever started it
/// (cmd, a .bat file).
/// </summary>
internal static class Output
{
    static readonly IntPtr Invalid = new(-1);
    static IntPtr handle;
    static bool console;

    public static void Init()
    {
        const int StdOutput = -11, FileTypeDisk = 1, FileTypePipe = 3, AttachParent = -1;
        IntPtr h = GetStdHandle(StdOutput);
        int type = h != IntPtr.Zero && h != Invalid ? GetFileType(h) : 0;
        if (type is FileTypeDisk or FileTypePipe)
        {
            handle = h;
            return;
        }
        if (!AttachConsole(AttachParent)) return;
        h = CreateFileW("CONOUT$", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
        if (h == Invalid) return;
        handle = h;
        console = true;
    }

    public static void Write(string text)
    {
        if (handle == IntPtr.Zero) return;
        text = text.ReplaceLineEndings("\r\n").TrimEnd() + "\r\n";
        if (console)
        {
            WriteConsoleW(handle, text, text.Length, out _, IntPtr.Zero);
        }
        else
        {
            byte[] bytes = Encoding.UTF8.GetBytes(text);
            WriteFile(handle, bytes, bytes.Length, out _, IntPtr.Zero);
        }
    }

    [DllImport("kernel32.dll")]
    static extern IntPtr GetStdHandle(int which);

    [DllImport("kernel32.dll")]
    static extern int GetFileType(IntPtr file);

    [DllImport("kernel32.dll")]
    static extern bool AttachConsole(int processId);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr CreateFileW(string name, uint access, int share, IntPtr security, int disposition, int flags, IntPtr template);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    static extern bool WriteConsoleW(IntPtr console, string text, int length, out int written, IntPtr reserved);

    [DllImport("kernel32.dll")]
    static extern bool WriteFile(IntPtr file, byte[] bytes, int length, out int written, IntPtr overlapped);
}
