using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using OmniCodec.Core;

namespace OmniCodec.App;

/// <summary>The Portable / Installer choice (docs/INSTALLER.md §10.1), shown at start-up by the main window and on
/// demand by the État page. It only asks: the page runs the install.</summary>
public static class InstallOffer
{
    public static async Task<InstallMode?> AskAsync(XamlRoot root, ElementTheme theme, bool firstRun)
    {
        var text = new StackPanel { Spacing = 12 };
        text.Children.Add(new TextBlock
        {
            TextWrapping = TextWrapping.Wrap,
            Text = (firstRun ? "Bienvenue dans OmniCodec. " : "") +
                   "Les décodeurs sont copiés dans C:\\Program Files\\OmniCodec, pour que les formats restent actifs " +
                   "même si ce fichier est déplacé ou supprimé. Windows demandera l'autorisation administrateur.",
        });
        text.Children.Add(new TextBlock
        {
            TextWrapping = TextWrapping.Wrap,
            Text = "• Installer : l'application y est copiée aussi, avec un raccourci dans le menu Démarrer.\n" +
                   "• Portable : l'application reste où elle est (Téléchargements, clé USB…).",
        });
        text.Children.Add(new TextBlock
        {
            TextWrapping = TextWrapping.Wrap,
            Opacity = 0.8,
            Text = "Aucun format n'est activé à cette étape : vous les choisirez ensuite dans la page Formats. " +
                   "Tout se désinstalle depuis Paramètres › Applications. Vous pourrez aussi le faire plus tard depuis la page État.",
        });
        var dialog = new ContentDialog
        {
            XamlRoot = root,
            Title = "Installer OmniCodec",
            Content = text,
            PrimaryButtonText = "Installer",
            SecondaryButtonText = "Portable",
            CloseButtonText = firstRun ? "Plus tard" : "Annuler",
            DefaultButton = ContentDialogButton.Primary,
            RequestedTheme = theme,
        };
        return await dialog.ShowAsync() switch
        {
            ContentDialogResult.Primary => InstallMode.Installer,
            ContentDialogResult.Secondary => InstallMode.Portable,
            _ => null,
        };
    }
}
