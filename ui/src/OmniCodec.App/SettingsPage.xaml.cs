using System.Reflection;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Navigation;
using OmniCodec.Core;
using Windows.Storage.Pickers;

namespace OmniCodec.App;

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
        ShowIcons();
        ShowMenu();
    }

    private void ShowMenu()
    {
        var menu = _state.LastStatus?.Report?.ContextMenu;
        _loading = true;
        MenuSwitch.IsOn = menu?.Enabled ?? false;
        MenuSwitch.IsEnabled = !_state.IsBusy && _state.LastStatus?.Report is not null;
        _loading = false;
        MenuText.Text = menu is { Enabled: true } ? $"{menu.Extensions.Count} type(s) de fichier ont le menu de conversion." : "";
    }

    private async void Menu_Toggled(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        var enable = MenuSwitch.IsOn;
        MenuSwitch.IsEnabled = false;
        MenuText.Text = enable ? "Ajout du menu…" : "Retrait du menu…";
        var results = await _state.RunWriteAsync([enable ? CliCommands.MenuInstall : CliCommands.MenuRemove], null);
        var (ok, _, text) = Messages.Summarize(results);
        await _state.RefreshStatusAsync();
        ShowMenu();
        if (!ok) MenuText.Text = text;
    }

    private async void Replace_Changed(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        var replace = ReplaceBox.IsChecked == true;
        ReplaceBox.IsEnabled = false;
        var results = await _state.RunWriteAsync([replace ? CliCommands.IconsInstallReplacing() : CliCommands.IconsStopReplacing], null);
        var (ok, _, text) = Messages.Summarize(results);
        await _state.RefreshStatusAsync();
        ShowIcons();
        if (!ok) ReplacedText.Text = text;
    }

    private void ShowIcons()
    {
        var icons = _state.LastStatus?.Report?.Icons;
        _loading = true;
        IconsSwitch.IsOn = icons?.Enabled ?? false;
        IconsSwitch.IsEnabled = !_state.IsBusy && _state.LastStatus?.Report is not null;
        ReplaceBox.IsEnabled = !_state.IsBusy && icons is { Enabled: true };
        ReplaceBox.IsChecked = icons is { Replace.All: true } or { Replaced.Count: > 0 };
        _loading = false;
        ReplacedText.Text = icons is { Replaced.Count: > 0 }
            ? "Icône remplacée pour : " + string.Join(", ", icons.Replaced) + "."
            : ReplaceBox.IsChecked == true ? "Aucune icône existante à remplacer pour l'instant." : "";
        IconsText.Text = icons is { Enabled: true } ? $"{icons.Extensions.Count} type(s) de fichier ont une icône OmniCodec." : "";
    }

    private async void Icons_Toggled(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        var enable = IconsSwitch.IsOn;
        IconsSwitch.IsEnabled = false;
        IconsText.Text = enable ? "Ajout des icônes…" : "Retrait des icônes…";
        var results = await _state.RunWriteAsync([enable ? CliCommands.IconsInstall : CliCommands.IconsRemove], null);
        var (ok, _, text) = Messages.Summarize(results);
        await _state.RefreshStatusAsync();
        ShowIcons();
        if (!ok) IconsText.Text = text;
        else if (enable && _state.LastStatus?.Report?.Icons is { Enabled: false } or null)
            IconsText.Text = "Aucune icône ajoutée : activez d'abord des formats, ou Windows en affiche déjà une.";
    }

    private void ShowCli()
    {
        var cli = _state.CliPath;
        DetectedText.Text = cli is not null
            ? $"Utilisé : {cli}"
            : string.IsNullOrWhiteSpace(_state.Settings.CliPath)
                ? "omnicodec.exe est introuvable aux emplacements habituels."
                : "Le fichier choisi n'existe pas.";
        SearchedText.Text = "Emplacements cherchés : " + string.Join(" ; ", CliLocator.Candidates(_state.AppDirectory));
    }

    private void ShowAbout()
    {
        var version = Assembly.GetExecutingAssembly().GetCustomAttribute<AssemblyInformationalVersionAttribute>()?.InformationalVersion
                      ?? Assembly.GetExecutingAssembly().GetName().Version?.ToString() ?? "?";
        var plus = version.IndexOf('+');
        if (plus > 0) version = version[..plus];
        var s = _state.LastStatus?.Report;
        var lines = new List<string> { $"OmniCodec (application) {version}" };
        if (s is not null)
        {
            lines.Add($"omnicodec.exe {s.Version ?? "?"}");
            lines.Add(s.Runtime.Installed ? $"Runtime {s.Runtime.Version ?? "?"} dans {s.Runtime.Path}" : "Runtime non installé");
        }
        AboutText.Text = string.Join("\n", lines);
    }

    private void LoadNotices()
    {
        var path = Path.Combine(_state.AppDirectory, ThirdPartyNotices.FileName);
        if (!File.Exists(path))
        {
            NoticesSummary.Text = $"{ThirdPartyNotices.FileName} est absent du dossier de l'application.";
            return;
        }
        var (entries, paragraphs) = ThirdPartyNotices.Parse(File.ReadAllText(path));
        NoticeList.ItemsSource = entries;
        NoticesSummary.Text = $"{entries.Count} composants, d'après {ThirdPartyNotices.FileName}";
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
            DetectedText.Text = $"Choisissez un fichier nommé {CliLocator.ExeName}.";
            return;
        }
        SetCliPath(file.Path);
    }
}
