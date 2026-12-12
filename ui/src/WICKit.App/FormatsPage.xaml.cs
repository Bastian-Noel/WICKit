using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using WICKit.Core;

namespace WICKit.App;

public sealed partial class FormatsPage : Page
{
    private readonly AppState _state = AppState.Current;
    private SelectionModel? _model;
    private MainWindow? _window;
    private bool _loadedOnce;
    private PendingActivation? _pending;
    private bool _preselectDone;
    private bool _settingView;

    public FormatsPage()
    {
        InitializeComponent();
        ApplyView(_state.Settings.FormatsView);
        _state.BusyChanged += (_, _) => DispatcherQueue.TryEnqueue(UpdateControls);
    }

    protected override async void OnNavigatedTo(NavigationEventArgs e)
    {
        _window = e.Parameter as MainWindow ?? _window;
        // Status changes made elsewhere (État page) are picked up when coming back.
        // A format waiting for a component is re-checked on every visit: the component may have been installed meanwhile.
        if (!_loadedOnce || !ReferenceEquals(_state.LastStatus?.Report, _lastLoaded) || _state.Settings.PendingComponentExtensions.Count > 0)
        {
            _loadedOnce = true;
            await ReloadAsync(keepResult: true);
        }
    }

    private StatusReport? _lastLoaded;

    private async Task ReloadAsync(bool keepResult = false)
    {
        LoadingRing.IsActive = true;
        EmptyState.Visibility = Visibility.Collapsed;
        if (!keepResult) ResultBar.IsOpen = false;
        CliMissingBar.IsOpen = false;
        var expanded = _model?.Modules.Where(m => m.IsExpanded).Select(m => m.Id).ToHashSet() ?? [];
        var result = await _state.RefreshStatusAsync();
        LoadingRing.IsActive = false;

        if (!result.Success)
        {
            _model = null;
            AvailableList.ItemsSource = null;
            UnavailableList.ItemsSource = null;
            UnavailableSection.Visibility = Visibility.Collapsed;
            if (result.Outcome == CliOutcome.CliMissing)
            {
                CliMissingBar.Message = Messages.CliMissing;
                CliMissingBar.IsOpen = true;
                EmptyText.Text = Loc.Get("Formats_NoCli");
            }
            else
            {
                EmptyText.Text = Loc.Format("Formats_CannotRead", result.Message);
            }
            EmptyState.Visibility = Visibility.Visible;
            UpdateControls();
            return;
        }

        _lastLoaded = result.Report;
        if (_model is not null) _model.Changed -= Model_Changed;
        _model = new SelectionModel(result.Report!);
        foreach (var m in _model.Modules) m.IsExpanded = expanded.Contains(m.Id);
        _model.Changed += Model_Changed;
        // First visit and nothing activated yet: the recommended selection is checked for the user (pending
        // changes, confirmed by Apply). When formats are already active the installed state is shown as it is.
        var preselected = !_preselectDone && _model.PreselectRecommendedIfNoneActive();
        _preselectDone = true;
        AvailableList.ItemsSource = _model.AvailableModules.ToList();
        UnavailableList.ItemsSource = _model.UnavailableModules.ToList();
        ApplyFilter();
        if (_model.Modules.Count == 0)
        {
            EmptyText.Text = Loc.Get("Formats_NoModule");
            EmptyState.Visibility = Visibility.Visible;
        }
        if (result.Report!.Schema > CliJson.SupportedSchema)
            ShowResult(InfoBarSeverity.Informational, Loc.Get("Formats_NewerCli"), Loc.Get("Formats_NewerCliText"));
        RefreshPendingBanner();
        UpdateControls();
        if (preselected && !ResultBar.IsOpen)
            ShowResult(InfoBarSeverity.Informational, Loc.Get("Formats_Preselected"), Loc.Get("Formats_PreselectedText"));
    }

    private void Model_Changed(object? sender, EventArgs e) => UpdateControls();

