using OmniCodec.Core;

namespace OmniCodec.App;

/// <summary>State shared by the pages: settings, the CLI runner and the last status. Everything that changes
/// the system goes through <see cref="RunWriteAsync"/> (omnicodec.exe, elevated per command).</summary>
public sealed class AppState
{
    public static AppState Current { get; } = new();

    private AppState()
    {
        Settings = AppSettings.Load();
        var launcher = new ProcessLauncher();
        Runner = new CliRunner(() => CliPath, launcher);
        PackageRunner = new CliRunner(() => ExtractedPackage()?.CliPath, launcher);
        try
        {
            EmbeddedManifest = EmbeddedPackage.ReadManifest(typeof(AppState).Assembly);
        }
        catch (InvalidDataException e)
        {
            EmbeddedPackageError = e.Message;
        }
    }

    private readonly object _extractLock = new();
    private ExtractedPackage? _extracted;

    public AppSettings Settings { get; }
    public CliRunner Runner { get; }
    /// <summary>The embedded package's own CLI: installs and updates the runtime (§10.4), so that a newer exe is
    /// never installed by an older CLI.</summary>
    public CliRunner PackageRunner { get; }
    public string AppDirectory => AppContext.BaseDirectory;

    /// <summary>Runtime package carried by this OmniCodec.exe (single-file build), or null (development build,
    /// or a damaged package: see <see cref="EmbeddedPackageError"/>).</summary>
    public PackageManifest? EmbeddedManifest { get; }
    public string? EmbeddedPackageError { get; private set; }

    /// <summary>Current omnicodec.exe: the one chosen in Paramètres, one next to the app, the installed runtime
    /// (docs/INSTALLER.md §10.4: state is always read and changed through the installed CLI); else the CLI of
    /// the embedded package, extracted on first use; else null.</summary>
    public string? CliPath => CliLocator.Locate(Settings.CliPath, AppDirectory) ?? ExtractedPackage()?.CliPath;

    /// <summary>The embedded package extracted to %TEMP% (once per run), or null when there is none or it is
    /// damaged.</summary>
    public ExtractedPackage? ExtractedPackage()
    {
        if (EmbeddedManifest is null) return null;
        lock (_extractLock)
        {
            if (_extracted is null && EmbeddedPackageError is null)
            {
                try
                {
                    _extracted = EmbeddedPackage.Extract(typeof(AppState).Assembly);
                }
                catch (Exception e) when (e is InvalidDataException or IOException or UnauthorizedAccessException)
                {
                    EmbeddedPackageError = e.Message;
                }
            }
            return _extracted;
        }
    }

    /// <summary>Folder given to <c>runtime install --from</c>: the embedded package when there is one, else the
    /// package around the current CLI (development layout package\tools, package\modules).</summary>
    public string? PackageDirectoryForInstall()
    {
        if (ExtractedPackage() is { } pkg) return pkg.Directory;
        var cli = CliPath;
        return cli is null ? null : CliLocator.PackageDirectoryOf(cli);
    }

    /// <summary>True when this app is the copy installed in the runtime folder (Installer mode).</summary>
    public bool RunningFromRuntime(string? runtimePath) =>
        Environment.ProcessPath is { } self && CliLocator.IsInRuntimeFolder(self, runtimePath);

    /// <summary>Version of the runtime this exe would install: the embedded package's, else null.</summary>
    public string? PackageVersion => EmbeddedManifest?.Version;

    /// <summary>Deletes the extracted package (app exit).</summary>
    public void Cleanup()
    {
        lock (_extractLock)
        {
            _extracted?.Dispose();
            _extracted = null;
        }
    }

    /// <summary>Version of this app (Directory.Build.props), used to find the sample pack.</summary>
    public string AppVersion { get; } =
        (typeof(AppState).Assembly.GetCustomAttributes(typeof(System.Reflection.AssemblyInformationalVersionAttribute), false)
            .OfType<System.Reflection.AssemblyInformationalVersionAttribute>().FirstOrDefault()?.InformationalVersion
         ?? typeof(AppState).Assembly.GetName().Version?.ToString(3) ?? "0").Split('+')[0];

    /// <summary>The wizard is shown once the status is read and nothing is installed, unless it was finished or
    /// skipped. OMNICODEC_WELCOME=1 shows it whatever the state (screenshots, tests): nothing is changed by that.</summary>
    public bool MayShowWelcome =>
        Environment.GetEnvironmentVariable("OMNICODEC_WELCOME") == "1" || (EmbeddedManifest is not null && !Settings.WelcomeDone);

    public bool ShouldShowWelcome(StatusReport? status) =>
        Environment.GetEnvironmentVariable("OMNICODEC_WELCOME") == "1"
        || (EmbeddedManifest is not null && !Settings.WelcomeDone && status is { Runtime.Installed: false });

    public StoreCodecService StoreCodecs { get; } = new(new PackageManagerSource());

    public CliResult<StatusReport>? LastStatus { get; private set; }

    /// <summary>A write command is running (one at a time).</summary>
    public bool IsBusy { get; private set; }

    /// <summary>Raised on the UI thread after each status refresh.</summary>
    public event EventHandler? StatusRefreshed;
    public event EventHandler? BusyChanged;
    public event EventHandler? ThemeChanged;

    public async Task<CliResult<StatusReport>> RefreshStatusAsync()
    {
        LastStatus = await Runner.GetStatusAsync();
        StatusRefreshed?.Invoke(this, EventArgs.Empty);
        return LastStatus;
    }

    public async Task<IReadOnlyList<CliResult<CommandReport>>> RunWriteAsync(IReadOnlyList<CliCommand> commands,
        IProgress<ProgressLine>? progress)
    {
        if (IsBusy) throw new InvalidOperationException("Une opération est déjà en cours.");
        bool install = commands.Count > 0 && commands[0].Args is ["runtime", "install", ..] && ExtractedPackage() is not null;
        var runner = install ? PackageRunner : Runner;
        // An elevated command must not start files that changed in %TEMP% after extraction.
        if (_extracted is { } pkg && (install || UsesExtractedPackage(commands, pkg)) && !pkg.Verify())
            throw new InvalidOperationException(
                "Les fichiers d'installation extraits de OmniCodec.exe ont été modifiés : opération annulée. Relancez l'application.");
        SetBusy(true);
        try
        {
            return await runner.RunWriteAsync(commands, progress);
        }
        finally
        {
            SetBusy(false);
        }
    }

    private bool UsesExtractedPackage(IReadOnlyList<CliCommand> commands, ExtractedPackage pkg)
    {
        var root = Path.TrimEndingDirectorySeparator(pkg.Directory) + Path.DirectorySeparatorChar;
        bool under(string? path) => path is not null
            && Path.GetFullPath(path).StartsWith(root, StringComparison.OrdinalIgnoreCase);
        return under(CliPath) || commands.Any(c => c.Args.Any(under));
    }

    public void SaveSettings() => Settings.Save();

    public void SetTheme(ThemeChoice theme)
    {
        Settings.Theme = theme;
        SaveSettings();
        ThemeChanged?.Invoke(this, EventArgs.Empty);
    }

    /// <summary>Marks the app busy during an operation that does not go through <see cref="RunWriteAsync"/>
    /// (removal of a Store package), so that the pages disable their buttons.</summary>
    public void SetBusyExternally(bool value) => SetBusy(value);

    private void SetBusy(bool value)
    {
        IsBusy = value;
        BusyChanged?.Invoke(this, EventArgs.Empty);
    }
}
