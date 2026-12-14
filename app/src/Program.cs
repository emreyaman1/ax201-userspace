using System.IO;
using System.Windows;
using System.Windows.Threading;
using Axdrop.Engine;
using Axdrop.Model;
using Axdrop.Radio;
using Axdrop.Shell;
using Axdrop.Theme;
using Axdrop.Views;

namespace Axdrop;

public static class Program
{
    private const string OnlyOne = @"Local\axdrop-app";
    private const string ShowSignal = @"Local\axdrop-show";
    /// <summary>What follows this on the command line goes to the engine, for a
    /// test without a radio: --engine --loopback --peer [::1]:8772</summary>
    private const string EngineFlag = "--engine";
    /// <summary>Start in the notification area, with no window: how Windows starts it at sign-in.</summary>
    public const string BackgroundFlag = "--background";

    [STAThread]
    public static int Main(string[] args) => args switch
    {
        [LinkHost.Flag] => LinkHost.Run(),
        [RadioSupervisor.Flag, .. var rest] => RadioSupervisor.Run(rest),
        [Dev.Stage.Flag, .. var rest] => Dev.Stage.Run(rest),
        [Dev.Drive.Flag, .. var rest] => Dev.Drive.Run(rest),
        [Dev.Checks.Flag, .. var rest] => Dev.Checks.Run(rest),
        [WifiCard.GiveBackFlag] => WifiCard.GiveBackNow(new WindowsCard(), RadioSupervisor.LogFolder),
        _ => RunApp(args),
    };

    /// <summary>The styles every window and every render shares.</summary>
    public static ThemeService Dress(Application app)
    {
        app.Resources.MergedDictionaries.Add((ResourceDictionary)Application.LoadComponent(
            new Uri("/axdrop;component/src/theme/controls.xaml", UriKind.Relative)));
        return new ThemeService(app.Resources, app.Dispatcher);
    }

    private static int RunApp(string[] args)
    {
        using var only = new Mutex(true, OnlyOne, out var first);
        using var show = new EventWaitHandle(false, EventResetMode.AutoReset, ShowSignal);
        var background = args.Contains(BackgroundFlag);
        if (!first)
        {
            // Already running, perhaps with its window closed: bring that one up.
            if (!background) show.Set();
            return 0;
        }

        var app = new Application { ShutdownMode = ShutdownMode.OnExplicitShutdown };
        app.DispatcherUnhandledException += OnCrash;
        var theme = Dress(app);
        theme.Watch();

        var engineArguments = args.SkipWhile(argument => argument != EngineFlag).Skip(1).ToList();
        var repo = Repo.Find();
        var settings = SettingsStore.Load();
        var engine = new EngineProcess(app.Dispatcher, repo, engineArguments);
        // An installed copy has the service, which keeps the internet on; a clone
        // moves nothing and runs the radio as its scripts left it.
        IRadio radio = repo is not null && !Repo.IsSourceTree(repo)
            ? new LinkControl(app.Dispatcher, new WindowsCard())
            : new RadioControl(app.Dispatcher, repo);
        var model = new TableModel(engine, radio, new Desk(app.Dispatcher), settings);
        var window = new MainWindow(model, theme, settings);
        Tray? icon = null;
        var leaving = new Leaving(radio, () =>
        {
            radio.Retire();
            window.Quitting = true;
            window.Close();
            app.Shutdown();
        }, (text, press) => icon?.Say(text, press), window.Surface);
        // Windows signing out or shutting down: Wi-Fi goes back to Windows first.
        app.SessionEnding += (_, _) => radio.Retire();
        using var tray = new Tray(window, () =>
        {
            // The window goes at once; the app may stay in the notification area until Wi-Fi is back.
            window.Hide();
            leaving.Quit();
        }, model);
        icon = tray;
        window.Closed += (_, _) => app.Shutdown();
        window.WentToTray += () =>
        {
            if (settings.TrayNoticeShown) return;
            settings.TrayNoticeShown = true;
            settings.Save();
            tray.Say(L.T("axdrop is still receiving. Open it or quit it from this icon.",
                         "axdrop almaya devam ediyor. Açmak ya da kapatmak için bu simgeyi kullanın."));
        };
        var requests = new RequestWindow(model, () => window.IsActive);
        window.Activated += (_, _) => requests.Reconsider();
        window.Deactivated += (_, _) => requests.Reconsider();
        model.Attention += headline =>
        {
            if (!window.IsActive && !requests.Announce()) tray.Say(headline);
        };
        model.Arrived += arrival =>
        {
            if (!window.IsActive && !requests.Announce(arrival))
                tray.Say(arrival.Headline, () => arrival.Press?.Execute(null));
        };

        var waiting = new Thread(() =>
        {
            while (show.WaitOne()) app.Dispatcher.BeginInvoke(window.Surface);
        })
        {
            IsBackground = true, Name = "show",
        };
        waiting.Start();

        model.StartTheEngine();
        if (radio.KeepsWifi)
        {
            // What the person last chose with the switch: AirDrop comes on by itself.
            if (settings.On) radio.Start();
            else radio.Stop();
        }
        if (!background) window.Show();
        app.Run();
        engine.Stop();
        radio.Stop();
        return 0;
    }

    private static void OnCrash(object sender, DispatcherUnhandledExceptionEventArgs e)
    {
        var report = Path.Combine(Repo.DataFolder, "crash.log");
        File.AppendAllText(report, $"{DateTime.Now:u}\n{e.Exception}\n\n");
        MessageBox.Show(L.T($"axdrop has to close because of an error. What happened is written in\n{report}",
                            $"axdrop bir hata yüzünden kapanmak zorunda. Ayrıntı şu dosyada:\n{report}"),
                        "axdrop", MessageBoxButton.OK, MessageBoxImage.Error);
    }
}