    private void UpdateControls()
    {
        bool busy = _state.IsBusy;
        bool hasModel = _model is not null;
        var diff = _model?.ComputeDiff();
        ApplyButton.IsEnabled = !busy && diff is { IsEmpty: false };
        RecommendedButton.IsEnabled = SelectAllButton.IsEnabled = SelectNoneButton.IsEnabled = !busy && hasModel;
        AvailableList.IsEnabled = !busy;
        SearchBox.IsEnabled = hasModel;
        Busy.IsActive = busy;
        if (busy) return;   // DiffText shows the progress step meanwhile
        ApplyLabel.Text = diff is { IsEmpty: false } ? Loc.Format("Formats_ApplyCount", diff.ChangeCount) : Loc.Get("Formats_Appliquer");
        // The number of changes is already on the Apply button: nothing more to say next to it.
        DiffText.Text = diff is null || diff.IsEmpty ? (hasModel ? Loc.Get("Formats_NoChange") : "") : "";
    }

    private void ApplyView(FormatsView view)
    {
        _settingView = true;
        AvailableList.ItemTemplate = (DataTemplate)Resources[view == FormatsView.Compact ? "ModuleCompactTemplate" : "ModuleTemplate"];
        ViewSelector.SelectedItem = view == FormatsView.Compact ? CompactItem : DetailedItem;
        _settingView = false;
    }

    private void ViewSelector_SelectionChanged(SelectorBar sender, SelectorBarSelectionChangedEventArgs args)
    {
        if (_settingView) return;
        var view = ReferenceEquals(sender.SelectedItem, CompactItem) ? FormatsView.Compact : FormatsView.Detailed;
        if (view == _state.Settings.FormatsView) return;
        _state.Settings.FormatsView = view;
        _state.SaveSettings();
        // A new item template only applies to items generated afterwards: hand the same list over again.
        var items = AvailableList.ItemsSource;
        AvailableList.ItemsSource = null;
        AvailableList.ItemTemplate = (DataTemplate)Resources[view == FormatsView.Compact ? "ModuleCompactTemplate" : "ModuleTemplate"];
        AvailableList.ItemsSource = items;
    }

    private void SearchBox_TextChanged(AutoSuggestBox sender, AutoSuggestBoxTextChangedEventArgs args) => ApplyFilter();

    // Full labels need about 900 px; below that the buttons keep their icon (the tooltip carries the text).
    private void Toolbar_SizeChanged(object sender, SizeChangedEventArgs e)
    {
        var compact = e.NewSize.Width < 900;
        RecommendedLabel.Visibility = compact ? Visibility.Collapsed : Visibility.Visible;
    }

    private void ApplyFilter()
    {
        if (_model is null) return;
        _model.Filter(SearchBox.Text);
        // The "not available yet" heading only shows when at least one of those cards is visible.
        UnavailableSection.Visibility = _model.UnavailableModules.Any(m => m.IsVisible) ? Visibility.Visible : Visibility.Collapsed;
    }

    private void Recommended_Click(object sender, RoutedEventArgs e) => _model?.ApplyRecommended();

    private void SelectAll_Click(object sender, RoutedEventArgs e) => _model?.SelectAll();

    private void SelectNone_Click(object sender, RoutedEventArgs e) => _model?.SelectNone();

    /// <summary>The package to copy first when the decoders are not copied to the runtime folder yet (the start-up
    /// assistant was skipped): the copy and the activation then share one administrator prompt.</summary>
    private string? RuntimePackageToCopy() =>
        _state.LastStatus?.Report is { Runtime.Installed: false } ? _state.PackageDirectoryForInstall() : null;

    private async void Retry_Click(object sender, RoutedEventArgs e) => await ReloadAsync();

    private void OpenSettings_Click(object sender, RoutedEventArgs e) => _window?.NavigateTo("settings");

