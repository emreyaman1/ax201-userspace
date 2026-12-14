namespace Axdrop.Radio;

/// <summary>A program the service runs and talks to by lines.</summary>
public interface ILineProgram
{
    bool Running { get; }
    /// <summary>The lines it has said since the last call.</summary>
    IReadOnlyList<string> Take();
    void Say(string line);
    /// <summary>Ends it the polite way, and by force if that takes longer than `patience`.</summary>
    void Stop(TimeSpan patience);
}

/// <summary>The three programs of the link; see docs\always-on-plan.md.</summary>
public interface IPrograms
{
    /// <summary>fwboot --link: holds the card's memory, joins the network, serves AWDL.</summary>
    ILineProgram StartLink();
    /// <summary>The AWDL daemon, which the link program serves over a pipe.</summary>
    ILineProgram StartAwdl();
    /// <summary>blewatch: says when an iPhone nearby opens AirDrop's share sheet.</summary>
    ILineProgram StartWatcher();
}

/// <summary>The service's decisions, one step per Tick. The rule that comes first: never
/// leave the PC without Wi-Fi. The card is taken only for a network the link can join,
/// and given back whenever the link does not get or stay online.</summary>
public sealed class LinkService
{
    public static readonly TimeSpan MemoryWait = TimeSpan.FromSeconds(90), ConnectWait = TimeSpan.FromSeconds(75),
        OfflineGiveUp = TimeSpan.FromSeconds(45), NetworkRetry = TimeSpan.FromSeconds(15),
        UnsupportedRetry = TimeSpan.FromMinutes(1), AskWait = TimeSpan.FromSeconds(30),
        ReleaseWait = TimeSpan.FromSeconds(12), SteadyEnough = TimeSpan.FromMinutes(5),
        Silence = TimeSpan.FromSeconds(30);
    private static readonly TimeSpan[] Backoff = [TimeSpan.FromMinutes(1), TimeSpan.FromMinutes(5), TimeSpan.FromMinutes(15)];
    private const int AwdlRestarts = 3, WakeSeconds = 15;
    // A fainter advertisement is a phone far away (a neighbour's, say): going
    // to AirDrop's channel for it would only cost the internet.
    private const int WakeDbm = -85;

    private enum Step { Idle, Starting, Asking, Connecting, Online, Releasing, Waiting }

    private readonly IPrograms _programs;
    private readonly ICard _card;
    private readonly string _inf;
    private readonly Func<DateTime> _now;
    private readonly Func<LinkWanted> _wanted;
    private readonly Action<LinkStatus> _report;
    private readonly Action<string> _log;

    private ILineProgram? _link, _awdl, _watcher;
    private IDisposable? _moving;
    private Step _step = Step.Idle;
    private DateTime _since, _retryAt, _beat, _tick, _heard;
    private DateTime? _offlineSince, _onlineSince;
    private bool _memory, _taken, _released;
    private string _reason = "";
    private int _failures, _awdlRestarts, _retrySeen;
    private Step _afterRelease;
    private TimeSpan _delay;
    private LinkStatus _status = new(LinkStates.Off);
    private int _channel;
    private bool _shared, _secured;
    private bool? _bluetooth;

    public LinkService(IPrograms programs, ICard card, string inf, Func<LinkWanted> wanted, Action<LinkStatus> report,
                       Action<string>? log = null, Func<DateTime>? now = null)
    {
        (_programs, _card, _inf, _wanted, _report) = (programs, card, inf, wanted, report);
        _log = log ?? (_ => { });
        _now = now ?? (() => DateTime.UtcNow);
        _tick = _since = _now();
    }

    /// <summary>Whether the card is with axdrop right now.</summary>
    public bool HasCard => _taken;

