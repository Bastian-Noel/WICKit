using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using OmniCodec.Core;
using Windows.Storage.Pickers;

namespace OmniCodec.App;

/// <summary>Explorer folder view (IExplorerBrowser) to check thumbnails before and after enabling OmniCodec.
/// The view is a native child window: it is positioned over <c>ViewHost</c> and destroyed when the page is left
/// (a Win32 window would otherwise stay on top of every other page).</summary>
public sealed partial class PreviewPage : Page
{
    // Kept for the session so coming back to the page shows the same folder.
    private static string? s_folder;

    private readonly AppState _state = AppState.Current;
    private MainWindow? _window;
    private ExplorerHost? _host;
    private ExplorerHost.NativeRect _lastRect;
    private bool _active;
    private bool _syncing;
    private XamlRoot? _root;

    public PreviewPage()
    {
        InitializeComponent();
        LayoutUpdated += (_, _) => SyncView();
        Unloaded += (_, _) => DestroyView();
    }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        _window = e.Parameter as MainWindow ?? _window;
        s_folder ??= DefaultFolder();
        PathBox.Text = s_folder;
        _active = true;
        _root = XamlRoot;
        if (_root is not null) _root.Changed += Root_Changed;   // DPI / size changes of the window
        SyncView();
    }

    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        _active = false;
        if (_root is not null) _root.Changed -= Root_Changed;
        _root = null;
        DestroyView();
    }

    private static string DefaultFolder()
    {
        var pictures = Environment.GetFolderPath(Environment.SpecialFolder.MyPictures);
        return !string.IsNullOrEmpty(pictures) && Directory.Exists(pictures)
            ? pictures : Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
    }

    private void Root_Changed(XamlRoot sender, XamlRootChangedEventArgs args) => SyncView();
    private void ViewHost_Loaded(object sender, RoutedEventArgs e) => SyncView();
    private void ViewHost_SizeChanged(object sender, SizeChangedEventArgs e) => SyncView();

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
        if (_host is null || s_folder is null) return;
        var error = _host.Browse(s_folder);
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

    private async void Choose_Click(object sender, RoutedEventArgs e)
    {
        if (_window is null) return;
        var picker = new FolderPicker { SuggestedStartLocation = PickerLocationId.PicturesLibrary };
        picker.FileTypeFilter.Add("*");
        WinRT.Interop.InitializeWithWindow.Initialize(picker, _window.Hwnd);
        var folder = await picker.PickSingleFolderAsync();
        if (folder is null) return;
        s_folder = folder.Path;
        PathBox.Text = s_folder;
        if (_host is null) SyncView(); else Navigate();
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