    private async void Apply_Click(object sender, RoutedEventArgs e)
    {
        if (_model is null || _state.IsBusy) return;
        var diff = _model.ComputeDiff();
        if (diff.IsEmpty) return;

        var dialog = new ContentDialog
        {
            XamlRoot = XamlRoot,
            Title = Loc.Get("Formats_ApplyQuestion"),
            Content = BuildDiffView(diff, RuntimePackageToCopy() is not null),
            PrimaryButtonText = Loc.Get("Formats_Appliquer"),
            SecondaryButtonText = Loc.Get("Formats_Revert"),
            CloseButtonText = Loc.Get("Formats_Close"),
            DefaultButton = ContentDialogButton.Primary,
            RequestedTheme = ActualTheme,
        };
        var choice = await dialog.ShowAsync();
        if (choice == ContentDialogResult.Secondary)
        {
            _model.ResetToCurrent();
            return;
        }
        if (choice != ContentDialogResult.Primary) return;

        // Formats whose component is missing: go on without them (remembered), or install the component too.
        string? installComponent = null;
        if (diff.Blocked.Count > 0)
        {
            var decision = await AskAboutMissingComponentAsync(diff.Blocked);
            if (decision is null) return;
            foreach (var group in diff.Blocked.GroupBy(b => b.Component))
                _state.Settings.AddPending(group.Key, group.Select(b => b.Ext));
            _state.SaveSettings();
            if (decision == true) installComponent = diff.Blocked[0].Component;
        }

        var applied = _model.ComputeDiff(excludeBlocked: true);
        IReadOnlyList<CliCommand> commands;
        try
        {
            commands = SelectionModel.BuildCommands(applied, RuntimePackageToCopy());
        }
        catch (ArgumentException ex)
        {
            ShowResult(InfoBarSeverity.Error, Loc.Get("Msg_FailureTitle"), ex.Message);
            return;
        }

        var refused = false;
        if (commands.Count > 0)
        {
            ResultBar.IsOpen = false;
            DiffText.Text = Loc.Get("Formats_Applying");
            var progress = new Progress<ProgressLine>(p =>
                DiffText.Text = Messages.CliText(p.Step, "") is { Length: > 0 } step ? $"{step} ({p.Progress:P0})" : p.Progress.ToString("P0"));
            IReadOnlyList<CliResult<CommandReport>> results;
            try
            {
                results = await _state.RunWriteAsync(commands, progress);
            }
            catch (InvalidOperationException ex)
            {
                ShowResult(InfoBarSeverity.Warning, Loc.Get("Common_Wait"), ex.Message);
                return;
            }

            var (ok, title, text) = Messages.Summarize(results);
            refused = results.Any(r => r.Outcome == CliOutcome.ElevationRefused);
            // Reload even after a failure: part of the batch may have been applied.
            if (!refused) await ReloadAsync(keepResult: true);
            else UpdateControls();
            ShowResult(ok ? InfoBarSeverity.Success : refused ? InfoBarSeverity.Warning : InfoBarSeverity.Error, title, text);
            if (!ok) return;
        }
        else
        {
            await ReloadAsync(keepResult: true);
            ShowResult(InfoBarSeverity.Informational, Loc.Get("Formats_NothingYet"), Loc.Get("Formats_NothingYetText"));
        }

        if (installComponent is not null && !refused)
        {
            ComponentsPage.RequestedComponent = installComponent;
            _window?.NavigateTo("components");
        }
    }

    /// <summary>Asks what to do with the checked formats whose component is missing. True: also install the
    /// component now; false: only go on without it; null: cancel.</summary>
    private async Task<bool?> AskAboutMissingComponentAsync(IReadOnlyList<BlockedExtension> blocked)
    {
        var component = ModuleCatalog.ComponentName(blocked[0].Component);
        var formats = string.Join(", ", blocked.Select(b => b.FormatId.ToUpperInvariant()).Distinct());
        var content = new StackPanel { Spacing = 8, MinWidth = 380 };
        content.Children.Add(new TextBlock
        {
            TextWrapping = TextWrapping.Wrap,
            Text = Loc.Format("Formats_Missing1", formats, component),
        });
        content.Children.Add(new TextBlock
        {
            TextWrapping = TextWrapping.Wrap,
            Text = Loc.Format("Formats_Missing2", formats, component),
        });
        var dialog = new ContentDialog
        {
            XamlRoot = XamlRoot,
            Title = Loc.Format("Formats_MissingTitle", component),
            Content = content,
            PrimaryButtonText = Loc.Format("Formats_MissingSkip", formats),
            SecondaryButtonText = Loc.Format("Formats_MissingInstall", component),
            CloseButtonText = Loc.Get("Common_Cancel"),
            DefaultButton = ContentDialogButton.Primary,
            RequestedTheme = ActualTheme,
        };
        dialog.Resources["ContentDialogMaxWidth"] = 760.0;   // the three buttons share the width: long labels need room
        return await dialog.ShowAsync() switch
        {
            ContentDialogResult.Primary => false,
            ContentDialogResult.Secondary => true,
            _ => null,
        };
    }

