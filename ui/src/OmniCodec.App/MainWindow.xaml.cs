using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using OmniCodec.Core;

namespace OmniCodec.App;

public sealed partial class MainWindow : Window
{
    // Logical (96 DPI) sizes; scaled by the monitor DPI.
    private const int MinWidth = 760, MinHeight = 560, StartWidth = 1100, StartHeight = 760;

    public MainWindow()
    {
        InitializeComponent();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);
        AppWindow.Title = "OmniCodec";
        var icon = Path.Combine(AppContext.BaseDirectory, "Assets", "OmniCodec.ico");
        if (File.Exists(icon)) AppWindow.SetIcon(icon);

        ApplyTheme();
        AppState.Current.ThemeChanged += (_, _) => ApplyTheme();

        Root.Loaded += (_, _) =>
        {
            ApplySizeConstraints(initial: true);
            Root.XamlRoot.Changed += (_, _) => ApplySizeConstraints(initial: false);
        };

        Nav.Loaded += (_, _) =>
        {
            if (Nav.SettingsItem is NavigationViewItem settings)
            {
                settings.Content = "Paramètres";
                Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(settings, "Paramètres");
            }
            Nav.SelectedItem = Nav.MenuItems[0];
            _ = OfferInstallAtStartAsync();
        };
    }

    /// <summary>First launch of the single exe with nothing installed: offer Portable or Installer whatever the page,
    /// once per launch (never in silent mode: App.OnLaunched does not create this window then). The choice is run by
    /// the État page, which shows the progress and the result.</summary>
    private async Task OfferInstallAtStartAsync()
    {
        var state = AppState.Current;
        if (state.InstallOffered || state.EmbeddedManifest is null) return;
        state.InstallOffered = true;
        var status = await state.RefreshStatusAsync();
        if (status.Report is not { Runtime.Installed: false } || state.IsBusy || Root.XamlRoot is null) return;
        if (await InstallOffer.AskAsync(Root.XamlRoot, Root.ActualTheme, firstRun: true) is { } mode)
        {
            state.PendingInstall = mode;
            NavigateTo("status");
        }
    }

    /// <summary>Win32 handle of this window (pickers, the Explorer view).</summary>
    public IntPtr Hwnd => WinRT.Interop.WindowNative.GetWindowHandle(this);

    public void ShowGlobalError(string message)
    {
        GlobalError.Message = message;
        GlobalError.IsOpen = true;
    }

    /// <summary>Navigates to a page by tag (used by the "Choisir…" buttons of the pages).</summary>
    public void NavigateTo(string tag)
    {
        if (tag == "settings") Nav.SelectedItem = Nav.SettingsItem;
        else Nav.SelectedItem = Nav.MenuItems.OfType<NavigationViewItem>().FirstOrDefault(i => (string)i.Tag == tag);
    }

    private void Nav_SelectionChanged(NavigationView sender, NavigationViewSelectionChangedEventArgs args)
    {
        Type page = args.IsSettingsSelected ? typeof(SettingsPage)
            : (args.SelectedItem as NavigationViewItem)?.Tag switch
            {
                "status" => typeof(StatusPage),
                "components" => typeof(ComponentsPage),
                "preview" => typeof(PreviewPage),
                _ => typeof(FormatsPage),
            };
        if (ContentFrame.CurrentSourcePageType != page) ContentFrame.Navigate(page, this);
    }

    private void ApplyTheme()
    {
        var theme = AppState.Current.Settings.Theme switch
        {
            ThemeChoice.Light => ElementTheme.Light,
            ThemeChoice.Dark => ElementTheme.Dark,
            _ => ElementTheme.Default,
        };
        Root.RequestedTheme = theme;
        // Caption buttons (minimize, maximize, close) follow the same theme.
        AppWindow.TitleBar.PreferredTheme = theme switch
        {
            ElementTheme.Light => TitleBarTheme.Light,
            ElementTheme.Dark => TitleBarTheme.Dark,
            _ => TitleBarTheme.UseDefaultAppMode,
        };
    }

    private void ApplySizeConstraints(bool initial)
    {
        var scale = Root.XamlRoot?.RasterizationScale ?? 1.0;
        if (AppWindow.Presenter is OverlappedPresenter p)
        {
            p.PreferredMinimumWidth = (int)(MinWidth * scale);
            p.PreferredMinimumHeight = (int)(MinHeight * scale);
        }
        if (initial)
        {
            var area = DisplayArea.GetFromWindowId(AppWindow.Id, DisplayAreaFallback.Primary).WorkArea;
            int w = Math.Min((int)(StartWidth * scale), area.Width);
            int h = Math.Min((int)(StartHeight * scale), area.Height);
            AppWindow.MoveAndResize(new Windows.Graphics.RectInt32(area.X + (area.Width - w) / 2, area.Y + (area.Height - h) / 2, w, h));
        }
    }
}
