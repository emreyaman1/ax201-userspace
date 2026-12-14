using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Windows;
using System.Windows.Automation.Peers;
using System.Windows.Automation.Provider;
using System.Windows.Controls;
using System.Windows.Documents;
using Axdrop.Engine;
using Axdrop.Model;
using Axdrop.Radio;
using Axdrop.Shell;
using Axdrop.Theme;
using Axdrop.Views;

namespace Axdrop.Dev;

/// <summary>The checks that need neither a radio nor the engine: the colors'
/// contrast for any accent, the wording, what each state of the radio and the
/// engine puts on screen, and the supervisor that runs the two daemons.</summary>
public static class Checks
{
    public const string Flag = "--check";

    private static StreamWriter _log = null!;
    private static int _passed, _failed;

    public static int Run(string[] args)
    {
        if (args.Length < 1) return 2;
        var folder = Directory.CreateDirectory(args[0]).FullName;
        using var log = new StreamWriter(Path.Combine(folder, "check.log")) { AutoFlush = true };
        _log = log;
        // The expectations below are written in English, whatever Windows speaks.
        L.Turkish = false;
        try
        {
            Colors();
            Wording();
            var app = new Application { ShutdownMode = ShutdownMode.OnExplicitShutdown };
            Program.Dress(app).Apply(Palette.Light(Rgb.Hex("#0078D4")));
            Motion.Reduced = true;
            States(app);
            Card();
            Networks(Path.Combine(folder, "networks"));
            Tidying(Path.Combine(folder, "tidy"));
            RadioWatch(app);
            Carrying(folder);
            Supervisor(Path.Combine(folder, "supervised"));
            Service();
            Borrowing();
            ServiceWindow(app, Path.Combine(folder, "link"));
            Turkish(app);
        }
        catch (Exception error)
        {
            log.WriteLine($"STOPPED {error}");
            return 1;
        }
        log.WriteLine(_failed == 0 ? $"ALL {_passed} PASSED" : $"{_failed} FAILED, {_passed} passed");
        return _failed == 0 ? 0 : 1;
    }

    private static void Expect(bool ok, string what)
    {
        if (ok) _passed++;
        else _failed++;
        _log.WriteLine($"{(ok ? "PASS" : "FAIL")}  {what}");
    }

    /// <summary>The 48 accents Windows offers, and the extremes nobody offers.</summary>
    private static readonly string[] Accents =
    [
        "FFB900", "FF8C00", "F7630C", "CA5010", "DA3B01", "EF6950", "D13438", "FF4343", "E74856", "E81123",
        "EA005E", "C30052", "E3008C", "BF0077", "C239B3", "9A0089", "0078D4", "0063B1", "8E8CD8", "6B69D6",
        "8764B8", "744DA9", "B146C2", "881798", "0099BC", "2D7D9A", "00B7C3", "038387", "00B294", "018574",
        "00CC6A", "10893E", "7A7574", "5D5A58", "68768A", "515C6B", "567C73", "486860", "498205", "107C10",
        "767676", "4C4A48", "69797E", "4A5459", "647C64", "525E54", "847545", "7E735F",
        "FFFFFF", "000000", "FFFF00", "0000FF", "808080",
    ];

    private static void Colors()
    {
        double text = double.MaxValue, onFill = double.MaxValue, accentText = double.MaxValue,
               fill = double.MaxValue, tinted = double.MaxValue;
        foreach (var accent in Accents.Select(Rgb.Hex))
            foreach (var palette in (Palette[])[Palette.Light(accent), Palette.Night(accent)])
            {
                foreach (var surface in palette.Surfaces)
                {
                    foreach (var ink in (Rgb[])[palette.Ink, palette.InkSoft, palette.Ember])
                        text = Math.Min(text, Rgb.Contrast(ink, surface));
                    accentText = Math.Min(accentText, Rgb.Contrast(palette.AccentText, surface));
                    fill = Math.Min(fill, Rgb.Contrast(palette.Accent, surface));
                }
                onFill = Math.Min(onFill, Rgb.Contrast(palette.OnAccent, palette.Accent));
                tinted = Math.Min(tinted, Math.Min(Rgb.Contrast(palette.Ink, palette.AccentSoft),
                                                   Rgb.Contrast(palette.InkSoft, palette.AccentSoft)));
            }
        var cases = $"{Accents.Length} accents, light and dark";
        Expect(text >= Palette.TextContrast, $"ink, soft ink and ember on every surface: lowest {text:0.00} to 1");
        Expect(onFill >= Palette.TextContrast, $"text on an accent fill, {cases}: lowest {onFill:0.00} to 1");
        Expect(accentText >= Palette.TextContrast, $"accent as text or focus ring on every surface, {cases}: lowest {accentText:0.00} to 1");
        Expect(fill >= Palette.ShapeContrast, $"accent as a fill against every surface, {cases}: lowest {fill:0.00} to 1");
        Expect(tinted >= Palette.TextContrast, $"ink on the tint of a transfer in progress, {cases}: lowest {tinted:0.00} to 1");
    }

    private static void Wording()
    {
        Expect(Words.Size(512) == "512 bytes" && Words.Size(1) == "1 byte" && Words.Size(26_100_000) == "24.9 MB"
               && Words.Size(3 * 1024L * 1024 * 1024) == "3.00 GB" && Words.Size(20_000) == "20 KB",
               "sizes read as Windows writes them");
        Expect(Words.Things(["a.jpg"]) == "a photo" && Words.Things(["a.jpg", "b.HEIC"]) == "2 photos"
               && Words.Things(["a.mov"]) == "a video" && Words.Things(["a.jpg", "b.mov"]) == "2 photos and videos"
               && Words.Things(["a.pdf", "b.jpg"]) == "2 files" && Words.Things([], 1) == "a link"
               && Words.Things([], 3) == "3 links" && Words.Things([]) == "something",
               "what is being sent is named by its kind");
        Expect(Words.KindOfDevice("iPhone14,2") == DeviceKind.Phone && Words.KindOfDevice("iPad13,1") == DeviceKind.Tablet
               && Words.KindOfDevice("MacBookPro18,3") == DeviceKind.Computer && Words.KindOfDevice("Macmini9,1") == DeviceKind.Computer
               && Words.KindOfDevice(null) == DeviceKind.Other && Words.KindOfDevice("RealityDevice14,1") == DeviceKind.Other,
               "a device's kind comes from the model it reports");
        Expect(Words.Percent(0.999) == "99%" && Words.Percent(1) == "100%" && Words.Percent(-1) == "0%",
               "a percentage never shows 100 before the end");
    }

    /// <summary>What a received file carries when it is dragged out of the window.</summary>
    private static void Carrying(string folder)
    {
        var path = Path.Combine(folder, "carried photo.jpg");
        File.WriteAllBytes(path, [0xFF, 0xD8, 0xFF, 0xD9]);
        var data = Drag.ShellData(path);
        string[] carried = [];
        if (data != IntPtr.Zero)
        {
            try
            {
                var wrapped = new DataObject(
                    (System.Runtime.InteropServices.ComTypes.IDataObject)Marshal.GetObjectForIUnknown(data));
                carried = wrapped.GetData(DataFormats.FileDrop) as string[] ?? [];
            }
            finally
            {
                Marshal.Release(data);
            }
        }
        Expect(carried.SequenceEqual([path]), $"a received file dragged out carries its own path, as Explorer's drag does: {string.Join(", ", carried)}");
        File.Delete(path);
        Expect(!Drag.Out(new Border(), path), "a received file that is gone from the folder is not dragged");
    }

    private static MainView Show(Stage.World world)
    {
        var view = new MainView { DataContext = world.Model };
        var host = new AdornerDecorator { Child = view };
        host.Measure(new Size(460, 720));
        host.Arrange(new Rect(0, 0, 460, 720));
        host.UpdateLayout();
        return view;
    }

    private static bool Press(FrameworkElement view, string name)
    {
        view.UpdateLayout();
        var control = Stage.Controls(view).FirstOrDefault(one => one.Line.Contains($"\"{name}\"")).Control;
        if (control is null) return false;
        var peer = UIElementAutomationPeer.CreatePeerForElement(control);
        if (peer.GetPattern(PatternInterface.Invoke) is IInvokeProvider invoke) invoke.Invoke();
        else if (peer.GetPattern(PatternInterface.Toggle) is IToggleProvider toggle) toggle.Toggle();
        else return false;
        Stage.Pump(view.Dispatcher, 80);
        return true;
    }

