using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Net.NetworkInformation;
using System.Xml.Linq;
using Microsoft.Win32;

namespace Axdrop.Radio;

/// <summary>Who has the Intel AX201: Windows' Wi-Fi (its vendor's driver), or this app's driver.</summary>
public enum CardHolder { Wifi, Axdrop, Missing }

/// <summary>The cause, in the app's words, of a card that could not be moved.</summary>
public sealed class CardException(string message) : Exception(message);

/// <summary>The one Wi-Fi card, which this app's radio and Windows' Wi-Fi take turns with.</summary>
public interface ICard
{
    CardHolder Holder();
    /// <summary>Puts axdrop's driver package from `inf` on the card. Throws CardException.</summary>
    void Take(string inf);
    /// <summary>Gives the card back to its own driver and waits until it has started. Throws CardException.</summary>
    void GiveBack();
}

public static class WifiCard
{
    public const string HardwareId = @"PCI\VEN_8086&DEV_43F0";
    /// <summary>The installed copy's certificate. The development package is signed by another and is never touched.</summary>
    public const string Signer = "axprobe driver (signed on this PC)";
    public const string InfName = "axprobe.inf";

    /// <summary>The entry point the startup task, the installers and the app's "Give Wi-Fi back" run.</summary>
    public const string GiveBackFlag = "--give-wifi-back";

    public const string Busy = "Another axdrop is still moving the Wi-Fi card. Try again in a moment.";
    /// <summary>Long enough for another copy to stop its radio and give the card back.</summary>
    public static readonly TimeSpan WaitForOthers = TimeSpan.FromSeconds(60);

    /// <summary>Held by whichever copy of axdrop is moving the card, across sessions and
    /// accounts: the app's radio copy, the startup task, an installer.</summary>
    public static IDisposable Lock(TimeSpan wait)
    {
        var mutex = new Mutex(false, @"Global\axdrop-wifi-card");
        try
        {
            if (!mutex.WaitOne(wait))
            {
                mutex.Dispose();
                throw new CardException(Busy);
            }
        }
        catch (AbandonedMutexException)
        {
            // A copy that held it was killed: the card is this one's to look at now.
        }
        return new Held(mutex);
    }

    private sealed class Held(Mutex mutex) : IDisposable
    {
        public void Dispose()
        {
            mutex.ReleaseMutex();
            mutex.Dispose();
        }
    }

    /// <summary>Gives the card back if axdrop's driver has it, and says what was done in wifi.log.
    /// Returns 0 when Wi-Fi has the card (or there is none), 1 when it could not be given back.</summary>
    public static int GiveBackNow(ICard card, string logs, TimeSpan? wait = null)
    {
        Directory.CreateDirectory(logs);
        void Say(string line) =>
            File.AppendAllLines(Path.Combine(logs, "wifi.log"), [$"{DateTime.Now:yyyy-MM-dd HH:mm:ss} {line}"]);
        try
        {
            using var held = Lock(wait ?? WaitForOthers);
            var holder = card.Holder();
            if (holder != CardHolder.Axdrop)
            {
                Say($"nothing to give back ({(holder == CardHolder.Wifi ? "Wi-Fi has the card" : "no card")})");
                return 0;
            }
            card.GiveBack();
            Say("gave Wi-Fi back");
            return 0;
        }
        catch (Exception error)
        {
            // Whatever Windows threw, the line says it: the installers and the app show it.
            Say($"could not give Wi-Fi back: {error.Message}");
            return 1;
        }
    }

    public static string PackageInf(string root) => Path.Combine(root, "driver", InfName);

    /// <summary>Published names (oemNN.inf) of the installed copy's packages, from `pnputil /enum-drivers /format xml`.</summary>
    public static IReadOnlyList<string> OwnPackages(string driversXml) =>
        [.. XDocument.Parse(driversXml).Descendants("Driver")
            .Where(driver => (string?)driver.Element("OriginalName") == InfName
                             && (string?)driver.Element("SignerName") == Signer)
            .Select(driver => (string?)driver.Attribute("DriverName") ?? "")
            .Where(name => name.Length > 0)];

