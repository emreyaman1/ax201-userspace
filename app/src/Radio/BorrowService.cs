using System.Text.RegularExpressions;

namespace Axdrop.Radio;

/// <summary>The programs of the borrowing service.</summary>
public interface IBorrowPrograms
{
    /// <summary>fwboot --service: holds the card's memory, then serves the card once it has the driver.</summary>
    ILineProgram StartRadio();
    ILineProgram StartAwdl();
    /// <summary>blewatch: says when an iPhone nearby opens AirDrop.</summary>
    ILineProgram StartWatcher();
}

/// <summary>The service's decisions, one step per Tick. Windows keeps the Wi-Fi card, and with it
/// whatever network it is on, until an iPhone nearby opens AirDrop (or the person wants to send):
/// the card is then borrowed for that transfer and given back. Nothing is joined or signed in to
/// by us, so every kind of network works; the internet is away while the card is ours.</summary>
public sealed partial class BorrowService
{
    // The radio program gives up on memory by itself; ending it sooner only loses what it gathered.
    public static readonly TimeSpan MemoryWait = TimeSpan.FromMinutes(10), ReadyWait = TimeSpan.FromSeconds(60),
        AfterDone = TimeSpan.FromMilliseconds(700), PhoneGone = TimeSpan.FromSeconds(20),
        NothingHappens = TimeSpan.FromSeconds(90), Longest = TimeSpan.FromMinutes(10),
        AppSilence = TimeSpan.FromSeconds(20), Cooldown = TimeSpan.FromMinutes(2),
        ShortRetry = TimeSpan.FromMinutes(1), Quiet = TimeSpan.FromSeconds(5);
    private static readonly TimeSpan[] Backoff = [TimeSpan.FromMinutes(1), TimeSpan.FromMinutes(5), TimeSpan.FromMinutes(15)];
    /// <summary>An advertisement this strong is a phone at hand; a neighbour's is fainter.</summary>
    public const int NearDbm = -70;
    /// <summary>After a borrowing that led to nothing, for a while: right by the PC.</summary>
    public const int CloserDbm = -55;
    /// <summary>Frames handed on in one of the radio program's five-second reports that mean a
    /// file is on its way (idle AWDL chatter is some 40, a photo several hundred).</summary>
    private const int BusyFrames = 150;

    private enum Step { Idle, Arming, Armed, Booting, Serving, Waiting }

    private readonly IBorrowPrograms _programs;
    private readonly ICard _card;
    private readonly string _inf;
    private readonly Func<DateTime> _now;
    private readonly Func<LinkWanted> _wanted;
    private readonly Action<LinkStatus> _report;
    private readonly Action<string> _log;
    private readonly Action _tidy;

    private ILineProgram? _radio, _awdl, _watcher;
    private IDisposable? _moving;
    private Step _step = Step.Idle;
    private DateTime _since, _retryAt, _beat, _tick, _closerUntil, _busyAt, _phoneAt;
    private DateTime? _doneAt;
    private bool _memory, _ready, _taken, _heardPhone, _used, _sending, _lingering;
    private string _reason = "";
    private int _failures, _retrySeen, _sendSeen, _doneSeen;
    private long _frames;
    private LinkStatus _status = new(LinkStates.Off);
    private bool? _bluetooth;

    public BorrowService(IBorrowPrograms programs, ICard card, string inf, Func<LinkWanted> wanted,
                         Action<LinkStatus> report, Action<string>? log = null, Func<DateTime>? now = null,
                         Action? tidy = null)
    {
        (_programs, _card, _inf, _wanted, _report) = (programs, card, inf, wanted, report);
        _log = log ?? (_ => { });
        _now = now ?? (() => DateTime.UtcNow);
        _tidy = tidy ?? (() => { });
        _tick = _since = _now();
        var first = wanted();
        (_retrySeen, _sendSeen, _doneSeen) = (first.Retry, first.Send, first.Done);
    }

    /// <summary>Whether the card is with axdrop right now.</summary>
    public bool HasCard => _taken;

    [GeneratedRegex(@"iletilen (\d+),")]
    private static partial Regex Forwarded();

