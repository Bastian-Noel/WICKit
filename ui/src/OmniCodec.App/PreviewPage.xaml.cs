using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using OmniCodec.Core;
using System.Net.Http;

namespace OmniCodec.App;

/// <summary>Explorer folder view (IExplorerBrowser) to check thumbnails before and after enabling OmniCodec.
/// The view is a native child window: it is positioned over <c>ViewHost</c> and destroyed when the page is left
/// (a Win32 window would otherwise stay on top of every other page).</summary>
public sealed partial class PreviewPage : Page
{
    private readonly SamplesStore _samples = new();
    private string? _folder;   // the sample folder while installed; null = empty state, no native view

    private readonly AppState _state = AppState.Current;
    private MainWindow? _window;
    private ExplorerHost? _host;
    private ExplorerHost.NativeRect _lastRect;
    private bool _active;
    private bool _syncing;
    private bool _syncQueued;
    private XamlRoot? _root;

    public PreviewPage()
    {
        InitializeComponent();
        LayoutUpdated += (_, _) => QueueSync();
        Unloaded += (_, _) => DestroyView();
    }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        _window = e.Parameter as MainWindow ?? _window;
        _active = true;
        UpdateMode();
        _ = LoadIconsAsync();
        _root = XamlRoot;
        if (_root is not null) _root.Changed += Root_Changed;   // DPI / size changes of the window
        QueueSync();
    }

    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        _active = false;
        if (_root is not null) _root.Changed -= Root_Changed;
        _root = null;
        DestroyView();
    }

    /// <summary>Decides what the page shows: the view of the sample folder, or the empty state (no native view).</summary>
    private void UpdateMode()
    {
        _folder = _samples.GetState().Installed ? _samples.Folder : null;
        bool view = _folder is not null;
        EmptyPanel.Visibility = view ? Visibility.Collapsed : Visibility.Visible;
        Toolbar.Visibility = ViewHost.Visibility = view ? Visibility.Visible : Visibility.Collapsed;
        IntroText.Text = view
            ? "La vue ci-dessous est celle de l'Explorateur Windows : ce que vous y voyez est ce que Windows affiche réellement."
            : "Installez un dossier d'exemples pour voir les miniatures de chaque format.";
        if (!view) { DestroyView(); UpdateSource(); }
        else QueueSync();
    }

    private void Root_Changed(XamlRoot sender, XamlRootChangedEventArgs args) => QueueSync();
    private void ViewHost_Loaded(object sender, RoutedEventArgs e) => QueueSync();
    private void ViewHost_SizeChanged(object sender, SizeChangedEventArgs e) => QueueSync();

    /// <summary>Layout events only schedule the sync: creating, moving or navigating the native view pumps
    /// messages, and doing that inside a XAML layout pass re-enters layout, which WinUI ends with a fail-fast
    /// (0xC000027B, E_UNEXPECTED). One queued sync at a time.</summary>
    private void QueueSync()
    {
        if (_syncQueued || !_active) return;
        _syncQueued = DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () =>
        {
            _syncQueued = false;
            SyncView();
        });
    }

    /// <summary>Client-area rectangle (physical pixels) of the placeholder, or null while it has no size.</summary>
    private ExplorerHost.NativeRect? CurrentRect()
    {
        if (XamlRoot is null || ViewHost.ActualWidth < 1 || ViewHost.ActualHeight < 1 || !ViewHost.IsLoaded) return null;
        var scale = XamlRoot.RasterizationScale;
        var b = ViewHost.TransformToVisual(null).TransformBounds(new Windows.Foundation.Rect(0, 0, ViewHost.ActualWidth, ViewHost.ActualHeight));
        // Keep the 1 px border of the placeholder visible around the native view.
        int border = Math.Max(1, (int)Math.Round(scale));
        int left = (int)Math.Round(b.Left * scale) + border, top = (int)Math.Round(b.Top * scale) + border;
        int right = (int)Math.Round(b.Right * scale) - border, bottom = (int)Math.Round(b.Bottom * scale) - border;
        return right - left < 8 || bottom - top < 8 ? null : new ExplorerHost.NativeRect(left, top, right, bottom);
    }

    /// <summary>Creates the view on first call, then keeps it aligned with the placeholder.</summary>
    private void SyncView()
    {
        if (!_active || _window is null || _syncing) return;
        if (CurrentRect() is not { } rect) return;
        _syncing = true;
        try
        {
            if (_host is { IsCreated: true })
            {
                if (!rect.Equals(_lastRect)) _host.SetBounds(rect);
                _lastRect = rect;
                return;
            }
            _host?.Dispose();
            _host = new ExplorerHost(_window.Hwnd);
            var error = _host.Create(rect);
            _lastRect = rect;
            if (error is not null)
            {
                _host = null;
                ShowMessage(InfoBarSeverity.Error, "Vue de l'Explorateur indisponible", error);
                return;
            }
            MessageBar.IsOpen = false;
            Navigate();
        }
        finally
        {
            _syncing = false;
        }
    }

    private void Navigate()
    {
        if (_host is null || _folder is null) return;
        var error = _host.Browse(_folder);
        if (error is not null) ShowMessage(InfoBarSeverity.Error, "Dossier non affiché", error);
        else if (MessageBar.Severity == InfoBarSeverity.Error) MessageBar.IsOpen = false;
    }

    private void DestroyView()
    {
        _host?.Dispose();
        _host = null;
        _lastRect = default;
    }

    private void ShowMessage(InfoBarSeverity severity, string title, string message)
    {
        MessageBar.Severity = severity;
        MessageBar.Title = title;
        MessageBar.Message = message;
        MessageBar.IsOpen = true;
    }

    private SamplesSource? _source;

    /// <summary>Looks for the pack (download address, else a zip next to the exe or in builds\app) and enables the
    /// button, or explains why there is nothing to install.</summary>
    private void UpdateSource()
    {
        _source = SamplesSources.Locate(_state.AppVersion, _state.AppDirectory, Environment.CurrentDirectory);
        InstallButton.IsEnabled = _source is not null && !_installing;
        SourceText.Text = _source is null
            ? "Les fichiers d'exemple ne sont pas disponibles pour le moment : le téléchargement n'est pas encore en ligne et aucun fichier " +
              $"{SamplesSources.ZipName(_state.AppVersion)} (avec son empreinte .sha256) n'a été trouvé à côté de l'application."
            : $"Ils seront {_source.Describe()}.";
    }

    private bool _installing;

    private async void Install_Click(object sender, RoutedEventArgs e)
    {
        if (_source is not { } source || _installing) return;
        _installing = true;
        InstallButton.IsEnabled = false;
        ProgressPanel.Visibility = Visibility.Visible;
        InstallProgress.Value = 0;
        ProgressText.Text = source.IsRemote ? "Téléchargement…" : "Copie des exemples…";
        var progress = new Progress<double>(f =>
        {
            InstallProgress.Value = f;
            ProgressText.Text = (source.IsRemote && f < 0.7 ? "Téléchargement… " : "Installation… ") + $"{f:P0}";
        });
        try
        {
            await _samples.InstallFromSourceAsync(source, progress);
            MessageBar.IsOpen = false;
            _installing = false;
            UpdateMode();
            ShowMessage(InfoBarSeverity.Success, "Exemples installés", $"{_samples.GetState().FileCount} fichiers dans {_samples.Folder}");
        }
        catch (Exception ex) when (ex is InvalidDataException or IOException or UnauthorizedAccessException or HttpRequestException or TaskCanceledException)
        {
            ShowMessage(InfoBarSeverity.Error, "Installation impossible", ex.Message);
        }
        finally
        {
            _installing = false;
            ProgressPanel.Visibility = Visibility.Collapsed;
            UpdateSource();
        }
    }

    private void Remove_Click(object sender, RoutedEventArgs e)
    {
        DestroyView();   // the view holds the folder open
        try
        {
            _samples.Remove();
            MessageBar.IsOpen = false;
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            ShowMessage(InfoBarSeverity.Error, "Suppression impossible", ex.Message);
        }
        UpdateMode();
    }

    private void Refresh_Click(object sender, RoutedEventArgs e)
    {
        if (_host is null) SyncView(); else Navigate();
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
                Navigate();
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