    /// <summary>Banner at the top when a component the user was waiting for has been detected.</summary>
    private void RefreshPendingBanner()
    {
        _pending = null;
        PendingBar.IsOpen = false;
        if (_model is null) return;
        var settings = _state.Settings;
        bool changed = false;
        foreach (var (component, list) in settings.PendingComponentExtensions.ToList())
        {
            var obsolete = _model.ObsoletePending(list);
            if (obsolete.Count == 0) continue;
            settings.RemovePending(component, obsolete);
            changed = true;
        }
        if (changed) _state.SaveSettings();
        _pending = _model.ReadyPending(settings.PendingComponentExtensions).FirstOrDefault();
        if (_pending is null) return;
        PendingBar.Title = Loc.Format("Formats_PendingTitle", _pending.ComponentName, _pending.Label);
        PendingBar.Message = Loc.Get("Formats_PendingText");
        PendingBar.IsOpen = true;
    }

    private async void PendingActivate_Click(object sender, RoutedEventArgs e)
    {
        if (_pending is not { } pending || _state.IsBusy) return;
        var commands = SelectionModel.BuildActivation(pending.Extensions, RuntimePackageToCopy());
        PendingBar.IsOpen = false;
        DiffText.Text = Loc.Get("Formats_Activating");
        IReadOnlyList<CliResult<CommandReport>> results;
        try
        {
            results = await _state.RunWriteAsync(commands, null);
        }
        catch (InvalidOperationException ex)
        {
            ShowResult(InfoBarSeverity.Warning, Loc.Get("Common_Wait"), ex.Message);
            return;
        }
        var (ok, title, text) = Messages.Summarize(results);
        var refused = results.Any(r => r.Outcome == CliOutcome.ElevationRefused);
        if (ok)
        {
            _state.Settings.RemovePending(pending.Component, pending.Extensions.Select(x => x.Ext));
            _state.SaveSettings();
        }
        if (!refused) await ReloadAsync(keepResult: true);
        else UpdateControls();
        ShowResult(ok ? InfoBarSeverity.Success : refused ? InfoBarSeverity.Warning : InfoBarSeverity.Error, title, text);
    }

    private void ShowResult(InfoBarSeverity severity, string title, string message)
    {
        ResultBar.Severity = severity;
        ResultBar.Title = title;
        ResultBar.Message = message;
        ResultBar.IsOpen = true;
    }

    private static UIElement BuildDiffView(SelectionDiff d, bool copyRuntime)
    {
        var panel = new StackPanel { Spacing = 12, MinWidth = 380 };
        void Section(string title, IReadOnlyList<string> items)
        {
            if (items.Count == 0) return;
            var block = new StackPanel { Spacing = 2 };
            block.Children.Add(new TextBlock
            {
                Text = $"{title} ({items.Count})",
                Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"],
            });
            block.Children.Add(new TextBlock { Text = string.Join(", ", items), TextWrapping = TextWrapping.Wrap });
            panel.Children.Add(block);
        }
        Section(Loc.Get("Diff_ModulesOn"), d.ModulesAdded);
        Section(Loc.Get("Diff_ModulesOff"), d.ModulesRemoved);
        Section(Loc.Get("Diff_ExtAdded"), d.ExtensionsAdded.Except(d.Blocked.Select(x => x.Ext)).ToList());
        Section(Loc.Get("Diff_ExtRemoved"), d.ExtensionsRemoved);
        foreach (var group in d.Blocked.GroupBy(b => b.Component))
            Section(Loc.Format("Diff_Waiting", ModuleCatalog.ComponentName(group.Key)), group.Select(b => b.Ext).ToList());
        if (d.ExtensionsAdded.Count == 0 && d.ExtensionsRemoved.Count == 0 && d.Blocked.Count == 0)
            panel.Children.Add(new TextBlock { Text = Loc.Get("Diff_ModulesOnly"), TextWrapping = TextWrapping.Wrap });
        if (copyRuntime && d.ModulesToInstall.Count > 0)
            panel.Children.Add(new TextBlock
            {
                Text = Loc.Get("Diff_CopyFirst"),
                TextWrapping = TextWrapping.Wrap,
            });
        panel.Children.Add(new TextBlock
        {
            Text = Loc.Get("Diff_Admin"),
            TextWrapping = TextWrapping.Wrap,
            Style = (Style)Application.Current.Resources["CaptionTextBlockStyle"],
        });
        return new ScrollViewer { Content = panel, MaxHeight = 420 };
    }
}