    public void Tick()
    {
        var now = _now();
        var slept = now - _tick > TimeSpan.FromSeconds(20);
        _tick = now;
        var wanted = _wanted();
        // The window says it lives: without it nothing would receive, so nothing is borrowed.
        var open = wanted.On && now - wanted.Alive < AppSilence;
        if (wanted.Retry != _retrySeen)
        {
            (_retrySeen, _failures, _closerUntil) = (wanted.Retry, 0, default);
            if (_step == Step.Waiting) Enter(Step.Idle);
        }
        ReadPrograms(now);
        if (_radio is { Running: false })
        {
            Forget(ref _radio);
            _memory = false;
            if (_step is Step.Booting or Step.Serving) Fail("radio-stopped");
            else if (_step is Step.Arming or Step.Armed)
            {
                _log("the radio program ended");
                Wait(ShortRetry, "radio-stopped");
            }
        }
        if (slept && _step is Step.Booting or Step.Serving)
        {
            _log("the PC slept; the card goes back");
            GiveBackNow();
        }

        switch (_step)
        {
            case Step.Idle:
                // The memory is taken at once and held: it is easy to get early and hard later.
                if (_radio is null && !Start(ref _radio, _programs.StartRadio, "radio")) Wait(ShortRetry, "radio-missing");
                else Enter(Step.Arming);
                break;
            case Step.Arming when _memory:
                Enter(Step.Armed);
                break;
            case Step.Arming when now - _since > MemoryWait:
                _log("no memory for the card");
                StopRadio();
                Wait(ShortRetry, "memory");
                break;
            case Step.Armed:
                if (!open) StopWatcher();
                else if (_watcher is null && !Start(ref _watcher, _programs.StartWatcher, "watcher"))
                    Wait(ShortRetry, "radio-missing");
                _sending = wanted.Send != _sendSeen;
                _sendSeen = wanted.Send;
                // The sheet of the borrowing that just ended is still open on the phone: not a new one.
                if (_lingering && now - _phoneAt > Quiet) _lingering = false;
                if (open && ((_heardPhone && !_lingering) || _sending)) Take(wanted);
                break;
            case Step.Booting when !open:
                GiveBackNow();
                break;
            case Step.Booting when _ready:
                _log($"the card was ready {(now - _since).TotalSeconds:0.0} s after it was taken");
                if (!Start(ref _awdl, _programs.StartAwdl, "AWDL daemon")) Fail("radio-missing");
                else
                {
                    Enter(Step.Serving);
                    _busyAt = _phoneAt = _now();
                }
                break;
            case Step.Booting when now - _since > ReadyWait:
                _log("the card did not get ready");
                Fail("card");
                break;
            case Step.Serving:
                Serve(now, wanted, open);
                break;
            case Step.Waiting when now >= _retryAt:
                if (!_taken || GiveBack()) Enter(Step.Idle);
                else Wait(ShortRetry, "wifi-left-off");
                break;
        }
        _heardPhone = false;
        Publish(open, now);
    }

    /// <summary>Ends everything, giving the card back: the service is stopping.</summary>
    public void Close()
    {
        StopAwdl();
        StopWatcher();
        StopRadio();
        GiveBack();
        _report(Status(LinkStates.Off));
    }

    private void Take(LinkWanted wanted)
    {
        _report(Status(LinkStates.Taking));
        (_ready, _used, _doneAt, _doneSeen, _frames) = (false, false, null, wanted.Done, 0);
        try
        {
            _moving ??= WifiCard.Lock(TimeSpan.FromSeconds(30));
            _taken = true;      // half taken, perhaps, if this fails: it is asked for back
            _card.Take(_inf);
            _reason = "";
            Enter(Step.Booting);
        }
        catch (Exception error)
        {
            _log($"the Wi-Fi card could not be taken: {error.Message}");
            Fail("card");
        }
    }

    private void Serve(DateTime now, LinkWanted wanted, bool open)
    {
        if (_awdl is { Running: false })
        {
            Fail("awdl-stopped");
            return;
        }
        if (wanted.Busy) (_busyAt, _used) = (now, true);
        if (wanted.Done != _doneSeen)
        {
            (_doneSeen, _doneAt, _used) = (wanted.Done, now, true);
        }
        // A send asked for while the card is already here keeps it.
        if (wanted.Send != _sendSeen) (_sendSeen, _busyAt, _doneAt, _sending) = (wanted.Send, now, null, true);
        var over = !open
                   || (!wanted.Busy && now - _doneAt >= AfterDone)
                   // Someone picking a phone to send to is given the longer wait.
                   || (!wanted.Busy && !_sending && now - _busyAt > PhoneGone && now - _phoneAt > PhoneGone)
                   || (!wanted.Busy && now - _busyAt > NothingHappens)
                   || now - _since > Longest;
        if (over)
        {
            _failures = 0;
            GiveBackNow();
        }
    }

