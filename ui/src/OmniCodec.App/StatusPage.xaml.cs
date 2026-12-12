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

/// <summary>One known Microsoft Store codec package, installed or not, as shown in the list.</summary>
public sealed class StoreEntryView(StoreEntry entry)
{
    public StoreEntry Entry { get; } = entry;
    public string Name => Entry.Package.Name;
    public string Title => Entry.Package.Title;
    public string Covers => "Prend en charge : " + Entry.Package.Covers + ".";
    public string Detail => Entry.Installed is { } c ? c.TakeoverText : Entry.AdviceText;
    public string StatusText => Entry.Installed is { } c ? "Installée · version " + c.Version : "Non installée";
    public string RemoveName => "Désinstaller " + Title;
    public string GetName => "Obtenir " + Title + " dans le Store";
    public Visibility RemoveVisibility => Entry.IsInstalled ? Visibility.Visible : Visibility.Collapsed;
    public Visibility GetVisibility => Entry.CanGet ? Visibility.Visible : Visibility.Collapsed;
    public Visibility BadgeVisibility => Entry.Highlighted ? Visibility.Visible : Visibility.Collapsed;
}

public sealed partial class StatusPage : Page
{
    private readonly AppState _state = AppState.Current;
    private MainWindow? _window;
    private bool _updateAvailable;

    public StatusPage()
    {
        InitializeComponent();
    }

    protected override async void OnNavigatedTo(NavigationEventArgs e)
    {
        _window = e.Parameter as MainWindow;
        await RefreshAsync();
    }

    private IReadOnlyList<StoreEntry> _store = [];

    private async Task RefreshAsync()
    {
        LoadingRing.IsActive = true;
        RefreshButton.IsEnabled = false;
        CliMissingBar.IsOpen = false;
        var statusTask = _state.RefreshStatusAsync();
        var doctorTask = _state.Runner.GetDoctorAsync();
        var status = await statusTask;
        var doctor = await doctorTask;
        var store = await _state.StoreCodecs.ListAllAsync(status.Report);
        LoadingRing.IsActive = false;
        RefreshButton.IsEnabled = true;

        if (status.Outcome == CliOutcome.CliMissing)
        {
            CliMissingBar.Message = Messages.CliMissing;
            CliMissingBar.IsOpen = true;
        }
        ShowSummary(status);
        ShowBanners(status.Report);
        ShowStore(store);
        ShowDoctor(doctor, status.Outcome == CliOutcome.CliMissing);
        ShowChoices(status.Report);
        UpdateButtons();
    }

    private void ShowSummary(CliResult<StatusReport> status)
    {
        var s = status.Report;
        var cli = _state.CliPath;
        var summary = StatusSummary.From(s);
        var vsRuntime = s is null ? PackageVsRuntime.Same : VersionText.Classify(_state.PackageVersion, s.Runtime.Installed, s.Runtime.Version);
        _updateAvailable = s is not null && (vsRuntime == PackageVsRuntime.Newer
            || (_state.PackageVersion is null && s.Runtime.Installed && s.Runtime.UpdateAvailable && !s.Runtime.RunningFromRuntime && cli is not null));

        TileInstalled.Text = s is null ? "Inconnu" : summary.Installed ? "Oui" : "Non";
        TileMode.Text = summary.ModeLabel;
        TileVersion.Text = summary.Version ?? "—";
        TileFormats.Text = s is null ? "—" : summary.Installed ? summary.ActiveFormats.ToString() : "0";

        bool ok = summary.Installed && !_updateAvailable;
        SummaryOkIcon.Visibility = ok ? Visibility.Visible : Visibility.Collapsed;
        SummaryWarnIcon.Visibility = ok ? Visibility.Collapsed : Visibility.Visible;
        if (s is null)
        {
            SummaryTitle.Text = "État inconnu";
            SummaryText.Text = status.Outcome == CliOutcome.CliMissing
                ? "Les décodeurs d'OmniCodec sont introuvables."
                : "Impossible de lire l'état : " + status.Message;
        }
        else if (!summary.Installed)
        {
            SummaryTitle.Text = "OmniCodec n'est pas installé";
            SummaryText.Text = "Installez-le pour que Windows ouvre vos formats (miniatures, aperçus, applications de photos).";
        }
        else if (_updateAvailable)
        {
            SummaryTitle.Text = "Une mise à jour est disponible";
            SummaryText.Text = $"La version installée est la {s.Runtime.Version ?? "inconnue"} ; cette application contient la {_state.PackageVersion ?? s.Version ?? "dernière"}.";
        }
        else
        {
            SummaryTitle.Text = "OmniCodec est installé";
            SummaryText.Text = summary.ActiveFormats == 0
                ? "Aucun format n'est encore activé : choisissez-les dans la page Formats."
                : $"{summary.ActiveFormats} format(s) actif(s), soit {summary.ActiveExtensions} extension(s) ouvertes par OmniCodec.";
        }

        // Technical details (collapsed by default).
        RuntimeText.Text = s is null ? "" : s.Runtime.Installed
            ? $"Installé dans {s.Runtime.Path} (version {s.Runtime.Version ?? "inconnue"})."
            : "Non installé. Les décodeurs sont copiés dans C:\\Program Files\\OmniCodec à l'installation.";
        CliText.Text = cli is null ? "" : $"omnicodec.exe {s?.Version ?? ""} : {cli}";
    }

