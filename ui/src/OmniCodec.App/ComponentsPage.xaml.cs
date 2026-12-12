using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Navigation;
using OmniCodec.Core;
using Windows.ApplicationModel.DataTransfer;
using Windows.Storage;
using Windows.Storage.Pickers;

namespace OmniCodec.App;

/// <summary>External components (SDKs the app does not ship): download through <c>omnicodec fetch</c>, signature
/// check by the CLI, then an explicit user decision before the installer is started.</summary>
public sealed partial class ComponentsPage : Page
{
    private readonly AppState _state = AppState.Current;
    private MainWindow? _window;
    private List<SdkRow> _rows = [];
    private CancellationTokenSource? _cts;
    private readonly Microsoft.UI.Dispatching.DispatcherQueueTimer _installWatch;

    /// <summary>Component the Formats page wants installed (set right before navigating here): its journey starts at once.</summary>
    public static string? RequestedComponent { get; set; }

    public ComponentsPage()
    {
        InitializeComponent();
        _installWatch = DispatcherQueue.CreateTimer();
        _installWatch.Interval = TimeSpan.FromSeconds(3);
        _installWatch.Tick += async (_, _) => await CheckInstalledAsync();
    }

    protected override async void OnNavigatedTo(NavigationEventArgs e)
    {
        _window = e.Parameter as MainWindow ?? _window;
        await LoadAsync();
        if (RequestedComponent is { } id)
        {
            RequestedComponent = null;
            if (_rows.FirstOrDefault(r => r.Id == id) is { IsInstalled: false } row && _cts is null)
                await FetchAsync(row, null, openBrowser: true);
        }
    }

    protected override void OnNavigatedFrom(NavigationEventArgs e)
    {
        // Leaving the page ends a running download: the CLI would otherwise wait up to 30 minutes in the background.
        _cts?.Cancel();
        _installWatch.Stop();
    }

    /// <summary>After the installer was started: looks every few seconds for the component to show up.</summary>
    private async Task CheckInstalledAsync()
    {
        var waiting = _rows.Where(r => r.WaitingForInstall && !r.IsInstalled).ToList();
        if (waiting.Count == 0) { _installWatch.Stop(); return; }
        var result = await _state.Runner.GetFetchListAsync();
        if (result.Report is not { } list) return;
        foreach (var row in waiting)
        {
            if (list.Sdks.FirstOrDefault(s => s.Id == row.Id) is { Installed: true } info)
            {
                row.Info.Installed = true;
                row.Info.Version = info.Version;
                row.SetInstalled(true, justInstalled: true);
                row.ShowMessage(InfoBarSeverity.Success, $"{row.Name} est installé",
                    "Les formats qui l'attendaient pourront être activés depuis la page Formats.");
            }
        }
        if (!_rows.Any(r => r.WaitingForInstall && !r.IsInstalled)) _installWatch.Stop();
    }

    private void Back_Click(object sender, RoutedEventArgs e) => _window?.NavigateTo("formats");

    private static bool IsFile(IStorageItem item) => item is StorageFile;

    private void Page_DragOver(object sender, DragEventArgs e)
    {
        if (_cts is null && e.DataView.Contains(StandardDataFormats.StorageItems) && DropTarget() is not null)
        {
            e.AcceptedOperation = DataPackageOperation.Copy;
            e.DragUIOverride.Caption = "Vérifier ce fichier";
        }
    }

    private async void Page_Drop(object sender, DragEventArgs e)
    {
        if (_cts is not null || DropTarget() is not { } row || !e.DataView.Contains(StandardDataFormats.StorageItems)) return;
        var deferral = e.GetDeferral();
        try
        {
            var items = await e.DataView.GetStorageItemsAsync();
            if (items.FirstOrDefault(IsFile) is StorageFile file) await FetchAsync(row, file.Path);
        }
        finally { deferral.Complete(); }
    }

