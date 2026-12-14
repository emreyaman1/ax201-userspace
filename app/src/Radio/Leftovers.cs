using System.IO;
using System.Security;
using System.Text.RegularExpressions;
using System.Xml.Linq;
using Microsoft.Win32;

namespace Axdrop.Radio;

/// <summary>What moving the card leaves in Windows, and clears away again. Every time the card comes
/// back Windows makes a new Wi-Fi adapter with two hidden "Wi-Fi Direct" devices beside it, and
/// keeps the old ones' devices, settings and saved networks for good: over years of borrowing that
/// is thousands of them.</summary>
public static partial class Leftovers
{
    private const string Net = @"\{4D36E972-E325-11CE-BFC1-08002BE10318}";
    private const string Class = @"SYSTEM\CurrentControlSet\Control\Class" + Net;
    private const string NetBt = @"SYSTEM\CurrentControlSet\Services\NetBT\Parameters\Interfaces";
    private static readonly string[] PerAdapter =
    [
        SavedNetworks.Records,
        @"SYSTEM\CurrentControlSet\Control\Network" + Net,
        @"SYSTEM\CurrentControlSet\Services\Tcpip\Parameters\Interfaces",
        @"SYSTEM\CurrentControlSet\Services\Tcpip6\Parameters\Interfaces",
    ];
    /// <summary>The instance ids of the Wi-Fi Direct devices begin with this.</summary>
    public const string VirtualPrefix = @"{5D624F94-8850-40C3-A3FA-A4FD2080BAF3}\VWIFIMP_WFD\";

    public sealed record Cleared(int Devices, int Adapters, int Failed);

    /// <summary>The Wi-Fi Direct devices in `pnputil /enum-devices /class Net /disconnected /format xml`.</summary>
    public static IReadOnlyList<string> GhostsFrom(string devicesXml) =>
        [.. XDocument.Parse(devicesXml).Descendants("Device")
            .Select(device => (string?)device.Attribute("InstanceId") ?? "")
            .Where(id => id.StartsWith(VirtualPrefix, StringComparison.OrdinalIgnoreCase))];

    /// <summary>Removes the `ghosts` (devices that are not there) and forgets the adapters no device
    /// has any more. An adapter holding a saved network that `current` does not list is kept.
    /// `root` is HKLM, `profiles` the folder of the saved networks' files.</summary>
    public static Cleared Clean(RegistryKey root, string profiles, string? current, IReadOnlyList<string> ghosts,
                                Action<string> remove)
    {
        int devices = 0, adapters = 0, failed = 0;
        var gone = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var ghost in ghosts)
        {
            try
            {
                var adapter = AdapterOf(root, ghost);
                remove(ghost);
                devices++;
                if (adapter is not null) gone.Add(adapter);
            }
            catch (Exception error) when (Refused(error))
            {
                failed++;
            }
        }
        using var records = root.OpenSubKey(SavedNetworks.Records);
        if (current is null || records is null) return new(devices, adapters, failed);
        var kept = SavedNetworks.ListedNames(records, profiles, current);
        // Until the current adapter has its networks, the old ones may be the only copy.
        if (kept.Count == 0) return new(devices, adapters, failed);
        gone.UnionWith(records.GetSubKeyNames());
        if (Directory.Exists(profiles))
            gone.UnionWith(Directory.GetDirectories(profiles).Select(folder => Path.GetFileName(folder)));
        gone.ExceptWith(Owned(root));
        gone.Remove(current);
        foreach (var adapter in gone.Where(name => Braced().IsMatch(name)))
        {
            try
            {
                if (!SavedNetworks.FileNames(profiles, adapter).All(kept.Contains)) continue;
                Forget(root, profiles, adapter);
                adapters++;
            }
            catch (Exception error) when (Refused(error))
            {
                failed++;
            }
        }
        return new(devices, adapters, failed);
    }

    private static bool Refused(Exception error) =>
        error is IOException or UnauthorizedAccessException or SecurityException or System.Xml.XmlException
            or InvalidOperationException or CardException;

    /// <summary>The adapters some device, present or not, still has.</summary>
    private static List<string> Owned(RegistryKey root)
    {
        var owned = new List<string>();
        using var devices = root.OpenSubKey(Class);
        foreach (var name in devices?.GetSubKeyNames() ?? [])
        {
            if (!Numbered().IsMatch(name)) continue;    // "Properties" is Windows' alone
            using var device = devices!.OpenSubKey(name);
            if (device?.GetValue("NetCfgInstanceId") is string adapter) owned.Add(adapter);
        }
        return owned;
    }

    private static string? AdapterOf(RegistryKey root, string instance)
    {
        using var device = root.OpenSubKey($@"SYSTEM\CurrentControlSet\Enum\{instance}");
        if (device?.GetValue("Driver") is not string driver) return null;
        using var software = root.OpenSubKey($@"SYSTEM\CurrentControlSet\Control\Class\{driver}");
        return software?.GetValue("NetCfgInstanceId") as string;
    }

    private static void Forget(RegistryKey root, string profiles, string adapter)
    {
        foreach (var path in PerAdapter)
        {
            using var parent = root.OpenSubKey(path, writable: true);
            parent?.DeleteSubKeyTree(adapter, throwOnMissingSubKey: false);
        }
        using (var netbt = root.OpenSubKey(NetBt, writable: true))
            netbt?.DeleteSubKeyTree("Tcpip_" + adapter, throwOnMissingSubKey: false);
        var folder = Path.Combine(profiles, adapter);
        if (Directory.Exists(folder)) Directory.Delete(folder, recursive: true);
    }

    [GeneratedRegex(@"^\{[0-9A-Fa-f]{8}(-[0-9A-Fa-f]{4}){3}-[0-9A-Fa-f]{12}\}$")]
    private static partial Regex Braced();

    [GeneratedRegex(@"^\d{4}$")]
    private static partial Regex Numbered();
}
