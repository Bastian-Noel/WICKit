using System.Net;

namespace WICKit.Core;

public enum SamplesPhase { Absent, Downloading, Installing, Installed }

/// <summary>French messages for what can go wrong with the sample pack (network, missing release, bad hash, disk).</summary>
public static class SamplesMessages
{
    /// <summary>The download itself could not be done (no network, timeout, server error): a local zip may stand in.</summary>
    public static bool IsNetworkFailure(Exception e) => e is HttpRequestException or TaskCanceledException or OperationCanceledException;

    public static string Describe(Exception e) => e switch
    {
        SamplesHashMismatchException =>
            "Le fichier téléchargé ne correspond pas à l'empreinte SHA-256 attendue (téléchargement corrompu ou fichier modifié) : il n'a pas été installé. Réessayez plus tard.",
        HttpRequestException { StatusCode: HttpStatusCode.NotFound } =>
            "Les fichiers d'exemple ne sont pas encore publiés sur GitHub (erreur 404). Réessayez plus tard.",
        HttpRequestException { StatusCode: { } code } =>
            $"GitHub a répondu par une erreur ({(int)code}). Réessayez plus tard.",
        HttpRequestException =>
            "Pas de connexion à GitHub : le téléchargement est impossible. Vérifiez votre connexion Internet, puis réessayez.",
        TaskCanceledException or OperationCanceledException =>
            "Le téléchargement a pris trop de temps ou a été interrompu. Vérifiez votre connexion Internet, puis réessayez.",
        InvalidDataException => "Le fichier d'exemples est invalide ou incomplet : il n'a pas été installé. (" + e.Message + ")",
        IOException or UnauthorizedAccessException => "Écriture impossible dans le dossier des exemples : " + e.Message,
        _ => e.Message,
    };
}

/// <summary>State machine of the sample pack on the Icônes et aperçu page: Absent → Downloading (remote only) →
/// Installing → Installed, and back to Absent by <see cref="Remove"/>. A failure returns to the previous resting
/// state with <see cref="Error"/> set. The page only reflects <see cref="Changed"/>.</summary>
public sealed class SamplesController
{
    private readonly SamplesStore _store;
    private readonly Func<SamplesSource?> _locate;

    public SamplesController(SamplesStore store, Func<SamplesSource?> locate)
    {
        _store = store;
        _locate = locate;
        Refresh();
    }

    public SamplesStore Store => _store;
    public SamplesPhase Phase { get; private set; }
    /// <summary>Progress 0..1 while working.</summary>
    public double Fraction { get; private set; }
    public int FileCount { get; private set; }
    /// <summary>French message of the last failure, null otherwise (cleared when a new operation starts).</summary>
    public string? Error { get; private set; }
    public SamplesSource? Source { get; private set; }

    public bool IsBusy => Phase is SamplesPhase.Downloading or SamplesPhase.Installing;
    public bool CanInstall => Phase == SamplesPhase.Absent && Source is not null;

    public event EventHandler? Changed;

    /// <summary>Re-reads the disk (and looks for the source again while nothing is installed).</summary>
    public void Refresh()
    {
        if (IsBusy) return;
        var state = _store.GetState();
        FileCount = state.FileCount;
        Phase = state.Installed ? SamplesPhase.Installed : SamplesPhase.Absent;
        Source = Phase == SamplesPhase.Absent ? _locate() : null;
        Raise();
    }

    public async Task InstallAsync(HttpClient? client = null, CancellationToken ct = default)
    {
        if (!CanInstall) return;
        var source = Source!;
        Error = null;
        Fraction = 0;
        Phase = source.IsRemote ? SamplesPhase.Downloading : SamplesPhase.Installing;
        Raise();
        var progress = new Progress<double>(f =>
        {
            if (!IsBusy) return;
            Fraction = f;
            Phase = source.IsRemote && f < SamplesStore.DownloadFraction ? SamplesPhase.Downloading : SamplesPhase.Installing;
            Raise();
        });
        try
        {
            await _store.InstallFromSourceAsync(source, progress, client, ct);
            Phase = SamplesPhase.Absent;   // settled by Refresh below
        }
        catch (Exception e) when (e is InvalidDataException or SamplesHashMismatchException or IOException or UnauthorizedAccessException
                                      or HttpRequestException or OperationCanceledException)
        {
            Phase = SamplesPhase.Absent;
            Error = SamplesMessages.Describe(e);
        }
        var error = Error;
        Refresh();
        Error = error;
        Raise();
    }

    /// <summary>Deletes the sample folder and returns to the initial state (download button).</summary>
    public void Remove()
    {
        if (IsBusy) return;
        Error = null;
        try { _store.Remove(); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            Error = "Suppression impossible : " + e.Message;
        }
        var error = Error;
        Refresh();
        Error = error;
        Raise();
    }

    private void Raise() => Changed?.Invoke(this, EventArgs.Empty);
}