    /// <summary>One InfoBar per thing the user can fix: installing the app too, an older exe, damaged files, previous
    /// installations (all of them in a single bar). The update itself is the first action, not a banner.</summary>
    private void ShowBanners(StatusReport? s)
    {
        BannerPanel.Children.Clear();
        if (s is null) return;
        var vsRuntime = VersionText.Classify(_state.PackageVersion, s.Runtime.Installed, s.Runtime.Version);
        if (_state.EmbeddedPackageError is { } error)
        {
            AddBanner(InfoBarSeverity.Error, "Les fichiers d'installation sont endommagés",
                "Ils ne correspondent pas à ce qu'OmniCodec.exe attend : retéléchargez l'application. (" + error + ")", null, null);
        }
        else if (!_updateAvailable && s.Runtime.Installed && s.Runtime.Mode == "portable" && _state.EmbeddedManifest is not null
                 && vsRuntime == PackageVsRuntime.Same && !_state.RunningFromRuntime(s.Runtime.Path))
        {
            AddBanner(InfoBarSeverity.Informational, "Installer aussi l'application ?",
                "Les décodeurs sont installés en mode Portable : cette application reste où elle est. Vous pouvez la copier dans " +
                $"{s.Runtime.Path} avec un raccourci dans le menu Démarrer.",
                "Installer l'application", async () =>
                {
                    if (_state.PackageDirectoryForInstall() is { } package && Environment.ProcessPath is { } self)
                        await RunAsync([InstallCommands.RuntimeInstall(package, InstallMode.Installer, self)], "Application installée");
                });
        }
        else if (vsRuntime == PackageVsRuntime.Older)
        {
            AddBanner(InfoBarSeverity.Warning, "Une version plus récente est déjà installée",
                $"Cette application contient la version {_state.PackageVersion}, mais la version {s.Runtime.Version} est installée. " +
                "Rien n'est remplacé. Pour revenir à une version antérieure, désinstallez d'abord OmniCodec.", null, null);
        }

        var previous = s.OtherInstalls.Where(o => o.IsPrevious && !string.IsNullOrWhiteSpace(o.InstallDir)).ToList();
        var orphans = s.OtherInstalls.Where(o => o.IsOrphan).ToList();
        if (previous.Count + orphans.Count > 0)
        {
            var exts = previous.Concat(orphans).SelectMany(o => o.Extensions).Distinct().ToList();
            AddBanner(InfoBarSeverity.Warning, "Restes d'anciennes installations d'OmniCodec",
                "Windows utilise encore des décodeurs OmniCodec qui ne viennent pas de l'installation actuelle" +
                (exts.Count == 0 ? "." : $" ({string.Join(", ", exts.Take(10))}{(exts.Count > 10 ? "…" : "")}).") +
                " Les retirer évite des conflits.",
                "Nettoyer", async () =>
                {
                    if (!await ConfirmAsync("Retirer les anciennes installations ?",
                            "Les formats enregistrés par ces anciennes installations seront retirés avec leurs fichiers, et les réglages " +
                            "d'origine de Windows qu'elles avaient sauvegardés seront restaurés. L'installation actuelle n'est pas touchée.\n\n" +
                            "Windows demandera l'autorisation administrateur.", "Retirer", destructive: true))
                        return;
                    var commands = previous.Select(o => CliCommands.RemovePreviousInstall(o.InstallDir!)).ToList();
                    if (orphans.Count > 0) commands.Add(CliCommands.UninstallOrphans);
                    await RunAsync(commands, "Anciennes installations retirées");
                });
        }
    }

    private void SetBannersEnabled(bool enabled)
    {
        foreach (var bar in BannerPanel.Children.OfType<InfoBar>())
            if (bar.ActionButton is Button b) b.IsEnabled = enabled;
    }