    private static void States(Application app)
    {
        // The radio, from off to on and through each way it can fail.
        var world = Stage.NewWorld(app.Dispatcher);
        var view = Show(world);
        var model = world.Model;
        Expect(model.Across == Across.RadioOff && model.Presence == "Not visible" && !model.RadioOn,
               $"no link: \"{model.PanelTitle}\", header \"{model.Presence}\"");
        Expect(Press(view, "Turn on the radio") && world.Radio.Starts == 1 && model.Across == Across.RadioStarting && model.RadioOn,
               $"Turn on the radio -> the radio is started once: \"{model.PanelTitle}\"");
        world.Radio.Become(RadioPhase.Starting, "radio: card ready");
        Expect(model.PanelBody == "radio: card ready", "while it starts, the panel shows what the radio last wrote");
        world.Engine.Say(new { @event = "link", up = true });
        world.Engine.Say(new { @event = "receiving", on = true });
        Expect(model.Across == Across.Nearby && world.Radio.Phase == RadioPhase.Running && model.Presence == "Visible as STUDY-PC",
               $"link up -> the devices' side, header \"{model.Presence}\", \"{model.NobodyTitle}\"");
        world.Engine.Say(new { @event = "looking", on = true, beacon = false, why = "the radio is off" });
        world.Engine.Say(new { @event = "unwilling", count = 2 });
        world.Engine.Say(new { @event = "receiving", on = false, reason = "port_held" });
        Expect(model.Notices.Count == 3 && model.Presence == "Not visible yet",
               $"no Bluetooth, a held port and shy devices -> three notices: {string.Join(" | ", model.Notices)}");
        world.Engine.Say(new { @event = "unwilling", count = 1 });
        Expect(model.Notices.Contains("A device nearby only answers devices it knows. Set its AirDrop to Everyone for 10 Minutes."),
               "one device that refuses this PC or keeps its name -> the notice says what to change on it");
        world.Engine.Say(new { @event = "unwilling", count = 0 });
        Expect(model.Notices.Count == 2, "it stops refusing, or leaves -> the notice goes");
        world.Engine.Say(new { @event = "link", up = false });
        world.Radio.Become(RadioPhase.Failed, "radio: could not get 6 locked 2 MiB blocks below 4 GiB");
        Expect(model.Across == Across.RadioProblem && model.PanelTitle == "The radio stopped" && model.PanelHasLog,
               $"the radio ends by itself -> \"{model.PanelTitle}\": \"{model.PanelBody}\"");
        Expect(Press(view, "Open the logs") && world.Desk.Opened.Last().StartsWith("open "), "Open the logs -> the log folder is opened (recorded)");
        Expect(Press(view, "Try again") && world.Radio.Starts == 2, "Try again -> the radio is started again");
        world.Radio.Become(RadioPhase.Failed, "");
        Expect(model.PanelTitle == "The radio did not start" && model.PanelBody == "It left nothing in its log.",
               $"it fails before running, silent -> \"{model.PanelTitle}\": \"{model.PanelBody}\"");
        world.Radio.Become(RadioPhase.Refused);
        Expect(model.PanelTitle == "The radio stayed off" && !model.PanelHasLog && !model.RadioOn,
               $"Windows was told no -> \"{model.PanelTitle}\": \"{model.PanelBody}\"");
        world.Radio.Become(RadioPhase.NotBuilt);
        Expect(model.PanelBody.Contains("build-radio.ps1"), $"nothing built -> \"{model.PanelTitle}\": \"{model.PanelBody}\"");

        // The engine, each way it can be missing.
        foreach (var (why, detail, title) in new[]
                 {
                     ("no_python", "", "Python was not found"), ("no_engine", "", "axdrop's files are incomplete"),
                     ("no_certificate", "OpenSSL not found", "No certificate could be made"),
                     ("ended", "", "The AirDrop engine stopped"),
                 })
        {
            world.Engine.End(why, detail);
            Expect(model.Across == Across.EngineDown && model.PanelTitle == title && model.PanelBody.Length > 20 || detail.Length > 0 && model.PanelBody == detail,
                   $"engine {why} -> \"{model.PanelTitle}\": \"{model.PanelBody}\"");
        }
        var before = world.Engine.Told.Count;
        Expect(Press(view, "Start it again") && model.Across != Across.EngineDown && world.Engine.Told.Count > before,
               "Start it again -> the engine is started and told whether to look");

        // The switch does what the panel's button does, and takes it back.
        world = Stage.NewWorld(app.Dispatcher);
        view = Show(world);
        model = world.Model;
        Expect(Press(view, "Radio") && world.Radio.Starts == 1 && model.RadioOn, "the Radio switch, off -> the radio is started");
        Expect(Press(view, "Radio") && world.Radio.Phase == RadioPhase.Off && !model.RadioOn, "the Radio switch, on -> the radio the app started is stopped");

        // A transfer that the device walks away from, and one that is lost on the way in.
        world = Stage.NewWorld(app.Dispatcher);
        view = Show(world);
        model = world.Model;
        var copied = Stage.SampleFiles(Path.Combine(Path.GetTempPath(), "axdrop-check-files"));
        world.Desk.Picked = copied[..2];
        model.Paste.Execute(null);
        Expect(model.Held.Count == 2, "the command behind Ctrl+V takes the files on the clipboard in hand (the keys were not pressed)");
        model.ClearHeld.Execute(null);
        world.Engine.Say(new { @event = "link", up = true });
        world.Engine.Say(new { @event = "peer", id = "a", name = "Stand-in iPhone", model = "iPhone14,2" });
        var files = Stage.SampleFiles(Path.Combine(Path.GetTempPath(), "axdrop-check-files"));
        world.Desk.Picked = files[..2];
        Expect(Press(view, "Stand-in iPhone") && model.Held.Count == 2 && world.Engine.Told.Last().Contains("\"do\":\"send\""),
               "press a device with nothing in hand -> files are chosen and sent to it in one go");
        world.Engine.Say(new { @event = "peer_gone", id = "a" });
        Expect(model.Peers.Count == 1, "it stops announcing itself mid-transfer -> its plate stays until the transfer ends");
        world.Engine.Say(new { @event = "send", id = "s1", state = "failed", reason = "no_answer" });
        Expect(model.Peers.Count == 0, "the transfer fails -> the plate of the device that left goes too");
        world.Engine.Say(new { @event = "asked", id = "r1", sender = "", files = Array.Empty<object>(), links = 2, waits = true });
        Expect(model.Incoming[0].Headline == "A device nearby wants to send you 2 links", $"a nameless sender with links -> \"{model.Incoming[0].Headline}\"");
        world.Engine.Say(new { @event = "answered", id = "r1", how = "left" });
        Expect(model.Incoming.Count == 0, "the sender stops waiting -> its request goes by itself");
        world.Engine.Say(new { @event = "asked", id = "r2", sender = "Stand-in iPhone", files = new[] { new { name = "a.mov", size = 5, type = "" } }, links = 0, total = 5, waits = false });
        world.Engine.Say(new { @event = "lost", id = "r2", reason = "nothing arrived" });
        Expect(model.Incoming[0].IsLost && Press(view, "Dismiss") && model.Incoming.Count == 0,
               "a transfer lost on the way in says so, and Dismiss removes it");

        // A device that is announced again while a transfer to it runs.
        world.Engine.Say(new { @event = "peer", id = "b", name = "Stand-in iPad", model = "iPad13,1" });
        Press(view, "Stand-in iPad");
        world.Engine.Say(new { @event = "peer_gone", id = "b" });
        world.Engine.Say(new { @event = "peer", id = "b", name = "Stand-in iPad", model = "iPad13,1" });
        Expect(model.Peers.Count == 1 && model.Peers[0].IsBusy,
               "it is announced again mid-transfer -> the same plate, still sending");
        world.Engine.Say(new { @event = "send", id = "s2", state = "failed", reason = "no_answer" });
        Expect(model.Peers.Count == 1, "that transfer fails -> its plate stays, because the device is back");

        // A Live Photo is one photo, on the way in and on the shelf.
        world.Engine.Say(new { @event = "asked", id = "r3", sender = "Stand-in iPhone", files = new[] { new { name = "IMG_1.pvt", size = 0, type = "com.apple.private.live-photo-bundle" } }, links = 0, total = 0, waits = true });
        Expect(model.Incoming[0].Headline == "Stand-in iPhone wants to send you a photo" && model.Incoming[0].Detail == "IMG_1",
               $"a Live Photo is asked about -> \"{model.Incoming[0].Headline}\", \"{model.Incoming[0].Detail}\"");
        var shelf = Path.Combine(Path.GetTempPath(), "axdrop-check-files");
        world.Engine.Say(new
        {
            @event = "stored", id = "r3", folder = shelf, names = new[] { "IMG_1.MOV", "IMG_1.jpg", "note.txt" },
            live = new[] { new[] { "IMG_1.jpg", "IMG_1.MOV" } },
        });
        Expect(model.Received.Select(file => file.Name).SequenceEqual(["IMG_1.jpg", "note.txt"]),
               $"a Live Photo and a note are stored -> on the shelf: {string.Join(", ", model.Received.Select(file => file.Name))}");
        var live = model.Received.FirstOrDefault(file => file.Name == "IMG_1.jpg");
        live?.PlayVideo?.Execute(null);
        Expect(live is { HasVideo: true, Hint: "IMG_1.jpg, a Live Photo" } && world.Desk.Opened.Last() == "open " + Path.Combine(shelf, "IMG_1.MOV"),
               "the photo says it is a Live Photo, and Play the video opens its video (recorded)");
        Expect(model.Received.First(file => file.Name == "note.txt") is { HasVideo: false, Hint: "note.txt" }, "any other file has no video to play");
        Expect(world.Desk.Copied.Count == 0, "nothing is copied when a picture came with the note");

        Directory.CreateDirectory(shelf);
        File.WriteAllText(Path.Combine(shelf, "text.txt"), "merhaba dünya");
        File.WriteAllText(Path.Combine(shelf, "site.url"), "[InternetShortcut]\r\nURL=https://example.org/a?b=1\r\n");
        world.Engine.Say(new { @event = "stored", id = "r4", folder = shelf, names = new[] { "text.txt" } });
        Expect(world.Desk.Copied.LastOrDefault() == "merhaba dünya", "text that arrives goes on the clipboard");
        world.Engine.Say(new { @event = "stored", id = "r5", folder = shelf, names = new[] { "site.url" } });
        Expect(world.Desk.Copied.LastOrDefault() == "https://example.org/a?b=1", "a link that arrives goes on the clipboard as its address");
        Expect(Words.Things(["text.txt"]) == "a text", "text is called a text");

        Handover(app);
        Quitting();
        Always(app);
        Requests(app);
    }

    private static object Ask(string id, string sender, string model, bool waits = true) => new
    {
        @event = "asked", id, sender, model, links = 0, total = 5, waits,
        files = new[] { new { name = "a.jpg", size = 5, type = "public.jpeg" } },
    };

    /// <summary>What the window says while the Wi-Fi card moves, in an installed copy.</summary>
    private static void Handover(Application app)
    {
        const string plainOff = "Turn it on to see nearby iPhones, iPads and Macs, and to be seen by them. "
                                + "Windows asks for permission first.";
        var world = Stage.NewWorld(app.Dispatcher);
        world.Radio.SwapsCard = true;
        var view = Show(world);
        var model = world.Model;
        Expect(model.PanelTitle == "The radio is off" && model.PanelActionLabel == "Turn on the radio"
               && model.PanelBody == "Turn it on to see nearby iPhones, iPads and Macs, and to be seen by them. It uses the "
                                     + "Wi-Fi card, so Wi-Fi is off while the radio is on. Windows asks for permission first.",
               $"off, installed -> it says the radio turns Wi-Fi off: \"{model.PanelBody}\"");
        world.Radio.Become(RadioPhase.TakingCard);
        Expect(model.Across == Across.RadioStarting && model.RadioOn && model.PanelTitle == "Starting the radio" && !model.PanelHasAction
               && model.PanelBody == "Taking the Wi-Fi card from Windows. Wi-Fi is off until the radio is turned off.",
               $"taking the card -> \"{model.PanelTitle}\": \"{model.PanelBody}\"");
        world.Radio.Become(RadioPhase.GivingBack);
        Expect(model.Across == Across.RadioOff && model.PanelTitle == "Giving Wi-Fi back" && !model.PanelHasAction
               && model.PanelBody == "The radio has stopped. The Wi-Fi card is going back to Windows."
               && model.TrayText == "axdrop\nGiving Wi-Fi back",
               $"giving it back -> \"{model.PanelTitle}\": \"{model.PanelBody}\", icon \"{model.TrayText.Replace("\n", " / ")}\"");
        var starts = world.Radio.Starts;
        model.RadioOn = true;
        Expect(world.Radio.Starts == starts, "the switch flipped on while Wi-Fi is given back -> nothing starts until it is back");
        world.Radio.Become(RadioPhase.WifiLeftOff, "Windows wants a restart to finish giving Wi-Fi back.");
        Expect(model.Across == Across.RadioProblem && model.PanelTitle == "Wi-Fi is still off"
               && model.PanelBody == "Windows wants a restart to finish giving Wi-Fi back. Restarting the PC also gives it back."
               && model.PanelActionLabel == "Give Wi-Fi back" && model.PanelAsksWindows && !model.PanelHasLog
               && model.TrayText == "axdrop\nWi-Fi is still off",
               $"Wi-Fi left off -> \"{model.PanelTitle}\": \"{model.PanelBody}\", press \"{model.PanelActionLabel}\" with the shield");
        Expect(Press(view, "Give Wi-Fi back") && world.Radio.GiveBacks == 1, "Give Wi-Fi back -> Windows is asked to give the card back");

        var clone = Stage.NewWorld(app.Dispatcher);
        Expect(clone.Model.PanelBody == plainOff, "run from a clone -> the off panel says nothing about Wi-Fi");
    }

