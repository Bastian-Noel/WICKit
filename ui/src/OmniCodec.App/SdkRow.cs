using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using OmniCodec.Core;

namespace OmniCodec.App;

/// <summary>View model of one external component on the "Composants externes" page.</summary>
public sealed class SdkRow : Observable
{
    private bool _installed, _fetching, _otherFetching, _justInstalled;
    private double _progress;
    private bool _indeterminate = true;
    private string _step = "";
    private FetchResult? _verified;
    private string? _outcomeTitle, _outcomeMessage;
    private InfoBarSeverity _severity = InfoBarSeverity.Informational;

    public SdkRow(SdkInfo info)
    {
        Info = info;
        _installed = info.Installed;
        var known = ModuleCatalog.ComponentName(info.Id);
        Name = known != info.Id ? known : string.IsNullOrWhiteSpace(info.Name) ? info.Id : info.Name!;
        ModulesText = ModuleCatalog.ComponentUsage(info.Id, info.Modules);
        Detail = info.Detail ?? "";
        DownloadLabel = $"Ouvrir la page de téléchargement de {Name} dans le navigateur";
        CopyLabel = $"Copier le lien de téléchargement de {Name}";
        ChooseLabel = $"Choisir le fichier d'installation de {Name}";
        CancelLabel = $"Annuler le téléchargement de {Name}";
        ProgressLabel = $"Progression du téléchargement de {Name}";
        LaunchLabel = $"Lancer l'installateur de {Name}";
    }

    public SdkInfo Info { get; }
    public string Id => Info.Id;
    public string Name { get; }
    public string ModulesText { get; }
    public string Detail { get; }
    public string DownloadLabel { get; }
    public string CopyLabel { get; }
    /// <summary>Official download page (copied by "Copier le lien").</summary>
    public string? Page => Info.Page;
    public string DropHint => "Le téléchargement est détecté tout seul. Vous pouvez aussi glisser-déposer le fichier téléchargé sur cette page.";
    public string ChooseLabel { get; }
    public string CancelLabel { get; }
    public string ProgressLabel { get; }
    public string LaunchLabel { get; }

    public string StateText => _installed ? "Installé" + (string.IsNullOrEmpty(Info.Version) ? "" : $" (version {Info.Version})")
        : Info.TooOld ? $"Version {Info.Version} trop ancienne : à mettre à jour"
        : "Non installé";

    /// <summary>Set once the component was seen installed during this visit: "Retour aux formats".</summary>
    public Visibility ShowBack => _justInstalled ? Visibility.Visible : Visibility.Collapsed;
    public bool IsFetching => _fetching;
    public bool IsInstalled => _installed;
    public FetchResult? Verified => _verified;

    public bool CanStart => !_otherFetching;
    public Visibility ShowStart => !_installed && !_fetching ? Visibility.Visible : Visibility.Collapsed;
    public Visibility ShowCancel => _fetching ? Visibility.Visible : Visibility.Collapsed;
    public Visibility ShowProgress => _fetching ? Visibility.Visible : Visibility.Collapsed;
    public Visibility ShowOutcome => _outcomeTitle is null ? Visibility.Collapsed : Visibility.Visible;
    public Visibility ShowFileInfo => _verified is null ? Visibility.Collapsed : Visibility.Visible;
    /// <summary>The launch button exists only for a file the CLI verified; a refused file never gets one.</summary>
    public Visibility ShowLaunch => _verified is { CanRunInstaller: true } && !_installed ? Visibility.Visible : Visibility.Collapsed;
    public double ProgressValue => _progress;
    public bool IsIndeterminate => _indeterminate;
    public string Step => _step;
    public string OutcomeTitle => _outcomeTitle ?? "";
    public string OutcomeMessage => _outcomeMessage ?? "";
    public InfoBarSeverity OutcomeSeverity => _severity;

    public string FileLine => _verified is null ? "" : $"Fichier : {_verified.File} ({FormatSize(_verified.Size)})";
    public string SignerLine => _verified?.Signature is { } s
        ? $"Signataire : {s.Signer ?? "inconnu"}" + (s.PublisherOk ? " (éditeur attendu)" : "")
        : "";
    public string HashLine => _verified is null ? "" : $"SHA-256 : {_verified.Sha256}";

    public void SetInstalled(bool installed, bool justInstalled = false)
    {
        _installed = installed;
        _justInstalled = installed && justInstalled;
        Notify(nameof(StateText), nameof(ShowStart), nameof(ShowLaunch), nameof(ShowBack));
    }

    /// <summary>The installer was started: the page watches for the component to appear.</summary>
    public bool WaitingForInstall { get; private set; }

    /// <summary>Another row is downloading: the start buttons are disabled (one fetch at a time).</summary>
    public void SetOtherFetching(bool value)
    {
        _otherFetching = value;
        Notify(nameof(CanStart));
    }

    public void Begin(string step)
    {
        _fetching = true;
        _verified = null;
        _outcomeTitle = _outcomeMessage = null;
        _progress = 0;
        _indeterminate = true;
        _step = step;
        Notify(nameof(ShowStart), nameof(ShowCancel), nameof(ShowProgress), nameof(ShowOutcome), nameof(ShowFileInfo),
            nameof(ShowLaunch), nameof(ProgressValue), nameof(IsIndeterminate), nameof(Step));
    }

    public void SetProgress(double fraction, string step)
    {
        _indeterminate = false;
        _progress = Math.Clamp(fraction, 0, 1) * 100;
        if (!string.IsNullOrWhiteSpace(step)) _step = step;
        Notify(nameof(ProgressValue), nameof(IsIndeterminate), nameof(Step));
    }

    public void End()
    {
        _fetching = false;
        Notify(nameof(ShowStart), nameof(ShowCancel), nameof(ShowProgress));
    }

    public void ShowMessage(InfoBarSeverity severity, string title, string message)
    {
        _severity = severity;
        _outcomeTitle = title;
        _outcomeMessage = message;
        Notify(nameof(OutcomeSeverity), nameof(OutcomeTitle), nameof(OutcomeMessage), nameof(ShowOutcome));
    }

    public void ShowVerified(FetchResult result)
    {
        _verified = result;
        ShowMessage(InfoBarSeverity.Success, "Fichier vérifié",
            result.Message ?? "La signature du fichier est valide. Rien n'est lancé sans votre accord.");
        Notify(nameof(ShowFileInfo), nameof(ShowLaunch), nameof(FileLine), nameof(SignerLine), nameof(HashLine));
    }

    public void Launched()
    {
        WaitingForInstall = true;
        OnPropertyChanged(nameof(WaitingForInstall));
        ShowMessage(InfoBarSeverity.Success, "Installateur lancé",
            "Terminez l'assistant d'installation : OmniCodec détectera le composant tout seul.");
    }

    private void Notify(params string[] names)
    {
        foreach (var n in names) OnPropertyChanged(n);
    }

    private static string FormatSize(long bytes) => bytes switch
    {
        <= 0 => "taille inconnue",
        < 1024 * 1024 => $"{bytes / 1024.0:0.#} Ko",
        _ => $"{bytes / 1048576.0:0.#} Mo",
    };
}
