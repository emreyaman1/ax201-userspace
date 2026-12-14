using System.Collections.Concurrent;
using System.Diagnostics;
using System.IO;
using System.Text;
using Axdrop.Engine;

namespace Axdrop.Radio;

/// <summary>A program run with its lines read as they come, kept in a log, and, for those
/// that take commands, written to on their standard input.</summary>
public sealed class LineProgram : ILineProgram, IDisposable
{
    private const long LogLimitBytes = 2 * 1024 * 1024;
    private static readonly UTF8Encoding Utf8 = new(encoderShouldEmitUTF8Identifier: false);

    private readonly Process _process;
    private readonly ConcurrentQueue<string> _lines = new();
    private readonly StreamWriter _log;
    private readonly bool _takesInput;

    private LineProgram(Process process, StreamWriter log, bool takesInput) =>
        (_process, _log, _takesInput) = (process, log, takesInput);

    public static LineProgram Start(string program, IReadOnlyList<string> arguments, string logPath, bool takesInput,
                                    Action<IntPtr>? adopt = null)
    {
        var log = new StreamWriter(new FileStream(logPath, FileMode.Create, FileAccess.Write, FileShare.ReadWrite), Utf8)
        {
            AutoFlush = true,
        };
        var start = new ProcessStartInfo(program)
        {
            // A console of its own, never shown: without one there is nothing to send Ctrl+C through.
            UseShellExecute = false, CreateNoWindow = false, WindowStyle = ProcessWindowStyle.Hidden,
            RedirectStandardOutput = true, RedirectStandardError = true, RedirectStandardInput = takesInput,
            StandardOutputEncoding = Utf8, StandardErrorEncoding = Utf8,
            WorkingDirectory = Path.GetDirectoryName(program),
        };
        if (takesInput) start.StandardInputEncoding = Utf8;
        foreach (var argument in arguments) start.ArgumentList.Add(argument);
        var process = new Process { StartInfo = start };
        var made = new LineProgram(process, log, takesInput);
        process.OutputDataReceived += made.Read;
        process.ErrorDataReceived += made.Read;
        try
        {
            process.Start();
        }
        catch
        {
            log.Dispose();
            throw;
        }
        adopt?.Invoke(process.Handle);
        process.BeginOutputReadLine();
        process.BeginErrorReadLine();
        return made;
    }

    private void Read(object _, DataReceivedEventArgs line)
    {
        if (line.Data is null) return;
        lock (_log)
        {
            try
            {
                if (_log.BaseStream.Length > LogLimitBytes) _log.BaseStream.SetLength(0);
                _log.WriteLine(line.Data);
            }
            catch (Exception error) when (error is ObjectDisposedException or IOException)
            {
            }
        }
        _lines.Enqueue(line.Data.TrimEnd());
    }

    public bool Running => !_process.HasExited;

    public IReadOnlyList<string> Take()
    {
        var lines = new List<string>();
        while (_lines.TryDequeue(out var line)) lines.Add(line);
        return lines;
    }

    public void Say(string line)
    {
        try
        {
            if (_takesInput && !_process.HasExited)
            {
                _process.StandardInput.WriteLine(line);
                _process.StandardInput.Flush();
            }
        }
        catch (IOException)
        {
            // It is ending; its exit is seen on its own.
        }
    }

    public void Stop(TimeSpan patience)
    {
        if (_process.HasExited) return;
        if (_takesInput)
        {
            try
            {
                _process.StandardInput.Close();     // the cue to leave cleanly
            }
            catch (IOException)
            {
            }
        }
        else
        {
            RadioSupervisor.Interrupt(_process);
        }
        if (!_process.WaitForExit((int)patience.TotalMilliseconds))
        {
            _process.Kill();
            _process.WaitForExit(2000);
        }
    }

    public void Dispose()
    {
        if (_process.HasExited) _process.WaitForExit();     // the last lines
        lock (_log) _log.Dispose();
        _process.Dispose();
    }
}

/// <summary>The installed copy's three programs, ended with the service however it ends.</summary>
public sealed class LinkPrograms(string root, string logs, Action<IntPtr> adopt) : IPrograms, IBorrowPrograms
{
    /// <summary>Seconds the radio program holds its memory waiting for the card: weeks.</summary>
    private const string HoldFor = "2000000";

