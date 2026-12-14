using System.IO;
using System.Xml.Linq;
using Microsoft.Win32;

namespace Axdrop.Radio;

/// <summary>The Wi-Fi networks Windows has saved for one adapter, carried to another. Windows lists
/// a network only when it has both: the file in the adapter's folder, and the adapter's registry
/// records that name it. Both keep their names, so a saved school sign-in still matches.
/// `records` is HKLM\SOFTWARE\Microsoft\WlanSvc\Interfaces, `files` the folders beside it.</summary>
public static class SavedNetworks
{
    public const string Records = @"SOFTWARE\Microsoft\WlanSvc\Interfaces";
    private const string List = "ProfileList", Order = "ProfileIndex";

    /// <summary>Whether `to` lists more than a network joined by hand.</summary>
    public static bool HasOwn(RegistryKey records, string to) => Listed(records, to).Length > 1;

    /// <summary>The names of the networks `adapter` lists.</summary>
    public static HashSet<string> ListedNames(RegistryKey records, string files, string adapter) =>
        Listed(records, adapter).Select(id => Name(files, adapter, id)).OfType<string>().ToHashSet(StringComparer.Ordinal);

    /// <summary>The names of the networks in `adapter`'s folder, listed or not.</summary>
    public static IReadOnlyList<string> FileNames(string files, string adapter)
    {
        var folder = Path.Combine(files, adapter);
        return Directory.Exists(folder)
            ? [.. Directory.GetFiles(folder, "*.xml")
                .Select(file => Name(files, adapter, Path.GetFileNameWithoutExtension(file))).OfType<string>()]
            : [];
    }

    /// <summary>The networks of `from` that `to` does not list, neither by file nor by name.</summary>
    public static IReadOnlyList<string> Missing(RegistryKey records, string files, string from, string to)
    {
        var have = Listed(records, to);
        var names = ListedNames(records, files, to);
        return
        [
            .. Listed(records, from).Where(id =>
                !have.Contains(id, StringComparer.OrdinalIgnoreCase)
                && Name(files, from, id) is { } name && !names.Contains(name)
                && Has(records, $@"{from}\Profiles\{id}")),
        ];
    }

    /// <summary>Gives `to` what it is missing; how many. The Wi-Fi service must be stopped.</summary>
    public static int Copy(RegistryKey records, string files, string from, string to)
    {
        var missing = Missing(records, files, from, to);
        if (missing.Count == 0) return 0;
        var list = Listed(records, to).ToList();
        // The higher the number, the sooner Windows tries the network.
        var top = list.Count > 0 ? Number(records, $@"{to}\Profiles\{list[0]}")
                                 : Number(records, $@"{from}\Profiles\{missing[0]}");
        Directory.CreateDirectory(Path.Combine(files, to));
        foreach (var id in missing)
        {
            var target = Path.Combine(files, to, id + ".xml");
            if (!File.Exists(target)) File.Copy(Path.Combine(files, from, id + ".xml"), target);
            using var source = records.OpenSubKey($@"{from}\Profiles\{id}")!;
            using var copy = records.CreateSubKey($@"{to}\Profiles\{id}");
            CopyKey(source, copy);
            copy.SetValue(Order, top - list.Count, RegistryValueKind.DWord);
            list.Add(id);
        }
        using var adapter = records.CreateSubKey(to);
        adapter.SetValue(List, list.ToArray(), RegistryValueKind.MultiString);
        return missing.Count;
    }

    private static string[] Listed(RegistryKey records, string adapter)
    {
        using var key = records.OpenSubKey(adapter);
        return (key?.GetValue(List) as string[])?.Where(id => id.Length > 0).ToArray() ?? [];
    }

    private static bool Has(RegistryKey records, string path)
    {
        using var key = records.OpenSubKey(path);
        return key is not null;
    }

    private static int Number(RegistryKey records, string path)
    {
        using var key = records.OpenSubKey(path);
        return key?.GetValue(Order) is int number ? number : 0x0FFFFFFF;
    }

    private static string? Name(string files, string adapter, string id)
    {
        var file = Path.Combine(files, adapter, id + ".xml");
        if (!File.Exists(file)) return null;
        return XDocument.Load(file).Root?.Elements().FirstOrDefault(element => element.Name.LocalName == "name")?.Value;
    }

    private static void CopyKey(RegistryKey from, RegistryKey to)
    {
        foreach (var name in from.GetValueNames())
            to.SetValue(name, from.GetValue(name, null, RegistryValueOptions.DoNotExpandEnvironmentNames)!,
                        from.GetValueKind(name));
        foreach (var child in from.GetSubKeyNames())
        {
            using var source = from.OpenSubKey(child)!;
            using var target = to.CreateSubKey(child);
            CopyKey(source, target);
        }
    }
}
