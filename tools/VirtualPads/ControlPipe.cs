// The channel between a command typed somewhere ("VirtualPads.exe add 2") and the window that carries it
// out: a named pipe that only the same user can open. One line goes in (the arguments, separated by tabs)
// and the answer comes back (the exit code on the first line, the text after it).
using System.Diagnostics;
using System.IO.Pipes;
using System.Text;

namespace VirtualPads;

internal sealed class ControlServer(Func<string[], Task<CommandResult>> handler) : IDisposable
{
    public const string PipeName = "VirtualPads.Control";

    const int MaxRequest = 4096;

    readonly CancellationTokenSource stop = new();
    int serving;

    public void Start() => _ = Task.Run(Accept);

    public void Dispose()
    {
        stop.Cancel();
        // Let the answers that are on their way out leave first; the answer to "exit" is one of them.
        var limit = Stopwatch.StartNew();
        while (Volatile.Read(ref serving) > 0 && limit.ElapsedMilliseconds < 1000) Thread.Sleep(10);
    }

    async Task Accept()
    {
        while (!stop.IsCancellationRequested)
        {
            NamedPipeServerStream pipe;
            try
            {
                pipe = new NamedPipeServerStream(PipeName, PipeDirection.InOut, NamedPipeServerStream.MaxAllowedServerInstances,
                    PipeTransmissionMode.Byte, PipeOptions.Asynchronous | PipeOptions.CurrentUserOnly);
            }
            catch (Exception)
            {
                return;   // the name is taken by something else: the window works, commands do not
            }
            try
            {
                await pipe.WaitForConnectionAsync(stop.Token);
            }
            catch (Exception)
            {
                pipe.Dispose();
                if (stop.IsCancellationRequested) return;
                await Task.Delay(100);
                continue;
            }
            Interlocked.Increment(ref serving);
            _ = Task.Run(() => Serve(pipe));
        }
    }

    async Task Serve(NamedPipeServerStream pipe)
    {
        try
        {
            using (pipe)
            {
                string? line = await ReadLine(pipe);
                if (line == null) return;
                CommandResult result = await handler(line.Split('\t', StringSplitOptions.RemoveEmptyEntries));
                byte[] reply = Encoding.UTF8.GetBytes($"{result.Code}\n{result.Text}");
                await pipe.WriteAsync(reply);
                await pipe.FlushAsync();
                pipe.WaitForPipeDrain();
            }
        }
        catch (Exception ex) when (ex is IOException or ObjectDisposedException or OperationCanceledException)
        {
            // the other side went away
        }
        finally
        {
            Interlocked.Decrement(ref serving);
        }
    }

    // One line from the caller; gives up on a caller that connects and then says nothing.
    static async Task<string?> ReadLine(NamedPipeServerStream pipe)
    {
        using var patience = new CancellationTokenSource(5000);
        var bytes = new List<byte>();
        var one = new byte[1];
        while (bytes.Count < MaxRequest)
        {
            if (await pipe.ReadAsync(one, patience.Token) == 0) break;
            if (one[0] == (byte)'\n') return Encoding.UTF8.GetString(bytes.ToArray()).TrimEnd('\r');
            bytes.Add(one[0]);
        }
        return null;
    }
}

internal static class ControlClient
{
    /// <summary>Hands a command to the open window. Null when there is no window to take it.</summary>
    public static CommandResult? Send(string[] args, int waitMs)
    {
        try
        {
            using var pipe = new NamedPipeClientStream(".", ControlServer.PipeName, PipeDirection.InOut, PipeOptions.CurrentUserOnly);
            pipe.Connect(waitMs);
            byte[] request = Encoding.UTF8.GetBytes(string.Join('\t', args.Select(Clean)) + "\n");
            pipe.Write(request, 0, request.Length);
            pipe.Flush();
            using var reader = new StreamReader(pipe, new UTF8Encoding(false));
            string reply = reader.ReadToEnd();
            int cut = reply.IndexOf('\n');
            if (cut < 0 || !int.TryParse(reply.AsSpan(0, cut), out int code)) return CommandResult.Fail("窗口没有给出回答（它可能正在关闭）。");
            return new CommandResult(code, reply[(cut + 1)..]);
        }
        catch (Exception ex) when (ex is TimeoutException or IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    static string Clean(string arg) => arg.Replace('\t', ' ').Replace('\r', ' ').Replace('\n', ' ');
}