    /// <summary>The component a dropped file is checked for: the only one still to install, else the first.</summary>
    private SdkRow? DropTarget() => _rows.FirstOrDefault(r => !r.IsInstalled && r.CanStart);

    private async Task LoadAsync()
    {
        LoadingRing.IsActive = true;
        RefreshButton.IsEnabled = false;
        CliMissingBar.IsOpen = false;
        ErrorBar.IsOpen = false;
        EmptyText.Visibility = Visibility.Collapsed;
        var result = await _state.Runner.GetFetchListAsync();
        LoadingRing.IsActive = false;
        RefreshButton.IsEnabled = _cts is null;

        if (result.Report is { } list)
        {
            // Keep the rows (and their progress) of a download that is still running.
            var running = _rows.FirstOrDefault(r => r.IsFetching);
            _rows = list.Sdks.Select(s => running is not null && running.Id == s.Id ? running : new SdkRow(s)).ToList();
            foreach (var r in _rows) r.SetOtherFetching(_cts is not null && !r.IsFetching);
            SdkList.ItemsSource = _rows;
            EmptyText.Text = "Aucun composant externe n'est déclaré par cette version d'omnicodec.exe.";
            EmptyText.Visibility = _rows.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
            return;
        }

        _rows = [];
        SdkList.ItemsSource = null;
        if (result.Outcome == CliOutcome.CliMissing)
        {
            CliMissingBar.Message = Messages.CliMissing;
            CliMissingBar.IsOpen = true;
        }
        else
        {
            ErrorBar.Title = "Liste des composants indisponible";
            ErrorBar.Message = result.Message;
            ErrorBar.IsOpen = true;
        }
    }

    private async void Refresh_Click(object sender, RoutedEventArgs e) => await LoadAsync();

    private void OpenSettings_Click(object sender, RoutedEventArgs e) => _window?.NavigateTo("settings");

    private static SdkRow? RowOf(object sender) => (sender as FrameworkElement)?.DataContext as SdkRow;

    private async void OpenBrowser_Click(object sender, RoutedEventArgs e)
    {
        if (RowOf(sender) is { } row) await FetchAsync(row, null, openBrowser: true);
    }

    private async void CopyLink_Click(object sender, RoutedEventArgs e)
    {
        if (RowOf(sender) is not { } row || string.IsNullOrEmpty(row.Page)) return;
        var data = new DataPackage();
        data.SetText(row.Page);
        Clipboard.SetContent(data);
        await FetchAsync(row, null, openBrowser: false,
            note: "Lien copié. Ouvrez-le dans votre navigateur : le téléchargement sera détecté ici.");
    }

    private async void ChooseFile_Click(object sender, RoutedEventArgs e)
    {
        if (RowOf(sender) is not { } row || _window is null) return;
        var picker = new FileOpenPicker
        {
            SuggestedStartLocation = PickerLocationId.Downloads,
            ViewMode = PickerViewMode.List,
        };
        picker.FileTypeFilter.Add(".exe");
        picker.FileTypeFilter.Add(".msi");
        WinRT.Interop.InitializeWithWindow.Initialize(picker, _window.Hwnd);
        var file = await picker.PickSingleFileAsync();
        if (file is not null) await FetchAsync(row, file.Path);
    }

    private void Cancel_Click(object sender, RoutedEventArgs e) => _cts?.Cancel();

    private async void Launch_Click(object sender, RoutedEventArgs e)
    {
        if (RowOf(sender) is { Verified: { } } row) await OfferLaunchAsync(row);
    }

