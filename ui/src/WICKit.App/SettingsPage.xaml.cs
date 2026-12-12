using System.Reflection;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Navigation;
using WICKit.Core;
using Windows.Storage.Pickers;

namespace WICKit.App;

public sealed partial class SettingsPage : Page
{
    private readonly AppState _state = AppState.Current;
    private MainWindow? _window;
    private bool _loading;

    public SettingsPage()
    {
        InitializeComponent();
        LoadNotices();
    }

    protected override void OnNavigatedTo(NavigationEventArgs e)
    {
        _window = e.Parameter as MainWindow;
        _loading = true;
        ThemeChoice.SelectedIndex = (int)_state.Settings.Theme;
        CliPathBox.Text = _state.Settings.CliPath ?? "";
        _loading = false;
        ShowCli();
        ShowAbout();
        ShowMenu();
        ShowOpenWith();
    }

    private void ShowOpenWith()
    {
        var report = _state.LastStatus?.Report;
        var ow = report?.OpenWith;
        // Needs the app installed at a stable path: Installer mode (docs/WINDOWS_INTEGRATION.md §6.7).
        var available = ow?.Available ?? false;
        _loading = true;
        OpenWithCheck.IsChecked = ow?.Enabled ?? false;
        OpenWithCheck.IsEnabled = available && !_state.IsBusy;
        _loading = false;
        OpenWithText.Text = report is null ? ""
            : !available ? Loc.Get("Settings_OpenWithPortable")
            : ow!.Enabled ? Loc.Plural("Settings_OpenWithTypes", ow.Extensions.Count)
            : "";
    }

    private async void OpenWith_Changed(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        var enable = OpenWithCheck.IsChecked == true;
        OpenWithCheck.IsEnabled = false;
        OpenWithText.Text = enable ? Loc.Get("Settings_OpenWithAdding") : Loc.Get("Settings_OpenWithRemoving");
        var results = await _state.RunWriteAsync([enable ? CliCommands.OpenWithInstall : CliCommands.OpenWithRemove], null);
        var (ok, _, text) = Messages.Summarize(results);
        await _state.RefreshStatusAsync();
        ShowOpenWith();
        if (!ok) OpenWithText.Text = text;
    }

    private void ShowMenu()
    {
        var menu = _state.LastStatus?.Report?.ContextMenu;
        _loading = true;
        MenuSwitch.IsOn = menu?.Enabled ?? false;
        MenuSwitch.IsEnabled = !_state.IsBusy && _state.LastStatus?.Report is not null;
        _loading = false;
        MenuText.Text = menu is { Enabled: true } ? Loc.Plural("Settings_MenuTypes", menu.Extensions.Count) : "";
    }

    private async void Menu_Toggled(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        var enable = MenuSwitch.IsOn;
        MenuSwitch.IsEnabled = false;
        MenuText.Text = Loc.Get(enable ? "Settings_MenuAdding" : "Settings_MenuRemoving");
        var results = await _state.RunWriteAsync([enable ? CliCommands.MenuInstall : CliCommands.MenuRemove], null);
        var (ok, _, text) = Messages.Summarize(results);
        await _state.RefreshStatusAsync();
        ShowMenu();
        if (!ok) MenuText.Text = text;
    }

    private void ShowCli()
    {
        var cli = _state.CliPath;
        DetectedText.Text = cli is not null
            ? Loc.Format("Settings_Used", cli)
            : string.IsNullOrWhiteSpace(_state.Settings.CliPath)
                ? Loc.Get("Settings_NotFound")
                : Loc.Get("Settings_ChosenMissing");
        SearchedText.Text = Loc.Format("Settings_Searched", string.Join(" ; ", CliLocator.Candidates(_state.AppDirectory)));
    }

    private void ShowAbout()
    {
        var version = Assembly.GetExecutingAssembly().GetCustomAttribute<AssemblyInformationalVersionAttribute>()?.InformationalVersion
                      ?? Assembly.GetExecutingAssembly().GetName().Version?.ToString() ?? "?";
        var plus = version.IndexOf('+');
        if (plus > 0) version = version[..plus];
        var s = _state.LastStatus?.Report;
        var lines = new List<string> { Loc.Format("Settings_AboutApp", version) };
        if (s is not null)
        {
            lines.Add($"wickit.exe {s.Version ?? "?"}");
            lines.Add(s.Runtime.Installed ? Loc.Format("Settings_AboutRuntime", s.Runtime.Version ?? "?", s.Runtime.Path) : Loc.Get("Settings_AboutNoRuntime"));
        }
        AboutText.Text = string.Join("\n", lines);
    }

    private void LoadNotices()
    {
        var path = Path.Combine(_state.AppDirectory, ThirdPartyNotices.FileName);
        if (!File.Exists(path))
        {
            NoticesSummary.Text = Loc.Format("Settings_NoticesMissing", ThirdPartyNotices.FileName);
            return;
        }
        var (entries, paragraphs) = ThirdPartyNotices.Parse(File.ReadAllText(path));
        NoticeList.ItemsSource = entries;
        NoticesSummary.Text = Loc.Format("Settings_NoticesSummary", entries.Count, ThirdPartyNotices.FileName);
        NoticesFooter.Text = string.Join("\n", paragraphs);
    }

    private void Theme_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_loading || ThemeChoice.SelectedIndex < 0) return;
        _state.SetTheme((ThemeChoice)ThemeChoice.SelectedIndex);
    }

    private void SetCliPath(string? path)
    {
        path = string.IsNullOrWhiteSpace(path) ? null : path.Trim().Trim('"');
        if (path == _state.Settings.CliPath) return;
        _state.Settings.CliPath = path;
        _state.SaveSettings();
        CliPathBox.Text = path ?? "";
        ShowCli();
        _ = _state.RefreshStatusAsync();
    }

    private void CliPathBox_LostFocus(object sender, RoutedEventArgs e) => SetCliPath(CliPathBox.Text);

    private void CliPathBox_KeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key == Windows.System.VirtualKey.Enter) SetCliPath(CliPathBox.Text);
    }

    private void Auto_Click(object sender, RoutedEventArgs e) => SetCliPath(null);

    private async void Browse_Click(object sender, RoutedEventArgs e)
    {
        if (_window is null) return;
        var picker = new FileOpenPicker { SuggestedStartLocation = PickerLocationId.ComputerFolder };
        picker.FileTypeFilter.Add(".exe");
        WinRT.Interop.InitializeWithWindow.Initialize(picker, WinRT.Interop.WindowNative.GetWindowHandle(_window));
        var file = await picker.PickSingleFileAsync();
        if (file is null) return;
        if (!string.Equals(Path.GetFileName(file.Path), CliLocator.ExeName, StringComparison.OrdinalIgnoreCase))
        {
            DetectedText.Text = Loc.Format("Settings_ChooseNamed", CliLocator.ExeName);
            return;
        }
        SetCliPath(file.Path);
    }
}