    private void AddBanner(InfoBarSeverity severity, string title, string message, string? buttonText, Func<Task>? action)
    {
        Button? button = null;
        if (buttonText is not null && action is not null)
        {
            button = new Button { Content = buttonText };
            Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(button, buttonText);
            button.Click += async (_, _) => await action();
        }
        BannerPanel.Children.Add(new InfoBar
        {
            Severity = severity, Title = title, Message = message, IsOpen = true, IsClosable = false, ActionButton = button,
        });
    }

    private void ShowStore(IReadOnlyList<StoreEntry> entries)
    {
        _store = entries;
        StoreList.ItemsSource = entries.Select(e => new StoreEntryView(e)).ToList();
        int replaced = entries.Count(e => e.Installed?.IsReplaced == true);
        RemoveAllHint.Visibility = replaced == 0 ? Visibility.Visible : Visibility.Collapsed;
        RemoveAllHint.Text = "Aucune extension installée n'est remplacée par OmniCodec pour l'instant : activez d'abord les formats dans la page Formats.";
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
            DoctorSummary.Text = cliMissing ? "Diagnostic indisponible : les décodeurs d'OmniCodec sont introuvables." : "Diagnostic indisponible : " + doctor.Message;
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
        bool installed = s?.Runtime.Installed == true;

        UpdateTitle.Text = installed ? "Mettre à jour" : "Installer OmniCodec";
        UpdateButton.Content = installed ? "Mettre à jour" : "Installer…";
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(UpdateButton, installed ? "Mettre à jour OmniCodec" : "Installer OmniCodec");
        UpdateButton.IsEnabled = !busy && cli is not null && s is not null
            && (installed ? _updateAvailable : !fromRuntime || _state.EmbeddedManifest is not null);
        VersionsRow.Visibility = installed ? Visibility.Visible : Visibility.Collapsed;
        if (installed)
        {
            InstalledVersionText.Text = s!.Runtime.Version ?? "inconnue";
            ExeVersionText.Text = _state.PackageVersion ?? s.Version ?? "inconnue";
        }
        bool older = installed && VersionText.Classify(_state.PackageVersion, true, s!.Runtime.Version) == PackageVsRuntime.Older;
        UpdateText.Text = !installed
            ? "Copie OmniCodec sur cet ordinateur, sans activer de format : vous choisissez le mode Installer ou Portable. Windows demandera l'autorisation administrateur."
            : _updateAvailable
                ? s!.Runtime.Mode == "installer"
                    ? "Remplace les décodeurs installés et l'application installée par ceux de cet exe. Les formats déjà actifs sont réenregistrés."
                    : "Remplace les décodeurs installés par ceux de cet exe. Les formats déjà actifs sont réenregistrés."
                : older ? "Une version plus récente est déjà installée : rien à mettre à jour."
                : "Les deux versions sont identiques : OmniCodec est à jour.";
        WelcomeButton.IsEnabled = !busy && _window is not null;
        RemoveAllStoreButton.IsEnabled = !busy && _store.Any(e => e.Installed?.IsReplaced == true);
        UninstallAllButton.IsEnabled = !busy && s is not null && (installed || s.Modules.Any(m => m.Installed));
        ClearCacheButton.IsEnabled = !busy && cli is not null;
        BusyPanel.Visibility = busy ? Visibility.Visible : Visibility.Collapsed;
        SetBannersEnabled(!busy);
        foreach (var b in AllStoreButtons()) b.IsEnabled = !busy;
    }

    private IEnumerable<Button> AllStoreButtons()
    {
        for (int i = 0; i < (StoreList.Items?.Count ?? 0); i++)
            if (StoreList.ContainerFromIndex(i) is DependencyObject c && FindButton(c) is { } b) yield return b;
    }

    private static Button? FindButton(DependencyObject root)
    {
        int n = Microsoft.UI.Xaml.Media.VisualTreeHelper.GetChildrenCount(root);
        for (int i = 0; i < n; i++)
        {
            var child = Microsoft.UI.Xaml.Media.VisualTreeHelper.GetChild(root, i);
            if (child is Button b) return b;
            if (FindButton(child) is { } found) return found;
        }
        return null;
    }

    private async void Refresh_Click(object sender, RoutedEventArgs e) => await RefreshAsync();

    private void OpenSettings_Click(object sender, RoutedEventArgs e) => _window?.NavigateTo("settings");

