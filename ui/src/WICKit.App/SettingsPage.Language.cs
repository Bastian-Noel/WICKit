using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using WICKit.Core;

namespace WICKit.App;

/// <summary>Language card of the Settings page (kept apart from the rest of the page).</summary>
public sealed partial class SettingsPage
{
    private bool _languageLoading;

    private void LanguageBox_Loaded(object sender, RoutedEventArgs e)
    {
        if (LanguageBox.Items.Count > 0) return;
        _languageLoading = true;
        LanguageBox.Items.Add(new ComboBoxItem { Content = Loc.Get("Settings_LanguageAuto"), Tag = "auto" });
        foreach (var code in Languages.Supported)
            LanguageBox.Items.Add(new ComboBoxItem { Content = Languages.NativeName(code), Tag = code });
        var chosen = Languages.FromTag(_state.Settings.Language) is { } c ? c : "auto";
        LanguageBox.SelectedItem = LanguageBox.Items.OfType<ComboBoxItem>().First(i => (string)i.Tag == chosen);
        _languageLoading = false;
    }

    private void LanguageBox_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_languageLoading || LanguageBox.SelectedItem is not ComboBoxItem { Tag: string tag }) return;
        _state.Settings.Language = tag == "auto" ? null : tag;
        _state.SaveSettings();
        // The texts are read once at start-up: the new language applies after a restart.
        var next = Languages.ResolveForWindows(_state.Settings.Language);
        LanguageBar.IsOpen = next != Loc.Code;
    }

    private void RestartNow_Click(object sender, RoutedEventArgs e)
    {
        if (!AppLanguage.Restart()) LanguageBar.Message = Loc.Get("Settings_LanguageBusy");
    }
}
