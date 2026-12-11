using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using OmniCodec.Core;

namespace OmniCodec.App;

public sealed partial class FormatsPage : Page
{
    private readonly AppState _state = AppState.Current;
    private SelectionModel? _model;
    private MainWindow? _window;
    private bool _loadedOnce;

    public FormatsPage()
    {
        InitializeComponent();
        _state.BusyChanged += (_, _) => DispatcherQueue.TryEnqueue(UpdateControls);
    }

    protected override async void OnNavigatedTo(NavigationEventArgs e)
    {
        _window = e.Parameter as MainWindow ?? _window;
        // Status changes made elsewhere (État page) are picked up when coming back.
        if (!_loadedOnce || !ReferenceEquals(_state.LastStatus?.Report, _lastLoaded))
        {
            _loadedOnce = true;
            await ReloadAsync();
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
            ModuleList.ItemsSource = null;
            if (result.Outcome == CliOutcome.CliMissing)
            {
                CliMissingBar.Message = Messages.CliMissing;
                CliMissingBar.IsOpen = true;
                EmptyText.Text = "Aucun format à afficher sans omnicodec.exe.";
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
        _model.Filter(SearchBox.Text);
        ModuleList.ItemsSource = _model.Modules;
        if (_model.Modules.Count == 0)
        {
            EmptyText.Text = "omnicodec.exe ne signale aucun module.";
            EmptyState.Visibility = Visibility.Visible;
        }
        if (result.Report!.Schema > CliJson.SupportedSchema)
            ShowResult(InfoBarSeverity.Informational, "Version plus récente d'omnicodec.exe",
                "omnicodec.exe utilise un format de réponse plus récent que cette application ; certaines informations peuvent manquer.");
        UpdateControls();
    }

    private void Model_Changed(object? sender, EventArgs e) => UpdateControls();

    private void UpdateControls()
    {
        bool busy = _state.IsBusy;
        bool hasModel = _model is not null;
        var diff = _model?.ComputeDiff();
        ApplyButton.IsEnabled = !busy && diff is { IsEmpty: false };
        RecommendedButton.IsEnabled = !busy && hasModel;
        ResetButton.IsEnabled = !busy && diff is { IsEmpty: false };
        ModuleList.IsEnabled = !busy;
        SearchBox.IsEnabled = hasModel;
        Busy.IsActive = busy;
        if (busy) return;   // DiffText shows the progress step meanwhile
        DiffText.Text = diff is null || diff.IsEmpty ? (hasModel ? "Aucun changement" : "")
            : DiffSummary(diff);
    }

    private static string DiffSummary(SelectionDiff d)
    {
        var parts = new List<string>();
        if (d.ExtensionsAdded.Count > 0) parts.Add($"+{d.ExtensionsAdded.Count} extension(s)");
        if (d.ExtensionsRemoved.Count > 0) parts.Add($"−{d.ExtensionsRemoved.Count} extension(s)");
        if (parts.Count == 0) parts.Add("Modules modifiés");
        return string.Join(", ", parts);
    }

    private void SearchBox_TextChanged(AutoSuggestBox sender, AutoSuggestBoxTextChangedEventArgs args) =>
        _model?.Filter(sender.Text);

    private void Recommended_Click(object sender, RoutedEventArgs e) => _model?.ApplyRecommended();

    private void Reset_Click(object sender, RoutedEventArgs e) => _model?.ResetToCurrent();

    private async void Retry_Click(object sender, RoutedEventArgs e) => await ReloadAsync();

    private void OpenSettings_Click(object sender, RoutedEventArgs e) => _window?.NavigateTo("settings");

    private async void Apply_Click(object sender, RoutedEventArgs e)
    {
        if (_model is null || _state.IsBusy) return;
        var diff = _model.ComputeDiff();
        if (diff.IsEmpty) return;

        IReadOnlyList<CliCommand> commands;
        try
        {
            commands = SelectionModel.BuildCommands(diff);
        }
        catch (ArgumentException ex)
        {
            ShowResult(InfoBarSeverity.Error, "Échec", ex.Message);
            return;
        }

        var dialog = new ContentDialog
        {
            XamlRoot = XamlRoot,
            Title = "Appliquer les modifications ?",
            Content = BuildDiffView(diff),
            PrimaryButtonText = "Appliquer",
            CloseButtonText = "Annuler",
            DefaultButton = ContentDialogButton.Primary,
            RequestedTheme = ActualTheme,
        };
        if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;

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
        var refused = results.Any(r => r.Outcome == CliOutcome.ElevationRefused);
        // Reload even after a failure: part of the batch may have been applied.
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

    private static UIElement BuildDiffView(SelectionDiff d)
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
        Section("Extensions ajoutées", d.ExtensionsAdded);
        Section("Extensions retirées", d.ExtensionsRemoved);
        if (d.ExtensionsAdded.Count == 0 && d.ExtensionsRemoved.Count == 0)
            panel.Children.Add(new TextBlock { Text = "La sélection des modules change, sans effet sur les extensions.", TextWrapping = TextWrapping.Wrap });
        panel.Children.Add(new TextBlock
        {
            Text = "Windows demandera l'autorisation administrateur pour cette seule opération.",
            TextWrapping = TextWrapping.Wrap,
            Style = (Style)Application.Current.Resources["CaptionTextBlockStyle"],
        });
        return new ScrollViewer { Content = panel, MaxHeight = 420 };
    }
}
