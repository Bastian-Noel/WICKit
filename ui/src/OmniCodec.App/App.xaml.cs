using Microsoft.UI.Xaml;
using OmniCodec.Core;

namespace OmniCodec.App;

public partial class App : Application
{
    private MainWindow? _window;

    public App()
    {
        InitializeComponent();
        UnhandledException += (_, e) =>
        {
            // Last resort: keep the window alive and show the error instead of closing silently.
            e.Handled = true;
            _window?.ShowGlobalError(e.Exception?.Message ?? e.Message);
        };
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        var commandLine = Environment.GetCommandLineArgs().Skip(1).ToArray();
        if (SilentRequest.IsRequested(commandLine))
        {
            _ = RunSilentAsync(commandLine);
            return;
        }
        _window = new MainWindow();
        _window.Closed += (_, _) => AppState.Current.Cleanup();
        _window.Activate();
        // Single-file build with no runtime installed yet: extract the embedded package in the background
        // so that the first status read does not wait for it.
        var state = AppState.Current;
        _ = Task.Run(() => EmbeddedPackage.DeleteLeftovers());
        if (state.EmbeddedManifest is not null && CliLocator.Locate(state.Settings.CliPath, state.AppDirectory) is null)
            _ = Task.Run(state.ExtractedPackage);
    }

    /// <summary>Silent mode (docs/INSTALLER.md §10.1): no window; runtime install (+ app in Installer mode) then
    /// format registration, in one elevated batch; exit code 0 / 1 (failure) / 2 (bad arguments). A short log goes
    /// to %TEMP%\OmniCodec-install.log for the person or tool that ran it.</summary>
    private static async Task RunSilentAsync(string[] args)
    {
        var state = AppState.Current;
        var log = new List<string> { $"{DateTime.Now:s} OmniCodec.exe {string.Join(' ', args)}" };
        int code;
        try
        {
            var request = SilentRequest.Parse(args);
            var package = state.ExtractedPackage()
                          ?? throw new InvalidOperationException(state.EmbeddedPackageError ?? "cet exe ne contient pas de paquet d'installation");
            var results = await state.RunWriteAsync(request.Commands(package.Directory, Environment.ProcessPath!), null);
            foreach (var r in results)
                log.Add($"{(r.Success ? "ok" : "ÉCHEC")} : {r.Report?.Message ?? r.Message}");
            code = results.Count == 2 && results.All(r => r.Success) ? SilentRequest.ExitOk : SilentRequest.ExitFailed;
        }
        catch (ArgumentException e)
        {
            log.Add("arguments : " + e.Message);
            log.Add("usage : OmniCodec.exe --install [--portable] --silent [--modules heif,web] [--ext +.jxl,-.flif]");
            code = SilentRequest.ExitBadArguments;
        }
        catch (Exception e)
        {
            log.Add("échec : " + e.Message);
            code = SilentRequest.ExitFailed;
        }
        log.Add("code de sortie : " + code);
        try { File.AppendAllLines(Path.Combine(Path.GetTempPath(), "OmniCodec-install.log"), log); } catch (IOException) { }
        state.Cleanup();
        Environment.Exit(code);
    }
}
