using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using OmniCodec.Core;

namespace OmniCodec.App;

public sealed class IssueView(DoctorIssue issue)
{
    public DoctorIssue Issue { get; } = issue;
    public string Explanation { get; } = Messages.ExplainIssue(issue);
    public string Details { get; } = string.Join(" · ", new[]
    {
        issue.Level switch { IssueSeverity.Error => "Erreur", IssueSeverity.Warning => "Avertissement", _ => "Information" },
        issue.Ext is null ? null : $"Extension {issue.Ext}",
        string.IsNullOrEmpty(issue.Code) ? null : $"code {issue.Code}",
    }.Where(s => s is not null));
}

public sealed record ChoiceView(string Ext, string Choice, string Module);

public sealed partial class StatusPage : Page
{
    private readonly AppState _state = AppState.Current;
    private MainWindow? _window;

    public StatusPage()
    {
        InitializeComponent();
    }

    protected override async void OnNavigatedTo(NavigationEventArgs e)
    {
        _window = e.Parameter as MainWindow;
        await RefreshAsync();
    }

    private async Task RefreshAsync()
    {
        LoadingRing.IsActive = true;
        RefreshButton.IsEnabled = false;
        CliMissingBar.IsOpen = false;
        var statusTask = _state.RefreshStatusAsync();
        var doctorTask = _state.Runner.GetDoctorAsync();
        var status = await statusTask;
        var doctor = await doctorTask;
        LoadingRing.IsActive = false;
        RefreshButton.IsEnabled = true;

        if (status.Outcome == CliOutcome.CliMissing)
        {
            CliMissingBar.Message = Messages.CliMissing;
            CliMissingBar.IsOpen = true;
        }
        ShowRuntime(status);
        ShowBanners(status.Report);
        ShowDoctor(doctor, status.Outcome == CliOutcome.CliMissing);
        ShowChoices(status.Report);
        UpdateButtons();
    }

    private void ShowRuntime(CliResult<StatusReport> status)
    {
        var cli = _state.CliPath;
        if (status.Report is { } s)
        {
            RuntimeText.Text = s.Runtime.Installed
                ? $"Installé dans {s.Runtime.Path} (version {s.Runtime.Version ?? "inconnue"})."
                : "Non installé. Le runtime copie les DLL et omnicodec.exe dans C:\\Program Files\\OmniCodec pour que les formats restent actifs quel que soit l'emplacement de cette application.";
            CliText.Text = $"omnicodec.exe {s.Version ?? ""} : {cli}";
        }
        else
        {
            RuntimeText.Text = status.Outcome == CliOutcome.CliMissing ? "État inconnu : omnicodec.exe est introuvable." : "État inconnu : " + status.Message;
            CliText.Text = cli is null ? "" : $"omnicodec.exe : {cli}";
        }
    }

    /// <summary>One InfoBar per thing the user can fix: runtime update, each previous installation, orphan registrations.</summary>
    private void ShowBanners(StatusReport? s)
    {
        BannerPanel.Children.Clear();
        if (s is null) return;
        var cli = _state.CliPath;

        if (s.Runtime.Installed && s.Runtime.UpdateAvailable && !s.Runtime.RunningFromRuntime && cli is not null)
        {
            var package = CliLocator.PackageDirectoryOf(cli);
            AddBanner(InfoBarSeverity.Informational, "Mise à jour du runtime disponible",
                $"Le runtime installé (version {s.Runtime.Version ?? "inconnue"}) est plus ancien que ce paquet (version {s.Version ?? "inconnue"}). " +
                "Les formats déjà actifs sont réenregistrés depuis les nouveaux fichiers.",
                "Mettre à jour", async () =>
                {
                    await RunAsync(CliCommands.UpdateRuntime(package), "Runtime mis à jour");
                });
        }

        foreach (var other in s.OtherInstalls.Where(o => o.IsPrevious && !string.IsNullOrWhiteSpace(o.InstallDir)))
        {
            var dir = other.InstallDir!;
            AddBanner(InfoBarSeverity.Warning, "Ancienne installation d'OmniCodec détectée",
                $"Des décodeurs sont encore enregistrés depuis « {dir} »" +
                (other.RuntimeVersion is null ? "" : $" (version {other.RuntimeVersion})") +
                (other.Extensions.Count == 0 ? "." : $" pour {string.Join(", ", other.Extensions.Take(10))}{(other.Extensions.Count > 10 ? "…" : "")}.") +
                (other.DllsPresent ? "" : " Certaines de ses DLL ont disparu."),
                "Retirer l'ancienne installation", async () =>
                {
                    if (!await ConfirmAsync("Retirer l'ancienne installation ?",
                            $"Tous les enregistrements faits depuis « {dir} » seront retirés, ainsi que ses fichiers d'installation, " +
                            "et les réglages d'origine de Windows sauvegardés dans son install.json seront restaurés. " +
                            "L'installation actuelle n'est pas touchée.\n\nWindows demandera l'autorisation administrateur.",
                            "Retirer", destructive: true))
                        return;
                    await RunAsync(CliCommands.RemovePreviousInstall(dir), "Ancienne installation retirée");
                });
        }

        var orphans = s.OtherInstalls.Where(o => o.IsOrphan).ToList();
        if (orphans.Count > 0)
        {
            var exts = orphans.SelectMany(o => o.Extensions).Distinct().ToList();
            AddBanner(InfoBarSeverity.Warning, "Enregistrements orphelins",
                "Des décodeurs OmniCodec sont enregistrés sans qu'aucun install.json ne les décrive" +
                (exts.Count == 0 ? "." : $" ({string.Join(", ", exts.Take(10))}{(exts.Count > 10 ? "…" : "")}).") +
                " Les clés d'extension qu'ils ont écrites restent en place.",
                "Nettoyer", async () => await RunAsync(CliCommands.UninstallOrphans, "Enregistrements orphelins retirés"));
        }
    }