    /// <summary>Quit from the notification area while the radio has the Wi-Fi card.</summary>
    private static void Quitting()
    {
        (Leaving Leaving, ScriptedRadio Radio, List<string> Done) Quit(RadioPhase phase, bool swaps = true)
        {
            var radio = new ScriptedRadio { SwapsCard = swaps, StopsAtOnce = false };
            radio.Become(phase);
            var done = new List<string>();
            var leaving = new Leaving(radio, () => done.Add("shut down"), (text, _) => done.Add($"said: {text}"),
                                      () => done.Add("shown"));
            leaving.Quit();
            return (leaving, radio, done);
        }

        var (_, radio, done) = Quit(RadioPhase.Running);
        var stillThere = done.Count == 0 && radio.Phase == RadioPhase.Stopping;
        radio.Become(RadioPhase.GivingBack);
        stillThere &= done.Count == 0;
        radio.Become(RadioPhase.Off);
        Expect(stillThere && done is ["shut down"],
               $"Quit with the radio on -> it stops, the app stays until Wi-Fi is back, then goes: {string.Join(", ", done)}");

        var (leaving, stuck, said) = Quit(RadioPhase.Running);
        stuck.Become(RadioPhase.WifiLeftOff, "x");
        var waits = said is ["said: Wi-Fi is still off. Press here to give it back."];
        leaving.Quit();
        Expect(waits && said.Last() == "shut down",
               $"Wi-Fi cannot be given back -> it says so from the icon and stays, until Quit again: {string.Join(", ", said)}");

        var (_, taking, failed) = Quit(RadioPhase.TakingCard);
        taking.Become(RadioPhase.Failed, "The Wi-Fi card was not found.");
        Expect(failed is ["shut down"], $"Quit while the card is being taken, and taking it fails -> it goes: {string.Join(", ", failed)}");

        var (_, _, off) = Quit(RadioPhase.Off);
        var (_, _, left) = Quit(RadioPhase.WifiLeftOff);
        var (_, _, clone) = Quit(RadioPhase.Running, swaps: false);
        Expect(off is ["shut down"] && left is ["shut down"] && clone is ["shut down"],
               "radio off, Wi-Fi already known to be off, or a clone -> Quit goes at once");
    }

    /// <summary>A device whose requests are accepted without asking.</summary>
    private static void Always(Application app)
    {
        var world = Stage.NewWorld(app.Dispatcher);
        var view = Show(world);
        var model = world.Model;
        var saved = 0;
        world.Settings.Save = () => saved++;
        var attention = new List<string>();
        var arrived = new List<string>();
        model.Attention += attention.Add;
        model.Arrived += arrival => arrived.Add(arrival.Headline);
        world.Engine.Say(new { @event = "link", up = true });

        world.Engine.Say(Ask("r1", "Stand-in iPhone", "iPhone14,2"));
        Expect(model.Incoming[0].ShowsAlways && attention.Count == 1, "a request from a named device offers Always accept, and asks for attention");
        Expect(Press(view, "Always accept from Stand-in iPhone") && world.Engine.Told.Last().Contains("\"id\":\"r1\",\"accept\":true"),
               "Always accept from Stand-in iPhone -> this request is accepted");
        Expect(world.Settings.AlwaysAccept is [{ Name: "Stand-in iPhone", Model: "iPhone14,2" }] && saved == 1 && model.Trusted.Count == 1,
               "the device is remembered by its name and model, and that is written down");
        world.Engine.Say(new { @event = "answered", id = "r1", how = "accepted" });

        world.Engine.Say(Ask("r2", "Stand-in iPhone", "iPhone14,2"));
        Expect(world.Engine.Told.Last().Contains("\"id\":\"r2\",\"accept\":true") && !model.Incoming[0].IsAsking && attention.Count == 1,
               "its next request is accepted at once: no question, no call for attention");
        world.Engine.Say(new { @event = "stored", id = "r2", folder = Path.GetTempPath(), names = new[] { "a.jpg" } });
        Expect(arrived is ["Stand-in iPhone sent you a photo"], $"what it sent is said once it is stored: \"{arrived.LastOrDefault()}\"");

        var told = world.Engine.Told.Count;
        world.Engine.Say(Ask("r3", "Stand-in iPhone", "iPhone15,3"));
        Expect(model.Incoming[0].IsAsking && world.Engine.Told.Count == told && attention.Count == 2,
               "the same name from another model of device is asked about");
        world.Engine.Say(new { @event = "answered", id = "r3", how = "declined" });
        world.Engine.Say(Ask("r4", "", ""));
        Expect(model.Incoming[0].IsAsking && !model.Incoming[0].ShowsAlways, "a device that gives no name cannot be always accepted");
        world.Engine.Say(new { @event = "answered", id = "r4", how = "declined" });

        model.SettingsOpen = true;
        var listed = Stage.Controls(view).Select(one => one.Line).ToList();
        Expect(listed.Any(line => line.Contains("\"Stop always accepting from Stand-in iPhone\"")),
               "settings lists the device, with a way to stop");
        Expect(Press(view, "Stop always accepting from Stand-in iPhone") && world.Settings.AlwaysAccept.Count == 0
               && model.Trusted.Count == 0 && saved == 2, "Stop always accepting -> it is forgotten, and that is written down");
        model.SettingsOpen = false;
        world.Engine.Say(Ask("r5", "Stand-in iPhone", "iPhone14,2"));
        Expect(model.Incoming[0].IsAsking && model.Incoming[0].ShowsAlways, "its next request is asked about again");

        // Remembered across a restart: the model starts from what was written down.
        var kept = new AppSettings { AlwaysAccept = [new KnownDevice { Name = "Stand-in iPad", Model = "iPad13,1" }] };
        var again = new TableModel(world.Engine, world.Radio, world.Desk, kept);
        Expect(again.Trusted is [{ Name: "Stand-in iPad" }], "a remembered device is listed when the app starts again");

        // Taking everything asks nobody, so what arrives is said as well.
        world = Stage.NewWorld(app.Dispatcher);
        arrived.Clear();
        world.Model.Arrived += arrival => arrived.Add(arrival.Headline);
        world.Engine.Say(Ask("r1", "Stand-in Mac", "MacBookPro18,3", waits: false));
        world.Engine.Say(new { @event = "stored", id = "r1", folder = Path.GetTempPath(), names = new[] { "a.jpg" } });
        Expect(arrived is ["Stand-in Mac sent you a photo"], "with Take everything, what arrived is said too");
    }

    /// <summary>The card that shows a request while the window is not in front.</summary>
    private static void Requests(Application app)
    {
        var world = Stage.NewWorld(app.Dispatcher);
        var model = world.Model;
        var card = new RequestsView { DataContext = model };
        var host = new AdornerDecorator { Child = card };
        void Lay()
        {
            host.Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
            host.Arrange(new Rect(host.DesiredSize));
            host.UpdateLayout();
        }

        world.Engine.Say(new { @event = "link", up = true });
        world.Engine.Say(Ask("r1", "Stand-in iPhone", "iPhone14,2"));
        Lay();
        var controls = Stage.Controls(card).Select(one => one.Line).ToList();
        Expect(controls.Count == 2 && controls[0].Contains("\"Decline\"") && controls[1].Contains("\"Accept\"")
               && controls.All(line => !line.Contains("NO FOCUS RING")),
               $"a waiting request is a card with two presses: {string.Join(", ", controls)}");
        Expect(Press(card, "Accept") && world.Engine.Told.Last().Contains("\"id\":\"r1\",\"accept\":true"), "Accept on the card -> the request is accepted");
        world.Engine.Say(new { @event = "answered", id = "r1", how = "accepted" });
        Lay();
        Expect(Stage.Controls(card).Count == 0 && !model.HasRequests, "once answered, the card is gone while the transfer runs in the window");
        world.Engine.Say(Ask("r2", "Stand-in iPhone", "iPhone14,2"));
        Lay();
        Expect(Press(card, "Decline") && world.Engine.Told.Last().Contains("\"id\":\"r2\",\"accept\":false"), "Decline on the card -> the request is declined");

        // The window that holds the cards, kept off screen.
        var inFront = false;
        var window = new RequestWindow(model, () => inFront) { Spot = new Point(-30000, -30000) };
        world.Settings.ShowRequests = false;
        Expect(!window.Announce() && !window.IsVisible, "with the setting off, a request is not shown on screen and is said another way");
        world.Settings.ShowRequests = true;
        // What Announce answers also depends on Windows: a full-screen app would have it say no.
        var announced = window.Announce();
        Stage.Pump(app.Dispatcher, 80);
        Expect(!announced || window.IsVisible && !window.IsActive && window.Left <= -29000,
               announced ? "a request while the window is not in front -> the card window shows, without taking the keyboard"
                         : "Windows takes no notices right now (a full-screen app or a presentation): nothing is shown");
        inFront = true;
        window.Reconsider();
        Expect(!window.IsVisible, "the app's window comes to the front -> the card window goes: the request is there already");
        inFront = false;
        window.Reconsider();
        Expect(!announced || window.IsVisible, "it leaves the front with the request still waiting -> the card window is back");
        world.Engine.Say(new { @event = "answered", id = "r2", how = "left" });
        Stage.Pump(app.Dispatcher, 80);
        Expect(!window.IsVisible && !model.HasRequests, "the sender stops waiting -> the card window goes by itself");

        // What arrived, said on a card that leads to it.
        var shelf = Path.Combine(Path.GetTempPath(), "axdrop-check-files");
        world.Engine.Say(new { @event = "stored", id = "r1", folder = shelf, names = Array.Empty<string>() });
        var arrivals = new List<ArrivalModel>();
        model.Arrived += arrivals.Add;
        world.Engine.Say(Ask("r3", "Stand-in iPhone", "iPhone14,2", waits: false));
        world.Engine.Say(new { @event = "incoming", id = "r3", done = 2, total = 5 });
        Expect(model.TrayText == "axdrop\nStand-in iPhone is sending you a photo: 40% of 5 bytes",
               $"the notification area icon says what is arriving and how far along: \"{model.TrayText.Replace("\n", " / ")}\"");
        world.Engine.Say(new { @event = "stored", id = "r3", folder = shelf, names = new[] { "IMG_1.jpg" } });
        Expect(arrivals is [{ Headline: "Stand-in iPhone sent you a photo", Single: true, PressLabel: "Open" }]
               && arrivals[0].Detail.StartsWith("IMG_1.jpg"), $"one file stored -> \"{arrivals.LastOrDefault()?.Headline}\", \"{arrivals.LastOrDefault()?.Detail}\"");
        Expect(model.TrayText == "axdrop\nNot visible yet", $"with nothing moving the icon says how visible this PC is: \"{model.TrayText.Replace("\n", " / ")}\"");
        var said = window.Announce(arrivals[0]);
        Stage.Pump(app.Dispatcher, 80);
        Expect(said == announced && (!said || window.IsVisible && model.Arrivals.Count == 1),
               said ? "what arrived while the window is not in front -> a card for it" : "Windows takes no notices right now: no card");
        if (!said) model.Arrivals.Add(arrivals[0]);
        Lay();
        controls = Stage.Controls(card).Select(one => one.Line).ToList();
        Expect(controls.Count == 4 && controls[0].Contains("\"Open IMG_1.jpg\"") && controls[1].Contains("\"Dismiss\"")
               && controls[2].Contains("\"Show in folder\"") && controls[3].Contains("\"Open\""),
               $"the card is itself the press, and holds three more: {string.Join(", ", controls)}");
        Expect(Press(card, "Open IMG_1.jpg") && world.Desk.Opened.Last() == "open " + Path.Combine(shelf, "IMG_1.jpg") && model.Arrivals.Count == 0,
               "press the card -> the file is opened (recorded), and the card goes");
        Stage.Pump(app.Dispatcher, 80);
        Expect(!window.IsVisible, "with no card left, the card window goes");

        world.Engine.Say(Ask("r4", "Stand-in iPhone", "iPhone14,2", waits: false));
        world.Engine.Say(new { @event = "stored", id = "r4", folder = shelf, names = new[] { "a.jpg", "b.jpg" } });
        Expect(arrivals.Last() is { Single: false, PressLabel: "Show in folder" }, "several files stored -> the card shows them in their folder");
        model.Arrivals.Add(arrivals.Last());
        Lay();
        Expect(Press(card, "Show what arrived in its folder") && world.Desk.Opened.Last() == "reveal " + Path.Combine(shelf, "a.jpg"),
               "press it -> the folder is opened on the first of them (recorded)");
        model.Arrivals.Add(arrivals.Last());
        Lay();
        Expect(Press(card, "Dismiss") && model.Arrivals.Count == 0, "Dismiss -> the card goes, and nothing is opened");
        model.Arrivals.Add(arrivals.Last());
        inFront = true;
        window.Reconsider();
        Expect(model.Arrivals.Count == 0 && !window.IsVisible, "the app's window comes to the front -> the card goes: the files are on its shelf");

        // Sending, as the icon says it.
        var held = Stage.SampleFiles(shelf);
        world.Engine.Say(new { @event = "peer", id = "a", name = "Stand-in iPad", model = "iPad13,1" });
        model.Hold(held[..2]);
        model.SendTo(model.Peers[0]);
        Expect(model.TrayText == "axdrop\nWaiting for Stand-in iPad to accept", $"a send that waits: \"{model.TrayText.Replace("\n", " / ")}\"");
        world.Engine.Say(new { @event = "send", id = "s1", state = "sending", done = 50, total = 200 });
        Expect(model.TrayText == "axdrop\nSending to Stand-in iPad: 25% of 200 bytes", $"a send under way: \"{model.TrayText.Replace("\n", " / ")}\"");
        world.Engine.Say(new { @event = "send", id = "s1", state = "sent" });
        Expect(model.TrayText == "axdrop\nSent 2 files to Stand-in iPad", $"a send that got through: \"{model.TrayText.Replace("\n", " / ")}\"");
        world.Engine.Say(Ask("r5", new string('n', 200), "iPhone14,2"));
        Expect(model.TrayText.Length == TableModel.MostTrayText && model.TrayText.EndsWith('…'),
               "a line too long for Windows is cut where Windows would cut it");
        window.Close();
    }