    private void ReadPrograms(DateTime now)
    {
        if (_radio is not null)
            foreach (var line in _radio.Take())
            {
                if (line == "MEMORY_READY") _memory = true;
                else if (line == "RADIO_READY") _ready = true;
                else if (Forwarded().Match(line) is { Success: true } report)
                {
                    var frames = long.Parse(report.Groups[1].Value);
                    if (frames - _frames >= BusyFrames) (_busyAt, _used) = (now, true);
                    _frames = frames;
                }
            }
        _awdl?.Take();
        if (_watcher is null) return;
        foreach (var line in _watcher.Take())
        {
            if (line.StartsWith("AIRDROP", StringComparison.Ordinal))
            {
                if (!int.TryParse(line.AsSpan("AIRDROP".Length).Trim(), out var dbm)) continue;
                if (dbm >= (now < _closerUntil ? CloserDbm : NearDbm)) _heardPhone = true;
                if (dbm >= NearDbm) _phoneAt = now;
            }
            else if (line == "BLE listening") _bluetooth = true;
            else if (line.StartsWith("BLE ", StringComparison.Ordinal)) _bluetooth = false;
        }
        if (!_watcher.Running) Forget(ref _watcher);
    }

    /// <summary>A borrowing that ran its course: the card goes back and the next one is waited for.</summary>
    private void GiveBackNow()
    {
        _report(Status(LinkStates.Releasing));
        var started = _now();
        var served = _awdl is not null;
        StopAwdl();
        // Once its client has gone it lets the card go and keeps its memory for next time.
        if (served && Released()) (_memory, _ready) = (false, false);
        else StopRadio();
        _log($"the programs let the card go in {(_now() - started).TotalSeconds:0.0} s");
        if (!_used) _closerUntil = _now() + Cooldown;
        _lingering = true;
        if (GiveBack()) Enter(Step.Idle);
        else
        {
            _report(Status(LinkStates.WifiLeftOff));
            Wait(ShortRetry, "wifi-left-off");
        }
    }

    private bool Released()
    {
        if (_radio is null) return false;
        for (var waited = 0; waited < 3000; waited += 20)
        {
            if (_radio.Take().Contains("RADIO_RELEASED")) return true;
            if (!_radio.Running) return false;
            Thread.Sleep(20);
        }
        return false;
    }

    /// <summary>Something went wrong: the card goes back and another try comes later.</summary>
    private void Fail(string reason)
    {
        var delay = Backoff[Math.Min(_failures++, Backoff.Length - 1)];
        StopAwdl();
        StopRadio();
        Wait(delay, GiveBack() ? reason : "wifi-left-off");
    }

    private void Wait(TimeSpan delay, string reason)
    {
        _reason = reason;
        _retryAt = _now() + delay;
        Enter(Step.Waiting);
    }

    /// <summary>The card to Windows again. False when it could not be.</summary>
    private bool GiveBack()
    {
        if (!_taken) return true;
        try
        {
            if (_card.Holder() != CardHolder.Wifi) _card.GiveBack();
            _taken = false;
            _log("the Wi-Fi card: given back");
            _tidy();
            return true;
        }
        catch (Exception error)
        {
            _log($"the Wi-Fi card could not be given back: {error.Message}");
            return false;
        }
        finally
        {
            _moving?.Dispose();
            _moving = null;
        }
    }

    private bool Start(ref ILineProgram? program, Func<ILineProgram> start, string what)
    {
        try
        {
            program = start();
            return true;
        }
        catch (Exception error)
        {
            _log($"the {what} could not be started: {error.Message}");
            return false;
        }
    }

    private void StopRadio()
    {
        _radio?.Stop(TimeSpan.FromSeconds(3));
        Forget(ref _radio);
        (_memory, _ready) = (false, false);
    }

    private void StopAwdl()
    {
        _awdl?.Stop(TimeSpan.FromSeconds(3));
        Forget(ref _awdl);
    }

    private void StopWatcher()
    {
        _watcher?.Stop(TimeSpan.FromSeconds(2));
        Forget(ref _watcher);
    }

    private static void Forget(ref ILineProgram? program)
    {
        (program as IDisposable)?.Dispose();
        program = null;
    }

    private void Enter(Step step)
    {
        if (step == Step.Armed) _reason = "";
        _step = step;
        _since = _now();
    }

    private LinkStatus Status(string state) =>
        new(state, _reason, Bluetooth: _bluetooth, RetryAt: _step == Step.Waiting ? _retryAt : null);

    private void Publish(bool open, DateTime now)
    {
        var state = _step switch
        {
            Step.Idle or Step.Arming => open ? LinkStates.Starting : LinkStates.Off,
            Step.Armed => open ? LinkStates.Armed : LinkStates.Off,
            Step.Booting => LinkStates.Taking,
            Step.Serving => LinkStates.Ready,
            _ => _reason == "wifi-left-off" ? LinkStates.WifiLeftOff : LinkStates.Waiting,
        };
        var status = Status(state);
        if (status == _status && now - _beat < TimeSpan.FromSeconds(2)) return;
        _status = status;
        _beat = now;
        _report(status with { Beat = now });
    }
}