    private void SetBannersEnabled(bool enabled)
    {
        foreach (var bar in BannerPanel.Children.OfType<InfoBar>())
            if (bar.ActionButton is Button b) b.IsEnabled = enabled;
    }

    private void AddBanner(InfoBarSeverity severity, string title, string message, string buttonText, Func<Task> action)
    {
        var button = new Button { Content = buttonText };
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(button, buttonText);
        button.Click += async (_, _) => await action();
        BannerPanel.Children.Add(new InfoBar
        {
            Severity = severity, Title = title, Message = message, IsOpen = true, IsClosable = false, ActionButton = button,
        });
    }

    private void ShowDoctor(CliResult<DoctorReport> doctor, bool cliMissing)
    {
        if (doctor.Report is { } d)
        {
            var issues = d.Issues.OrderByDescending(i => i.Level).Select(i => new IssueView(i)).ToList();
            IssueList.ItemsSource = issues;
            int errors = d.Issues.Count(i => i.Level == IssueSeverity.Error);
            int warnings = d.Issues.Count(i => i.Level == IssueSeverity.Warning);
            DoctorSummary.Text = issues.Count == 0 ? "Aucun problème détecté."
                : errors + warnings == 0 ? $"Aucun problème : {issues.Count} information(s)."
                : $"{errors} erreur(s), {warnings} avertissement(s), {issues.Count - errors - warnings} information(s).";
        }
        else
        {
            IssueList.ItemsSource = null;
            DoctorSummary.Text = cliMissing ? "Diagnostic indisponible sans omnicodec.exe." : "Diagnostic indisponible : " + doctor.Message;
        }
    }

    private void ShowChoices(StatusReport? s)
    {
        ChoiceList.ItemsSource = s?.Modules
            .SelectMany(m => m.Formats.SelectMany(f => f.Extensions.Select(e => new ChoiceView(
                e.Ext,
                e.WicChoice ?? "Aucun décodeur",
                m.Name ?? m.Id))))
            .OrderBy(c => c.Ext, StringComparer.Ordinal)
            .ToList();
    }

    private void UpdateButtons()
    {
        var cli = _state.CliPath;
        var s = _state.LastStatus?.Report;
        bool busy = _state.IsBusy;
        bool fromRuntime = cli is not null && CliLocator.IsInRuntimeFolder(cli, s?.Runtime.Path);
        InstallRuntimeButton.IsEnabled = !busy && cli is not null && s is not null && !fromRuntime;
        ToolTipService.SetToolTip(InstallRuntimeButton, fromRuntime
            ? "omnicodec.exe est déjà celui du runtime installé."
            : "Copie le runtime de ce paquet dans C:\\Program Files\\OmniCodec");
        UninstallAllButton.IsEnabled = !busy && s is not null && (s.Runtime.Installed || s.Modules.Any(m => m.Installed));
        ClearCacheButton.IsEnabled = !busy && cli is not null;
        Busy.IsActive = busy;
        SetBannersEnabled(!busy);
    }