    public ILineProgram StartRadio() => LineProgram.Start(
        LinkProgram(root), [RadioSupervisor.Firmware(root), "--service", RadioSupervisor.Channel, HoldFor, "--stay"],
        Path.Combine(logs, "radio.log"), takesInput: false, adopt);

    public static string LinkProgram(string root) => Path.Combine(root, "radio", "fwboot.exe");
    public static string WatcherProgram(string root) => Path.Combine(root, "radio", "blewatch.exe");

    public ILineProgram StartLink() => LineProgram.Start(
        LinkProgram(root), [RadioSupervisor.Firmware(root), "--link", Path.Combine(root, "awdl", "wintun.dll")],
        Path.Combine(logs, "radio.log"), takesInput: true, adopt);

    public ILineProgram StartAwdl() => LineProgram.Start(
        RadioSupervisor.AwdlProgram(root), ["-c", RadioSupervisor.Channel, "-r"], Path.Combine(logs, "awdld.log"),
        takesInput: false, adopt);

    public ILineProgram StartWatcher() => LineProgram.Start(
        WatcherProgram(root), [], Path.Combine(logs, "ble.log"), takesInput: true, adopt);
}

/// <summary>`axdrop.exe --service`: the process the sign-in task starts, with administrator
/// rights. It runs until it is ended or the stop signal is given.</summary>
public static class LinkHost
{
    public const string Flag = "--service";
    public const string TaskName = "AXDrop Service";
    /// <summary>Set by the installer and the uninstaller before they end the task.</summary>
    public const string StopSignal = @"Global\axdrop-service-stop";
    private const string OnlyOne = @"Global\axdrop-service";

    public static string StatusPath => Path.Combine(RadioSupervisor.LogFolder, LinkStatus.FileName);

    public static int Run()
    {
        using var only = new Mutex(true, OnlyOne, out var first);
        if (!first) return 0;
        if (Repo.Find() is not { } root) return 2;
        var logs = Directory.CreateDirectory(RadioSupervisor.LogFolder).FullName;
        void Log(string line)
        {
            try
            {
                var file = new FileInfo(Path.Combine(logs, "service.log"));
                if (file.Exists && file.Length > 256 * 1024) file.Delete();
                File.AppendAllLines(file.FullName, [$"{DateTime.Now:yyyy-MM-dd HH:mm:ss} {line}"]);
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException)
            {
            }
        }

        using var stop = new EventWaitHandle(false, EventResetMode.ManualReset, StopSignal);
        stop.Reset();
        using var job = RadioSupervisor.KillOnCloseJob();
        var card = new WindowsCard();
        // Left with our driver by a crash or a restart: Windows gets it first.
        WifiCard.GiveBackNow(card, logs);
        WindowsCard.StartWifiService();
        var programs = new LinkPrograms(root, logs, handle => RadioSupervisor.AssignToJob(job, handle));
        var wanted = LinkWanted.DefaultPath;
        // The window rewrites it every few seconds: a read that collides keeps what was read before.
        var last = new LinkWanted(false);
        LinkWanted Wanted() => last = LinkWanted.TryRead(wanted) ?? last;
        // One tidying at a time, beside the service: it is slow and nothing waits for it.
        var tidying = Task.CompletedTask;
        void Tidy()
        {
            if (tidying.IsCompleted) tidying = Task.Run(WindowsCard.Tidy);
        }
        BorrowService Make() => new(programs, card, WifiCard.PackageInf(root), Wanted,
                                    status => status.Write(StatusPath), Log, tidy: Tidy);
        var service = Make();
        Log("the service started");
        Tidy();     // what a crash or an earlier version left
        try
        {
            while (!stop.WaitOne(200))
            {
                try
                {
                    service.Tick();
                }
                catch (Exception error)
                {
                    // Whatever broke, Wi-Fi comes back and the service carries on.
                    Log($"{error.GetType().Name}: {error.Message}");
                    service.Close();
                    service = Make();
                    Thread.Sleep(TimeSpan.FromSeconds(30));
                }
            }
        }
        finally
        {
            service.Close();
            Log("the service ended");
        }
        return 0;
    }
}
