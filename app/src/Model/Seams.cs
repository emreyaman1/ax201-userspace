using System.Text.Json;
using System.Windows.Media;

namespace Axdrop.Model;

/// <summary>The AirDrop engine as the model sees it. Both events arrive on the
/// thread the model lives on.</summary>
public interface IEngine
{
    event Action<JsonElement> Said;
    /// <summary>The engine is not running: "no_python", "no_engine", or "ended"
    /// with the last thing it wrote.</summary>
    event Action<string, string> Stopped;

    void Start(string name, string folder, bool ask);
    void Tell(Dictionary<string, object?> command);
    void Stop();
}

/// <summary>TakingCard and GivingBack are the Wi-Fi card moving between Windows' Wi-Fi and the
/// radio; WifiLeftOff is axdrop's driver holding it with no radio running.</summary>
public enum RadioPhase { Off, TakingCard, Starting, Running, Stopping, GivingBack, Refused, NotBuilt, Failed, WifiLeftOff }

/// <summary>The radio and AWDL daemons, which run elevated and apart from the app.</summary>
public interface IRadio
{
    RadioPhase Phase { get; }
    /// <summary>What the daemons last wrote: progress while starting, the cause after a failure.</summary>
    string LastLine { get; }
    string LogFolder { get; }
    /// <summary>The app runs from a clone of the repository, whose programs are
    /// built there, and not from an installed copy.</summary>
    bool FromSource { get; }
    /// <summary>The radio takes the Wi-Fi card from Windows and gives it back: an installed copy.</summary>
    bool SwapsCard { get; }
    /// <summary>The internet connection stays while the radio is on (the link service): what is
    /// wanted is a switch of its own, apart from how far the radio has got.</summary>
    bool KeepsWifi => false;
    /// <summary>With KeepsWifi: Windows has the card and the service waits for an iPhone to open AirDrop.</summary>
    bool Armed => false;
    /// <summary>With KeepsWifi: whether a transfer is asked about or under way, and whether one just ended.</summary>
    void Transfers(bool busy, bool finished)
    {
    }
    /// <summary>With Armed: the person wants to send, so the card is needed now.</summary>
    void Reach()
    {
    }
    /// <summary>With KeepsWifi: the person wants AirDrop on.</summary>
    bool Wanted => false;
    /// <summary>With KeepsWifi: what the connection is doing, for under the header.</summary>
    string NetworkLine => "";
    /// <summary>With KeepsWifi: something the person should know about, or nothing.</summary>
    string Warning => "";
    event Action Changed;

    void Start();
    void Stop();
    /// <summary>Gives the Wi-Fi card back to Windows, asking Windows for permission first.</summary>
    void GiveWifiBack();
    /// <summary>The AWDL adapter came up or went away.</summary>
    void Linked(bool up);
    /// <summary>The app is about to end: nothing is to go on without it.</summary>
    void Retire()
    {
    }
}

/// <summary>What the model asks of Windows.</summary>
public interface IDesk
{
    IReadOnlyList<string> PickFiles();
    string? PickFolder(string from);
    IReadOnlyList<string> ClipboardFiles();
    /// <summary>Puts text on the clipboard; false where Windows would not take it.</summary>
    bool Copy(string text);
    void Open(string path);
    void Reveal(string path);
    /// <summary>Windows starts the app, in the notification area, when this person signs in.</summary>
    bool StartsWithWindows { get; set; }
    Task<ImageSource?> Thumbnail(string path);
    /// <summary>Runs `action` once, after `delay`, on the model's thread.</summary>
    void Later(TimeSpan delay, Action action);
    /// <summary>Seconds on a clock that only goes forward.</summary>
    double Now { get; }
}

/// <summary>A device whose requests are accepted without asking. The name and
/// the model are what it says of itself: AirDrop gives a PC nothing sturdier.</summary>
public sealed class KnownDevice
{
    public string Name { get; set; } = "";
    public string Model { get; set; } = "";
}

public sealed class AppSettings
{
    public string? Name { get; set; }
    public string? Folder { get; set; }
    public bool Ask { get; set; } = true;
    /// <summary>The person wants AirDrop on (an installed copy turns it on by itself).</summary>
    public bool On { get; set; } = true;
    /// <summary>A received photo or video opens by itself.</summary>
    public bool OpenArrivals { get; set; }
    public List<KnownDevice> AlwaysAccept { get; set; } = [];
    /// <summary>A request shows on screen while the window is not in front.</summary>
    public bool ShowRequests { get; set; } = true;
    public bool KeepInTray { get; set; } = true;
    public bool TrayNoticeShown { get; set; }
    public double[]? Window { get; set; }

    /// <summary>Called after a change, to write it down.</summary>
    [System.Text.Json.Serialization.JsonIgnore]
    public Action Save { get; set; } = () => { };
}