    public void Tick()
    {
        var now = _now();
        // After sleep, every clock of a wait starts again: nothing was really waited.
        if (now - _tick > TimeSpan.FromSeconds(20))
        {
            _log("the PC slept; the waits start again");
            (_since, _heard, _offlineSince) = (now, now, _offlineSince is null ? null : now);
        }
        _tick = now;
        var wanted = _wanted();
        if (wanted.Retry != _retrySeen)
        {
            _retrySeen = wanted.Retry;
            _failures = 0;
            if (_step == Step.Waiting) Enter(Step.Idle);
        }

        ReadPrograms();
        if (_link is not null && !_link.Running)
        {
            _log("the radio program ended");
            Forget(ref _link);
            _memory = false;
            if (_step != Step.Releasing) Fail("radio-stopped");
            else _released = true;
        }
        if (!wanted.On && _step is Step.Connecting or Step.Online) Release(Step.Idle, TimeSpan.Zero, "");
        // A card that could not be given back is tried again whether or not AirDrop is wanted.
        else if (!wanted.On && !_taken && _step is Step.Asking or Step.Waiting)
        {
            _reason = "";
            Enter(Step.Idle);
        }
        // The program that holds the memory is kept even while AirDrop is off: the large
        // block of memory it needs is easy to get early and hard to get later.
        if (_link is null && _step is Step.Idle && (wanted.On || !_memory))
        {
            try
            {
                _link = _programs.StartLink();
                _memory = false;
                Enter(Step.Starting);
            }
            catch (Exception error)
            {
                _log($"the radio program could not be started: {error.Message}");
                Wait(UnsupportedRetry, "radio-missing");
            }
        }

        switch (_step)
        {
            case Step.Idle when wanted.On && _memory:
                _link!.Say("network");
                Enter(Step.Asking);
                break;
            case Step.Starting when _memory:
                if (wanted.On)
                {
                    _link!.Say("network");
                    Enter(Step.Asking);
                }
                else Enter(Step.Idle);
                break;
            case Step.Starting when now - _since > MemoryWait:
                _log("no memory for the card");
                StopLink();
                Fail("memory");
                break;
            case Step.Asking when now - _since > AskWait:
                StopLink();
                Fail("radio-silent");
                break;
            case Step.Connecting when now - _since > ConnectWait:
                _log($"not online after {ConnectWait.TotalSeconds:0} s");
                Fail(_reason.Length > 0 ? _reason : "no-connection");
                break;
            case Step.Online:
                Watch(now);
                break;
            case Step.Releasing when _released || now - _since > ReleaseWait:
                FinishRelease();
                break;
            case Step.Waiting when now >= _retryAt:
                if (_taken) Release(Step.Idle, TimeSpan.Zero, "wifi-left-off");
                else Enter(Step.Idle);
                break;
        }

        Publish(wanted.On, now);
    }

    /// <summary>Ends everything, giving the card back: the service is stopping.</summary>
    public void Close()
    {
        StopAwdl();
        StopWatcher();
        if (_link is not null)
        {
            _link.Say("quit");
            _link.Stop(ReleaseWait);
            Forget(ref _link);
        }
        GiveBack();
        _report(Status(LinkStates.Off));
    }

    private void Watch(DateTime now)
    {
        // The radio program says it lives every few seconds: a hung one is not left
        // holding the Wi-Fi card.
        if (now - _heard > Silence)
        {
            _log("the radio program stopped answering");
            StopLink();
            Fail("radio-silent");
            return;
        }
        if (_offlineSince is { } since && now - since > OfflineGiveUp)
        {
            _log($"offline for {OfflineGiveUp.TotalSeconds:0} s");
            Fail(_reason.Length > 0 ? _reason : "offline");
            return;
        }
        if (_offlineSince is null && _onlineSince is { } online && now - online > SteadyEnough) _failures = 0;
        if (_awdl is not null && !_awdl.Running)
        {
            Forget(ref _awdl);
            if (_awdlRestarts++ < AwdlRestarts)
            {
                _log("the AWDL daemon ended; starting it again");
                _awdl = _programs.StartAwdl();
            }
            else
            {
                Fail("awdl-stopped");
            }
        }
        if (_watcher is not null && !_watcher.Running) Forget(ref _watcher);
    }

    private void ReadPrograms()
    {
        if (_link is not null)
        {
            var lines = _link.Take();
            if (lines.Count > 0) _heard = _now();
            foreach (var line in lines) LinkSaid(line);
        }
        if (_awdl is not null) _awdl.Take();
        if (_watcher is not null)
            foreach (var line in _watcher.Take())
            {
                if (line.StartsWith("AIRDROP", StringComparison.Ordinal))
                {
                    var near = !int.TryParse(line.AsSpan("AIRDROP".Length).Trim(), out var dbm) || dbm >= WakeDbm;
                    if (_step == Step.Online && !_shared && near) _link?.Say($"wake {WakeSeconds}");
                }
                else if (line == "BLE listening") _bluetooth = true;
                else if (line.StartsWith("BLE ", StringComparison.Ordinal)) _bluetooth = false;
            }
    }

    private void LinkSaid(string line)
    {
        if (!line.StartsWith('@')) return;
        var words = line.Split(' ', 4, StringSplitOptions.RemoveEmptyEntries);
        var detail = words.Length > 2 ? string.Join(' ', words[2..]) : "";
        switch (words[0])
        {
            case "@memory":
                _memory = true;
                break;
            case "@network" when _step == Step.Asking && words.Length > 1:
                Network(words);
                break;
            case "@state" when words.Length > 1:
                State(words[1], detail);
                break;
        }
    }

    private void Network(string[] words)
    {
        switch (words[1])
        {
            // "remembered": Windows did not say it is on one now, so the card stays with it.
            case "ok" when !words[^1].EndsWith("remembered", StringComparison.Ordinal):
                var parts = string.Join(' ', words[2..]).Split(' ');
                _secured = parts[0] == "wpa2";
                Take();
                break;
            case "unsupported":
                _log($"this network cannot be joined: {(words.Length > 2 ? words[2] : "")}");
                Wait(UnsupportedRetry, words.Length > 2 ? words[2] : "unsupported");
                break;
            default:
                Wait(NetworkRetry, "no-network");
                break;
        }
    }