    private async Task FetchAsync(SdkRow row, string? file, bool openBrowser = true, string? note = null)
    {
        if (_cts is not null) return;
        ErrorBar.IsOpen = false;
        using var cts = _cts = new CancellationTokenSource();
        foreach (var r in _rows.Where(r => r != row)) r.SetOtherFetching(true);
        RefreshButton.IsEnabled = false;
        row.Begin(file is null ? (openBrowser ? "Ouverture de la page officielle…" : "En attente du téléchargement…") : "Vérification du fichier…");
        if (note is not null) row.ShowMessage(InfoBarSeverity.Informational, "En attente du fichier", note);
        var progress = new Progress<(double Progress, string Step)>(p => row.SetProgress(p.Progress, p.Step));

        CliResult<FetchResult> result;
        try
        {
            result = await _state.Runner.FetchAsync(row.Id, file, cts.Token, progress, openBrowser);
        }
        finally
        {
            _cts = null;
            row.End();
            foreach (var r in _rows) r.SetOtherFetching(false);
            RefreshButton.IsEnabled = true;
        }

        switch (result)
        {
            case { Outcome: CliOutcome.Cancelled }:
                row.ShowMessage(InfoBarSeverity.Informational, "Annulé", "Le téléchargement a été annulé. Rien n'a été lancé.");
                break;
            case { Report: { AlreadyInstalled: true } }:
                row.SetInstalled(true, justInstalled: true);
                row.ShowMessage(InfoBarSeverity.Success, "Déjà installé", result.Report.Message ?? "Ce composant est déjà installé.");
                break;
            case { Report: { CanRunInstaller: true } ok }:
                row.ShowVerified(ok);
                await OfferLaunchAsync(row);
                break;
            case { Success: true }:
                row.ShowMessage(InfoBarSeverity.Error, "Aucun fichier à lancer", result.Report?.Message ?? "Le fichier n'a pas pu être validé.");
                break;
            default:
                // signature_invalid, publisher_mismatch, timeout, …: the CLI's French message, and no way to run the file.
                row.ShowMessage(InfoBarSeverity.Error, TitleFor(result.ErrorCode, result.Outcome), result.Message);
                break;
        }
    }

    private static string TitleFor(string? code, CliOutcome outcome) => code switch
    {
        "signature_invalid" => "Signature invalide : fichier refusé",
        "publisher_mismatch" => "Éditeur inattendu : fichier refusé",
        "timeout" => "Aucun fichier reçu",
        _ => outcome == CliOutcome.CliMissing ? "omnicodec.exe introuvable" : "Échec",
    };

    /// <summary>Asks the user's explicit agreement; nothing starts unless the primary button is clicked.</summary>
    private async Task OfferLaunchAsync(SdkRow row)
    {
        if (row.Verified is not { CanRunInstaller: true } v) return;
        var content = new StackPanel { Spacing = 8 };
        content.Children.Add(new TextBlock
        {
            TextWrapping = TextWrapping.Wrap,
            Text = $"OmniCodec a vérifié la signature de ce fichier. Il ne le lancera que si vous y consentez maintenant.\n\n" +
                   $"Fichier : {v.Next!.Path}\nSignataire : {v.Signature?.Signer ?? "inconnu"}",
        });
        content.Children.Add(new TextBlock
        {
            Text = $"SHA-256 : {v.Sha256}", TextWrapping = TextWrapping.Wrap, FontFamily = new Microsoft.UI.Xaml.Media.FontFamily("Consolas"),
            IsTextSelectionEnabled = true,
        });
        content.Children.Add(new TextBlock
        {
            TextWrapping = TextWrapping.Wrap,
            Text = "Windows peut demander l'autorisation administrateur pour cet installateur.",
        });
        var dialog = new ContentDialog
        {
            XamlRoot = XamlRoot,
            Title = $"Lancer l'installateur de {row.Name} ?",
            Content = content,
            PrimaryButtonText = "Lancer l'installateur",
            CloseButtonText = "Pas maintenant",
            DefaultButton = ContentDialogButton.Close,
            RequestedTheme = ActualTheme,
        };
        if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;

        var outcome = await InstallerLauncher.LaunchAsync(v);
        if (outcome.Started)
        {
            row.Launched();
            _installWatch.Start();
        }
        else row.ShowMessage(InfoBarSeverity.Error, "Installateur non lancé", outcome.Message);
    }
}
