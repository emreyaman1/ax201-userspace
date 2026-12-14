using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Windows.Threading;
using Axdrop.Model;

namespace Axdrop.Radio;

/// <summary>What the header says the connection is doing.</summary>
public static class LinkControlLines
{
    public static string Shared => L.T("Internet on · it carries on during AirDrop",
                                       "İnternet açık · AirDrop sırasında da sürer");
    public static string Split => L.T("Internet on · a transfer pauses it briefly",
                                      "İnternet açık · aktarırken kısa bir bekleme olur");
    public static string Borrowed => L.T("The internet is paused until the transfer ends",
                                         "Aktarım bitene kadar internet duraklatıldı");
    public static string Returning => L.T("Bringing the internet back…", "İnternet geri getiriliyor…");
    public static string Reconnecting => L.T("Reconnecting to Wi-Fi…", "Wi-Fi'a yeniden bağlanılıyor…");
}

/// <summary>The window's side of the link service: it writes what is wanted, reads what the
/// service says, and starts the service's task when it does not answer. No permission prompt:
/// the task was set up by the installer.</summary>
public sealed class LinkControl : IRadio
{
    private static readonly TimeSpan Stale = TimeSpan.FromSeconds(10), Dead = TimeSpan.FromSeconds(30);

    private readonly ICard _card;
    private readonly string _statusPath, _wantedPath;
    private readonly Action _startService;
    private readonly Func<DateTime> _now;
    private readonly DispatcherTimer? _watch;
    private DateTime _askedAt, _startedService, _saidAlive;
    private LinkWanted _wanted;
    private Process? _giver;

    public LinkControl(Dispatcher? dispatcher, ICard card, string? statusPath = null, string? wantedPath = null,
                       Action? startService = null, Func<DateTime>? now = null)
    {
        _card = card;
        _statusPath = statusPath ?? LinkHost.StatusPath;
        _wantedPath = wantedPath ?? LinkWanted.DefaultPath;
        _startService = startService ?? StartTask;
        _now = now ?? (() => DateTime.UtcNow);
        // Nothing of an earlier run is under way any more.
        _wanted = LinkWanted.Read(_wantedPath) with { Busy = false };
        _askedAt = _now();
        if (dispatcher is not null)
            _watch = new DispatcherTimer(TimeSpan.FromMilliseconds(500), DispatcherPriority.Background,
                                         (_, _) => Look(), dispatcher);
        Look();
    }

    public RadioPhase Phase { get; private set; }
    public string LastLine { get; private set; } = "";
    public string NetworkLine { get; private set; } = "";
    public string Warning { get; private set; } = "";
    public string LogFolder => RadioSupervisor.LogFolder;
    public bool FromSource => false;
    public bool SwapsCard => true;
    public bool KeepsWifi => true;
    public bool Wanted => _wanted.On;
    public bool Armed { get; private set; }
    public event Action? Changed;

    public void Start()
    {
        // "Try again" while it is already wanted: the service is told to try now.
        var retry = _wanted.On ? _wanted.Retry + 1 : _wanted.Retry;
        Want(_wanted with { On = true, Retry = retry });
    }

    public void Stop() => Want(_wanted with { On = false });

    public void Transfers(bool busy, bool finished)
    {
        if (busy == _wanted.Busy && !finished) return;
        Want(_wanted with { Busy = busy, Done = _wanted.Done + (finished ? 1 : 0) });
    }

    public void Reach() => Want(_wanted with { Send = _wanted.Send + 1 });

    public void Retire()
    {
        if (_wanted.On) Stop();
    }

    public void Linked(bool up)
    {
    }

    public void GiveWifiBack()
    {
        if (_giver is not null) return;
        Stop();
        try
        {
            _giver = Process.Start(new ProcessStartInfo(Environment.ProcessPath!)
            {
                UseShellExecute = true, Verb = "runas", Arguments = WifiCard.GiveBackFlag,
            });
        }
        catch (Win32Exception)
        {
            return;
        }
        Look();
    }