    private async void Update_Click(object sender, RoutedEventArgs e)
    {
        var s = _state.LastStatus?.Report;
        if (s?.Runtime.Installed == true)
        {
            // Installer mode: the installed app is replaced too when this exe is newer (never with an older one).
            if (_state.PackageDirectoryForInstall() is { } package)
                await RunAsync([InstallCommands.Update(package, s.Runtime.Mode, s.Runtime.Version, _state.PackageVersion, Environment.ProcessPath)],
                    "OmniCodec est à jour");
            return;
        }
        if (_state.EmbeddedManifest is not null)
        {
            if (await AskModeAsync() is { } mode) await InstallAsync(mode);
            return;
        }
        if (_state.PackageDirectoryForInstall() is not { } dir) return;
        if (!await ConfirmAsync("Installer OmniCodec ?",
                $"Les décodeurs du dossier « {dir} » seront copiés dans C:\\Program Files\\OmniCodec, " +
                "et une entrée OmniCodec sera ajoutée dans Paramètres › Applications pour pouvoir tout désinstaller.\n\n" +
                "Windows demandera l'autorisation administrateur.", "Installer", destructive: false))
            return;
        await RunAsync([new CliCommand(["runtime", "install", "--from", dir, "--json"], true, "Installation d'OmniCodec")], "OmniCodec est installé");
    }

    private async void UninstallAll_Click(object sender, RoutedEventArgs e)
    {
        if (!await ConfirmAsync("Tout désinstaller ?",
                "Tous les formats ajoutés par OmniCodec seront retirés, ainsi que son entrée dans Paramètres › Applications et le dossier " +
                "C:\\Program Files\\OmniCodec. Les réglages d'origine de Windows sont restaurés.\n\n" +
                "Si des fichiers sont en cours d'utilisation, leur suppression aura lieu au prochain redémarrage.",
                "Tout désinstaller", destructive: true))
            return;
        await RunAsync([new CliCommand(["uninstall", "--all", "--json"], true, "Désinstallation complète")], "OmniCodec est désinstallé");
    }

    private async void ClearCache_Click(object sender, RoutedEventArgs e) =>
        await RunAsync([new CliCommand(["clear-cache", "--json"], true, "Cache des miniatures")], "Cache des miniatures vidé");

