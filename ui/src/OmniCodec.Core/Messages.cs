namespace OmniCodec.Core;

/// <summary>French texts shown to the user for CLI results and doctor issues.</summary>
public static class Messages
{
    public const string CliMissing =
        "omnicodec.exe est introuvable. Placez-le à côté de l'application ou indiquez son emplacement dans Paramètres.";

    public static string For<T>(CliResult<T> r) where T : class => r.Outcome switch
    {
        CliOutcome.Success => string.IsNullOrWhiteSpace(r.Detail) ? "Terminé." : r.Detail!,
        CliOutcome.ElevationRefused => "Autorisation administrateur refusée : aucune modification n'a été faite.",
        CliOutcome.CliMissing => CliMissing,
        CliOutcome.BadArguments =>
            "omnicodec.exe n'a pas compris la commande : sa version ne correspond peut-être pas à celle de l'application.",
        CliOutcome.Crashed when r.Elevated && r.ExitCode is null =>
            "Le résultat de la commande administrateur n'a pas pu être lu (fichier de résultat absent).",
        CliOutcome.Crashed => $"omnicodec.exe s'est arrêté sans donner de résultat (code {r.ExitCode?.ToString() ?? "inconnu"})."
                              + StderrHint(r.Stderr),
        CliOutcome.MalformedOutput => $"omnicodec.exe a renvoyé une réponse illisible ({r.Detail})." + StderrHint(r.Stderr),
        CliOutcome.LaunchFailed => $"Impossible de lancer omnicodec.exe : {r.Detail}",
        CliOutcome.Cancelled => "Opération annulée.",
        CliOutcome.Failed => FailureText(r.ErrorCode, r.Detail),
        _ => "Erreur inconnue.",
    };

    public static string FailureText(string? code, string? message)
    {
        var known = code switch
        {
            CliRunner.ElevationRequired => "Cette opération demande les droits administrateur.",
            "signature_invalid" => "Le fichier n'a pas de signature numérique valide : il n'est pas utilisé.",
            "publisher_mismatch" => "Le fichier est signé par un autre éditeur que celui attendu : il n'est pas utilisé.",
            "timeout" => "Aucun fichier complet n'est apparu dans le délai prévu.",
            "file_not_found" => "Le fichier est introuvable.",
            "downloads_not_found" => "Le dossier Téléchargements est introuvable.",
            _ => null,
        };
        if (!string.IsNullOrWhiteSpace(message)) return message!;
        if (known is not null) return known;
        return code is null ? "La commande a échoué." : $"La commande a échoué (code « {code} »).";
    }

    /// <summary>Summary of a batch of write commands, for the result InfoBar.</summary>
    public static (bool Success, string Title, string Text) Summarize(IReadOnlyList<CliResult<CommandReport>> results)
    {
        if (results.Count == 0) return (true, "Rien à faire", "Aucune modification à appliquer.");
        var failure = results.FirstOrDefault(r => !r.Success);
        if (failure is not null)
        {
            var title = failure.Outcome == CliOutcome.ElevationRefused ? "Opération annulée" : "Échec";
            var done = results.Where(r => r.Success).Sum(r => r.Report!.Changed.Count);
            var text = failure.Message + (done > 0 ? $" ({done} extension(s) déjà modifiée(s) avant l'erreur.)" : "");
            return (false, title, text);
        }
        var changed = results.SelectMany(r => r.Report!.Changed).Distinct().ToList();
        var messages = results.Select(r => r.Report!.Message).Where(m => !string.IsNullOrWhiteSpace(m)).ToList();
        var body = changed.Count switch
        {
            0 => "Aucune extension n'a changé.",
            1 => $"1 extension modifiée : {changed[0]}.",
            _ => $"{changed.Count} extensions modifiées : {string.Join(", ", changed.Take(12))}{(changed.Count > 12 ? "…" : "")}.",
        };
        if (messages.Count > 0) body += " " + string.Join(" ", messages);
        return (true, "Modifications appliquées", body);
    }

    private static string StderrHint(string stderr)
    {
        var line = stderr.Split('\n').Select(l => l.Trim()).LastOrDefault(l => l.Length > 0);
        return line is null ? "" : $" Dernier message : {line}";
    }

    /// <summary>Extra explanation for a doctor issue code; the CLI message stays the main text.</summary>
    public static string ExplainIssue(DoctorIssue issue)
    {
        var code = issue.Code.ToLowerInvariant();
        string? text = code switch
        {
            _ when code.Contains("not_listed") || code.Contains("wic_missing") || code.Contains("not_enumerated") =>
                "Windows ne voit pas le décodeur d'OmniCodec pour ce format : réinstallez le module ou lancez « omnicodec doctor » dans un terminal pour le détail.",
            _ when code.Contains("conflict") || code.Contains("other_decoder") || code.Contains("overlap") =>
                "Un autre logiciel (extension du Microsoft Store, Icaros…) déclare aussi ce format ; Windows peut choisir son décodeur à la place d'OmniCodec.",
            _ when code.Contains("dll") || code.Contains("missing_file") =>
                "Un fichier du runtime est absent ou déplacé : réinstallez le runtime depuis cette application.",
            _ when code.Contains("runtime") =>
                "Le runtime (C:\\Program Files\\OmniCodec) n'est pas installé ou ne correspond pas à cette version.",
            _ when code.Contains("plugin") =>
                "Un plugin facultatif manque (par exemple un décodeur HEVC) : le format concerné reste désactivé.",
            _ when code.Contains("cache") || code.Contains("thumbnail") =>
                "Les miniatures déjà en cache peuvent rester anciennes : videz le cache des miniatures.",
            _ when code.Contains("state") || code.Contains("install_json") =>
                "Le fichier install.json ne correspond plus au registre : réappliquez la sélection ou désinstallez tout.",
            _ => null,
        };
        if (text is not null) return text;
        return issue.Level switch
        {
            IssueSeverity.Error => "Ce problème empêche OmniCodec de fonctionner pour ce format.",
            IssueSeverity.Warning => "Ce point peut gêner l'affichage des images ou des miniatures.",
            _ => "Information, aucune action n'est nécessaire.",
        };
    }
}