    /// <summary>Who holds the card, from `pnputil /enum-devices /deviceid ... /format xml` and the driver store.</summary>
    public static CardHolder HolderFrom(string devicesXml, string driversXml)
    {
        var card = XDocument.Parse(devicesXml).Descendants("Device").FirstOrDefault();
        if (card is null) return CardHolder.Missing;
        var driver = (string?)card.Element("DriverName") ?? "";
        return OwnPackages(driversXml).Contains(driver, StringComparer.OrdinalIgnoreCase)
            ? CardHolder.Axdrop
            : CardHolder.Wifi;
    }

    /// <summary>The card has its own driver and Windows has started it.</summary>
    public static bool StartedWithWifi(string devicesXml, string driversXml) =>
        HolderFrom(devicesXml, driversXml) == CardHolder.Wifi
        && (string?)XDocument.Parse(devicesXml).Descendants("Device").First().Element("Status") == "Started";

    /// <summary>Whose saved networks a new Wi-Fi adapter gets: those of the adapter Wi-Fi had before
    /// the radio took the card, or, if it had none or none was noted, the newest set left by an
    /// adapter that is gone. Null when no adapter that is gone left any.</summary>
    public static string? ProfilesSource(string? before, IReadOnlyList<ProfileFolder> folders, IReadOnlyCollection<string> live)
    {
        var gone = folders.Where(folder => folder.Count > 0 && !live.Contains(folder.Adapter, StringComparer.OrdinalIgnoreCase))
                          .ToList();
        return gone.FirstOrDefault(folder => string.Equals(folder.Adapter, before, StringComparison.OrdinalIgnoreCase))?.Adapter
               ?? gone.OrderByDescending(folder => folder.Written).FirstOrDefault()?.Adapter;
    }
}

/// <summary>The folder where Windows keeps one adapter's saved Wi-Fi networks.</summary>
public sealed record ProfileFolder(string Adapter, DateTime Written, int Count);

/// <summary>The card as Windows has it, moved with pnputil and newdev.dll.</summary>
public sealed class WindowsCard : ICard
{
    private const int RestartNeeded = 3010;
    private static readonly TimeSpan BackWithin = TimeSpan.FromSeconds(20);

    public CardHolder Holder() => WifiCard.HolderFrom(Devices(), Drivers());