    private void Want(LinkWanted wanted)
    {
        if (wanted.On != _wanted.On || wanted.Retry != _wanted.Retry) _askedAt = _now();
        _wanted = wanted with { Alive = _saidAlive = _now() };
        try
        {
            _wanted.Write(_wantedPath);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            Become(RadioPhase.Failed, error.Message);
            return;
        }
        Look();
    }

    private static void StartTask()
    {
        try
        {
            using var _ = Process.Start(new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "schtasks.exe"),
                                                             $"/run /tn \"{LinkHost.TaskName}\"")
            {
                UseShellExecute = false, CreateNoWindow = true,
            });
        }
        catch (Win32Exception)
        {
        }
    }

    /// <summary>Reads what the service says and turns it into the window's words.</summary>
    public void Look()
    {
        if (_giver is { HasExited: false })
        {
            Become(RadioPhase.GivingBack, "");
            return;
        }
        _giver?.Dispose();
        _giver = null;

        // The service borrows the card only while this process is there to receive.
        if (_wanted.On && _now() - _saidAlive > TimeSpan.FromSeconds(3))
        {
            _wanted = _wanted with { Alive = _saidAlive = _now() };
            try
            {
                _wanted.Write(_wantedPath);
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException)
            {
                // Read by the service just now: written again in a moment.
            }
        }

        var status = LinkStatus.Read(_statusPath);
        var now = _now();
        var alive = status is not null && now - status.Beat < Stale;
        if (!alive)
        {
            Dead_(status, now);
            return;
        }
        NetworkLine = "";
        Armed = false;
        Warning = status!.Bluetooth == false && !status.Shared
            ? L.T("Bluetooth is off: this PC cannot hear an iPhone open AirDrop. Turn Bluetooth on in Windows.",
                  "Bluetooth kapalı: iPhone'da AirDrop açıldığını bilgisayar duyamaz. Windows'tan Bluetooth'u açın.")
            : "";
        switch (status.State)
        {
            case LinkStates.Off:
                Become(_wanted.On ? RadioPhase.Starting : RadioPhase.Off, "");
                break;
            case LinkStates.Starting:
            case LinkStates.Checking:
                Become(_wanted.On ? RadioPhase.Starting : RadioPhase.Off,
                       L.T("Getting ready.", "Hazırlanıyor."));
                break;
            case LinkStates.Taking:
                Become(RadioPhase.TakingCard, "");
                break;
            case LinkStates.Armed:
                Armed = _wanted.On;
                Become(RadioPhase.Off, "");
                break;
            case LinkStates.Ready:
                NetworkLine = LinkControlLines.Borrowed;
                Become(RadioPhase.Running, "");
                break;
            case LinkStates.Connecting:
                Become(RadioPhase.Starting, L.T("Joining your Wi-Fi network. The internet pauses for a few seconds.",
                                                "Wi-Fi ağına bağlanılıyor. İnternet birkaç saniye duraklar."));
                break;
            case LinkStates.Online:
                NetworkLine = status.Shared ? LinkControlLines.Shared : LinkControlLines.Split;
                Become(RadioPhase.Running, "");
                break;
            case LinkStates.Reconnecting:
                NetworkLine = LinkControlLines.Reconnecting;
                Become(RadioPhase.Running, "");
                break;
            case LinkStates.Releasing:
                NetworkLine = LinkControlLines.Returning;
                Become(_wanted.On ? RadioPhase.Starting : RadioPhase.GivingBack, "");
                break;
            case LinkStates.WifiLeftOff:
                Become(RadioPhase.WifiLeftOff, Why(status.Reason));
                break;
            case LinkStates.Waiting:
                Become(_wanted.On ? RadioPhase.Failed : RadioPhase.Off, _wanted.On ? WhyWaiting(status, now) : "");
                break;
        }
    }

    /// <summary>The service does not answer: it is started, and if it still does not, said so.</summary>
    private void Dead_(LinkStatus? status, DateTime now)
    {
        NetworkLine = Warning = "";
        Armed = false;
        if (Holds())
        {
            Become(RadioPhase.WifiLeftOff, L.T("Wi-Fi was left off when AirDrop last stopped.",
                                               "AirDrop son durduğunda Wi-Fi kapalı kaldı."));
            return;
        }
        if (!_wanted.On)
        {
            Become(RadioPhase.Off, "");
            return;
        }
        if (now - _startedService > Dead)
        {
            _startedService = now;
            _startService();
        }
        if (now - _askedAt < Dead) Become(RadioPhase.Starting, L.T("Starting.", "Başlatılıyor."));
        else
            Become(RadioPhase.Failed, L.T("The background service does not start. Restart the PC, or install AXDrop again.",
                                          "Arka plan hizmeti başlamıyor. Bilgisayarı yeniden başlatın ya da AXDrop'u yeniden kurun."));
    }

    private bool Holds()
    {
        try
        {
            return _card.Holder() == CardHolder.Axdrop;
        }
        catch (Exception)
        {
            return false;
        }
    }

    private static string WhyWaiting(LinkStatus status, DateTime now)
    {
        var why = Why(status.Reason);
        if (status.RetryAt is not { } at || at <= now) return why;
        var minutes = Math.Max(1, (int)Math.Ceiling((at - now).TotalMinutes));
        return why + " " + L.T($"Another try in about {minutes} min.", $"Yaklaşık {minutes} dk sonra yeniden denenecek.");
    }

    /// <summary>The service's and the link's reasons, in the person's words.</summary>
    public static string Why(string reason)
    {
        var (english, turkish) = reason switch
        {
            "radio-silent" => ("A background program stopped answering.", "Arka plan programlarından biri yanıt vermiyor."),
            "no-network" => ("This PC is not on a Wi-Fi network right now.",
                             "Bilgisayar şu anda bir Wi-Fi ağında değil."),
            "enterprise" => ("This network signs in with a user name, which is not supported.",
                             "Bu ağ kullanıcı adıyla giriş istiyor; bu desteklenmiyor."),
            "old-security" => ("This network's old security is not supported.",
                               "Bu ağın eski güvenlik türü desteklenmiyor."),
            "key-unreadable" => ("The network's saved password could not be read.",
                                 "Ağın kayıtlı şifresi okunamadı."),
            "unsupported" => ("This network cannot be used.", "Bu ağ kullanılamıyor."),
            "wrong password" => ("The saved password did not work.", "Kayıtlı Wi-Fi şifresi kabul edilmedi."),
            "no address from the network" => ("The network gave no address.", "Ağ bu bilgisayara adres vermedi."),
            "the network was not heard on 2.4 GHz" =>
                ("The network was not found on 2.4 GHz. A 5 GHz-only network is not supported yet.",
                 "Ağ 2,4 GHz'de bulunamadı. Yalnız 5 GHz yayın yapan ağlar henüz desteklenmiyor."),
            "the network's security is not supported" => ("This network's security is not supported.",
                                                          "Bu ağın güvenlik türü desteklenmiyor."),
            "memory" => ("The card's memory could not be had. Restart the PC.",
                         "Kart için bellek ayrılamadı. Bilgisayarı yeniden başlatın."),
            "driver" or "card" or "card-lost" => ("The driver could not use the Wi-Fi card.",
                                                  "Sürücü Wi-Fi kartını kullanamadı."),
            "adapter" or "wintun" => ("Windows' network adapter could not be set up.",
                                      "Windows ağ bağdaştırıcısı kurulamadı."),
            "radio-stopped" or "radio-missing" or "awdl-stopped" =>
                ("A background program stopped.", "Arka plan programlarından biri durdu."),
            "offline" or "the access point stopped answering" or "the access point let go of us" =>
                ("The Wi-Fi connection was lost.", "Wi-Fi bağlantısı koptu."),
            "wifi-left-off" => ("Wi-Fi could not be given back.", "Wi-Fi Windows'a geri verilemedi."),
            _ => ("The connection could not be made.", "Bağlantı kurulamadı."),
        };
        return L.T(english, turkish);
    }

    private void Become(RadioPhase phase, string line)
    {
        var changed = Phase != phase || LastLine != line || _shown != (NetworkLine, Warning, Armed);
        (Phase, LastLine) = (phase, line);
        _shown = (NetworkLine, Warning, Armed);
        if (changed) Changed?.Invoke();
    }

    private (string, string, bool) _shown = ("", "", false);
}
