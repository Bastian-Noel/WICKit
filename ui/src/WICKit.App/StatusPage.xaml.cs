using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using WICKit.Core;

namespace WICKit.App;

public sealed class IssueView(DoctorIssue issue)
{
    public DoctorIssue Issue { get; } = issue;
    public string Explanation { get; } = Messages.ExplainIssue(issue);
    public string Details { get; } = string.Join(" · ", new[]
    {
        issue.Level switch { IssueSeverity.Error => Loc.Get("Issue_LevelError"), IssueSeverity.Warning => Loc.Get("Issue_LevelWarning"), _ => Loc.Get("Issue_LevelInfo") },
        issue.Ext is null ? null : Loc.Format("Ext_AccessibleName", issue.Ext),
        string.IsNullOrEmpty(issue.Code) ? null : Loc.Format("Issue_Code", issue.Code),
    }.Where(s => s is not null));
}

public sealed record ChoiceView(string Ext, string Choice, string Module);

/// <summary>One known Microsoft Store codec package, installed or not, as shown in the list.</summary>
public sealed class StoreEntryView(StoreEntry entry)
{
    public StoreEntry Entry { get; } = entry;
    public string Name => Entry.Package.Name;
    public string Title => Entry.Package.Title;
    public string Covers => Loc.Format("Store_Covers", Entry.Package.Covers);
    public string Detail => Entry.Installed is { } c ? c.TakeoverText : Entry.AdviceText;
    public string StatusText => Entry.Installed is { } c ? Loc.Format("Store_StatusInstalled", c.Version) : Loc.Get("Store_StatusNot");
    public string RemoveName => Loc.Format("Store_RemoveName", Title);
    public string GetName => Loc.Format("Store_GetName", Title);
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

        TileInstalled.Text = s is null ? Loc.Get("Status_ModeUnknown") : summary.Installed ? Loc.Get("Common_Yes") : Loc.Get("Common_No");
        TileMode.Text = summary.ModeLabel;
        TileVersion.Text = summary.Version ?? "—";
        TileFormats.Text = s is null ? "—" : summary.Installed ? summary.ActiveFormats.ToString() : "0";

        bool ok = summary.Installed && !_updateAvailable;
        SummaryOkIcon.Visibility = ok ? Visibility.Visible : Visibility.Collapsed;
        SummaryWarnIcon.Visibility = ok ? Visibility.Collapsed : Visibility.Visible;
        if (s is null)
        {
            SummaryTitle.Text = Loc.Get("Status_UnknownTitle");
            SummaryText.Text = status.Outcome == CliOutcome.CliMissing
                ? Loc.Get("Status_DecodersMissing")
                : Loc.Format("Status_CannotRead", status.Message);
        }
        else if (!summary.Installed)
        {
            SummaryTitle.Text = Loc.Get("Status_NotInstalledTitle");
            SummaryText.Text = Loc.Get("Status_NotInstalledText");
        }
        else if (_updateAvailable)
        {
            SummaryTitle.Text = Loc.Get("Status_UpdateTitle");
            SummaryText.Text = Loc.Format("Status_UpdateText", s.Runtime.Version ?? Loc.Get("Msg_Unknown"), _state.PackageVersion ?? s.Version ?? Loc.Get("Status_Latest"));
        }
        else
        {
            SummaryTitle.Text = Loc.Get("Status_InstalledTitle");
            SummaryText.Text = summary.ActiveFormats == 0
                ? Loc.Get("Status_NoFormats")
                : Loc.Format("Status_ActiveSummary", Loc.Plural("Status_ActiveFormats", summary.ActiveFormats), Loc.Plural("Status_ActiveExtensions", summary.ActiveExtensions));
        }

