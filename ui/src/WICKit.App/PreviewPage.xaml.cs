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
            ? "L'aperçu s'ouvre dans une fenêtre qui est la vue de l'Explorateur Windows : ce que vous y voyez est ce que Windows affiche réellement."
            : "Installez des fichiers d'exemple (un par format) pour voir dans l'Explorateur les miniatures que Windows affiche.";
        if (!installed)
        {
            _host?.Close();
            var busy = _samples.IsBusy;
            InstallButton.IsEnabled = _samples.CanInstall;
            ProgressPanel.Visibility = busy ? Visibility.Visible : Visibility.Collapsed;
            InstallProgress.Value = _samples.Fraction;
            ProgressText.Text = _samples.Phase == SamplesPhase.Downloading
                ? $"Téléchargement depuis GitHub… {_samples.Fraction / SamplesStore.DownloadFraction:P0}"
                : busy ? $"Installation… {_samples.Fraction:P0}" : "";
            SourceText.Text = _samples.Source is null
                ? "Les fichiers d'exemple ne sont pas disponibles : le téléchargement n'est pas configuré et aucun fichier " +
                  $"{SamplesStore.PackName} (avec son empreinte .sha256) n'a été trouvé à côté de l'application."
                : busy ? "" : $"Ils seront {_samples.Source.Describe()}.";
            if (_samples.Error is { } error) ShowMessage(InfoBarSeverity.Error, "Installation impossible", error);
            else if (MessageBar.Severity == InfoBarSeverity.Error && !busy) MessageBar.IsOpen = false;
        }
        else if (_samples.Error is { } error) ShowMessage(InfoBarSeverity.Error, "Suppression impossible", error);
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
        if (error is not null) ShowMessage(InfoBarSeverity.Error, "Aperçu indisponible", error);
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
            ShowMessage(InfoBarSeverity.Success, "Exemples installés", $"{_samples.FileCount} fichiers dans {_samples.Store.Folder}");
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
            var command = new CliCommand(["clear-cache", "--json"], true, "Cache des miniatures");
            var results = await _state.RunWriteAsync([command], null);
            var r = results.FirstOrDefault();
            if (r is { Success: true })
            {
                ShowMessage(InfoBarSeverity.Success, "Cache des miniatures vidé", r.Report?.Message ?? Messages.Summarize(results).Text);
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
            ShowMessage(InfoBarSeverity.Warning, "Patientez", ex.Message);
        }
        finally
        {
            ClearCacheButton.IsEnabled = true;
        }
    }
}