    private void Take()
    {
        _report(Status(LinkStates.Taking));
        try
        {
            _moving ??= WifiCard.Lock(TimeSpan.FromSeconds(30));
            _card.Take(_inf);
            _taken = true;
        }
        catch (Exception error)
        {
            _log($"the Wi-Fi card could not be taken: {error.Message}");
            _taken = true;      // half taken, perhaps: it is asked for back
            Release(Step.Waiting, Next(), "card");
            return;
        }
        _offlineSince = null;
        _reason = "";
        _awdlRestarts = 0;
        try
        {
            _awdl = _programs.StartAwdl();
            _watcher = _programs.StartWatcher();
        }
        catch (Exception error)
        {
            _log($"a program of the link could not be started: {error.Message}");
            Release(Step.Waiting, Next(), "radio-missing");
            return;
        }
        _link!.Say("connect");
        Enter(Step.Connecting);
    }

    private void State(string state, string detail)
    {
        switch (state)
        {
            case "online" when _step is Step.Connecting or Step.Online:
                var parts = detail.Split(' ');
                _channel = int.TryParse(parts[0], out var channel) ? channel : 0;
                _shared = parts.Length > 1 && parts[1] == "shared";
                _offlineSince = null;
                _onlineSince = _heard = _now();
                _reason = "";
                Enter(Step.Online);
                break;
            case "offline" when _step == Step.Online:
                _offlineSince ??= _now();
                _reason = detail;
                break;
            case "failed" when detail is "driver" or "card" or "card-lost" or "adapter" or "wintun" or "no-network"
                             && _step is Step.Connecting or Step.Online:
                Fail(detail);
                break;
            case "failed":
                _reason = detail;
                if (_step == Step.Online) _offlineSince ??= _now();
                break;
            case "connecting" when _step == Step.Online:
                _offlineSince ??= _now();
                break;
            case "released":
                _released = true;
                break;
        }
    }

    private TimeSpan Next() => Backoff[Math.Min(_failures, Backoff.Length - 1)];

    /// <summary>Something went wrong: the card goes back and another try comes later.</summary>
    private void Fail(string reason)
    {
        var delay = Next();
        _failures++;
        if (_taken) Release(Step.Waiting, delay, reason);
        else Wait(delay, reason);
    }

    private void Wait(TimeSpan delay, string reason)
    {
        _reason = reason;
        _retryAt = _now() + delay;
        Enter(Step.Waiting);
    }

    private void Release(Step after, TimeSpan delay, string reason)
    {
        StopAwdl();
        StopWatcher();
        (_afterRelease, _delay, _reason) = (after, delay, reason);
        _released = _link is null;
        _link?.Say("release");
        Enter(Step.Releasing);
    }

    private void FinishRelease()
    {
        // A radio program that did not let go is ended: the driver stops the card then.
        if (!_released) StopLink();
        if (!GiveBack())
        {
            _report(Status(LinkStates.WifiLeftOff));
            Wait(TimeSpan.FromMinutes(1), "wifi-left-off");
            return;
        }
        _offlineSince = _onlineSince = null;
        if (_afterRelease == Step.Waiting) Wait(_delay, _reason);
        else Enter(Step.Idle);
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
        return true;
    }

    private void StopLink()
    {
        if (_link is null) return;
        _link.Say("quit");
        _link.Stop(TimeSpan.FromSeconds(5));
        Forget(ref _link);
        _memory = false;
    }

    private void StopAwdl()
    {
        _awdl?.Stop(TimeSpan.FromSeconds(5));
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
        _step = step;
        _since = _now();
    }

    private LinkStatus Status(string state) => new(state, state is LinkStates.Online ? "" : _reason, _channel, _shared,
                                                   _secured, _bluetooth, _step == Step.Waiting ? _retryAt : null);

    private void Publish(bool wanted, DateTime now)
    {
        var state = _step switch
        {
            Step.Idle => wanted ? LinkStates.Starting : LinkStates.Off,
            Step.Starting => wanted ? LinkStates.Starting : LinkStates.Off,
            Step.Asking => LinkStates.Checking,
            Step.Connecting => LinkStates.Connecting,
            Step.Online => _offlineSince is null ? LinkStates.Online : LinkStates.Reconnecting,
            Step.Releasing => LinkStates.Releasing,
            _ => _reason == "wifi-left-off" ? LinkStates.WifiLeftOff : LinkStates.Waiting,
        };
        var status = Status(state);
        if (status == _status && now - _beat < TimeSpan.FromSeconds(2)) return;
        _status = status;
        _beat = now;
        _report(status with { Beat = now });
    }
}
