using Microsoft.UI.Xaml;

namespace OmniCodec.App;

public partial class App : Application
{
    private MainWindow? _window;

    public App()
    {
        InitializeComponent();
        UnhandledException += (_, e) =>
        {
            // Last resort: keep the window alive and show the error instead of closing silently.
            e.Handled = true;
            _window?.ShowGlobalError(e.Exception?.Message ?? e.Message);
        };
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        _window = new MainWindow();
        _window.Activate();
    }
}