    private async void Refresh_Click(object sender, RoutedEventArgs e) => await RefreshAsync();

    private void OpenSettings_Click(object sender, RoutedEventArgs e) => _window?.NavigateTo("settings");

    private async void InstallRuntime_Click(object sender, RoutedEventArgs e)
    {
        var cli = _state.CliPath;
        if (cli is null) return;
        var package = CliLocator.PackageDirectoryOf(cli);
        if (!await ConfirmAsync("Installer le runtime ?",
                $"Les DLL et omnicodec.exe du paquet « {package} » seront copiés dans C:\\Program Files\\OmniCodec, " +
                "et une entrée OmniCodec sera ajoutée dans Paramètres › Applications pour pouvoir tout désinstaller.\n\n" +
                "Windows demandera l'autorisation administrateur.",
                "Installer", destructive: false))
            return;
        await RunAsync(new CliCommand(["runtime", "install", "--from", package, "--json"], true, "Installation du runtime"),
            "Runtime installé");
    }

    private async void UninstallAll_Click(object sender, RoutedEventArgs e)
    {
        if (!await ConfirmAsync("Tout désinstaller ?",
                "Tous les formats ajoutés par OmniCodec seront retirés, ainsi que l'entrée de Paramètres › Applications et le dossier " +
                "C:\\Program Files\\OmniCodec. Les réglages d'origine de Windows sauvegardés dans install.json sont restaurés.\n\n" +
                "Si des DLL sont en cours d'utilisation, leur suppression aura lieu au prochain redémarrage.",
                "Tout désinstaller", destructive: true))
            return;
        await RunAsync(new CliCommand(["uninstall", "--all", "--json"], true, "Désinstallation complète"), "OmniCodec désinstallé");
    }

    private async void ClearCache_Click(object sender, RoutedEventArgs e) =>
        await RunAsync(new CliCommand(["clear-cache", "--json"], true, "Cache des miniatures"), "Cache des miniatures vidé");

    private async Task RunAsync(CliCommand command, string successTitle)
    {
        ResultBar.IsOpen = false;
        BusyText.Text = "En cours…";
        UpdateButtonsWhileBusy();
        var progress = new Progress<ProgressLine>(p => BusyText.Text = p.Step ?? $"{p.Progress:P0}");
        IReadOnlyList<CliResult<CommandReport>> results;
        try
        {
            results = await _state.RunWriteAsync([command], progress);
        }
        catch (InvalidOperationException ex)
        {
            Show(InfoBarSeverity.Warning, "Patientez", ex.Message);
            return;
        }
        finally
        {
            BusyText.Text = "";
        }
        var r = results.FirstOrDefault();
        if (r is { Success: true })
        {
            Show(InfoBarSeverity.Success, successTitle, r.Report?.Message ?? Messages.Summarize(results).Text);
        }
        else
        {
            var (_, title, text) = Messages.Summarize(results);
            Show(r?.Outcome == CliOutcome.ElevationRefused ? InfoBarSeverity.Warning : InfoBarSeverity.Error, title, text);
        }
        await RefreshAsync();
    }

    private void UpdateButtonsWhileBusy()
    {
        InstallRuntimeButton.IsEnabled = UninstallAllButton.IsEnabled = ClearCacheButton.IsEnabled = false;
        Busy.IsActive = true;
        SetBannersEnabled(false);
    }

    private void Show(InfoBarSeverity severity, string title, string message)
    {
        ResultBar.Severity = severity;
        ResultBar.Title = title;
        ResultBar.Message = message;
        ResultBar.IsOpen = true;
    }

    private async Task<bool> ConfirmAsync(string title, string text, string primary, bool destructive)
    {
        var dialog = new ContentDialog
        {
            XamlRoot = XamlRoot,
            Title = title,
            Content = new TextBlock { Text = text, TextWrapping = TextWrapping.Wrap },
            PrimaryButtonText = primary,
            CloseButtonText = "Annuler",
            // A destructive action is never the default button (Entrée annule).
            DefaultButton = destructive ? ContentDialogButton.Close : ContentDialogButton.Primary,
            RequestedTheme = ActualTheme,
        };
        return await dialog.ShowAsync() == ContentDialogResult.Primary;
    }
}
