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
                EmptyText.Text = "Aucun format à afficher sans wickit.exe.";
            }
            else
            {
                EmptyText.Text = "Impossible de lire l'état des formats. " + result.Message;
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
            EmptyText.Text = "wickit.exe ne signale aucun module.";
            EmptyState.Visibility = Visibility.Visible;
        }
        if (result.Report!.Schema > CliJson.SupportedSchema)
            ShowResult(InfoBarSeverity.Informational, "Version plus récente d'wickit.exe",
                "wickit.exe utilise un format de réponse plus récent que cette application ; certaines informations peuvent manquer.");
        RefreshPendingBanner();
        UpdateControls();
        if (preselected && !ResultBar.IsOpen)
            ShowResult(InfoBarSeverity.Informational, "Sélection recommandée pré-cochée",
                "Vérifiez les formats cochés, puis cliquez sur Appliquer pour les activer.");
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
        ApplyLabel.Text = diff is { IsEmpty: false } ? $"Appliquer ({diff.ChangeCount})" : "Appliquer";
        // The number of changes is already on the Apply button: nothing more to say next to it.
        DiffText.Text = diff is null || diff.IsEmpty ? (hasModel ? "Aucun changement" : "") : "";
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
            Title = "Appliquer les modifications ?",
            Content = BuildDiffView(diff, RuntimePackageToCopy() is not null),
            PrimaryButtonText = "Appliquer",
            SecondaryButtonText = "Revenir à l'état installé",
            CloseButtonText = "Fermer",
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
            ShowResult(InfoBarSeverity.Error, "Échec", ex.Message);
            return;
        }

        var refused = false;
        if (commands.Count > 0)
        {
            ResultBar.IsOpen = false;
            DiffText.Text = "Application en cours…";
            var progress = new Progress<ProgressLine>(p =>
                DiffText.Text = p.Step is null ? $"{p.Progress:P0}" : $"{p.Step} ({p.Progress:P0})");
            IReadOnlyList<CliResult<CommandReport>> results;
            try
            {
                results = await _state.RunWriteAsync(commands, progress);
            }
            catch (InvalidOperationException ex)
            {
                ShowResult(InfoBarSeverity.Warning, "Patientez", ex.Message);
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
            ShowResult(InfoBarSeverity.Informational, "Rien à activer pour l'instant",
                "Ces formats seront proposés dès que le composant sera installé.");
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
            Text = $"{formats} ne peut pas être activé tant que {component} n'est pas installé (ou n'est pas assez récent).",
        });
        content.Children.Add(new TextBlock
        {
            TextWrapping = TextWrapping.Wrap,
            Text = $"Dans les deux cas, le reste de votre sélection est activé maintenant, sans {formats} pour l'instant ; {formats} sera proposé dès que {component} sera détecté.",
        });
        var dialog = new ContentDialog
        {
            XamlRoot = XamlRoot,
            Title = $"{component} est nécessaire",
            Content = content,
            PrimaryButtonText = $"Activer le reste sans {formats}",
            SecondaryButtonText = $"Installer {component}",
            CloseButtonText = "Annuler",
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
        PendingBar.Title = $"{_pending.ComponentName} est installé : activer {_pending.Label} maintenant ?";
        PendingBar.Message = "Une seule demande d'autorisation administrateur.";
        PendingBar.IsOpen = true;
    }

    private async void PendingActivate_Click(object sender, RoutedEventArgs e)
    {
        if (_pending is not { } pending || _state.IsBusy) return;
        var commands = SelectionModel.BuildActivation(pending.Extensions, RuntimePackageToCopy());
        PendingBar.IsOpen = false;
        DiffText.Text = "Activation en cours…";
        IReadOnlyList<CliResult<CommandReport>> results;
        try
        {
            results = await _state.RunWriteAsync(commands, null);
        }
        catch (InvalidOperationException ex)
        {
            ShowResult(InfoBarSeverity.Warning, "Patientez", ex.Message);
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
        Section("Modules activés", d.ModulesAdded);
        Section("Modules désactivés", d.ModulesRemoved);
        Section("Extensions ajoutées", d.ExtensionsAdded.Except(d.Blocked.Select(x => x.Ext)).ToList());
        Section("Extensions retirées", d.ExtensionsRemoved);
        foreach (var group in d.Blocked.GroupBy(b => b.Component))
            Section($"En attente de {ModuleCatalog.ComponentName(group.Key)}", group.Select(b => b.Ext).ToList());
        if (d.ExtensionsAdded.Count == 0 && d.ExtensionsRemoved.Count == 0 && d.Blocked.Count == 0)
            panel.Children.Add(new TextBlock { Text = "La sélection des modules change, sans effet sur les extensions.", TextWrapping = TextWrapping.Wrap });
        if (copyRuntime && d.ModulesToInstall.Count > 0)
            panel.Children.Add(new TextBlock
            {
                Text = "Les décodeurs sont d'abord copiés dans C:\\Program Files\\WICKit, pour que les formats restent actifs même si ce fichier est déplacé.",
                TextWrapping = TextWrapping.Wrap,
            });
        panel.Children.Add(new TextBlock
        {
            Text = "Windows demandera l'autorisation administrateur pour cette seule opération.",
            TextWrapping = TextWrapping.Wrap,
            Style = (Style)Application.Current.Resources["CaptionTextBlockStyle"],
        });
        return new ScrollViewer { Content = panel, MaxHeight = 420 };
    }
}
