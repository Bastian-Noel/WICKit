using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using WICKit.Core;

namespace WICKit.App;

/// <summary>The icon pack options of the "Icônes et aperçu" page (they used to sit in Paramètres): enable the pack,
/// choose which extensions get an icon and whether a program's own icon is replaced. Nothing is written until
/// Apply, so the whole change costs one administrator prompt.</summary>
public sealed partial class PreviewPage
{
    private readonly List<IconExtensionItem> _iconItems = [];
    private IconsChoice _iconsCurrent = new(false, false, new HashSet<string>());
    private bool _iconsLoading;

    private async Task LoadIconsAsync()
    {
        if (_state.LastStatus?.Report is null) await _state.RefreshStatusAsync();
        ShowIcons();
    }

    private void ShowIcons()
    {
        var report = _state.LastStatus?.Report;
        _iconsLoading = true;
        _iconsCurrent = IconsOptions.Current(report?.Icons, _state.Settings);
        IconsSwitch.IsOn = _iconsCurrent.Enabled;
        ModeChoice.SelectedIndex = _iconsCurrent.ReplaceApps ? 1 : 0;
        ReplaceWarning.IsOpen = _iconsCurrent.ReplaceApps;
        foreach (var item in _iconItems) item.PropertyChanged -= IconItem_Changed;
        _iconItems.Clear();
        if (report is not null)
            _iconItems.AddRange(IconsOptions.AllExtensions(report)
                .Select(e => new IconExtensionItem(e, !_iconsCurrent.Excluded.Contains(e))));
        foreach (var item in _iconItems) item.PropertyChanged += IconItem_Changed;
        IconExtensionList.ItemsSource = _iconItems;
        _iconsLoading = false;

        var icons = report?.Icons;
        IconsSummary.Text = report is null ? "État indisponible : wickit.exe est introuvable."
            : icons is { Enabled: true }
                ? $"Activés : {icons.Extensions.Count} type(s) de fichier affichent le logo de leur format."
                : "Désactivés : les fichiers gardent l'icône que Windows leur donne.";
        IconsStatus.Text = icons is { Replaced.Count: > 0 }
            ? "Icône d'une autre application remplacée par le logo du format pour : " + string.Join(", ", icons.Replaced) + "."
            : "";
        UpdateIconsControls();
    }

    private IconsChoice DesiredIcons() => new(IconsSwitch.IsOn, ModeChoice.SelectedIndex == 1,
        _iconItems.Where(i => !i.IsChecked).Select(i => i.Ext).ToHashSet(StringComparer.Ordinal));

    private void UpdateIconsControls()
    {
        if (_iconsLoading) return;
        var report = _state.LastStatus?.Report;
        var busy = _state.IsBusy;
        var desired = DesiredIcons();
        var changed = report is not null && IconsOptions.Build(_iconsCurrent, desired).Count > 0;
        IconsApplyButton.IsEnabled = !busy && changed;
        IconsSwitch.IsEnabled = ModeChoice.IsEnabled = IconExtensionList.IsHitTestVisible = !busy && report is not null;
        ReplaceWarning.IsOpen = desired.ReplaceApps;
        var excluded = desired.Excluded.Count;
        ExtensionsHeader.Text = $"Extensions concernées ({_iconItems.Count - excluded} sur {_iconItems.Count})";
    }

    private void IconsOption_Changed(object sender, object e) => UpdateIconsControls();

    private void IconItem_Changed(object? sender, System.ComponentModel.PropertyChangedEventArgs e) => UpdateIconsControls();

    private void IconsAll_Click(object sender, RoutedEventArgs e) => SetAllIcons(true);

    private void IconsNone_Click(object sender, RoutedEventArgs e) => SetAllIcons(false);

    private void SetAllIcons(bool value)
    {
        _iconsLoading = true;
        foreach (var item in _iconItems) item.IsChecked = value;
        _iconsLoading = false;
        UpdateIconsControls();
    }

    private async void IconsApply_Click(object sender, RoutedEventArgs e)
    {
        if (_state.IsBusy) return;
        var desired = DesiredIcons();
        IReadOnlyList<CliCommand> commands;
        try
        {
            commands = IconsOptions.Build(_iconsCurrent, desired);
        }
        catch (ArgumentException ex)
        {
            IconsStatus.Text = ex.Message;
            return;
        }
        if (commands.Count == 0) return;
        IconsApplyButton.IsEnabled = false;
        IconsBusy.IsActive = true;
        IconsStatus.Text = desired.Enabled ? "Application des logos…" : "Retrait des logos…";
        IReadOnlyList<CliResult<CommandReport>> results;
        try
        {
            results = await _state.RunWriteAsync(commands, null);
        }
        catch (InvalidOperationException ex)
        {
            IconsBusy.IsActive = false;
            IconsStatus.Text = ex.Message;
            UpdateIconsControls();
            return;
        }
        var (ok, _, text) = Messages.Summarize(results);
        if (ok)
        {
            // Remembered for when the pack is off, so that the choices come back when it is switched on again.
            _state.Settings.IconsExcluded = [.. desired.Excluded.OrderBy(x => x, StringComparer.Ordinal)];
            _state.Settings.IconsReplaceApps = desired.ReplaceApps;
            _state.SaveSettings();
        }
        await _state.RefreshStatusAsync();
        IconsBusy.IsActive = false;
        ShowIcons();
        if (!ok) IconsStatus.Text = text;
        else if (desired.Enabled && _state.LastStatus?.Report?.Icons is { Enabled: false } or null)
            IconsStatus.Text = "Aucun logo ajouté : activez d'abord des formats (page Formats), ou Windows affiche déjà une icône pour ces fichiers (voir le choix ci-dessus).";
    }
}
