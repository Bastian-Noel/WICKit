using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using WICKit.Core;

namespace WICKit.App;

/// <summary>First-launch wizard (docs/INSTALLER.md §10.1), shown full window before the interface: Accueil, Mode,
/// Formats, Résumé. Nothing changes in Windows before the Résumé screen; the install runs as one elevated batch
/// (none for Portable + Passer).</summary>
public sealed partial class WelcomeView : UserControl
{
    private const int Welcome = 0, Mode = 1, Formats = 2, Summary = 3;
    private readonly AppState _state = AppState.Current;
    private int _step;
    private bool _running, _done;

    /// <summary>Raised when the wizard is over (finished or skipped): the host shows the interface.</summary>
    public event EventHandler<bool>? Finished;

    public WelcomeView()
    {
        InitializeComponent();
    }

    /// <summary>Starts at the first screen, with the defaults (Installer, recommended formats). WICKIT_WELCOME_STEP
    /// (0-3) and WICKIT_WELCOME_MODE (portable) open another screen: used for screenshots, changes nothing.</summary>
    public void Start()
    {
        _done = false;
        _running = false;
        ResultBar.IsOpen = false;
        BusyPanel.Visibility = Visibility.Collapsed;
        ModeInstaller.IsChecked = true;
        FormatsEnable.IsChecked = true;
        int step = int.TryParse(Environment.GetEnvironmentVariable("WICKIT_WELCOME_STEP"), out var s) ? Math.Clamp(s, 0, 3) : 0;
        if (Environment.GetEnvironmentVariable("WICKIT_WELCOME_MODE") == "portable") ModePortable.IsChecked = true;
        if (Environment.GetEnvironmentVariable("WICKIT_WELCOME_FORMATS") == "skip") FormatsSkip.IsChecked = true;
        Show(step);
    }

    private WelcomePlan Plan => new(ModePortable.IsChecked == true ? InstallMode.Portable : InstallMode.Installer,
        FormatsEnable.IsChecked == true);

    private void Show(int step)
    {
        _step = step;
        WelcomeStep.Visibility = step == Welcome ? Visibility.Visible : Visibility.Collapsed;
        ModeStep.Visibility = step == Mode ? Visibility.Visible : Visibility.Collapsed;
        FormatsStep.Visibility = step == Formats ? Visibility.Visible : Visibility.Collapsed;
        SummaryStep.Visibility = step == Summary ? Visibility.Visible : Visibility.Collapsed;
        StepCounter.Text = Loc.Format("Welcome_StepCounter", step + 1, 4);
        BackButton.Visibility = step == Welcome || _done ? Visibility.Collapsed : Visibility.Visible;
        LaterButton.Visibility = _done || _running ? Visibility.Collapsed : Visibility.Visible;
        BackButton.IsEnabled = !_running;
        NextButton.IsEnabled = !_running;
        NextButton.Content = Loc.Get(step == Summary ? (_done ? "Welcome_OpenWickit" : Plan.NeedsElevation ? "Status_Install" : "Welcome_Finish") : "Welcome_Suivant");
        if (step == Formats)
            SkipText.Text = ModePortable.IsChecked == true
                ? Loc.Get("Welcome_SkipPortable")
                : Loc.Get("Welcome_SkipInstaller");
        if (step == Summary && !_done) ShowSummary();
    }

    private void ShowSummary()
    {
        var plan = Plan;
        var self = Environment.ProcessPath ?? "WICKit.exe";
        SummaryIntro.Text = Loc.Get(plan.NeedsElevation ? "Welcome_IntroChanges" : "Welcome_IntroChosen");
        ChangeList.ItemsSource = plan.Changes(self);
        AdminNote.Text = plan.NeedsElevation
            ? Loc.Get("Welcome_AdminOnce")
            : Loc.Get("Welcome_AdminNone");
    }

    private void Choice_Changed(object sender, RoutedEventArgs e)
    {
        // The Formats screen wording depends on the mode; nothing else to refresh before the Résumé.
        if (_step == Formats) Show(Formats);
    }

    private void Back_Click(object sender, RoutedEventArgs e) => Show(Math.Max(Welcome, _step - 1));

    private void Later_Click(object sender, RoutedEventArgs e) => Finish(completed: false);

    private async void Next_Click(object sender, RoutedEventArgs e)
    {
        if (_step < Summary) { Show(_step + 1); return; }
        if (_done) { Finish(completed: true); return; }
        await RunAsync();
    }

    private async Task RunAsync()
    {
        var plan = Plan;
        var commands = plan.NeedsElevation && _state.PackageDirectoryForInstall() is { } package && Environment.ProcessPath is { } self
            ? plan.Commands(package, self)
            : [];
        if (plan.NeedsElevation && commands.Count == 0)
        {
            ShowResult(InfoBarSeverity.Error, Loc.Get("Preview_InstallFailed"), Loc.Get("Welcome_FilesMissing"));
            return;
        }
        _running = true;
        ResultBar.IsOpen = false;
        if (commands.Count > 0)
        {
            BusyPanel.Visibility = Visibility.Visible;
            Progress.IsIndeterminate = true;
            BusyText.Text = Loc.Get("Welcome_WaitingAdmin");
        }
        Show(Summary);
        IReadOnlyList<CliResult<CommandReport>> results = [];
        try
        {
            if (commands.Count > 0)
            {
                var progress = new Progress<ProgressLine>(p =>
                {
                    Progress.IsIndeterminate = false;
                    Progress.Value = p.Progress;
                    BusyText.Text = Messages.CliText(p.Step, "") is { Length: > 0 } step ? step : p.Progress.ToString("P0");
                });
                results = await _state.RunWriteAsync(commands, progress);
            }
        }
        catch (InvalidOperationException ex)
        {
            _running = false;
            BusyPanel.Visibility = Visibility.Collapsed;
            ShowResult(InfoBarSeverity.Warning, Loc.Get("Common_Wait"), ex.Message);
            Show(Summary);
            return;
        }
        _running = false;
        BusyPanel.Visibility = Visibility.Collapsed;
        bool ok = results.All(r => r.Success);
        if (!ok)
        {
            var (_, title, text) = Messages.Summarize(results);
            ShowResult(results.Any(r => r.Outcome == CliOutcome.ElevationRefused) ? InfoBarSeverity.Warning : InfoBarSeverity.Error,
                title, text + " " + Loc.Get("Welcome_RetryHint"));
            Show(Summary);
            NextButton.Content = Loc.Get("Formats_Reessayer");
            return;
        }
        _done = true;
        _state.Settings.WelcomeDone = true;
        _state.SaveSettings();
        await _state.RefreshStatusAsync();
        SummaryTitle.Text = Loc.Get("Welcome_Done");
        SummaryIntro.Text = "";
        ChangeList.ItemsSource = null;
        AdminNote.Text = "";
        ShowResult(InfoBarSeverity.Success, Loc.Get("Welcome_Ready"),
            Loc.Get(!plan.NeedsElevation ? "Welcome_ReadyPortable" : plan.EnableFormats ? "Welcome_ReadyFormats" : "Welcome_ReadyDecoders"));
        Show(Summary);
    }

    private void ShowResult(InfoBarSeverity severity, string title, string message)
    {
        ResultBar.Severity = severity;
        ResultBar.Title = title;
        ResultBar.Message = message;
        ResultBar.IsOpen = true;
    }

    private void Finish(bool completed)
    {
        if (!completed)
        {
            _state.Settings.WelcomeDone = true;
            _state.SaveSettings();
        }
        Finished?.Invoke(this, completed);
    }
}
