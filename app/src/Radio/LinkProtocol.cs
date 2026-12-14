using System.IO;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Axdrop.Radio;

/// <summary>What the person wants, written by the window and read by the service:
/// %LOCALAPPDATA%\axdrop\link.json. `Retry` changes when they press "try again", `Send` when
/// they want to send a file. `Busy` while a transfer is asked about or under way, `Done` counts
/// the finished ones, and `Alive` is renewed while the window's process lives.</summary>
public sealed record LinkWanted(bool On, int Retry = 0, bool Busy = false, int Done = 0, int Send = 0,
                                DateTime Alive = default)
{
    public static string Folder => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "axdrop");

    public static string DefaultPath => Path.Combine(Folder, "link.json");

    /// <summary>Off while there is no file, or none that reads: the card is taken only when asked.</summary>
    public static LinkWanted Read(string path) => TryRead(path) ?? new LinkWanted(false);

    /// <summary>Null when there is a file that cannot be read just now.</summary>
    public static LinkWanted? TryRead(string path)
    {
        try
        {
            return JsonSerializer.Deserialize<LinkWanted>(File.ReadAllText(path), JsonSerializerOptions.Web) ?? new LinkWanted(false);
        }
        catch (Exception error) when (error is FileNotFoundException or DirectoryNotFoundException)
        {
            return new LinkWanted(false);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException)
        {
            return null;
        }
    }

    public void Write(string path)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var temporary = path + ".new";
        File.WriteAllText(temporary, JsonSerializer.Serialize(this, JsonSerializerOptions.Web));
        File.Move(temporary, path, overwrite: true);
    }
}

/// <summary>Where the service is. The words are what the window reads, so they stay as they are.</summary>
public static class LinkStates
{
    public const string Off = "off";                    // not wanted
    public const string Armed = "armed";                // Windows has the card; waiting for a phone
    public const string Ready = "ready";                // the card is borrowed: the phone sees this PC
    public const string Starting = "starting";          // the radio program is getting ready
    public const string Checking = "checking";          // asking what Windows is connected to
    public const string Taking = "taking";              // the card is moving to us
    public const string Connecting = "connecting";      // joining the network
    public const string Online = "online";
    public const string Reconnecting = "reconnecting";  // the link dropped; the radio program is on it
    public const string Releasing = "releasing";        // the card is going back to Windows
    public const string Waiting = "waiting";            // gave up for now; `Reason` says why
    public const string WifiLeftOff = "wifi-left-off";  // the card could not be given back
}

/// <summary>What the service says: ProgramData\axdrop\logs\link.status. `Beat` is renewed
/// while the service lives.</summary>
public sealed record LinkStatus(string State, string Reason = "", int Channel = 0, bool Shared = false,
                                bool Secured = false, bool? Bluetooth = null, DateTime? RetryAt = null)
{
    public DateTime Beat { get; init; }

    public static string FileName => "link.status";

    [JsonIgnore]
    public static JsonSerializerOptions Options => JsonSerializerOptions.Web;

    public static LinkStatus? Read(string path)
    {
        try
        {
            using var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            return JsonSerializer.Deserialize<LinkStatus>(file, Options);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException)
        {
            return null;
        }
    }

    public void Write(string path)
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            var temporary = path + ".new";
            File.WriteAllText(temporary, JsonSerializer.Serialize(this, Options));
            File.Move(temporary, path, overwrite: true);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            // A reader had it for a moment: the next beat writes it.
        }
    }
}