        // Technical details (collapsed by default).
        RuntimeText.Text = s is null ? "" : s.Runtime.Installed
            ? Loc.Format("Status_RuntimeAt", s.Runtime.Path, s.Runtime.Version ?? Loc.Get("Msg_Unknown"))
            : Loc.Get("Status_RuntimeNot");
        CliText.Text = cli is null ? "" : $"wickit.exe {s?.Version ?? ""} : {cli}";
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
            AddBanner(InfoBarSeverity.Error, Loc.Get("Status_Damaged"),
                Loc.Format("Status_DamagedText", error), null, null);
        }
        else if (!_updateAvailable && s.Runtime.Installed && s.Runtime.Mode == "portable" && _state.EmbeddedManifest is not null
                 && vsRuntime == PackageVsRuntime.Same && !_state.RunningFromRuntime(s.Runtime.Path))
        {
            AddBanner(InfoBarSeverity.Informational, Loc.Get("Status_AlsoApp"),
                Loc.Format("Status_AlsoAppText", s.Runtime.Path),
                Loc.Get("Status_AlsoAppButton"), async () =>
                {
                    if (_state.PackageDirectoryForInstall() is { } package && Environment.ProcessPath is { } self)
                        await RunAsync([InstallCommands.RuntimeInstall(package, InstallMode.Installer, self)], Loc.Get("Status_AppInstalled"));
                });
        }
        else if (vsRuntime == PackageVsRuntime.Older)
        {
            AddBanner(InfoBarSeverity.Warning, Loc.Get("Status_Newer"),
                Loc.Format("Status_NewerText", _state.PackageVersion, s.Runtime.Version), null, null);
        }

        var previous = s.OtherInstalls.Where(o => o.IsPrevious && !string.IsNullOrWhiteSpace(o.InstallDir)).ToList();
        var orphans = s.OtherInstalls.Where(o => o.IsOrphan).ToList();
        if (previous.Count + orphans.Count > 0)
        {
            var exts = previous.Concat(orphans).SelectMany(o => o.Extensions).Distinct().ToList();
            AddBanner(InfoBarSeverity.Warning, Loc.Get("Status_Leftovers"),
                Loc.Get("Status_LeftoversText") +
                (exts.Count == 0 ? "" : $" ({string.Join(", ", exts.Take(10))}{(exts.Count > 10 ? "…" : "")})") +
                " " + Loc.Get("Status_LeftoversText2"),
                Loc.Get("Status_Clean"), async () =>
                {
                    if (!await ConfirmAsync(Loc.Get("Status_RemoveOldTitle"),
                            Loc.Get("Status_RemoveOldText") + "\n\n" + Loc.Get("Common_AdminPrompt"), Loc.Get("Status_Remove"), destructive: true))
                        return;
                    var commands = previous.Select(o => CliCommands.RemovePreviousInstall(o.InstallDir!)).ToList();
                    if (orphans.Count > 0) commands.Add(CliCommands.UninstallOrphans);
                    await RunAsync(commands, Loc.Get("Status_OldRemoved"));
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
        RemoveAllHint.Text = Loc.Get("Status_NothingReplaced");
    }

    private void ShowDoctor(CliResult<DoctorReport> doctor, bool cliMissing)
    {
        if (doctor.Report is { } d)
        {
            var issues = d.Issues.OrderByDescending(i => i.Level).Select(i => new IssueView(i)).ToList();
            IssueList.ItemsSource = issues;
            int errors = d.Issues.Count(i => i.Level == IssueSeverity.Error);
            int warnings = d.Issues.Count(i => i.Level == IssueSeverity.Warning);
            DoctorSummary.Text = issues.Count == 0 ? Loc.Get("Status_NoIssue")
                : errors + warnings == 0 ? Loc.Plural("Status_NoIssueInfos", issues.Count)
                : string.Join(", ", Loc.Plural("Status_Errors", errors), Loc.Plural("Status_Warnings", warnings), Loc.Plural("Status_Infos", issues.Count - errors - warnings));
        }
        else
        {
            IssueList.ItemsSource = null;
            DoctorSummary.Text = cliMissing ? Loc.Get("Status_DoctorMissing") : Loc.Format("Status_DoctorFailed", doctor.Message);
        }
    }

    private void ShowChoices(StatusReport? s)
    {
        ChoiceList.ItemsSource = s?.Modules
            .SelectMany(m => m.Formats.SelectMany(f => f.Extensions.Select(e => new ChoiceView(
                e.Ext,
                e.WicChoice ?? Loc.Get("Status_NoDecoder"),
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

        UpdateTitle.Text = installed ? Loc.Get("Status_Update") : Loc.Get("Status_InstallWickit");
        UpdateButton.Content = installed ? Loc.Get("Status_Update") : Loc.Get("Status_InstallDots");
        Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(UpdateButton, Loc.Get(installed ? "Status_UpdateWickit" : "Status_InstallWickit"));
        UpdateButton.IsEnabled = !busy && cli is not null && s is not null
            && (installed ? _updateAvailable : !fromRuntime || _state.EmbeddedManifest is not null);
        VersionsRow.Visibility = installed ? Visibility.Visible : Visibility.Collapsed;
        if (installed)
        {
            InstalledVersionText.Text = s!.Runtime.Version ?? Loc.Get("Msg_Unknown");
            ExeVersionText.Text = _state.PackageVersion ?? s.Version ?? Loc.Get("Msg_Unknown");
        }
        bool older = installed && VersionText.Classify(_state.PackageVersion, true, s!.Runtime.Version) == PackageVsRuntime.Older;
        UpdateText.Text = !installed
            ? Loc.Get("Status_InstallExplain")
            : _updateAvailable
                ? s!.Runtime.Mode == "installer"
                    ? Loc.Get("Status_UpdateExplainInstaller")
                    : Loc.Get("Status_UpdateExplain")
                : older ? Loc.Get("Status_NothingToUpdate")
                : Loc.Get("Status_UpToDate");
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
                    Loc.Get("Status_UpToDateTitle"));
            return;
        }
        if (_state.EmbeddedManifest is not null)
        {
            if (await AskModeAsync() is { } mode) await InstallAsync(mode);
            return;
        }
        if (_state.PackageDirectoryForInstall() is not { } dir) return;
        if (!await ConfirmAsync(Loc.Get("Status_InstallQuestion"),
                Loc.Format("Status_InstallFolderText", dir) + "\n\n" + Loc.Get("Common_AdminPrompt"), Loc.Get("Status_Install"), destructive: false))
            return;
        await RunAsync([new CliCommand(["runtime", "install", "--from", dir, "--json"], true, Loc.Get("Cmd_InstallWickit"))], Loc.Get("Status_InstalledTitle"));
    }

    private async void UninstallAll_Click(object sender, RoutedEventArgs e)
    {
        if (!await ConfirmAsync(Loc.Get("Status_UninstallQuestion"),
                Loc.Get("Status_UninstallText"), Loc.Get("Status_UninstallAll"), destructive: true))
            return;
        await RunAsync([new CliCommand(["uninstall", "--all", "--json"], true, Loc.Get("Cmd_UninstallAll"))], Loc.Get("Status_Uninstalled"));
    }

    private async void ClearCache_Click(object sender, RoutedEventArgs e) =>
        await RunAsync([new CliCommand(["clear-cache", "--json"], true, Loc.Get("Cmd_ClearCache"))], Loc.Get("Cache_Cleared"));

    private async void RemoveStore_Click(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.Tag is not string fullName) return;
        var codec = _store.FirstOrDefault(v => v.Package.Name == fullName)?.Installed;
        if (codec is null) return;
        if (!await ConfirmAsync(Loc.Format("Store_UninstallQuestion", codec.Title), codec.ConfirmText, Loc.Get("Store_Uninstall"), destructive: true)) return;
        ResultBar.IsOpen = false;
        BusyText.Text = Loc.Format("Store_Uninstalling", codec.Title);
        _state.SetBusyExternally(true);
        UpdateButtons();
        string? error;
        try { error = await _state.StoreCodecs.RemoveAsync(codec.FullName); }
        finally { _state.SetBusyExternally(false); BusyText.Text = ""; }
        if (error is null)
            Show(InfoBarSeverity.Success, Loc.Format("Store_Uninstalled", codec.Title), Loc.Get("Store_RestartApps"));
        else
            Show(InfoBarSeverity.Error, Loc.Format("Store_UninstallFailed", codec.Title), error);
        await RefreshAsync();
    }

    private async void GetStore_Click(object sender, RoutedEventArgs e)
    {
        if ((sender as FrameworkElement)?.Tag is not string name) return;
        var known = StoreCodecService.Known.FirstOrDefault(k => k.Name == name);
        if (known is null) return;
        if (!await Windows.System.Launcher.LaunchUriAsync(known.StoreUri))
            Show(InfoBarSeverity.Warning, Loc.Get("Store_NotOpened"), Loc.Format("Store_NotOpenedText", known.Title));
    }

    /// <summary>« Tout désinstaller » of the Store section: the image packages WICKit replaces, after a confirmation
    /// that lists what stops working. Video packages and HEVC are never touched.</summary>
    private async void RemoveAllStore_Click(object sender, RoutedEventArgs e)
    {
        var codecs = _store.Where(x => x.Installed?.IsReplaced == true).Select(x => x.Installed!).ToList();
        if (codecs.Count == 0) return;
        bool hevc = _store.Any(x => x.Package.Name == "Microsoft.HEVCVideoExtension" && x.IsInstalled);
        if (!await ConfirmAsync(Loc.Get("Store_RemoveAllQuestion"), StoreCodecService.RemoveAllConfirmText(codecs, hevc),
                Loc.Get("Status_UninstallAll"), destructive: true))
            return;
        ResultBar.IsOpen = false;
        BusyText.Text = Loc.Get("Store_UninstallingAll");
        _state.SetBusyExternally(true);
        UpdateButtons();
        IReadOnlyList<string> errors;
        try { errors = await _state.StoreCodecs.RemoveAllAsync(codecs); }
        finally { _state.SetBusyExternally(false); BusyText.Text = ""; }
        if (errors.Count == 0)
            Show(InfoBarSeverity.Success, Loc.Get("Store_AllUninstalled"), Loc.Get("Store_RestartApps"));
        else
            Show(InfoBarSeverity.Error, Loc.Get("Store_SomeFailed"), string.Join("\n", errors));
        await RefreshAsync();
    }

    private void Welcome_Click(object sender, RoutedEventArgs e) => _window?.ShowWelcome();

    /// <summary>The Installer / Portable choice of the « Installer » action (copy only: no format is activated).</summary>
    private async Task<InstallMode?> AskModeAsync()
    {
        var dialog = new ContentDialog
        {
            XamlRoot = XamlRoot,
            Title = Loc.Get("Status_InstallWickit"),
            Content = new TextBlock
            {
                TextWrapping = TextWrapping.Wrap,
                Text = Loc.Get("Status_AskMode") + "\n\n" + Loc.Get("Status_AskModeInstaller") + "\n" + Loc.Get("Status_AskModePortable") +
                       "\n\n" + Loc.Get("Common_AdminPrompt"),
            },
            PrimaryButtonText = Loc.Get("Status_Install"),
            SecondaryButtonText = Loc.Get("Status_ModePortable"),
            CloseButtonText = Loc.Get("Common_Cancel"),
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
            Loc.Get(mode == InstallMode.Installer ? "Status_InstalledTitle" : "Status_InstalledPortable"));
        if (ok && mode == InstallMode.Installer && _state.LastStatus?.Report?.Runtime is { Installed: true } rt)
            Show(InfoBarSeverity.Success, Loc.Get("Status_InstalledTitle"), Loc.Format("Status_InstalledApp", rt.Path));
        else if (ok)
            Show(InfoBarSeverity.Success, Loc.Get("Status_InstalledTitle"), Loc.Get("Status_InstalledDecoders"));
    }

    /// <summary>Runs elevated commands in one batch, shows the result, refreshes; true on success.</summary>
    private async Task<bool> RunAsync(IReadOnlyList<CliCommand> commands, string successTitle)
    {
        ResultBar.IsOpen = false;
        BusyText.Text = Loc.Get("Common_InProgress");
        UpdateButtonsWhileBusy();
        var progress = new Progress<ProgressLine>(p => BusyText.Text = Messages.CliText(p.Step, "") is { Length: > 0 } step ? step : p.Progress.ToString("P0"));
        IReadOnlyList<CliResult<CommandReport>> results;
        try
        {
            results = await _state.RunWriteAsync(commands, progress);
        }
        catch (InvalidOperationException ex)
        {
            Show(InfoBarSeverity.Warning, Loc.Get("Common_Wait"), ex.Message);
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
            CloseButtonText = Loc.Get("Common_Cancel"),
            // A destructive action is never the default button (Enter cancels).
            DefaultButton = destructive ? ContentDialogButton.Close : ContentDialogButton.Primary,
            RequestedTheme = ActualTheme,
        };
        return await dialog.ShowAsync() == ContentDialogResult.Primary;
    }
}