    /// <summary>What a log holds so far, read while its writer still has it open.</summary>
    private static string Written(string path)
    {
        try
        {
            using var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using var reader = new StreamReader(file);
            return reader.ReadToEnd();
        }
        catch (IOException)
        {
            return "";
        }
    }

    /// <summary>Which driver packages in the store are the installed copy's own.</summary>
    private static void Card()
    {
        const string store = """
            <PnpUtil><Driver DriverName="oem66.inf"><OriginalName>axprobe.inf</OriginalName>
            <SignerName>axprobe driver (signed on this PC)</SignerName></Driver>
            <Driver DriverName="oem70.inf"><OriginalName>axprobe.inf</OriginalName>
            <SignerName>axprobe local test</SignerName></Driver>
            <Driver DriverName="oem92.inf"><OriginalName>netrtwlane6e.inf</OriginalName>
            <SignerName>Microsoft Windows Hardware Compatibility Publisher</SignerName></Driver></PnpUtil>
            """;
        Expect(WifiCard.OwnPackages(store) is ["oem66.inf"],
               "only the installed copy's own package counts as axdrop's, not the development one");
        Expect(WifiCard.OwnPackages("<PnpUtil />").Count == 0, "an empty driver store holds none of axdrop's");
        Expect(WifiCard.PackageInf(@"C:\Program Files\axdrop") == @"C:\Program Files\axdrop\driver\axprobe.inf",
               "the installed copy's package is in its driver folder");
        string Card(string driver, string status) =>
            $"<PnpUtil><Device InstanceId=\"x\"><Status>{status}</Status><DriverName>{driver}</DriverName></Device></PnpUtil>";
        Expect(WifiCard.HolderFrom(Card("oem66.inf", "Started"), store) == CardHolder.Axdrop
               && WifiCard.HolderFrom(Card("oem70.inf", "Started"), store) == CardHolder.Wifi
               && WifiCard.HolderFrom(Card("oem92.inf", "Started"), store) == CardHolder.Wifi
               && WifiCard.HolderFrom("<PnpUtil />", store) == CardHolder.Missing,
               "the card is axdrop's only on the installed copy's package; no device is a missing card");
        Expect(WifiCard.StartedWithWifi(Card("oem92.inf", "Started"), store)
               && !WifiCard.StartedWithWifi(Card("oem92.inf", "Problem"), store)
               && !WifiCard.StartedWithWifi(Card("oem66.inf", "Started"), store),
               "Wi-Fi is back only once its own driver has the card and Windows has started it");

        // Windows makes a new Wi-Fi adapter each time the card comes back, and files saved networks by adapter.
        var day = new DateTime(2026, 10, 24);
        ProfileFolder[] folders =
        [
            new("{OLDEST}", day.AddHours(1), 46), new("{BEFORE}", day.AddHours(2), 45),
            new("{EMPTY}", day.AddHours(3), 0), new("{NOW}", day.AddHours(4), 0),
        ];
        string[] live = ["{NOW}"];
        Expect(WifiCard.ProfilesSource("{OLDEST}", folders, live) == "{OLDEST}",
               "the adapter Wi-Fi had before the radio took the card -> its saved networks come back");
        Expect(WifiCard.ProfilesSource("{EMPTY}", folders, live) == "{BEFORE}"
               && WifiCard.ProfilesSource(null, folders, live) == "{BEFORE}",
               "that adapter had none, or none was noted -> the newest set left by an adapter that is gone");
        Expect(WifiCard.ProfilesSource(null, [new("{NOW}", day, 12)], live) is null
               && WifiCard.ProfilesSource(null, [new("{GONE}", day, 0)], live) is null,
               "no adapter that is gone left any -> nothing is brought back, and the current one is never copied onto itself");

        // --give-wifi-back, as the startup task, the installer and the app's press run it.
        var logs = Path.Combine(Path.GetTempPath(), $"axdrop-check-wifi-{Environment.ProcessId}");
        Directory.CreateDirectory(logs);
        string Last() => File.ReadAllLines(Path.Combine(logs, "wifi.log")).Last();
        var held = new ScriptedCard { Now = CardHolder.Axdrop };
        Expect(WifiCard.GiveBackNow(held, logs) == 0 && held.Calls is ["give back"] && Last().EndsWith("gave Wi-Fi back"),
               $"axdrop's driver has the card -> it is given back: \"{Last()}\"");
        var free = new ScriptedCard { Now = CardHolder.Wifi };
        var none = new ScriptedCard { Now = CardHolder.Missing };
        Expect(WifiCard.GiveBackNow(free, logs) == 0 && free.Calls.Count == 0
               && WifiCard.GiveBackNow(none, logs) == 0 && none.Calls.Count == 0,
               "Wi-Fi already has the card, or there is none -> nothing is done");
        var failing = new ScriptedCard { Now = CardHolder.Axdrop, GiveBackFails = "x" };
        Expect(WifiCard.GiveBackNow(failing, logs) == 1 && Last().EndsWith("could not give Wi-Fi back: x"),
               $"it cannot be given back -> exit 1, and the log says why: \"{Last()}\"");
        var unreadable = new ScriptedCard { HolderBreaks = true };
        Expect(WifiCard.GiveBackNow(unreadable, logs) == 1 && Last().Contains("could not give Wi-Fi back") && Last().Contains("not XML"),
               $"Windows cannot even say who has the card -> exit 1, and the log says why: \"{Last()}\"");
        using (var other = new Hold())
        {
            var waiting = new ScriptedCard { Now = CardHolder.Axdrop };
            Expect(WifiCard.GiveBackNow(waiting, logs, TimeSpan.FromSeconds(1)) == 1 && waiting.Calls.Count == 0
                   && Last().EndsWith("Another axdrop is still moving the Wi-Fi card. Try again in a moment."),
                   $"another copy is moving the card -> it is left alone: \"{Last()}\"");
        }
        Directory.Delete(logs, recursive: true);
    }

    /// <summary>How the app reads the elevated copy's radio.status, and a card left with axdrop.</summary>
    private static void RadioWatch(Application app)
    {
        Expect(RadioControl.During("""{"step":"taking"}""") == RadioPhase.TakingCard
               && RadioControl.During("""{"step":"running"}""") == RadioPhase.Starting
               && RadioControl.During("""{"step":"giving"}""") == RadioPhase.GivingBack
               && RadioControl.During("") is null,
               "while the radio's copy runs, its step says whether the card is being taken or given back");
        Expect(RadioControl.Ended("""{"step":"done","ended":"stopped","wifi":"off","why":"x"}""", false) == (RadioPhase.WifiLeftOff, "x"),
               "it ends with Wi-Fi left off -> the app says so, with why");
        Expect(RadioControl.Ended("""{"step":"done","ended":"card","wifi":"back","why":"The Wi-Fi card was not found."}""", false)
               == (RadioPhase.Failed, "The Wi-Fi card was not found."),
               "the card could not be taken -> the radio did not start, and why");
        Expect(RadioControl.Ended("""{"step":"done","ended":"stopped","wifi":"back","why":""}""", true) == (RadioPhase.Off, "")
               && RadioControl.Ended("""{"step":"done","ended":"owner","wifi":"untouched","why":""}""", false) == (RadioPhase.Off, "")
               && RadioControl.Ended("""{"step":"done","ended":"radio","wifi":"back","why":""}""", false) == (RadioPhase.Failed, ""),
               "a stop that was asked for is off; a daemon that ended by itself is a failure, as before");
        var left = new RadioControl(app.Dispatcher, null, new ScriptedCard { Now = CardHolder.Axdrop });
        Expect(left.Phase == RadioPhase.WifiLeftOff && left.SwapsCard
               && left.LastLine == "Wi-Fi was left off when the radio last stopped.",
               "the app starts and axdrop's driver still has the card -> it says Wi-Fi was left off");
        var fine = new RadioControl(app.Dispatcher, null, new ScriptedCard { Now = CardHolder.Wifi });
        var clone = new RadioControl(app.Dispatcher, null);
        Expect(fine.Phase == RadioPhase.Off && !clone.SwapsCard && clone.Phase == RadioPhase.Off,
               "Wi-Fi has the card, or the app runs from a clone -> nothing to say");
        var blind = new RadioControl(app.Dispatcher, null, new ScriptedCard { HolderBreaks = true });
        Expect(blind.Phase == RadioPhase.Off, "Windows cannot say who has the card when the app starts -> it still starts");

        // The radio's copy ended without saying it gave the card back (killed, crashed): the card itself is asked.
        var held = new RadioControl(app.Dispatcher, null, new ScriptedCard { Now = CardHolder.Wifi });
        var heldCard = new ScriptedCard { Now = CardHolder.Axdrop };
        var killed = new RadioControl(app.Dispatcher, null, new ScriptedCard()) { };
        Expect(new RadioControl(app.Dispatcher, null, heldCard).AfterExit("""{"step":"giving"}""", true).Phase == RadioPhase.WifiLeftOff
               && new RadioControl(app.Dispatcher, null, heldCard).AfterExit("", false).Phase == RadioPhase.WifiLeftOff,
               "the radio's copy ends before saying it is done, and axdrop's driver still has the card -> Wi-Fi is still off");
        Expect(held.AfterExit("""{"step":"giving"}""", true).Phase == RadioPhase.Off
               && killed.AfterExit("""{"step":"done","ended":"stopped","wifi":"back","why":""}""", true).Phase == RadioPhase.Off,
               "it ends with Wi-Fi holding the card, or says it is done -> as before");
    }

