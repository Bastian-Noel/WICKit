using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using WICKit.Core;

namespace WICKit.App;

public sealed partial class MainWindow : Window
{
    // Logical (96 DPI) sizes; scaled by the monitor DPI.
    private const int MinWidth = 760, MinHeight = 560, StartWidth = 1100, StartHeight = 760;

    public MainWindow()
    {
        InitializeComponent();
        ExtendsContentIntoTitleBar = true;
        SetTitleBar(AppTitleBar);
        AppWindow.Title = "WICKit";
        var icon = Path.Combine(AppContext.BaseDirectory, "Assets", "WICKit.ico");
        if (File.Exists(icon)) AppWindow.SetIcon(icon);

        // The interface stays hidden until we know whether the wizard comes first (no flash of the Formats page).
        if (AppState.Current.MayShowWelcome)
        {
            Nav.Visibility = Visibility.Collapsed;
            StartRing.Visibility = Visibility.Visible;
            StartRing.IsActive = true;
        }

        ApplyTheme();
        AppState.Current.ThemeChanged += (_, _) => ApplyTheme();

        Root.Loaded += (_, _) =>
        {
            ApplySizeConstraints(initial: true);
            _ = ShowWelcomeAtStartAsync();
            Root.XamlRoot.Changed += (_, _) => ApplySizeConstraints(initial: false);
        };

        Nav.Loaded += (_, _) =>
        {
            if (Nav.SettingsItem is NavigationViewItem settings)
            {
                settings.Content = Loc.Get("Nav_Settings");
                Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(settings, Loc.Get("Nav_Settings"));
            }
            Nav.SelectedItem = Nav.MenuItems[0];
        };
        WelcomeHost.Finished += (_, completed) =>
        {
            HideWelcome();
            if (completed && AppState.Current.LastStatus?.Report?.Runtime.Installed == true) NavigateTo("formats");
        };
    }

    /// <summary>First launch of the single exe with nothing installed: the wizard replaces the interface (never in
    /// silent mode: App.OnLaunched does not create this window then).</summary>
    private async Task ShowWelcomeAtStartAsync()
    {
        var state = AppState.Current;
        if (!state.MayShowWelcome) return;
        // WICKIT_WELCOME=1 (screenshots) does not wait for the status.
        var report = Environment.GetEnvironmentVariable("WICKIT_WELCOME") == "1" ? null : (await state.RefreshStatusAsync()).Report;
        StartRing.IsActive = false;
        StartRing.Visibility = Visibility.Collapsed;
        if (state.ShouldShowWelcome(report) && !state.IsBusy) ShowWelcome();
        else Nav.Visibility = Visibility.Visible;
    }

    /// <summary>Shows the wizard instead of the interface (first launch, or « Relancer l'assistant » in État).</summary>
    public void ShowWelcome()
    {
        Nav.Visibility = Visibility.Collapsed;
        WelcomeHost.Visibility = Visibility.Visible;
        WelcomeHost.Start();
    }

    private void HideWelcome()
    {
        WelcomeHost.Visibility = Visibility.Collapsed;
        Nav.Visibility = Visibility.Visible;
        // Pages read the state when they are shown: show the current one again.
        ContentFrame.Navigate(ContentFrame.CurrentSourcePageType ?? typeof(FormatsPage), this);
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
