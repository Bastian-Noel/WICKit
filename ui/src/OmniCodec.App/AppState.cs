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
        Runner = new CliRunner(() => CliPath, new ProcessLauncher());
    }

    public AppSettings Settings { get; }
    public CliRunner Runner { get; }
    public string AppDirectory => AppContext.BaseDirectory;

    /// <summary>Current omnicodec.exe, or null when none is found.</summary>
    public string? CliPath => CliLocator.Locate(Settings.CliPath, AppDirectory);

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
        SetBusy(true);
        try
        {
            return await Runner.RunWriteAsync(commands, progress);
        }
        finally
        {
            SetBusy(false);
        }
    }

    public void SaveSettings() => Settings.Save();

    public void SetTheme(ThemeChoice theme)
    {
        Settings.Theme = theme;
        SaveSettings();
        ThemeChanged?.Invoke(this, EventArgs.Empty);
    }

    private void SetBusy(bool value)
    {
        IsBusy = value;
        BusyChanged?.Invoke(this, EventArgs.Empty);
    }
}