    /// <summary>The link service's decisions, with scripted programs, card and clock.</summary>
    private static void Service()
    {
        var now = new DateTime(2026, 12, 11, 12, 0, 0, DateTimeKind.Utc);
        var wanted = new LinkWanted(false);
        var programs = new ScriptedPrograms();
        var card = new ScriptedCard();
        LinkStatus last = new("none");
        var service = new LinkService(programs, card, @"C:\stand-in\axprobe.inf", () => wanted, status => last = status,
                                      now: () => now);
        void Run(double seconds)
        {
            for (var elapsed = 0.0; elapsed < seconds; elapsed += 0.2)
            {
                now = now.AddSeconds(0.2);
                service.Tick();
            }
        }

        Run(2);
        Expect(programs.Links.Count == 1 && card.Calls.Count == 0 && last.State == LinkStates.Off
               && programs.Links[0].Told.Count == 0,
               $"off: the radio program holds the memory, the card stays with Windows ({last.State})");

        wanted = new LinkWanted(true);
        Run(2);
        var link = programs.Links[0];
        Expect(card.Calls.SequenceEqual([@"take C:\stand-in\axprobe.inf"]) && link.Told.SequenceEqual(["network", "connect"])
               && programs.Awdls.Count == 1 && programs.Watchers.Count == 1,
               $"on: the network is asked first, then the card is taken and the programs started: {string.Join(", ", link.Told)}");
        Expect(last.State == LinkStates.Online && last is { Channel: 6, Shared: true, Secured: false },
               $"online, shared channel: {last.State} ch {last.Channel}");

        programs.Watchers[0].Says("BLE listening", "AIRDROP -55");
        Run(1);
        Expect(!link.Told.Contains("wake 15") && last.Bluetooth == true, "on a shared channel an AirDrop advertisement changes nothing");

        // Offline for a while, then back: the card stays.
        link.Says("@state offline the access point stopped answering");
        Run(20);
        Expect(last.State == LinkStates.Reconnecting && card.Calls.Count == 1, $"a short drop: the card is kept ({last.State})");
        link.Says("@state online 11 split open");
        Run(2);
        Expect(last.State == LinkStates.Online && !last.Shared && last.Channel == 11, "back online, now split");
        programs.Watchers[0].Says("AIRDROP -92");
        Run(1);
        Expect(!link.Told.Contains("wake 15"), "split: a phone too far away does not");
        programs.Watchers[0].Says("AIRDROP -55");
        Run(1);
        Expect(link.Told.Contains("wake 15"), "split: an iPhone's advertisement wakes the AirDrop side");

        // A pause of the whole PC does not count against a wait.
        link.Says("@state offline x");
        Run(1);
        now = now.AddMinutes(30);
        Run(5);
        Expect(card.Calls.Count == 1 && last.State == LinkStates.Reconnecting,
               "after sleep the offline wait starts again");

        // Offline too long: Wi-Fi goes back, with the radio side stopped first.
        var stoppedFirst = false;
        card.OnGiveBack = () => stoppedFirst = programs.Awdls[0].Stopped && programs.Watchers[0].Stopped && link.Told.Contains("release");
        Run(50);
        Expect(card.Calls.Last() == "give back" && stoppedFirst && card.Now == CardHolder.Wifi,
               "offline for 45 s: the programs are stopped and the card is given back");
        Expect(last.State == LinkStates.Waiting && last.RetryAt is not null && last.Reason == "x",
               $"it waits, and says why: {last.Reason}");
        var takes = card.Calls.Count(call => call.StartsWith("take", StringComparison.Ordinal));
        Run(62);
        Expect(card.Calls.Count(call => call.StartsWith("take", StringComparison.Ordinal)) == takes + 1 && last.State == LinkStates.Online,
               "a minute later it tries again, and is online");

        // Off again.
        wanted = new LinkWanted(false);
        Run(2);
        Expect(card.Now == CardHolder.Wifi && last.State == LinkStates.Off && programs.Links.Count == 1 && link.Running,
               $"turned off: Wi-Fi back, the radio program kept for its memory ({last.State})");

        // A network the link cannot join: the card is not touched.
        programs.Network = "@network unsupported enterprise";
        card.Calls.Clear();
        wanted = new LinkWanted(true);
        Run(2);
        Expect(card.Calls.Count == 0 && last.State == LinkStates.Waiting && last.Reason == "enterprise",
               $"an enterprise network: the card is left alone ({last.Reason})");
        programs.Network = "@network ok open 6 remembered";
        wanted = new LinkWanted(true, Retry: 1);
        Run(2);
        Expect(card.Calls.Count == 0 && last.Reason == "no-network",
               "Windows on no network: the card is left with it, even when one is remembered");

        // Never online: given back, and each wait is longer.
        programs.Network = "@network ok wpa2 6";
        programs.Online = null;
        wanted = new LinkWanted(true, Retry: 2);
        Run(2);
        Expect(card.Calls.Count == 1 && last.State == LinkStates.Connecting && last.Secured, "try again now: it tries at once");
        Run(76);
        var first = last.RetryAt - now;
        Expect(card.Now == CardHolder.Wifi && last.State == LinkStates.Waiting && first is { TotalSeconds: > 50 and <= 60 },
               $"not online within 75 s: Wi-Fi back, next try in {first?.TotalSeconds:0} s");
        Run(62 + 76);
        var second = last.RetryAt - now;
        Expect(card.Now == CardHolder.Wifi && second is { TotalMinutes: > 4 and <= 5 }, $"the next wait is longer: {second?.TotalMinutes:0.0} min");

        // The radio program dies while online.
        programs.Online = "@state online 6 shared wpa2";
        wanted = new LinkWanted(true, Retry: 3);
        Run(3);
        Expect(last.State == LinkStates.Online, "online again");
        programs.Links[^1].Running = false;
        Run(2);
        Expect(card.Now == CardHolder.Wifi && last.Reason == "radio-stopped", "the radio program dies: Wi-Fi back");
        Run(65);
        Expect(programs.Links.Count >= 2 && last.State == LinkStates.Online, "a new one is started at the next try");

        // The card cannot be given back.
        card.GiveBackFails = "Windows wants a restart to finish giving Wi-Fi back.";
        wanted = new LinkWanted(false);
        Run(3);
        Expect(last.State == LinkStates.WifiLeftOff, $"it cannot be given back: said so ({last.State})");
        card.GiveBackFails = null;
        Run(65);
        Expect(card.Now == CardHolder.Wifi || card.Calls.Last() == "give back", "and it is tried again");

        // The card cannot be taken at all.
        card.Now = CardHolder.Wifi;
        card.TakeFails = "no";
        card.Calls.Clear();
        wanted = new LinkWanted(true, Retry: 4);
        Run(3);
        Expect(card.Now == CardHolder.Wifi && last.State == LinkStates.Waiting && last.Reason == "card",
               $"taking fails: nothing is left half done ({last.Reason})");

        card.TakeFails = null;
        wanted = new LinkWanted(true, Retry: 5);
        Run(3);
        Expect(last.State == LinkStates.Online, "online once more");
        programs.Links[^1].Alive = false;
        Run(33);
        Expect(card.Now == CardHolder.Wifi && last.Reason == "radio-silent" && programs.Links[^1].Stopped,
               $"a radio program that goes quiet is ended and Wi-Fi given back ({last.Reason})");
        wanted = new LinkWanted(true, Retry: 6);
        Run(3);
        service.Close();
        Expect(card.Now == CardHolder.Wifi && programs.Links[^1].Told.Last() == "quit" && programs.Links[^1].Stopped,
               "closing the service ends the programs and gives Wi-Fi back");
    }

    /// <summary>The saved networks move to the new adapter: their files and the records that list them.</summary>
    private static void Networks(string folder)
    {
        if (Directory.Exists(folder)) Directory.Delete(folder, recursive: true);
        var branch = $@"Software\axdrop-check-{Environment.ProcessId}";
        using var records = Microsoft.Win32.Registry.CurrentUser.CreateSubKey(branch);
        try
        {
            void Network(string adapter, string id, string name, int order)
            {
                var file = Path.Combine(folder, adapter, id + ".xml");
                Directory.CreateDirectory(Path.GetDirectoryName(file)!);
                File.WriteAllText(file, $"<WLANProfile xmlns=\"urn:x\"><name>{name}</name></WLANProfile>");
                using var key = records.CreateSubKey($@"{adapter}\Profiles\{id}");
                key.SetValue("ProfileIndex", order, Microsoft.Win32.RegistryValueKind.DWord);
                using var meta = key.CreateSubKey("MetaData");
                meta.SetValue("Seen", new byte[] { 1, 2 }, Microsoft.Win32.RegistryValueKind.Binary);
            }
            void Listed(string adapter, params string[] ids)
            {
                using var key = records.CreateSubKey(adapter);
                key.SetValue("ProfileList", ids, Microsoft.Win32.RegistryValueKind.MultiString);
            }
            string[] List() => (string[])records.OpenSubKey("{NOW}")!.GetValue("ProfileList")!;
            int Order(string id) => (int)records.OpenSubKey($@"{{NOW}}\Profiles\{id}")!.GetValue("ProfileIndex")!;

            Network("{BEFORE}", "{A}", "school", 40);
            Network("{BEFORE}", "{B}", "dorm", 39);
            Network("{BEFORE}", "{C}", "Dorm", 38);
            Listed("{BEFORE}", "{A}", "{B}", "{C}");
            Network("{NOW}", "{D}", "dorm", 90);
            Listed("{NOW}", "{D}");

            Expect(SavedNetworks.Copy(records, folder, "{BEFORE}", "{NOW}") == 2 && List() is ["{D}", "{A}", "{C}"]
                   && File.Exists(Path.Combine(folder, "{NOW}", "{A}.xml")) && !File.Exists(Path.Combine(folder, "{NOW}", "{B}.xml")),
                   "the networks the new adapter lacks are listed and their files copied; a name it has is not doubled");
            Expect(Order("{D}") == 90 && Order("{A}") == 89 && Order("{C}") == 88
                   && records.OpenSubKey(@"{NOW}\Profiles\{A}\MetaData")!.GetValue("Seen") is byte[] { Length: 2 },
                   "the one joined by hand stays first, and each record comes whole");
            Expect(SavedNetworks.Copy(records, folder, "{BEFORE}", "{NOW}") == 0 && SavedNetworks.HasOwn(records, "{NOW}"),
                   "a second time there is nothing to do");
            Expect(SavedNetworks.Copy(records, folder, "{BEFORE}", "{FRESH}") == 3
                   && SavedNetworks.Missing(records, folder, "{BEFORE}", "{FRESH}").Count == 0,
                   "an adapter with nothing yet gets them all");
        }
        finally
        {
            Microsoft.Win32.Registry.CurrentUser.DeleteSubKeyTree(branch, throwOnMissingSubKey: false);
        }
    }