    private async void RemoveStore_Click(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.Tag is not string fullName) return;
        var codec = _store.FirstOrDefault(v => v.Package.Name == fullName)?.Installed;
        if (codec is null) return;
        if (!await ConfirmAsync($"Désinstaller « {codec.Title} » ?", codec.ConfirmText, "Désinstaller", destructive: true)) return;
        ResultBar.IsOpen = false;
        BusyText.Text = $"Désinstallation de {codec.Title}…";
        _state.SetBusyExternally(true);
        UpdateButtons();
        string? error;
        try { error = await _state.StoreCodecs.RemoveAsync(codec.FullName); }
        finally { _state.SetBusyExternally(false); BusyText.Text = ""; }
        if (error is null)
            Show(InfoBarSeverity.Success, $"{codec.Title} désinstallé", "Les applications déjà ouvertes peuvent avoir besoin d'être relancées.");
        else
            Show(InfoBarSeverity.Error, $"{codec.Title} n'a pas pu être désinstallé", error);
        await RefreshAsync();
    }

    private async void GetStore_Click(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.Tag is not string name) return;
        var known = StoreCodecService.Known.FirstOrDefault(k => k.Name == name);
        if (known is null) return;
        if (!await Windows.System.Launcher.LaunchUriAsync(known.StoreUri))
            Show(InfoBarSeverity.Warning, "Le Microsoft Store ne s'est pas ouvert",
                $"Ouvrez le Microsoft Store et cherchez « {known.Title} ».");
    }

    /// <summary>« Tout désinstaller » of the Store section: the image packages OmniCodec replaces, after a confirmation
    /// that lists what stops working. Video packages and HEVC are never touched.</summary>
    private async void RemoveAllStore_Click(object sender, RoutedEventArgs e)
    {
        var codecs = _store.Where(x => x.Installed?.IsReplaced == true).Select(x => x.Installed!).ToList();
        if (codecs.Count == 0) return;
        bool hevc = _store.Any(x => x.Package.Name == "Microsoft.HEVCVideoExtension" && x.IsInstalled);
        if (!await ConfirmAsync("Retirer les extensions d'image remplacées ?", StoreCodecService.RemoveAllConfirmText(codecs, hevc),
                "Tout désinstaller", destructive: true))
            return;
        ResultBar.IsOpen = false;
        BusyText.Text = "Désinstallation des extensions d'image…";
        _state.SetBusyExternally(true);
        UpdateButtons();
        IReadOnlyList<string> errors;
        try { errors = await _state.StoreCodecs.RemoveAllAsync(codecs); }
        finally { _state.SetBusyExternally(false); BusyText.Text = ""; }
        if (errors.Count == 0)
            Show(InfoBarSeverity.Success, "Extensions d'image désinstallées", "Les applications déjà ouvertes peuvent avoir besoin d'être relancées.");
        else
            Show(InfoBarSeverity.Error, "Certaines extensions n'ont pas pu être désinstallées", string.Join("\n", errors));
        await RefreshAsync();
    }

    private void Welcome_Click(object sender, RoutedEventArgs e) => _window?.ShowWelcome();

    /// <summary>The Installer / Portable choice of the « Installer » action (copy only: no format is activated).</summary>
    private async Task<InstallMode?> AskModeAsync()
    {
        var dialog = new ContentDialog
        {
            XamlRoot = XamlRoot,
            Title = "Installer OmniCodec",
            Content = new TextBlock
            {
                TextWrapping = TextWrapping.Wrap,
                Text = "Les décodeurs sont copiés dans C:\\Program Files\\OmniCodec, avec une entrée dans Paramètres › Applications. " +
                       "Aucun format n'est activé : vous les choisirez dans la page Formats.\n\n" +
                       "• Installer : l'application y est copiée aussi, avec un raccourci dans le menu Démarrer.\n" +
                       "• Portable : l'application reste où elle est.\n\nWindows demandera l'autorisation administrateur.",
            },
            PrimaryButtonText = "Installer",
            SecondaryButtonText = "Portable",
            CloseButtonText = "Annuler",
            DefaultButton = ContentDialogButton.Primary,
            RequestedTheme = ActualTheme,
        };
        return await dialog.ShowAsync() switch
        {
            ContentDialogResult.Primary => InstallMode.Installer,
            ContentDialogResult.Secondary => InstallMode.Portable,
            _ => null,
        };
    }

    /// <summary>Install with the chosen mode (docs/INSTALLER.md §10.1), one elevated command.</summary>
    private async Task InstallAsync(InstallMode mode)
    {
        if (_state.PackageDirectoryForInstall() is not { } package) return;
        bool ok = await RunAsync([InstallCommands.RuntimeInstall(package, mode, Environment.ProcessPath)],
            mode == InstallMode.Installer ? "OmniCodec est installé" : "OmniCodec est installé (mode Portable)");
        if (ok && mode == InstallMode.Installer && _state.LastStatus?.Report?.Runtime is { Installed: true } rt)
            Show(InfoBarSeverity.Success, "OmniCodec est installé",
                $"L'application est copiée dans {rt.Path} et se lance depuis le menu Démarrer. Ce fichier téléchargé peut être supprimé.");
        else if (ok)
            Show(InfoBarSeverity.Success, "OmniCodec est installé",
                "Les décodeurs sont dans C:\\Program Files\\OmniCodec. Choisissez maintenant les formats à activer dans la page Formats.");
    }

    /// <summary>Runs elevated commands in one batch, shows the result, refreshes; true on success.</summary>
    private async Task<bool> RunAsync(IReadOnlyList<CliCommand> commands, string successTitle)
    {
        ResultBar.IsOpen = false;
        BusyText.Text = "En cours…";
        UpdateButtonsWhileBusy();
        var progress = new Progress<ProgressLine>(p => BusyText.Text = p.Step ?? $"{p.Progress:P0}");
        IReadOnlyList<CliResult<CommandReport>> results;
        try
        {
            results = await _state.RunWriteAsync(commands, progress);
        }
        catch (InvalidOperationException ex)
        {
            Show(InfoBarSeverity.Warning, "Patientez", ex.Message);
            return false;
        }
        finally
        {
            BusyText.Text = "";
        }
        bool ok = results.Count > 0 && results.All(r => r.Success);
        if (ok)
        {
            Show(InfoBarSeverity.Success, successTitle, results[^1].Report?.Message ?? Messages.Summarize(results).Text);
        }
        else
        {
            var (_, title, text) = Messages.Summarize(results);
            Show(results.Any(r => r.Outcome == CliOutcome.ElevationRefused) ? InfoBarSeverity.Warning : InfoBarSeverity.Error, title, text);
        }
        await RefreshAsync();
        return ok;
    }

    private void UpdateButtonsWhileBusy()
    {
        UpdateButton.IsEnabled = UninstallAllButton.IsEnabled = ClearCacheButton.IsEnabled = false;
        WelcomeButton.IsEnabled = RemoveAllStoreButton.IsEnabled = false;
        BusyPanel.Visibility = Visibility.Visible;
        SetBannersEnabled(false);
        foreach (var b in AllStoreButtons()) b.IsEnabled = false;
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
