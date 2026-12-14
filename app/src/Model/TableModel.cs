using System.Collections.ObjectModel;
using System.IO;
using System.Reflection;
using System.Text.Json;
using System.Windows.Input;

namespace Axdrop.Model;

/// <summary>What fills the far side of the table.</summary>
public enum Across { EngineDown, RadioOff, RadioStarting, RadioProblem, Nearby }

/// <summary>Everything the window shows: the devices across the table, what they
/// want to send, and the files on this side.</summary>
public sealed class TableModel : Observable
{
    public const string Project = "https://github.com/raph559/axdrop";
    private const int MostReceived = 24;
    public const int MostTrayText = 127;
    private static readonly TimeSpan SentShownFor = TimeSpan.FromSeconds(4);
    private static readonly double[] Turns = [-2.5, 1.5, -1, 2, -1.5];

    private readonly IEngine _engine;
    private readonly IRadio _radio;
    private readonly IDesk _desk;
    private readonly AppSettings _settings;
    private int _sends;
    private bool _engineUp, _wantsLook, _linkUp, _looking, _beaconOn = true, _receiving, _settingsOpen;
    private bool _radioHasRun;
    private string _beaconWhy = "", _receivingProblem = "", _heldNotice = "", _radioNotice = "";
    private string _engineProblem = "", _engineDetail = "", _nameDraft = "", _nameError = "", _folderError = "";
    private int _unwilling;

    public TableModel(IEngine engine, IRadio radio, IDesk desk, AppSettings settings)
    {
        _engine = engine;
        _radio = radio;
        _desk = desk;
        _settings = settings;
        _nameDraft = Name;
        _engine.Said += OnSaid;
        _engine.Stopped += OnEngineStopped;
        _radio.Changed += OnRadioChanged;

        TurnOnRadio = new Command(() => RadioOn = true);
        ChooseFiles = new Command(() => Hold(_desk.PickFiles()));
        Paste = new Command(() => Hold(_desk.ClipboardFiles()));
        ClearHeld = new Command(() =>
        {
            Held.Clear();
            HeldChanged("");
        });
        OpenSettings = new Command(() => SettingsOpen = true);
        CloseSettings = new Command(() =>
        {
            CommitName();
            SettingsOpen = false;
        });
        ChangeFolder = new Command(PickFolder);
        OpenFolder = new Command(() => _desk.Open(Folder));
        OpenLog = new Command(() => _desk.Open(_radio.LogFolder));
        OpenProject = new Command(() => _desk.Open(Project));
        StartEngine = new Command(StartTheEngine);
        PanelAction = new Command(RunPanelAction);
        foreach (var device in _settings.AlwaysAccept) Trusted.Add(Listed(device));
    }

    public ObservableCollection<PeerModel> Peers { get; } = [];
    public ObservableCollection<IncomingModel> Incoming { get; } = [];
    public ObservableCollection<TrustedModel> Trusted { get; } = [];
    public ObservableCollection<FileItem> Held { get; } = [];
    public ObservableCollection<FileItem> Received { get; } = [];
    public ObservableCollection<string> Notices { get; } = [];

    public ICommand TurnOnRadio { get; }
    public ICommand ChooseFiles { get; }
    public ICommand Paste { get; }
    public ICommand ClearHeld { get; }
    public ICommand OpenSettings { get; }
    public ICommand CloseSettings { get; }
    public ICommand ChangeFolder { get; }
    public ICommand OpenFolder { get; }
    public ICommand OpenLog { get; }
    public ICommand OpenProject { get; }
    public ICommand StartEngine { get; }
    public ICommand PanelAction { get; }

    /// <summary>Something wants an answer; the window may be out of sight.</summary>
    public event Action<string>? Attention;
    /// <summary>Files have just been stored.</summary>
    public event Action? Landed;
    /// <summary>What a device sent has just been stored; the window may be out of sight.</summary>
    public event Action<ArrivalModel>? Arrived;

    public string Version { get; } =
        "axdrop " + (Assembly.GetExecutingAssembly().GetName().Version?.ToString(3) ?? "");