    public void Take(string inf)
    {
        var clock = Stopwatch.StartNew();
        // Each asked for once: they are what takes the time here.
        var devices = Devices();
        var drivers = Drivers();
        var holder = WifiCard.HolderFrom(devices, drivers);
        if (holder == CardHolder.Missing) throw new CardException("The Wi-Fi card was not found.");
        // Wi-Fi's adapter goes with the card, and its saved networks are filed under it: noted to bring them back.
        if (holder == CardHolder.Wifi)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(NotedAdapter)!);
            if (AdapterFrom(devices) is { } adapter) File.WriteAllText(NotedAdapter, adapter);
            // Its own driver, to go straight back to, and the network to join again.
            if (DriverOnCard(devices) is { Length: > 0 } own) File.WriteAllText(NotedDriver, own);
            // And the access point: a new adapter picks one afresh, and may pick a far one.
            if (Wlan.Current() is { } joinedTo)
                File.WriteAllLines(NotedNetwork, [joinedTo.Profile, Convert.ToHexString(joinedTo.AccessPoint)]);
            else File.Delete(NotedNetwork);
        }
        if (WifiCard.OwnPackages(drivers).Count == 0)
        {
            var (added, _) = PnpUtil("/add-driver", inf);
            if (added != 0)
                throw new CardException($"Windows would not take axdrop's driver (pnputil {added}). Its signature may not be trusted on this PC: install axdrop again.");
        }
        const uint force = 1;
        if (!UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, WifiCard.HardwareId, inf, force, out var reboot))
            throw new CardException($"Windows would not give the Wi-Fi card to axdrop's driver (error 0x{Marshal.GetLastWin32Error():X8}).");
        if (reboot) throw new CardException("Windows wants a restart before the card works with axdrop's driver.");
        // The Wi-Fi service has nothing to do until the card is back, and takes a while to stop:
        // stopped now, beside the transfer, it costs nothing then.
        _stopping = Task.Run(() => Run("net.exe", "stop", "wlansvc", "/y"));
        Say($"took the card in {clock.ElapsedMilliseconds} ms");
    }

    private Task? _stopping;

    public void GiveBack()
    {
        var clock = Stopwatch.StartNew();
        // The Wi-Fi service is down while the card moves: it reads its records when it starts,
        // and then finds the new adapter with its networks already there.
        _stopping?.Wait();
        _stopping = null;
        var before = File.Exists(NotedAdapter) ? File.ReadAllText(NotedAdapter).Trim() : null;
        var instance = InstanceFrom(Devices());
        long switched = 0, resumed = 0;
        string? adapter = null;
        var switching = Task.Run(SwitchBack);
        try
        {
            // Windows makes the new adapter before the driver has finished starting: its networks
            // are filed and the service started then, beside the rest of the driver's start.
            string? early = null;
            while (instance is not null && early is null && !switching.IsCompleted)
            {
                if (AdapterOf(instance) is { } made && !string.Equals(made, before, StringComparison.OrdinalIgnoreCase))
                    early = made;
                else Thread.Sleep(20);
            }
            if (early is not null)
            {
                Resume(early);
                resumed = clock.ElapsedMilliseconds;
            }
            var back = switching.GetAwaiter().GetResult();
            if (!back) RemovePackages();
            switched = clock.ElapsedMilliseconds;
            adapter = back ? early : null;
            if (adapter is null)
            {
                adapter = NewAdapter();
                if (adapter is null) Say("saved networks not brought back: the new Wi-Fi adapter did not appear");
                else Resume(adapter);
                resumed = clock.ElapsedMilliseconds;
            }
        }
        finally
        {
            StartService();     // whatever happened above
        }
        var joined = adapter is not null && Rejoin(adapter);
        if (!joined) Run("net.exe", "start", "wlansvc");    // and waited for, should that not have taken
        Say($"gave back: card {switched}, service asked {resumed}, "
            + $"{(joined ? "joined" : "not joined")} {clock.ElapsedMilliseconds} ms");
    }

    /// <summary>Files the saved networks under `adapter` with the Wi-Fi service stopped, and starts it.</summary>
    private static void Resume(string adapter)
    {
        Run("net.exe", "stop", "wlansvc", "/y");    // at once when it is stopped already
        // Wi-Fi is back whatever happens to the saved networks: a failure there is only written down.
        try
        {
            Say(CarryProfiles(adapter));
        }
        catch (Exception error)
        {
            Say($"saved networks not brought back: {error.Message}");
        }
        StartService();
    }

    /// <summary>Asks for the Wi-Fi service without waiting for it, as net.exe would for seconds:
    /// joining the network waits only for as long as it takes.</summary>
    private static void StartService()
    {
        const int alreadyRunning = 1056;
        var code = Run("sc.exe", "start", "wlansvc");
        if (code != 0 && code != alreadyRunning) Say($"the Wi-Fi service did not start again (sc {code})");
    }

    /// <summary>Joins the network in use before the card was taken, without waiting for Windows to.</summary>
    private static bool Rejoin(string adapter)
    {
        try
        {
            if (!File.Exists(NotedNetwork) || !Guid.TryParse(adapter, out var id)) return false;
            var noted = File.ReadAllLines(NotedNetwork);
            if (noted.Length == 0) return false;
            var point = noted.Length > 1 ? Convert.FromHexString(noted[1]) : null;
            var clock = Stopwatch.StartNew();
            var scanned = TimeSpan.FromSeconds(-10);
            // Asked for once it has been heard: before that Windows refuses at once, and the new
            // adapter has heard nothing yet. Past four seconds it is not about: whichever is.
            while (!Wlan.Hears(id, point) && clock.Elapsed < TimeSpan.FromSeconds(4))
            {
                if (clock.Elapsed - scanned > TimeSpan.FromSeconds(1.5))
                {
                    Wlan.Scan(id);
                    scanned = clock.Elapsed;
                }
                Thread.Sleep(50);
            }
            if (!Wlan.Hears(id, point)) point = null;
            while (clock.Elapsed < TimeSpan.FromSeconds(12))
            {
                // Windows may have joined it by itself meanwhile: another request would drop that.
                var on = Wlan.Current();
                if (on?.Adapter == id && on.Profile == noted[0] && (point is null || on.AccessPoint.AsSpan().SequenceEqual(point))
                    || Wlan.Join(id, noted[0], point))
                {
                    File.Delete(NotedNetwork);
                    return true;
                }
                point = null;
                Thread.Sleep(200);
            }
            return false;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or FormatException)
        {
            return false;
        }
    }

    private static string? NewAdapter()
    {
        var clock = Stopwatch.StartNew();
        string? adapter;
        while ((adapter = AdapterFrom(Devices())) is null && clock.Elapsed < BackWithin) Thread.Sleep(100);
        return adapter;
    }

    /// <summary>Straight to the driver the card had: much quicker than removing ours, which stays
    /// ready for the next time. False when that was not possible.</summary>
    private static bool SwitchBack()
    {
        if (!File.Exists(NotedDriver)) return false;
        var inf = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Windows), "INF",
                               Path.GetFileName(File.ReadAllText(NotedDriver).Trim()));
        // Asked for beside the switch: they do not change with it, and take a moment.
        var drivers = Task.Run(Drivers);
        const uint force = 1;
        if (!File.Exists(inf)
            || !UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, WifiCard.HardwareId, inf, force, out var reboot)
            || reboot)
            return false;
        return Started(drivers.Result);
    }

    /// <summary>Removes our package and lets Windows pick the card's driver again.</summary>
    private static void RemovePackages()
    {
        foreach (var package in WifiCard.OwnPackages(Drivers()))
        {
            var (code, _) = PnpUtil("/delete-driver", package, "/uninstall", "/force");
            if (code == RestartNeeded) throw new CardException("Windows wants a restart to finish giving Wi-Fi back.");
            if (code != 0) throw new CardException($"Windows would not remove axdrop's driver (pnputil {code}).");
        }
        PnpUtil("/scan-devices");
        if (!Started()) throw new CardException("The Wi-Fi card did not come back within 20 seconds.");
    }

    private static bool Started(string? known = null)
    {
        var clock = Stopwatch.StartNew();
        var drivers = known ?? Drivers();
        while (!WifiCard.StartedWithWifi(Devices(), drivers))
        {
            if (clock.Elapsed > BackWithin) return false;
            Thread.Sleep(100);
        }
        return true;
    }

    private static string? DriverOnCard(string devicesXml) =>
        (string?)XDocument.Parse(devicesXml).Descendants("Device").FirstOrDefault()?.Element("DriverName");

    private static string Noted(string file) => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData), "axdrop", file);
    private static string NotedDriver => Noted("wifi-driver.txt");
    private static string NotedAdapter => Noted("wifi-adapter.txt");
    private static string NotedNetwork => Noted("wifi-network.txt");
    private static string ProfileFolders => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData), "Microsoft", "Wlansvc", "Profiles", "Interfaces");

    private static void Say(string line)
    {
        try
        {
            Directory.CreateDirectory(RadioSupervisor.LogFolder);
            File.AppendAllLines(Path.Combine(RadioSupervisor.LogFolder, "wifi.log"),
                                [$"{DateTime.Now:yyyy-MM-dd HH:mm:ss} {line}"]);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
        }
    }

    /// <summary>Windows' Wi-Fi service is stopped for a moment while the card moves back: whatever
    /// ended that move half way, this starts it. Does nothing while it runs.</summary>
    public static void StartWifiService() => Run("net.exe", "start", "wlansvc");

    /// <summary>Clears away what earlier moves of the card left in Windows (see Leftovers). Slow
    /// enough to be done with the internet already back.</summary>
    public static void Tidy()
    {
        try
        {
            var ghosts = Leftovers.GhostsFrom(PnpUtil("/enum-devices", "/class", "Net", "/disconnected", "/format", "xml").Output);
            var devices = Devices();
            var current = WifiCard.HolderFrom(devices, Drivers()) == CardHolder.Wifi ? AdapterFrom(devices) : null;
            var cleared = Leftovers.Clean(Registry.LocalMachine, ProfileFolders, current, ghosts, instance =>
            {
                var (code, _) = PnpUtil("/remove-device", instance);
                if (code != 0) throw new CardException($"pnputil {code}");
            });
            if (cleared is not { Devices: 0, Adapters: 0, Failed: 0 })
                Say($"tidied: {cleared.Devices} hidden devices, {cleared.Adapters} old adapters, {cleared.Failed} refused");
        }
        catch (Exception error)
        {
            Say($"could not tidy: {error.Message}");
        }
    }

    /// <summary>The adapter Windows made for the card (its NetCfgInstanceId), while Wi-Fi's driver has it.</summary>
    private static string? AdapterFrom(string devicesXml) =>
        InstanceFrom(devicesXml) is { } instance ? AdapterOf(instance) : null;

    private static string? InstanceFrom(string devicesXml) =>
        (string?)XDocument.Parse(devicesXml).Descendants("Device").FirstOrDefault()?.Attribute("InstanceId");

    private static string? AdapterOf(string instance)
    {
        using var device = Registry.LocalMachine.OpenSubKey($@"SYSTEM\CurrentControlSet\Enum\{instance}");
        if (device?.GetValue("Driver") is not string driver) return null;
        using var software = Registry.LocalMachine.OpenSubKey($@"SYSTEM\CurrentControlSet\Control\Class\{driver}");
        return software?.GetValue("NetCfgInstanceId") as string;
    }

    /// <summary>Gives the new adapter the saved networks of the one Wi-Fi had before (see WifiCard.ProfilesSource).</summary>
    private static string CarryProfiles(string adapter)
    {
        var noted = File.Exists(NotedAdapter) ? File.ReadAllText(NotedAdapter).Trim() : null;
        File.Delete(NotedAdapter);
        if (!Directory.Exists(ProfileFolders)) return "no saved networks to bring back";
        var folders = Directory.GetDirectories(ProfileFolders)
            .Select(folder => new ProfileFolder(Path.GetFileName(folder), Directory.GetLastWriteTimeUtc(folder),
                                                Directory.GetFiles(folder, "*.xml").Length))
            .ToList();
        var live = NetworkInterface.GetAllNetworkInterfaces().Select(one => one.Id).Append(adapter).ToList();
        if (WifiCard.ProfilesSource(noted, folders, live) is not { } source) return "no saved networks to bring back";
        using var records = Registry.LocalMachine.OpenSubKey(SavedNetworks.Records, writable: true);
        if (records is null) return "saved networks not brought back: Windows keeps no records of them";
        // Without a note of where it came from, an adapter with networks of its own is left as it is.
        if (noted is null && SavedNetworks.HasOwn(records, adapter)) return "the Wi-Fi adapter kept its saved networks";
        var added = SavedNetworks.Copy(records, ProfileFolders, source, adapter);
        return $"brought back {added} saved networks from adapter {source}";
    }

    private static int Run(string program, params string[] arguments)
    {
        var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, program))
        {
            UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true,
        };
        foreach (var argument in arguments) start.ArgumentList.Add(argument);
        using var process = Process.Start(start)!;
        process.StandardOutput.ReadToEnd();
        process.StandardError.ReadToEnd();
        process.WaitForExit();
        return process.ExitCode;
    }

    private static string Devices() => PnpUtil("/enum-devices", "/deviceid", WifiCard.HardwareId, "/format", "xml").Output;
    private static string Drivers() => PnpUtil("/enum-drivers", "/format", "xml").Output;

    private static (int Code, string Output) PnpUtil(params string[] arguments)
    {
        var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "pnputil.exe"))
        {
            UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true,
        };
        foreach (var argument in arguments) start.ArgumentList.Add(argument);
        using var process = Process.Start(start)!;
        var output = process.StandardOutput.ReadToEndAsync();
        process.StandardError.ReadToEnd();
        process.WaitForExit();
        return (process.ExitCode, output.Result);
    }

    [DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool UpdateDriverForPlugAndPlayDevicesW(
        IntPtr window, string hardwareId, string infPath, uint flags, out bool rebootNeeded);
}