    /// <summary>What a card switch leaves behind is cleared, and nothing that is still needed.</summary>
    private static void Tidying(string folder)
    {
        if (Directory.Exists(folder)) Directory.Delete(folder, recursive: true);
        var branch = $@"Software\axdrop-tidy-{Environment.ProcessId}";
        using var root = Microsoft.Win32.Registry.CurrentUser.CreateSubKey(branch);
        try
        {
            const string net = @"\{4D36E972-E325-11CE-BFC1-08002BE10318}";
            const string classes = @"SYSTEM\CurrentControlSet\Control\Class" + net;
            const string tcpip = @"SYSTEM\CurrentControlSet\Services\Tcpip\Parameters\Interfaces";
            string Id(char digit) => "{" + new string(digit, 8) + "-0000-0000-0000-000000000000}";
            string now = Id('1'), old = Id('2'), precious = Id('3'), ghostly = Id('4'), other = Id('5');
            var ghost = Leftovers.VirtualPrefix + "4&1&0&11";
            void Set(string path, string name, string value)
            {
                using var key = root.CreateSubKey(path);
                key.SetValue(name, value);
            }
            bool Exists(string path)
            {
                using var key = root.OpenSubKey(path);
                return key is not null;
            }
            void Adapter(string adapter, params string[] networks)
            {
                Directory.CreateDirectory(Path.Combine(folder, adapter));
                var ids = new List<string>();
                foreach (var network in networks)
                {
                    var id = "{" + network + "}";
                    ids.Add(id);
                    File.WriteAllText(Path.Combine(folder, adapter, id + ".xml"), $"<WLANProfile><name>{network}</name></WLANProfile>");
                }
                using var key = root.CreateSubKey($@"{SavedNetworks.Records}\{adapter}");
                key.SetValue("ProfileList", ids.ToArray(), Microsoft.Win32.RegistryValueKind.MultiString);
                Set($@"{tcpip}\{adapter}", "x", "y");
            }
            Adapter(now, "school", "dorm");
            Adapter(old, "school");
            Adapter(precious, "school", "lab");
            Adapter(other, "dorm");
            Set($@"{classes}\0001", "NetCfgInstanceId", now);
            Set($@"{classes}\0002", "NetCfgInstanceId", ghostly);
            Set($@"{classes}\0003", "NetCfgInstanceId", other);
            Set($@"SYSTEM\CurrentControlSet\Enum\{ghost}", "Driver", "{4D36E972-E325-11CE-BFC1-08002BE10318}\\0002");
            Set($@"{tcpip}\{ghostly}", "x", "y");

            var removed = new List<string>();
            var cleared = Leftovers.Clean(root, folder, now, [ghost], id =>
            {
                removed.Add(id);
                root.DeleteSubKeyTree($@"{classes}\0002");
            });
            Expect(removed is [var one] && one == ghost && cleared is { Devices: 1, Adapters: 2, Failed: 0 },
                   $"the hidden device is removed, and the two adapters nobody has are forgotten ({cleared})");
            Expect(!Exists($@"{SavedNetworks.Records}\{old}") && !Exists($@"{tcpip}\{old}") && !Exists($@"{tcpip}\{ghostly}")
                   && !Directory.Exists(Path.Combine(folder, old)), "their records, settings and files are gone");
            Expect(Exists($@"{SavedNetworks.Records}\{precious}") && Directory.Exists(Path.Combine(folder, precious)),
                   "an adapter holding a network the current one lacks is kept");
            Expect(Exists($@"{SavedNetworks.Records}\{now}") && Exists($@"{SavedNetworks.Records}\{other}"),
                   "the current adapter and one a device still has are left alone");
            Expect(Leftovers.Clean(root, folder, Id('9'), [], _ => { }) is { Adapters: 0 } && Exists($@"{SavedNetworks.Records}\{precious}"),
                   "while the current adapter has no networks yet, nothing is forgotten");
            Expect(Leftovers.GhostsFrom($"<PnpUtil><Device InstanceId=\"{System.Security.SecurityElement.Escape(ghost)}\"/>"
                                        + "<Device InstanceId=\"ROOT\\NET\\0000\"/></PnpUtil>") is [var found] && found == ghost,
                   "only the Wi-Fi Direct devices are taken for ghosts");
        }
        finally
        {
            Microsoft.Win32.Registry.CurrentUser.DeleteSubKeyTree(branch, throwOnMissingSubKey: false);
        }
        // The WLAN API's structures, against this PC: it answers, on a network or not.
        var asked = Wlan.Current();
        Expect(asked is null || asked.Profile.Length is > 0 and < 256, "Windows says which saved network is in use");
        // netsh names the same access point, so the address is read from the right place.
        using var netsh = System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo("netsh.exe", "wlan show interfaces")
        {
            UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true,
        })!;
        var shown = System.Text.RegularExpressions.Regex.Match(netsh.StandardOutput.ReadToEnd(), @"BSSID\s*:\s*([0-9a-f]{2}(:[0-9a-f]{2}){5})");
        netsh.WaitForExit();
        Expect(asked is null || !shown.Success
               || Convert.ToHexString(asked.AccessPoint).Equals(shown.Groups[1].Value.Replace(":", ""), StringComparison.OrdinalIgnoreCase),
               "and which access point of it, as netsh names it");
        Expect(asked is null || Wlan.Hears(asked.Adapter, asked.AccessPoint),
               "and that access point is among those heard");
    }

    /// <summary>The borrowing service's decisions: Windows keeps the card until an iPhone needs it.</summary>
    private static void Borrowing()
    {
        var now = new DateTime(2026, 12, 14, 12, 0, 0, DateTimeKind.Utc);
        var wanted = new LinkWanted(false);
        var appRuns = true;
        var programs = new ScriptedPrograms();
        var card = new ScriptedCard();
        LinkStatus last = new("none");
        var service = new BorrowService(programs, card, @"C:\stand-in\axprobe.inf",
                                        () => wanted = appRuns ? wanted with { Alive = now } : wanted,
                                        status => last = status, now: () => now);
        void Run(double seconds)
        {
            for (var elapsed = 0.0; elapsed < seconds; elapsed += 0.2)
            {
                now = now.AddSeconds(0.2);
                service.Tick();
            }
        }
        void Hears(int dbm) => programs.Watchers[^1].Says($"AIRDROP {dbm}");
        int Takes() => card.Calls.Count(call => call.StartsWith("take", StringComparison.Ordinal));
        void Ready()
        {
            programs.Radios[^1].Says("RADIO_READY");
            Run(1);
        }

        Run(2);
        Expect(programs.Radios.Count == 1 && programs.Watchers.Count == 0 && card.Calls.Count == 0 && last.State == LinkStates.Off,
               $"off: the memory is held, the card stays with Windows ({last.State})");
        wanted = wanted with { On = true };
        Run(2);
        Expect(programs.Watchers.Count == 1 && card.Calls.Count == 0 && last.State == LinkStates.Armed,
               $"on: it listens for an iPhone, the card stays with Windows ({last.State})");
        Hears(-85);
        Run(1);
        Expect(Takes() == 0, "a phone too far away changes nothing");

        // A photo from the iPhone.
        Hears(-45);
        Run(1);
        Expect(Takes() == 1 && last.State == LinkStates.Taking && programs.Awdls.Count == 0, "a phone opens AirDrop: the card is borrowed");
        Ready();
        Expect(programs.Awdls.Count == 1 && last.State == LinkStates.Ready, $"the card is ready: AirDrop starts ({last.State})");
        wanted = wanted with { Busy = true };
        Run(60);
        Expect(card.Now == CardHolder.Axdrop, "a transfer under way keeps the card");
        var stoppedFirst = false;
        card.OnGiveBack = () => stoppedFirst = programs.Awdls[^1].Stopped && !programs.Radios[0].Stopped;
        wanted = wanted with { Busy = false, Done = 1 };
        Hears(-45);
        Run(4);
        Expect(card.Now == CardHolder.Wifi && stoppedFirst && programs.Radios.Count == 1,
               "the file is in: AirDrop is stopped, the radio program lets the card go and stays");
        Hears(-45);
        Run(3);
        Hears(-45);
        Run(3);
        Expect(Takes() == 1 && last.State == LinkStates.Armed, $"the sheet still open on the phone is not a new request ({last.State})");
        Run(6);
        Hears(-60);
        Run(1);
        Expect(Takes() == 2, "AirDrop opened again: borrowed again");

        // Nothing is sent, and the phone goes away.
        Ready();
        Run(25);
        Expect(card.Now == CardHolder.Wifi, "nothing sent and the phone gone: the card goes back");
        Run(8);
        Hears(-62);
        Run(1);
        Expect(Takes() == 2, "after a borrowing for nothing, a phone farther off is left alone for a while");
        Hears(-50);
        Run(1);
        Expect(Takes() == 3, "a phone right by the PC is not");

        // The radio program's own count of frames says a file is moving.
        Ready();
        for (var report = 1; report <= 8; report++)
        {
            programs.Radios[^1].Says($"[radio] alinan 900, iletilen {report * 400}, kaybedilen 0");
            Run(5);
        }
        Expect(card.Now == CardHolder.Axdrop, "frames keep arriving: the card is kept");
        Run(30);
        Expect(card.Now == CardHolder.Wifi, "they stop: it goes back");

        // Sending: asked for from the window.
        Run(6);
        wanted = wanted with { Send = 1 };
        Run(1);
        Ready();
        Run(60);
        Expect(card.Now == CardHolder.Axdrop, "asked to send: the card is borrowed and waits for a phone to be picked");
        programs.Awdls[^1].OnStop = null;
        var radios = programs.Radios.Count;
        Run(35);
        Expect(card.Now == CardHolder.Wifi, "nobody picked: it goes back");
        Run(2);
        Expect(programs.Radios.Count == radios + 1 && programs.Radios[radios - 1].Stopped,
               "a radio program that does not let the card go is ended and started again");

        // Nothing without the window, which is what receives.
        appRuns = false;
        Run(25);
        var before = Takes();
        Run(3);
        Expect(Takes() == before && programs.Watchers[^1].Stopped && last.State == LinkStates.Off,
               $"the app is gone: no listening, no borrowing ({last.State})");
        appRuns = true;
        Run(3);
        Expect(last.State == LinkStates.Armed, "the app is back: listening again");

        // Never longer than the limit.
        wanted = wanted with { Send = 2 };
        Run(1);
        Ready();
        wanted = wanted with { Busy = true };
        Run(BorrowService.Longest.TotalSeconds + 2);
        Expect(card.Now == CardHolder.Wifi, "a transfer that never ends does not keep the internet away for good");
        wanted = wanted with { Busy = false };

        // The card does not get ready; then it cannot be given back.
        Run(8);
        wanted = wanted with { Send = 3 };
        Run(65);
        Expect(card.Now == CardHolder.Wifi && last.State == LinkStates.Waiting && last.Reason == "card",
               $"not ready in a minute: given back, and it waits ({last.Reason})");
        wanted = wanted with { Retry = 1 };
        Run(2);
        wanted = wanted with { Send = 4 };
        card.GiveBackFails = "no";
        Run(65);
        Expect(last.State == LinkStates.WifiLeftOff, $"it cannot be given back: said so ({last.State})");
        card.GiveBackFails = null;
        Run(65);
        Expect(card.Now == CardHolder.Wifi, "and it is tried again");

        // The PC sleeps while the card is borrowed; the service stops.
        wanted = wanted with { Retry = 2 };
        Run(3);
        wanted = wanted with { Send = 5 };
        Run(1);
        Ready();
        now = now.AddMinutes(20);
        Run(1);
        Expect(card.Now == CardHolder.Wifi, "after sleep the card is Windows' again");
        Run(3);
        wanted = wanted with { Send = 6 };
        Run(1);
        service.Close();
        Expect(card.Now == CardHolder.Wifi && programs.Radios[^1].Stopped && last.State == LinkStates.Off,
               "closing the service gives Wi-Fi back");
    }

    /// <summary>How the window reads the service, and what it asks of it.</summary>
    private static void ServiceWindow(Application app, string folder)
    {
        Directory.CreateDirectory(folder);
        var status = Path.Combine(folder, LinkStatus.FileName);
        var wantedPath = Path.Combine(folder, "link.json");
        File.Delete(status);
        File.Delete(wantedPath);
        Expect(LinkWanted.TryRead(wantedPath) is { On: false }, "no request yet: nothing is wanted");
        using (new FileStream(wantedPath, FileMode.Create, FileAccess.Write, FileShare.None))
            Expect(LinkWanted.TryRead(wantedPath) is null, "a request being written is not taken for a refusal");
        File.Delete(wantedPath);
        var now = DateTime.UtcNow;
        var started = 0;
        var card = new ScriptedCard();
        var control = new LinkControl(null, card, status, wantedPath, () => started++, () => now);
        void Say(string state, string reason = "", bool shared = true, bool? bluetooth = true, DateTime? retry = null)
        {
            new LinkStatus(state, reason, 6, shared, false, bluetooth, retry) { Beat = now }.Write(status);
            control.Look();
        }

        Expect(control.Phase == RadioPhase.Off && !control.Wanted && control.KeepsWifi, "before the service says anything: off");
        control.Start();
        Expect(LinkWanted.Read(wantedPath) is { On: true, Retry: 0 } && control.Phase == RadioPhase.Starting && started == 1,
               "turned on with no service answering: it is written down and the service is started");
        Say(LinkStates.Armed);
        Expect(control.Phase == RadioPhase.Off && control.Armed, "waiting for a phone: ready, with the internet untouched");
        control.Reach();
        control.Transfers(busy: true, finished: false);
        control.Transfers(busy: false, finished: true);
        Expect(LinkWanted.Read(wantedPath) is { On: true, Send: 1, Busy: false, Done: 1 } && LinkWanted.Read(wantedPath).Alive == now,
               "sending, and a finished transfer, are written for the service");
        Say(LinkStates.Ready);
        Expect(control.Phase == RadioPhase.Running && control.NetworkLine.Contains("paused"),
               $"the card is borrowed: \"{control.NetworkLine}\"");
        Say(LinkStates.Taking);
        Expect(control.Phase == RadioPhase.TakingCard, "the card is moving");
        Say(LinkStates.Online);
        Expect(control.Phase == RadioPhase.Running && control.NetworkLine.Contains("carries on"),
               $"online on a shared channel: \"{control.NetworkLine}\"");
        Say(LinkStates.Online, shared: false, bluetooth: false);
        Expect(control.Warning.Contains("Bluetooth is off") && control.NetworkLine.Contains("pauses it briefly"),
               "split and Bluetooth off: it says what that costs");
        Say(LinkStates.Waiting, "wrong password", retry: now.AddMinutes(5));
        Expect(control.Phase == RadioPhase.Failed && control.LastLine.StartsWith("The saved password did not work.", StringComparison.Ordinal)
               && control.LastLine.Contains("about 5 min"), $"why it waits: \"{control.LastLine}\"");
        control.Start();
        Expect(LinkWanted.Read(wantedPath) is { On: true, Retry: 1 }, "try again: the service is told to try now");
        control.Retire();
        Expect(LinkWanted.Read(wantedPath) is { On: false } && !control.Wanted, "quitting: nothing goes on without the app");
        Say(LinkStates.Releasing);
        Expect(control.Phase == RadioPhase.GivingBack, "while the card goes back, the app waits");
        Say(LinkStates.Off);
        Expect(control.Phase == RadioPhase.Off, "off");

        control.Start();
        now = now.AddSeconds(45);
        card.Now = CardHolder.Axdrop;
        control.Look();
        Expect(control.Phase == RadioPhase.WifiLeftOff, "the service died holding the card: Wi-Fi is said to be off");
        card.Now = CardHolder.Wifi;
        control.Look();
        Expect(control.Phase == RadioPhase.Failed && control.LastLine.Contains("does not start") && started > 1,
               $"it does not come back: \"{control.LastLine}\"");

        // The window with the service behind it.
        var world = Stage.NewWorld(app.Dispatcher);
        world.Radio.KeepsWifi = true;
        world.Radio.SwapsCard = true;
        var view = Show(world);
        var model = world.Model;
        Expect(model.SwitchLabel == "AirDrop" && model.PanelTitle == "AirDrop is off" && model.PanelActionLabel == "Turn AirDrop on"
               && !model.PanelAsksWindows && model.PanelBody.Contains("pauses only during a transfer"),
               $"off, installed: \"{model.PanelBody}\"");
        var saved = 0;
        world.Settings.Save = () => saved++;
        Expect(Press(view, "AirDrop") && world.Radio.Starts == 1 && world.Settings.On && model.RadioOn,
               "the switch turns AirDrop on and remembers it");
        world.Radio.Become(RadioPhase.Failed, "The Wi-Fi connection was lost.");
        Expect(model.RadioOn && model.PanelTitle == "AirDrop is not on right now"
               && model.PanelBody == "The Wi-Fi connection was lost. Your internet is not affected.",
               $"a failed try keeps the switch on and says the internet is fine: \"{model.PanelBody}\"");
        Expect(Press(view, "AirDrop") && !world.Settings.On && !model.RadioOn && saved == 1, "the switch off is remembered too");
        world.Radio.NetworkLine = "Internet on.";
        world.Radio.Warning = "Bluetooth is off.";
        world.Radio.Become(RadioPhase.Running);
        world.Engine.Say(new { @event = "link", up = true });
        world.Engine.Say(new { @event = "receiving", on = true });
        Expect(model.NetworkLine == "Internet on." && model.Notices.Contains("Bluetooth is off.")
               && model.NobodyTitle == "Ready to receive" && model.NobodyBody.Contains("STUDY-PC"),
               $"on: the header says the internet is on, and the empty table says what to do: \"{model.NobodyBody}\"");

        world.Desk.Opened.Clear();
        world.Settings.OpenArrivals = true;
        var shelf = Path.Combine(Path.GetTempPath(), "axdrop-check-files");
        Directory.CreateDirectory(shelf);
        world.Engine.Say(Ask("r1", "Stand-in iPhone", "iPhone14,2", waits: false));
        world.Engine.Say(new { @event = "stored", id = "r1", folder = shelf, names = new[] { "IMG_9.jpg" } });
        Expect(world.Desk.Opened.Contains("open " + Path.Combine(shelf, "IMG_9.jpg")), "with the setting on, a photo opens as it arrives");
        world.Desk.Opened.Clear();
        world.Engine.Say(Ask("r2", "Stand-in iPhone", "iPhone14,2", waits: false));
        world.Engine.Say(new { @event = "stored", id = "r2", folder = shelf, names = new[] { "setup.exe" } });
        Expect(world.Desk.Opened.Count == 0, "but nothing that could run ever opens by itself");
        model.StartWithWindows = true;
        Expect(world.Desk.StartsWithWindows && model.StartWithWindows && model.IsInstalled, "start with Windows is set on the desk");
        File.Delete(status);
        File.Delete(wantedPath);
    }

    /// <summary>The same screens in Turkish.</summary>
    private static void Turkish(Application app)
    {
        L.Turkish = true;
        try
        {
            var world = Stage.NewWorld(app.Dispatcher);
            world.Radio.KeepsWifi = true;
            var model = world.Model;
            Expect(model.PanelTitle == "AirDrop kapalı" && model.PanelActionLabel == "AirDrop'u aç",
                   $"Turkish, off: \"{model.PanelTitle}\" / \"{model.PanelActionLabel}\"");
            world.Engine.Say(new { @event = "link", up = true });
            world.Engine.Say(Ask("r1", "iPhone'um", "iPhone14,2"));
            Expect(model.Incoming[0].Headline == "iPhone'um sana bir fotoğraf göndermek istiyor"
                   && model.Incoming[0].AlwaysLabel == "iPhone'um cihazını hep kabul et",
                   $"Turkish request: \"{model.Incoming[0].Headline}\"");
            Expect(Words.Things(["a.jpg", "b.heic"]) == "2 fotoğraf" && Words.Things(["a.mov", "b.jpg"]) == "2 fotoğraf ve video"
                   && Words.Things([], 2) == "2 bağlantı" && Words.Progress(0.5, 2 * 1024 * 1024) == "2,0 MB içinde %50",
                   "Turkish counts and progress");
            Expect(LinkControl.Why("wrong password") == "Kayıtlı Wi-Fi şifresi kabul edilmedi.", "Turkish reasons");
        }
        finally
        {
            L.Turkish = false;
        }
    }

    /// <summary>Another copy of axdrop in the middle of moving the card.</summary>
    private sealed class Hold : IDisposable
    {
        private readonly ManualResetEventSlim _held = new(), _release = new();
        private readonly Thread _thread;

        public Hold()
        {
            _thread = new Thread(() =>
            {
                using var held = WifiCard.Lock(TimeSpan.FromSeconds(5));
                _held.Set();
                _release.Wait();
            });
            _thread.Start();
            _held.Wait();
        }

        public void Dispose()
        {
            _release.Set();
            _thread.Join();
        }
    }

    private static void Supervisor(string logs)
    {
        // Ping stands in for both daemons: it runs until interrupted, and says so when it is.
        var ping = Path.Combine(Environment.SystemDirectory, "ping.exe");
        Daemon Forever(string name) => new(name, ping, ["-t", "127.0.0.1"]);

        (int Code, double Seconds, string Ended) Supervised(int owner, Daemon radio, Daemon awdl, Action<EventWaitHandle> during,
                                                            ICard? card = null, string? where = null, TimeSpan? cardWait = null)
        {
            var folder = where ?? logs;
            var name = $"axdrop-check-{Environment.ProcessId}-{Guid.NewGuid():N}";
            using var stop = new EventWaitHandle(false, EventResetMode.ManualReset, @"Local\" + name);
            var clock = Stopwatch.StartNew();
            var run = Task.Run(() => RadioSupervisor.Supervise(owner, name, radio, awdl, folder, card, @"C:\stand-in\axprobe.inf",
                                                               cardWait));
            during(stop);
            var code = run.Wait(TimeSpan.FromSeconds(30)) ? run.Result : -1;
            var status = Path.Combine(folder, RadioSupervisor.StatusFile);
            return (code, clock.Elapsed.TotalSeconds, File.Exists(status) ? File.ReadAllText(status) : "");
        }

        var asked = Supervised(Environment.ProcessId, Forever("radio"), Forever("awdld"), stop =>
        {
            Thread.Sleep(2500);
            stop.Set();
        });
        var said = File.ReadAllText(Path.Combine(logs, "awdld.log"));
        Expect(asked.Code == 0 && asked.Ended.Contains("stopped") && said.Contains("Reply from"),
               $"asked to stop -> both daemons end, exit {asked.Code}, their output is in the logs");
        Expect(said.Contains("Control-C") && asked.Seconds < 2.5 + 4,
               $"they are interrupted the way Ctrl+C does, not killed: stopped {asked.Seconds - 2.5:0.0} s after the request");
        Expect(Process.GetProcessesByName("PING").Length == 0, "no daemon is left running");

        // A daemon that says one line with a dash in it on its error stream, then stays.
        var dashed = $"up {(char)0x2014} ready";
        var speaker = new Daemon("radio", Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe"),
        [
            "-NoProfile", "-Command",
            "$e = [Console]::OpenStandardError(); $b = [Text.Encoding]::UTF8.GetBytes(\"" + dashed + "`n\"); "
            + "$e.Write($b, 0, $b.Length); $e.Flush(); Start-Sleep 30",
        ]);
        var spoken = Supervised(Environment.ProcessId, speaker, Forever("awdld"), stop =>
        {
            // PowerShell takes its time to start on a busy machine: wait for the line, not for a clock.
            var waited = Stopwatch.StartNew();
            while (waited.Elapsed.TotalSeconds < 25 && !Written(Path.Combine(logs, "radio.log")).Contains(dashed))
                Thread.Sleep(200);
            stop.Set();
        });
        Expect(spoken.Code == 0 && File.ReadAllText(Path.Combine(logs, "radio.log")).Contains(dashed),
               "what a daemon writes to its error stream in UTF-8 is in its log as written");

        var died = Supervised(Environment.ProcessId, new Daemon("radio", ping, ["-n", "1", "127.0.0.1"]), Forever("awdld"), _ => { });
        Expect(died.Code == 3 && died.Ended.Contains("radio"), $"a daemon ends by itself -> exit {died.Code}, the status names it, the other is stopped");

        using var owner = Process.Start(new ProcessStartInfo(ping, "-n 3 127.0.0.1") { CreateNoWindow = true, UseShellExecute = false })!;
        var orphaned = Supervised(owner.Id, Forever("radio"), Forever("awdld"), _ => { });
        Expect(orphaned.Code == 0 && orphaned.Ended.Contains("owner"), $"the app is gone -> the daemons are stopped, exit {orphaned.Code}");

        var missing = Supervised(Environment.ProcessId, new Daemon("radio", Path.Combine(logs, "no-such.exe"), []), Forever("awdld"), _ => { });
        Expect(missing.Code == 3 && missing.Ended.Contains("launch"), $"a daemon that cannot be started -> exit {missing.Code}, nothing left running");
        Expect(Process.GetProcessesByName("PING").Length == 0, "and again no daemon is left running");

        // The Wi-Fi card: taken before the daemons start, given back once both have ended.
        static string Field(string json, string name) =>
            json.Length > 0 && JsonDocument.Parse(json).RootElement.TryGetProperty(name, out var value) ? value.GetString() ?? "" : "";
        const string inf = @"C:\stand-in\axprobe.inf";
        var card = new ScriptedCard();
        var stillRunning = -1;
        card.OnGiveBack = () => stillRunning = Process.GetProcessesByName("PING").Length;
        var handed = Supervised(Environment.ProcessId, Forever("radio"), Forever("awdld"), stop =>
        {
            Thread.Sleep(1500);
            stop.Set();
        }, card);
        Expect(handed.Code == 0 && card.Calls.SequenceEqual([$"take {inf}", "give back"]) && Field(handed.Ended, "step") == "done"
               && Field(handed.Ended, "wifi") == "back" && card.Now == CardHolder.Wifi,
               $"asked to stop -> the card is taken first and given back last: {string.Join(", ", card.Calls)}, wifi {Field(handed.Ended, "wifi")}");
        Expect(stillRunning == 0, $"the card is given back only after both daemons have ended ({stillRunning} still running then)");

        // A daemon that does not take Ctrl+C is killed, and only then is the card given back.
        var stubborn = Path.Combine(logs, "stubborn.pid");
        File.Delete(stubborn);
        var deaf = new Daemon("radio", Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe"),
        [
            "-NoProfile", "-Command",
            $"[Console]::TreatControlCAsInput = $true; Set-Content '{stubborn}' $PID; Start-Sleep 60",
        ]);
        card = new ScriptedCard();
        var deafAlive = true;
        card.OnGiveBack = () =>
        {
            try { deafAlive = !Process.GetProcessById(int.Parse(File.ReadAllText(stubborn).Trim())).HasExited; }
            catch (Exception error) when (error is ArgumentException or IOException or FormatException) { deafAlive = false; }
        };
        var killed = Supervised(Environment.ProcessId, deaf, Forever("awdld"), stop =>
        {
            var waited = Stopwatch.StartNew();
            while (waited.Elapsed.TotalSeconds < 25 && !File.Exists(stubborn)) Thread.Sleep(200);
            stop.Set();
        }, card);
        Expect(killed.Code == 0 && card.Calls.LastOrDefault() == "give back" && !deafAlive,
               $"a daemon deaf to Ctrl+C is killed first, then the card is given back (it was {(deafAlive ? "still running" : "gone")})");

        // The card cannot be taken: nothing is started, and Wi-Fi was never off.
        var untaken = Path.Combine(logs, "untaken");
        if (Directory.Exists(untaken)) Directory.Delete(untaken, recursive: true);
        Directory.CreateDirectory(untaken);
        card = new ScriptedCard { TakeFails = "The Wi-Fi card was not found." };
        var refused = Supervised(Environment.ProcessId, Forever("radio"), Forever("awdld"), _ => { }, card, untaken);
        Expect(refused.Code == 4 && Field(refused.Ended, "ended") == "card" && Field(refused.Ended, "why") == "The Wi-Fi card was not found."
               && card.Calls.SequenceEqual([$"take {inf}"]) && card.Now == CardHolder.Wifi
               && !File.Exists(Path.Combine(untaken, "radio.log")),
               $"the card cannot be taken -> exit {refused.Code}, no daemon started, Wi-Fi untouched: \"{Field(refused.Ended, "why")}\"");

        // The card cannot be given back.
        card = new ScriptedCard { GiveBackFails = "Windows wants a restart to finish giving Wi-Fi back." };
        var stuck = Supervised(Environment.ProcessId, Forever("radio"), Forever("awdld"), stop =>
        {
            Thread.Sleep(1500);
            stop.Set();
        }, card);
        Expect(stuck.Code == 5 && Field(stuck.Ended, "wifi") == "off"
               && Field(stuck.Ended, "why") == "Windows wants a restart to finish giving Wi-Fi back.",
               $"the card cannot be given back -> exit {stuck.Code}, wifi {Field(stuck.Ended, "wifi")}: \"{Field(stuck.Ended, "why")}\"");

        // The app is gone: Wi-Fi comes back all the same.
        using var gone = Process.Start(new ProcessStartInfo(ping, "-n 3 127.0.0.1") { CreateNoWindow = true, UseShellExecute = false })!;
        card = new ScriptedCard();
        var left = Supervised(gone.Id, Forever("radio"), Forever("awdld"), _ => { }, card);
        Expect(left.Code == 0 && Field(left.Ended, "ended") == "owner" && card.Calls.LastOrDefault() == "give back"
               && Field(left.Ended, "wifi") == "back", "the app is gone -> the daemons stop and Wi-Fi is given back");

        // Run from a clone of the repository: no card is touched.
        var plain = Supervised(Environment.ProcessId, Forever("radio"), Forever("awdld"), stop =>
        {
            Thread.Sleep(1500);
            stop.Set();
        });
        Expect(plain.Code == 0 && Field(plain.Ended, "wifi") == "untouched", "without a card to move, Wi-Fi is left untouched");
        Expect(Process.GetProcessesByName("PING").Length == 0, "and no daemon is left running after the card checks");

        // The radio program is staged: it starts alone, the card is moved once it holds its memory,
        // and the AWDL daemon starts once the radio program serves the card.
        var powershell = Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe");
        string Folder(string name)
        {
            var path = Path.Combine(logs, name);
            if (Directory.Exists(path)) Directory.Delete(path, recursive: true);
            return Directory.CreateDirectory(path).FullName;
        }
        Daemon Staged(string pidFile, string script) => new("radio", powershell,
            ["-NoProfile", "-Command", $"Set-Content '{pidFile}' $PID; {script}"], RadioSupervisor.MemoryLine, RadioSupervisor.ReadyLine);
        bool Gone(string pidFile)
        {
            try { return Process.GetProcessById(int.Parse(File.ReadAllText(pidFile).Trim())).HasExited; }
            catch (Exception error) when (error is ArgumentException or IOException or FormatException) { return true; }
        }
        const string slow = "[Console]::Out.WriteLine('MEMORY_READY'); Start-Sleep 2; [Console]::Out.WriteLine('RADIO_READY'); Start-Sleep 60";

        var steps = Folder("staged");
        card = new ScriptedCard();
        var atTake = "";
        card.OnTake = () => atTake = Written(Path.Combine(steps, "radio.log")) + (File.Exists(Path.Combine(steps, "awdld.log")) ? " AWDLD" : "");
        var atAwdld = "";
        var ordered = Supervised(Environment.ProcessId, Staged(Path.Combine(steps, "radio.pid"), slow), Forever("awdld"), stop =>
        {
            var waited = Stopwatch.StartNew();
            while (waited.Elapsed.TotalSeconds < 40 && !File.Exists(Path.Combine(steps, "awdld.log"))) Thread.Sleep(50);
            atAwdld = Written(Path.Combine(steps, "radio.log"));
            stop.Set();
        }, card, steps);
        Expect(ordered.Code == 0 && atTake.Contains("MEMORY_READY") && !atTake.Contains("RADIO_READY") && !atTake.Contains("AWDLD")
               && atAwdld.Contains("RADIO_READY") && card.Calls.SequenceEqual([$"take {inf}", "give back"]) && Gone(Path.Combine(steps, "radio.pid")),
               $"staged: the card is taken after the radio holds its memory (not before, not after it serves), the AWDL daemon starts after it serves, exit {ordered.Code}");

        steps = Folder("staged-refused");
        card = new ScriptedCard { TakeFails = "The Wi-Fi card was not found." };
        var stagedRefused = Supervised(Environment.ProcessId, Staged(Path.Combine(steps, "radio.pid"), slow), Forever("awdld"), _ => { }, card, steps);
        Expect(stagedRefused.Code == 4 && Field(stagedRefused.Ended, "ended") == "card" && Gone(Path.Combine(steps, "radio.pid"))
               && !File.Exists(Path.Combine(steps, "awdld.log")) && card.Calls.SequenceEqual([$"take {inf}"]),
               $"staged: the card cannot be taken -> the radio program that was started ahead is stopped, no AWDL daemon, exit {stagedRefused.Code}");

        steps = Folder("staged-no-memory");
        card = new ScriptedCard();
        var noMemory = Supervised(Environment.ProcessId, Staged(Path.Combine(steps, "radio.pid"), "exit 1"), Forever("awdld"), _ => { }, card, steps);
        Expect(noMemory.Code == 3 && Field(noMemory.Ended, "ended") == "radio" && card.Calls.Count == 0 && Field(noMemory.Ended, "wifi") == "back"
               && !File.Exists(Path.Combine(steps, "awdld.log")),
               $"staged: the radio program ends before it holds its memory -> the card is never moved, exit {noMemory.Code}");

        // The elevated copy that the app starts moves the card in an installed copy only.
        var installedRoot = Directory.CreateDirectory(Path.Combine(logs, "installed-copy")).FullName;
        var (installedCard, installedInf) = RadioSupervisor.CardFor(installedRoot);
        var (cloneCard, cloneInf) = RadioSupervisor.CardFor(Repo.Find()!);
        Expect(installedCard is WindowsCard && installedInf == WifiCard.PackageInf(installedRoot)
               && cloneCard is null && cloneInf == "",
               "the radio's copy moves the card from an installed copy, and leaves it from a clone");

        // Windows fails in a way other than a CardException: the card still ends with Wi-Fi, or says it did not.
        card = new ScriptedCard { Breaks = new IOException("pnputil could not be started") };
        var broken = Supervised(Environment.ProcessId, Forever("radio"), Forever("awdld"), _ => { }, card, untaken);
        Expect(broken.Code == 4 && Field(broken.Ended, "ended") == "card" && Field(broken.Ended, "why").Contains("pnputil could not be started"),
               $"taking the card breaks -> exit {broken.Code}, nothing started: \"{Field(broken.Ended, "why")}\"");
        var breaksLater = new ScriptedCard();
        var cut = Supervised(Environment.ProcessId, Forever("radio"), Forever("awdld"), stop =>
        {
            Thread.Sleep(1500);
            breaksLater.Breaks = new System.Xml.XmlException("not XML");
            stop.Set();
        }, breaksLater);
        Expect(cut.Code == 5 && Field(cut.Ended, "step") == "done" && Field(cut.Ended, "wifi") == "off",
               $"giving the card back breaks -> exit {cut.Code}, wifi {Field(cut.Ended, "wifi")}: \"{Field(cut.Ended, "why")}\"");

        // Two copies never move the card at once: one that finds the card being moved waits, then gives up.
        using (var other = new Hold())
        {
            card = new ScriptedCard();
            var busy = Supervised(Environment.ProcessId, Forever("radio"), Forever("awdld"), _ => { }, card, untaken,
                                  TimeSpan.FromSeconds(1));
            Expect(busy.Code == 4 && card.Calls.Count == 0
                   && Field(busy.Ended, "why") == "Another axdrop is still moving the Wi-Fi card. Try again in a moment.",
                   $"another copy is moving the card -> this one does not touch it: \"{Field(busy.Ended, "why")}\"");
        }
        Expect(Process.GetProcessesByName("PING").Length == 0, "and no daemon is left running after the broken cards");

        var noRepo = new EngineProcess(System.Windows.Threading.Dispatcher.CurrentDispatcher, null, []);
        string? why = null;
        noRepo.Stopped += (reason, _) => why = reason;
        noRepo.Start("x", Path.GetTempPath(), true);
        Expect(why == "no_engine", "an app that cannot find its engine says so and starts nothing");
    }
}