    public string Name => _settings.Name ?? Environment.MachineName;
    public string Folder => _settings.Folder ??
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "Downloads");

    public void StartTheEngine()
    {
        _engineProblem = "";
        if (!Directory.Exists(Folder)) _settings.Folder = null;
        ChangedAll();
        _engine.Start(Name, Folder, _settings.Ask);
    }

    /// <summary>The window came into view or went out of it. Devices are only
    /// looked for while someone can see them.</summary>
    public void SetVisible(bool visible)
    {
        _wantsLook = visible;
        if (_engineUp) _engine.Tell(new() { ["do"] = "look", ["on"] = visible });
    }

    public Across Across
    {
        get
        {
            if (_engineProblem.Length > 0) return Across.EngineDown;
            if (_linkUp) return Across.Nearby;
            return _radio.Phase switch
            {
                RadioPhase.Starting or RadioPhase.TakingCard => Across.RadioStarting,
                RadioPhase.Refused or RadioPhase.NotBuilt or RadioPhase.Failed or RadioPhase.WifiLeftOff
                    => Across.RadioProblem,
                _ => Across.RadioOff,
            };
        }
    }

    public bool ShowsPanel => Across != Across.Nearby;
    public bool ShowsNearby => Across == Across.Nearby;
    public bool ShowsPeers => ShowsNearby && Peers.Count > 0;
    public bool ShowsNobody => ShowsNearby && Peers.Count == 0;

    public string PanelTitle => Across switch
    {
        Across.EngineDown => _engineProblem,
        Across.RadioStarting => _radio.KeepsWifi
            ? L.T("Turning AirDrop on", "AirDrop açılıyor")
            : L.T("Starting the radio", "Radyo başlatılıyor"),
        Across.RadioProblem => _radio.Phase switch
        {
            RadioPhase.Refused => L.T("The radio stayed off", "Radyo açılmadı"),
            RadioPhase.WifiLeftOff => L.T("Wi-Fi is still off", "Wi-Fi hâlâ kapalı"),
            RadioPhase.NotBuilt => _radio.FromSource
                ? L.T("The radio has not been built yet", "Radyo programı henüz derlenmedi")
                : L.T("The radio's programs are missing", "Radyo programları eksik"),
            _ when _radio.KeepsWifi => L.T("AirDrop is not on right now", "AirDrop şu an açık değil"),
            _ => _radioHasRun ? L.T("The radio stopped", "Radyo durdu") : L.T("The radio did not start", "Radyo açılamadı"),
        },
        Across.RadioOff when _radio.Armed => L.T("AirDrop is ready", "AirDrop hazır"),
        _ => _radio.Phase switch
        {
            RadioPhase.Stopping => _radio.KeepsWifi
                ? L.T("Turning AirDrop off", "AirDrop kapatılıyor")
                : L.T("Stopping the radio", "Radyo durduruluyor"),
            RadioPhase.GivingBack => L.T("Giving Wi-Fi back", "Wi-Fi geri veriliyor"),
            _ => _radio.KeepsWifi ? L.T("AirDrop is off", "AirDrop kapalı") : L.T("The radio is off", "Radyo kapalı"),
        },
    };

    public string PanelBody => Across switch
    {
        Across.EngineDown => _engineDetail,
        Across.RadioStarting => _radio.Phase == RadioPhase.TakingCard
            ? _radio.KeepsWifi
                ? L.T("The Wi-Fi card is getting ready for AirDrop. The internet pauses until the transfer ends.",
                      "Wi-Fi kartı AirDrop için hazırlanıyor. İnternet aktarım bitene kadar duraklar.")
                : L.T("Taking the Wi-Fi card from Windows. Wi-Fi is off until the radio is turned off.",
                      "Wi-Fi kartı Windows'tan alınıyor. Radyo kapanana kadar Wi-Fi kapalı.")
            : _radio.LastLine.Length > 0
                ? _radio.LastLine
                : L.T("The Wi-Fi card is being set up for AirDrop.", "Wi-Fi kartı AirDrop için hazırlanıyor."),
        Across.RadioProblem => _radio.Phase switch
        {
            RadioPhase.Refused => L.T("Windows asked for permission and the answer was no.",
                                      "Windows izin sordu, cevap hayır oldu."),
            RadioPhase.WifiLeftOff => _radio.LastLine + " " + L.T("Restarting the PC also gives it back.",
                                                                 "Bilgisayarı yeniden başlatmak da geri verir."),
            RadioPhase.NotBuilt => _radio.FromSource
                ? L.T("Run scripts\\build-radio.ps1 and scripts\\build-awdl.ps1 in the repository, then try again.",
                      "Depoda scripts\\build-radio.ps1 ve scripts\\build-awdl.ps1 çalıştırıp yeniden deneyin.")
                : L.T("This copy of axdrop is incomplete. Install it again.", "Bu kopya eksik. Yeniden kurun."),
            _ when _radio.KeepsWifi => (_radio.LastLine + " " + L.T("Your internet is not affected.",
                                                                    "İnternet bağlantın etkilenmiyor.")).Trim(),
            _ => _radio.LastLine.Length > 0 ? _radio.LastLine
                : L.T("It left nothing in its log.", "Kayıt dosyasında bir şey yok."),
        },
        Across.RadioOff when _radio.Armed => (_radio.NetworkLine + " " + L.T(
            "To receive, choose Share > AirDrop on your iPhone: this PC appears in a few seconds. "
            + "The internet pauses until the transfer ends.",
            "Almak için iPhone'da Paylaş > AirDrop'u seç: bu bilgisayar birkaç saniyede görünür. "
            + "İnternet aktarım bitene kadar duraklar.")).Trim(),
        _ => _radio.Phase switch
        {
            RadioPhase.Stopping => "",
            RadioPhase.GivingBack => L.T("The radio has stopped. The Wi-Fi card is going back to Windows.",
                                         "Radyo durdu. Wi-Fi kartı Windows'a geri dönüyor."),
            _ when _radio.KeepsWifi => L.T(
                "Turn it on and this PC shows up when an iPhone nearby opens AirDrop. The internet pauses only during a transfer.",
                "Açınca, yakındaki bir iPhone AirDrop'u açtığında bu bilgisayar görünür. İnternet yalnız aktarım sırasında duraklar."),
            _ => L.T("Turn it on to see nearby iPhones, iPads and Macs, and to be seen by them. ",
                     "Açınca yakındaki iPhone, iPad ve Mac'leri görürsün, onlar da seni görür. ")
                 + (_radio.SwapsCard ? L.T("It uses the Wi-Fi card, so Wi-Fi is off while the radio is on. ",
                                           "Wi-Fi kartını kullanır; radyo açıkken Wi-Fi kapalı olur. ") : "")
                 + L.T("Windows asks for permission first.", "Windows önce izin ister."),
        },
    };

    public string PanelActionLabel => Across switch
    {
        Across.EngineDown => L.T("Start it again", "Yeniden başlat"),
        Across.RadioOff when _radio.Armed => L.T("Send to an iPhone", "iPhone'a gönder"),
        Across.RadioOff => _radio.Phase is RadioPhase.Stopping or RadioPhase.GivingBack ? ""
            : _radio.KeepsWifi ? L.T("Turn AirDrop on", "AirDrop'u aç") : L.T("Turn on the radio", "Radyoyu aç"),
        Across.RadioProblem => _radio.Phase switch
        {
            RadioPhase.Refused => L.T("Turn on the radio", "Radyoyu aç"),
            RadioPhase.WifiLeftOff => L.T("Give Wi-Fi back", "Wi-Fi'ı geri ver"),
            _ => L.T("Try again", "Tekrar dene"),
        },
        _ => "",
    };

    public bool PanelHasAction => PanelActionLabel.Length > 0;
    /// <summary>The press leads to a Windows permission prompt, which Windows marks with a shield.</summary>
    public bool PanelAsksWindows => PanelHasAction && Across != Across.EngineDown
                                    && (!_radio.KeepsWifi || _radio.Phase == RadioPhase.WifiLeftOff);
    public bool PanelHasLog => Across == Across.RadioProblem && _radio.Phase == RadioPhase.Failed;

    private void RunPanelAction()
    {
        if (Across == Across.EngineDown) StartTheEngine();
        else if (_radio.Phase == RadioPhase.WifiLeftOff) _radio.GiveWifiBack();
        else if (_radio.Armed) _radio.Reach();
        else RadioOn = true;
    }

    public string NobodyTitle => _radio.KeepsWifi
        ? L.T("Ready to receive", "Fotoğraf bekliyor")
        : _looking ? L.T("No one nearby yet", "Yakında kimse yok") : L.T("Getting ready to look", "Aramaya hazırlanılıyor");
    public string NobodyBody => _radio.KeepsWifi
        ? L.T("On the iPhone: pick a photo, Share, AirDrop, then " + Name + ".",
              "iPhone'da: fotoğrafı seç, Paylaş, AirDrop, sonra " + Name + ".")
        : _looking
            ? L.T("Set AirDrop to Everyone for 10 Minutes on the device (Settings, General, AirDrop) and keep "
                  + "its screen on.",
                  "Cihazda AirDrop'u 10 Dakika Boyunca Herkes yapın (Ayarlar, Genel, AirDrop) ve ekranı açık tutun.")
            : L.T("Nearby devices are woken over Bluetooth first.", "Yakındaki cihazlar önce Bluetooth ile uyandırılır.");

    public string SwitchLabel => _radio.KeepsWifi ? "AirDrop" : L.T("Radio", "Radyo");

    /// <summary>The radio switch. It also reads as on while the radio starts.</summary>
    public bool RadioOn
    {
        get => _radio.KeepsWifi
            ? _radio.Wanted
            : _linkUp || _radio.Phase is RadioPhase.TakingCard or RadioPhase.Starting or RadioPhase.Running;
        set
        {
            _radioNotice = "";
            if (_radio.KeepsWifi)
            {
                // What is wanted is remembered; the service follows in its own time.
                if (_settings.On != value)
                {
                    _settings.On = value;
                    _settings.Save();
                }
                if (value) _radio.Start();
                else _radio.Stop();
            }
            // While the radio stops and Wi-Fi goes back, the card is still moving: nothing starts.
            else if (value && !RadioOn && _radio.Phase is not (RadioPhase.Stopping or RadioPhase.GivingBack)) _radio.Start();
            else if (!value && _radio.Phase is RadioPhase.TakingCard or RadioPhase.Starting or RadioPhase.Running)
                _radio.Stop();
            else if (!value && _linkUp)
                _radioNotice = L.T("The radio was started from a terminal. Stop it there with Ctrl+C.",
                                   "Radyo bir terminalden başlatılmış. Orada Ctrl+C ile durdurun.");
            Refresh();
        }
    }

    public string Presence => _linkUp && _receiving ? L.T($"Visible as {Name}", $"“{Name}” olarak görünüyorsun")
        : _linkUp ? L.T("Not visible yet", "Henüz görünmüyorsun")
        : L.T("Not visible", "Görünmüyorsun");

    /// <summary>Under the header: what the Wi-Fi connection is doing.</summary>
    public string NetworkLine => _radio.NetworkLine;
    public bool HasNetworkLine => _radio.NetworkLine.Length > 0;

    private void RefreshNotices()
    {
        var notices = new List<string>();
        if (_radioNotice.Length > 0) notices.Add(_radioNotice);
        if (_radio.Warning.Length > 0) notices.Add(_radio.Warning);
        if (_linkUp && !_receiving && _receivingProblem == "port_held")
            notices.Add(L.T("Another program is already receiving AirDrop on this PC. Close it "
                            + "(scripts\\airdrop-receive.ps1 in a terminal) and axdrop takes over.",
                            "Bu bilgisayarda AirDrop'u başka bir program alıyor. Onu kapatın; axdrop devralır."));
        else if (_linkUp && !_receiving && _receivingProblem.Length > 0)
            notices.Add(L.T($"Receiving could not start: {_receivingProblem}", $"Alma başlatılamadı: {_receivingProblem}"));
        if (_looking && !_beaconOn)
            notices.Add(L.T("Bluetooth could not wake nearby devices", "Bluetooth yakındaki cihazları uyandıramadı")
                        + (_beaconWhy.Length > 0 ? $" ({_beaconWhy})" : "")
                        + L.T(". A device shows up here while its own share sheet is open.",
                              ". Cihaz, kendi paylaşım ekranı açıkken burada görünür."));
        // Said of what was seen: one that keeps its name to itself, or would not
        // have this PC's certificate. Contacts Only is the likely cause of both.
        if (_unwilling > 0)
            notices.Add(_unwilling == 1
                ? L.T("A device nearby only answers devices it knows. Set its AirDrop to Everyone for 10 Minutes.",
                      "Yakındaki bir cihaz yalnız tanıdıklarına cevap veriyor. AirDrop'unu 10 Dakika Boyunca Herkes yapın.")
                : L.T($"{_unwilling} devices nearby only answer devices they know. Set their AirDrop to "
                      + "Everyone for 10 Minutes.",
                      $"Yakındaki {_unwilling} cihaz yalnız tanıdıklarına cevap veriyor. AirDrop'larını 10 Dakika Boyunca "
                      + "Herkes yapın."));
        if (!notices.SequenceEqual(Notices))
        {
            Notices.Clear();
            foreach (var notice in notices) Notices.Add(notice);
        }
    }

    private void Refresh()
    {
        RefreshNotices();
        foreach (var peer in Peers) peer.CanSend = Held.Count > 0;
        ChangedAll();
    }

    private void OnRadioChanged()
    {
        if (_radio.Phase == RadioPhase.Running) _radioHasRun = true;
        if (_radio.Phase == RadioPhase.Starting) _radioHasRun = false;
        Refresh();
    }

    private void OnEngineStopped(string why, string detail)
    {
        _engineUp = false;
        _linkUp = _looking = _receiving = false;
        Peers.Clear();
        Incoming.Clear();
        (_engineProblem, _engineDetail) = why switch
        {
            "no_python" => (L.T("Python was not found", "Python bulunamadı"),
                            L.T("The part of axdrop that speaks AirDrop runs on Python 3.10 or newer. "
                                + "Install it from python.org, then start it again.",
                                "axdrop'un AirDrop konuşan parçası Python 3.10 ya da yenisiyle çalışır. "
                                + "python.org'dan kurup yeniden başlatın.")),
            "no_engine" => (L.T("axdrop's files are incomplete", "axdrop'un dosyaları eksik"),
                            L.T("The airdrop folder of the repository was not found above the folder "
                                + "this app runs from.", "airdrop klasörü, programın üstündeki klasörlerde bulunamadı.")),
            "no_certificate" => (L.T("No certificate could be made", "Sertifika oluşturulamadı"), detail),
            _ => (L.T("The AirDrop engine stopped", "AirDrop motoru durdu"),
                  detail.Length > 0 ? detail : L.T("It ended without saying why.", "Neden durduğunu söylemedi.")),
        };
        Refresh();
    }

    private static string Text(JsonElement said, string name) =>
        said.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.String
            ? value.GetString() ?? ""
            : "";

    private static long? Number(JsonElement said, string name) =>
        said.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.Number
            ? value.GetInt64()
            : null;

    private static bool Flag(JsonElement said, string name) =>
        said.TryGetProperty(name, out var value) && value.ValueKind == JsonValueKind.True;

    private void OnSaid(JsonElement said)
    {
        switch (Text(said, "event"))
        {
            case "ready":
                _engineUp = true;
                AdoptSettings(said);
                _engine.Tell(new() { ["do"] = "look", ["on"] = _wantsLook });
                break;
            case "link":
                _linkUp = Flag(said, "up");
                _radio.Linked(_linkUp);
                if (!_linkUp)
                {
                    Peers.Clear();
                    Incoming.Clear();
                    _looking = _receiving = false;
                    _unwilling = 0;
                }
                break;
            case "receiving":
                _receiving = Flag(said, "on");
                _receivingProblem = Text(said, "reason");
                break;
            case "looking":
                _looking = Flag(said, "on");
                _beaconOn = !_looking || Flag(said, "beacon") || Text(said, "why") == "test receivers";
                _beaconWhy = Text(said, "why");
                break;
            case "unwilling":
                _unwilling = (int)(Number(said, "count") ?? 0);
                break;
            case "peer":
                AddPeer(Text(said, "id"), Text(said, "name"), Text(said, "model"));
                break;
            case "peer_gone":
                PeerGone(Text(said, "id"));
                break;
            case "asked":
                Asked(said);
                break;
            case "answered":
                Answered(Text(said, "id"), Text(said, "how"));
                break;
            case "incoming":
                Arriving(Text(said, "id"), Number(said, "done") ?? 0, Number(said, "total"));
                break;
            case "stored":
                Stored(said);
                break;
            case "lost":
                if (Find(Text(said, "id")) is { } lost)
                {
                    lost.State = IncomingState.Lost;
                    lost.Progress = 0;
                    lost.Status = L.T("Nothing was kept. Ask for it to be sent again.",
                                      "Hiçbir şey saklanmadı. Yeniden gönderilmesini isteyin.");
                }
                break;
            case "send":
                Sent(said);
                break;
            case "settings":
                SettingsSaid(said);
                break;
            case "fatal":
                OnEngineStopped(Text(said, "reason"), Text(said, "detail"));
                return;
        }
        ReportTransfers(Text(said, "event"));
        Refresh();
    }

    /// <summary>The link service keeps the borrowed card while something is asked or moving.</summary>
    private void ReportTransfers(string happened)
    {
        var sending = Peers.Any(peer => peer.IsBusy);
        _radio.Transfers(sending || Incoming.Any(item => item.State != IncomingState.Lost),
                         happened == "stored" || (happened == "send" && !sending));
    }

    private void AdoptSettings(JsonElement said)
    {
        _settings.Name = Text(said, "name");
        _settings.Folder = Text(said, "folder");
        _settings.Ask = Flag(said, "ask");
        _settings.Save();
        _nameDraft = Name;
    }

    private void AddPeer(string id, string name, string model)
    {
        if (Peers.FirstOrDefault(known => known.Id == id) is { } known)
        {
            // Announced again while a transfer to it runs: its plate carries on, and stays.
            if (known.IsBusy)
            {
                known.Left = false;
                return;
            }
            Peers.Remove(known);
        }
        PeerModel? peer = null;
        peer = new PeerModel(id, name, model.Length > 0 ? model : null)
        {
            Press = new Command(() => SendTo(peer!)),
            Stop = new Command(() => _engine.Tell(new() { ["do"] = "cancel", ["id"] = peer!.SendId })),
        };
        peer.Status = peer.Resting;
        Peers.Add(peer);
    }

    private void PeerGone(string id)
    {
        if (Peers.FirstOrDefault(peer => peer.Id == id) is not { } peer) return;
        if (peer.IsBusy) peer.Left = true;
        else Peers.Remove(peer);
    }

    public void SendTo(PeerModel peer, IEnumerable<string>? dropped = null)
    {
        if (peer.IsBusy) return;
        if (dropped is not null) Hold(dropped);
        else if (Held.Count == 0) Hold(_desk.PickFiles());
        if (Held.Count == 0) return;
        peer.SendId = $"s{++_sends}";
        peer.Sending = Held.Select(file => file.Path).ToList();
        peer.Progress = 0;
        peer.State = PeerState.Asking;
        peer.Status = L.T("Accept on the device to start", "Başlaması için cihazda kabul edin");
        _engine.Tell(new()
        {
            ["do"] = "send", ["id"] = peer.SendId, ["peer"] = peer.Id, ["files"] = peer.Sending,
        });
        Refresh();
    }

    private void Sent(JsonElement said)
    {
        var id = Text(said, "id");
        if (Peers.FirstOrDefault(known => known.SendId == id) is not { } peer) return;
        var total = Number(said, "total") ?? 0;
        var done = Number(said, "done") ?? 0;
        switch (Text(said, "state"))
        {
            case "asking":
                break;
            case "sending":
                peer.State = PeerState.Sending;
                peer.Rate.Note(_desk.Now, done);
                peer.Progress = total > 0 ? (double)done / total : 0;
                peer.Status = Words.Progress(peer.Progress, total)
                              + (peer.Rate.BytesPerSecond > 0 ? $" · {Words.Rate(peer.Rate.BytesPerSecond)}" : "");
                break;
            case "finishing":
                peer.State = PeerState.Finishing;
                peer.Progress = 1;
                peer.Status = L.T("Waiting for the device to confirm", "Cihazın onayı bekleniyor");
                break;
            case "sent":
                peer.State = PeerState.Sent;
                peer.Progress = 0;
                peer.Status = L.T($"Sent {Words.Count(peer.Sending.Count, "file", "files")}",
                                  $"{peer.Sending.Count} dosya gönderildi");
                if (peer.Sending.SequenceEqual(Held.Select(file => file.Path)))
                {
                    Held.Clear();
                    HeldChanged("");
                }
                _desk.Later(SentShownFor, () =>
                {
                    if (peer.State == PeerState.Sent) Rest(peer);
                });
                break;
            case "declined":
                Stopped(peer, PeerState.Declined, L.T("Declined on the device", "Cihazda reddedildi"));
                break;
            case "refused":
                Stopped(peer, PeerState.Failed, L.T("The device did not take the files", "Cihaz dosyaları almadı"));
                break;
            case "cancelled":
                Rest(peer);
                break;
            case "failed":
                Stopped(peer, PeerState.Failed, Text(said, "reason") switch
                {
                    "no_answer" => L.T("No answer. Check that its screen is still on, then send again.",
                                       "Cevap yok. Ekranının açık olduğunu kontrol edip yeniden gönderin."),
                    "unreachable" => L.T("It could not be reached. Keep its screen on and send again.",
                                         "Ulaşılamadı. Ekranını açık tutup yeniden gönderin."),
                    "gone" => L.T("It is no longer nearby.", "Artık yakında değil."),
                    "not_a_file" => L.T("One of these is no longer a file. Remove it and send again.",
                                        "Bunlardan biri artık dosya değil. Çıkarıp yeniden gönderin."),
                    "same_name" => L.T("Two of the files have the same name. Remove one and send again.",
                                       "İki dosyanın adı aynı. Birini çıkarıp yeniden gönderin."),
                    "unreadable" => L.T("One of the files could not be read. Remove it and send again.",
                                        "Dosyalardan biri okunamadı. Çıkarıp yeniden gönderin."),
                    _ => L.T("The connection broke partway. Send again.", "Bağlantı yarıda koptu. Yeniden gönderin."),
                });
                break;
        }
    }

    private void Stopped(PeerModel peer, PeerState state, string status)
    {
        peer.State = state;
        peer.Progress = 0;
        peer.Status = status;
        if (peer.Left) Peers.Remove(peer);
    }

    private void Rest(PeerModel peer)
    {
        peer.State = PeerState.Idle;
        peer.Progress = 0;
        peer.Status = peer.Resting;
        if (peer.Left) Peers.Remove(peer);
        Refresh();
    }

    private IncomingModel? Find(string id) => Incoming.FirstOrDefault(item => item.Id == id);

    private void Asked(JsonElement said)
    {
        var id = Text(said, "id");
        var names = new List<string>();
        if (said.TryGetProperty("files", out var files) && files.ValueKind == JsonValueKind.Array)
            names.AddRange(files.EnumerateArray().Select(file => Text(file, "name")));
        var links = (int)(Number(said, "links") ?? 0);
        var total = Number(said, "total");
        var sender = Text(said, "sender");
        var model = Text(said, "model");
        var known = sender.Length > 0 && IsTrusted(sender, model);
        var waits = Flag(said, "waits") && !known;
        var detail = names.Count == 1 ? Words.Title(names[0]) : "";
        if (total is > 0) detail += (detail.Length > 0 ? " · " : "") + Words.Size(total.Value);
        var item = new IncomingModel
        {
            Id = id,
            Sender = sender.Length > 0 ? sender : L.T("A device nearby", "Yakındaki bir cihaz"),
            Model = model,
            What = Words.Things(names, links),
            Detail = detail,
            Total = total,
            Accept = new Command(() => Answer(id, true)),
            Decline = new Command(() => Answer(id, false)),
            Always = new Command(() =>
            {
                Trust(sender, model);
                Answer(id, true);
            }),
            Dismiss = new Command(() =>
            {
                if (Find(id) is { } shown) Incoming.Remove(shown);
            }),
            CanAlways = waits && sender.Length > 0,
            State = waits ? IncomingState.Asking : IncomingState.Receiving,
            Status = waits ? detail : L.T("Waiting for the files", "Dosyalar bekleniyor"),
        };
        Incoming.Insert(0, item);
        // The engine holds the request of a device that is always accepted, as it does any other.
        if (known && Flag(said, "waits")) Answer(id, true);
        if (waits) Attention?.Invoke(item.Headline);
    }

    private void Answer(string id, bool accept) =>
        _engine.Tell(new() { ["do"] = "answer", ["id"] = id, ["accept"] = accept });

    private bool IsTrusted(string name, string model) =>
        _settings.AlwaysAccept.Any(device => device.Name == name && device.Model == model);

    private TrustedModel Listed(KnownDevice device)
    {
        TrustedModel? listed = null;
        listed = new TrustedModel(device)
        {
            Forget = new Command(() =>
            {
                _settings.AlwaysAccept.Remove(device);
                _settings.Save();
                Trusted.Remove(listed!);
                Refresh();
            }),
        };
        return listed;
    }

    private void Trust(string name, string model)
    {
        if (name.Length == 0 || IsTrusted(name, model)) return;
        var device = new KnownDevice { Name = name, Model = model };
        _settings.AlwaysAccept.Add(device);
        _settings.Save();
        Trusted.Add(Listed(device));
        // Its other requests that wait no longer need the choice.
        foreach (var waiting in Incoming.Where(waiting => waiting.Sender == name && waiting.Model == model))
            waiting.CanAlways = false;
        Refresh();
    }

    public bool HasTrusted => Trusted.Count > 0;
    /// <summary>A request waits for an answer.</summary>
    public bool HasRequests => Incoming.Any(item => item.IsAsking);

    private void Answered(string id, string how)
    {
        if (Find(id) is not { } item) return;
        if (how != "accepted")
        {
            Incoming.Remove(item);
            return;
        }
        item.State = IncomingState.Receiving;
        item.Status = L.T("Waiting for the files", "Dosyalar bekleniyor");
    }

    private void Arriving(string id, long done, long? total)
    {
        if (Find(id) is not { } item) return;
        item.Total = total ?? item.Total;
        item.Rate.Note(_desk.Now, done);
        if (item.Total is not > 0)
        {
            item.Status = L.T(Words.Size(done) + " so far", Words.Size(done) + " alındı");
            return;
        }
        item.Progress = (double)done / item.Total.Value;
        item.Status = done >= item.Total
            ? L.T("Saving", "Kaydediliyor")
            : Words.Progress(item.Progress, item.Total.Value)
              + (item.Rate.BytesPerSecond > 0 ? $" · {Words.Rate(item.Rate.BytesPerSecond)}" : "");
    }

    private void Stored(JsonElement said)
    {
        var item = Find(Text(said, "id"));
        if (item is not null) Incoming.Remove(item);
        var folder = Text(said, "folder");
        if (!said.TryGetProperty("names", out var names) || names.ValueKind != JsonValueKind.Array) return;
        // A Live Photo is stored as a still and a video, and is one thing here: its still.
        var videos = new Dictionary<string, string>();
        if (said.TryGetProperty("live", out var live) && live.ValueKind == JsonValueKind.Array)
            foreach (var pair in live.EnumerateArray())
                if (pair.ValueKind == JsonValueKind.Array && pair.GetArrayLength() == 2)
                    videos[pair[0].GetString() ?? ""] = pair[1].GetString() ?? "";
        var landed = new List<FileItem>();
        foreach (var name in names.EnumerateArray().Select(name => name.GetString() ?? "").Reverse())
        {
            if (videos.ContainsValue(name)) continue;
            var path = Path.Combine(folder, name);
            var video = videos.TryGetValue(name, out var beside) ? Path.Combine(folder, beside) : null;
            landed.Insert(0, new FileItem(path, _desk)
            {
                Turn = Turns[Received.Count % Turns.Length],
                Press = new Command(() => _desk.Open(path)),
                Reveal = new Command(() => _desk.Reveal(path)),
                PlayVideo = video is null ? null : new Command(() => _desk.Open(video)),
            });
            Received.Insert(0, landed[0]);
        }
        while (Received.Count > MostReceived) Received.RemoveAt(Received.Count - 1);
        Landed?.Invoke();
        var copied = Copy(landed);
        if (item is not null && landed.Count > 0) Arrived?.Invoke(Arrival(item, landed, copied));
        // Only pictures and videos open by themselves: nothing that could run.
        if (_settings.OpenArrivals && landed.Count > 0 && landed[0].Kind is FileKind.Photo or FileKind.Video)
            _desk.Open(landed[0].Path);
    }

    /// <summary>Text and links are wanted where the cursor is: when that is all
    /// that came, it goes on the clipboard, ready to be pasted.</summary>
    private bool Copy(List<FileItem> files)
    {
        var texts = files.Select(file => Words.TextToPaste(file.Path)).ToList();
        return texts.Count > 0 && !texts.Contains(null) && _desk.Copy(string.Join(Environment.NewLine, texts));
    }

    private ArrivalModel Arrival(IncomingModel from, List<FileItem> files, bool copied)
    {
        var first = files[0];
        var size = Words.Size(files.Sum(file => file.Bytes));
        ArrivalModel? arrival = null;
        void Leave() => Arrivals.Remove(arrival!);
        arrival = new ArrivalModel
        {
            Headline = L.T($"{from.Sender} sent you {from.What}", $"{from.Sender} sana {from.What} gönderdi"),
            Detail = copied ? L.T("Copied: press Ctrl+V to paste", "Kopyalandı: Ctrl+V ile yapıştır")
                     : files.Count == 1 ? $"{first.Name} · {size}" : size,
            File = first,
            Single = files.Count == 1,
            Press = new Command(() =>
            {
                if (files.Count == 1) _desk.Open(first.Path);
                else _desk.Reveal(first.Path);
                Leave();
            }),
            Reveal = new Command(() =>
            {
                _desk.Reveal(first.Path);
                Leave();
            }),
            Dismiss = new Command(Leave),
        };
        return arrival;
    }

    /// <summary>What arrived and is being said on screen, outside the window.</summary>
    public ObservableCollection<ArrivalModel> Arrivals { get; } = [];

    /// <summary>The line the notification area shows under the pointer: what
    /// is moving and how far along, or how visible this PC is.</summary>
    public string TrayText
    {
        get
        {
            var lines = new List<string>();
            foreach (var item in Incoming)
                lines.Add(item.IsReceiving && item.Status.Length > 0 ? $"{item.Headline}: {item.Status}" : item.Headline);
            foreach (var peer in Peers.Where(peer => peer.IsBusy || peer.IsSent))
                lines.Add(peer.State switch
                {
                    PeerState.Asking => L.T($"Waiting for {peer.Name} to accept", $"{peer.Name} kabul etsin diye bekleniyor"),
                    PeerState.Sent => L.T($"{peer.Status} to {peer.Name}", $"{peer.Name}: {peer.Status}"),
                    _ => L.T($"Sending to {peer.Name}: {peer.Status}", $"{peer.Name} cihazına gönderiliyor: {peer.Status}"),
                });
            if (lines.Count == 0)
                lines.Add(_radio.Phase switch
                {
                    RadioPhase.GivingBack => L.T("Giving Wi-Fi back", "Wi-Fi geri veriliyor"),
                    RadioPhase.WifiLeftOff => L.T("Wi-Fi is still off", "Wi-Fi hâlâ kapalı"),
                    _ when _radio.Armed => L.T("Ready: open AirDrop on your iPhone", "Hazır: iPhone'da AirDrop'u aç"),
                    _ => Presence,
                });
            var text = "axdrop\n" + string.Join("\n", lines);
            // Windows cuts what it shows there at 127 characters.
            return text.Length <= MostTrayText ? text : text[..(MostTrayText - 1)] + "…";
        }
    }

    /// <summary>Choosing files is the next thing to do: devices can be seen and
    /// nothing else is waiting for an answer.</summary>
    public bool ChooseIsNext => Across == Across.Nearby && !Incoming.Any(item => item.IsAsking);
    public bool TableInReach => !SettingsOpen;

    public bool HasHeld => Held.Count > 0;
    public bool HoldsNothing => Held.Count == 0;
    public bool HasReceived => Received.Count > 0;
    public string HeldNotice => _heldNotice;
    public bool HasHeldNotice => _heldNotice.Length > 0;
    public string HeldSummary =>
        $"{L.T(Words.Count(Held.Count, "file", "files"), Held.Count + " dosya")} · {Words.Size(Held.Sum(file => file.Bytes))}";
    public string HeldHint => Peers.Count > 0
        ? L.T("Press a device above to send them", "Göndermek için yukarıdaki cihaza basın")
        : L.T("They go to the device you press, once one shows up", "Bir cihaz görününce ona basınca giderler");

    /// <summary>Take these files in hand. Folders and second files of the same
    /// name stay out, because an AirDrop archive cannot carry them.</summary>
    public void Hold(IEnumerable<string> paths)
    {
        int folders = 0, clashes = 0;
        foreach (var path in paths)
        {
            if (Directory.Exists(path))
            {
                folders++;
                continue;
            }
            if (!File.Exists(path) || Held.Any(file => Same(file.Path, path))) continue;
            if (Held.Any(file => Same(file.Name, Path.GetFileName(path))))
            {
                clashes++;
                continue;
            }
            FileItem? item = null;
            item = new FileItem(path, _desk)
            {
                Turn = Turns[Held.Count % Turns.Length],
                Remove = new Command(() =>
                {
                    Held.Remove(item!);
                    HeldChanged("");
                }),
            };
            Held.Add(item);
        }
        HeldChanged(folders > 0 ? L.T("Folders cannot be sent. Drop the files inside instead.",
                                      "Klasör gönderilemez. İçindeki dosyaları bırakın.")
            : clashes > 0 ? L.T("Two files with the same name cannot go together. The second was left out.",
                                "Aynı adlı iki dosya birlikte gidemez. İkincisi alınmadı.")
            : "");
    }

    private static bool Same(string a, string b) => string.Equals(a, b, StringComparison.OrdinalIgnoreCase);

    private void HeldChanged(string notice)
    {
        _heldNotice = notice;
        Refresh();
    }

    public bool SettingsOpen
    {
        get => _settingsOpen;
        set
        {
            if (!Set(ref _settingsOpen, value)) return;
            if (value)
            {
                _nameDraft = Name;
                _nameError = _folderError = "";
            }
            ChangedAll();
        }
    }

    public string NameDraft { get => _nameDraft; set => Set(ref _nameDraft, value); }
    public string NameError => _nameError;
    public bool HasNameError => _nameError.Length > 0;
    public string FolderError => _folderError;
    public bool HasFolderError => _folderError.Length > 0;

    public bool AskFirst
    {
        get => _settings.Ask;
        set
        {
            if (_settings.Ask == value) return;
            _settings.Ask = value;
            _settings.Save();
            _engine.Tell(new() { ["do"] = "set", ["ask"] = value });
            ChangedAll();
        }
    }

    public bool TakeAll { get => !AskFirst; set => AskFirst = !value; }

    /// <summary>An installed copy offers to start with Windows and to keep the internet on.</summary>
    public bool IsInstalled => _radio.KeepsWifi;

    public bool StartWithWindows
    {
        get => _desk.StartsWithWindows;
        set
        {
            _desk.StartsWithWindows = value;
            Changed();
        }
    }

    public bool OpenArrivals
    {
        get => _settings.OpenArrivals;
        set
        {
            _settings.OpenArrivals = value;
            _settings.Save();
            Changed();
        }
    }

    public bool ShowRequests
    {
        get => _settings.ShowRequests;
        set
        {
            _settings.ShowRequests = value;
            _settings.Save();
            Changed();
        }
    }

    public bool KeepInTray
    {
        get => _settings.KeepInTray;
        set
        {
            _settings.KeepInTray = value;
            _settings.Save();
            Changed();
        }
    }

    public void CommitName()
    {
        var wanted = NameDraft.Trim();
        if (wanted == Name) return;
        _engine.Tell(new() { ["do"] = "set", ["name"] = wanted });
    }

    private void PickFolder()
    {
        if (_desk.PickFolder(Folder) is { } folder)
            _engine.Tell(new() { ["do"] = "set", ["folder"] = folder });
    }

    private void SettingsSaid(JsonElement said)
    {
        var refused = said.TryGetProperty("refused", out var value) ? value : default;
        bool Refused(string name) =>
            refused.ValueKind == JsonValueKind.Object && refused.TryGetProperty(name, out _);
        _nameError = Refused("name")
            ? L.T("Use 1 to 63 characters, and none of \\ / : * ? \" < > |",
                  "1-63 karakter kullanın; \\ / : * ? \" < > | olmasın")
            : "";
        _folderError = Refused("folder")
            ? L.T("That folder could not be used. The old one stays.", "Bu klasör kullanılamadı. Eskisi kalıyor.")
            : "";
        _settings.Name = Text(said, "name");
        _settings.Folder = Text(said, "folder");
        _settings.Ask = Flag(said, "ask");
        _settings.Save();
        if (!Refused("name")) _nameDraft = Name;
    }
}
