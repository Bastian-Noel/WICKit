using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using WICKit.Core;
using System.Net.Http;

namespace WICKit.App;

/// <summary>Sample files and the Explorer folder view used to check thumbnails before and after enabling WICKit. The view
/// opens in its own window (<see cref="ExplorerHost"/>): it cannot be embedded in a WinUI 3 window.</summary>
public sealed partial class PreviewPage : Page
{
    private readonly AppState _state = AppState.Current;
    private readonly SamplesController _samples;
    private MainWindow? _window;
    private ExplorerHost? _host;

    public PreviewPage()
    {
        InitializeComponent();
        _samples = new SamplesController(new SamplesStore(),
            () => SamplesSources.Locate(_state.AppVersion, _state.AppDirectory, Environment.CurrentDirectory));
        _samples.Changed += (_, _) => DispatcherQueue.TryEnqueue(UpdateSamplesUi);
        ActualThemeChanged += (_, _) => _host?.SetDark(IsDark);
    }

    private bool IsDark => ActualTheme == ElementTheme.Dark;

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        _window = e.Parameter as MainWindow ?? _window;
        UpdateMode();
        _ = LoadIconsAsync();
    }

    /// <summary>The preview window is a tool of this page: leaving the page leaves it open (it stays useful while
    /// the user changes formats), but it is closed with the page when the samples are removed.</summary>
    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
    }

    private void UpdateMode()
    {
        _samples.Refresh();
        UpdateSamplesUi();
    }

    private void UpdateSamplesUi()
    {
        bool installed = _samples.Phase == SamplesPhase.Installed;
        EmptyPanel.Visibility = installed ? Visibility.Collapsed : Visibility.Visible;
        Toolbar.Visibility = installed ? Visibility.Visible : Visibility.Collapsed;
        IntroText.Text = installed
            ? Loc.Get("Preview_IntroInstalled")
            : Loc.Get("Preview_IntroEmpty");
        if (!installed)
        {
            _host?.Close();
            var busy = _samples.IsBusy;
            InstallButton.IsEnabled = _samples.CanInstall;
            ProgressPanel.Visibility = busy ? Visibility.Visible : Visibility.Collapsed;
            InstallProgress.Value = _samples.Fraction;
            ProgressText.Text = _samples.Phase == SamplesPhase.Downloading
                ? Loc.Format("Preview_Downloading", (_samples.Fraction / SamplesStore.DownloadFraction).ToString("P0"))
                : busy ? Loc.Format("Preview_Installing", _samples.Fraction.ToString("P0")) : "";
            SourceText.Text = _samples.Source is null
                ? Loc.Format("Preview_NoSource", SamplesStore.PackName)
                : busy ? "" : _samples.Source.Describe();
            if (_samples.Error is { } error) ShowMessage(InfoBarSeverity.Error, Loc.Get("Preview_InstallFailed"), error);
            else if (MessageBar.Severity == InfoBarSeverity.Error && !busy) MessageBar.IsOpen = false;
        }
        else if (_samples.Error is { } error) ShowMessage(InfoBarSeverity.Error, Loc.Get("Preview_RemoveFailed"), error);
    }

    private void ShowMessage(InfoBarSeverity severity, string title, string message)
    {
        MessageBar.Severity = severity;
        MessageBar.Title = title;
        MessageBar.Message = message;
        MessageBar.IsOpen = true;
    }

    /// <summary>Opens the preview window on the sample folder, or brings it to the front.</summary>
    private void OpenPreview()
    {
        if (_window is null || _samples.Phase != SamplesPhase.Installed) return;
        _host ??= new ExplorerHost(_window.Hwnd);
        var error = _host.Open(_samples.Store.Folder, IsDark);
        if (error is not null) ShowMessage(InfoBarSeverity.Error, Loc.Get("Preview_Unavailable"), error);
        else if (MessageBar.Severity == InfoBarSeverity.Error) MessageBar.IsOpen = false;
    }

    private void OpenPreview_Click(object sender, RoutedEventArgs e) => OpenPreview();

    private async void Install_Click(object sender, RoutedEventArgs e)
    {
        if (!_samples.CanInstall) return;
        MessageBar.IsOpen = false;
        await _samples.InstallAsync();
        if (_samples.Phase == SamplesPhase.Installed)
        {
            ShowMessage(InfoBarSeverity.Success, Loc.Get("Preview_Installed"), Loc.Format("Preview_InstalledText", _samples.FileCount, _samples.Store.Folder));
            OpenPreview();
        }
    }

    private void Remove_Click(object sender, RoutedEventArgs e)
    {
        _host?.Close();   // the view holds the folder open
        MessageBar.IsOpen = false;
        _samples.Remove();
    }

    private void Refresh_Click(object sender, RoutedEventArgs e)
    {
        OpenPreview();
    }

    private async void ClearCache_Click(object sender, RoutedEventArgs e)
    {
        ClearCacheButton.IsEnabled = false;
        try
        {
            var command = new CliCommand(["clear-cache", "--json"], true, Loc.Get("Cmd_ClearCache"));
            var results = await _state.RunWriteAsync([command], null);
            var r = results.FirstOrDefault();
            if (r is { Success: true })
            {
                ShowMessage(InfoBarSeverity.Success, Loc.Get("Cache_Cleared"), Messages.CliText(r.Report?.Message, Messages.Summarize(results).Text));
                if (_host is { IsOpen: true }) OpenPreview();
            }
            else
            {
                var (_, title, text) = Messages.Summarize(results);
                ShowMessage(r?.Outcome == CliOutcome.ElevationRefused ? InfoBarSeverity.Warning : InfoBarSeverity.Error, title, text);
            }
        }
        catch (InvalidOperationException ex)
        {
            ShowMessage(InfoBarSeverity.Warning, Loc.Get("Common_Wait"), ex.Message);
        }
        finally
        {
            ClearCacheButton.IsEnabled = true;
        }
    }
}
