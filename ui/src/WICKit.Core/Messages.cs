namespace WICKit.Core;

/// <summary>Texts shown to the user for CLI results and doctor issues (the CLI itself stays in English: codes are translated here).</summary>
public static class Messages
{
    public static string CliMissing => Loc.Get("Msg_CliMissing");

    public static string For<T>(CliResult<T> r) where T : class => r.Outcome switch
    {
        CliOutcome.Success => Messages.CliText(r.Detail, Loc.Get("Msg_Done")),
        CliOutcome.ElevationRefused => Loc.Get("Msg_ElevationRefused"),
        CliOutcome.CliMissing => CliMissing,
        CliOutcome.BadArguments =>
            Loc.Get("Msg_BadArguments"),
        CliOutcome.Crashed when r.Elevated && r.ExitCode is null =>
            Loc.Get("Msg_ElevatedNoResult"),
        CliOutcome.Crashed => Loc.Format("Msg_Crashed", r.ExitCode?.ToString() ?? Loc.Get("Msg_Unknown"))
                              + StderrHint(r.Stderr),
        CliOutcome.MalformedOutput => Loc.Format("Msg_Malformed", r.Detail) + StderrHint(r.Stderr),
        CliOutcome.LaunchFailed => Loc.Format("Msg_LaunchFailed", r.Detail),
        CliOutcome.Cancelled => Loc.Get("Msg_Cancelled"),
        CliOutcome.Failed => FailureText(r.ErrorCode, r.Detail),
        _ => Loc.Get("Msg_UnknownError"),
    };

    /// <summary>The CLI writes its messages in French (docs/CLI_JSON.md) and stays untranslated: they are shown as they
    /// are only when the app is in French; in another language the app's own text (<paramref name="fallback"/>, chosen
    /// from the code of the result) is shown instead.</summary>
    public static string CliText(string? cliMessage, string fallback) =>
        Loc.Code == "fr" && !string.IsNullOrWhiteSpace(cliMessage) ? cliMessage! : fallback;

    public static string FailureText(string? code, string? message)
    {
        var known = code switch
        {
            CliRunner.ElevationRequired => Loc.Get("Msg_ElevationRequired"),
            "signature_invalid" => Loc.Get("Msg_SignatureInvalid"),
            "publisher_mismatch" => Loc.Get("Msg_PublisherMismatch"),
            "timeout" => Loc.Get("Msg_Timeout"),
            "file_not_found" => Loc.Get("Msg_FileNotFound"),
            "downloads_not_found" => Loc.Get("Msg_DownloadsNotFound"),
            _ => null,
        };
        // A code the app knows is translated here; otherwise the CLI's own message (English) is all there is.
        if (known is not null) return known;
        if (Loc.Code == "fr" && !string.IsNullOrWhiteSpace(message)) return message!;
        return code is null ? Loc.Get("Msg_CommandFailed") : Loc.Format("Msg_CommandFailedCode", code);
    }

    /// <summary>Summary of a batch of write commands, for the result InfoBar.</summary>
    public static (bool Success, string Title, string Text) Summarize(IReadOnlyList<CliResult<CommandReport>> results)
    {
        if (results.Count == 0) return (true, Loc.Get("Msg_NothingTitle"), Loc.Get("Msg_NothingText"));
        var failure = results.FirstOrDefault(r => !r.Success);
        if (failure is not null)
        {
            var title = failure.Outcome == CliOutcome.ElevationRefused ? Loc.Get("Msg_CancelledTitle") : Loc.Get("Msg_FailureTitle");
            var done = results.Where(r => r.Success).Sum(r => r.Report!.Changed.Count);
            var text = failure.Message + (done > 0 ? " " + Loc.Plural("Msg_DoneBeforeError", done) : "");
            return (false, title, text);
        }
        var changed = results.SelectMany(r => r.Report!.Changed).Distinct().ToList();
        var messages = Loc.Code != "fr" ? [] : results.Select(r => r.Report!.Message).Where(m => !string.IsNullOrWhiteSpace(m)).ToList();
        var body = changed.Count switch
        {
            0 => Loc.Get("Msg_NoneChanged"),
            1 => Loc.Format("Msg_OneChanged", changed[0]),
            _ => Loc.Format("Msg_ManyChanged", changed.Count, string.Join(", ", changed.Take(12)) + (changed.Count > 12 ? "…" : "")),
        };
        if (messages.Count > 0) body += " " + string.Join(" ", messages);
        return (true, Loc.Get("Msg_AppliedTitle"), body);
    }

    private static string StderrHint(string stderr)
    {
        var line = stderr.Split('\n').Select(l => l.Trim()).LastOrDefault(l => l.Length > 0);
        return line is null ? "" : " " + Loc.Format("Msg_LastMessage", line);
    }

    /// <summary>Extra explanation for a doctor issue code; the CLI message stays the main text.</summary>
    public static string ExplainIssue(DoctorIssue issue)
    {
        var code = issue.Code.ToLowerInvariant();
        string? text = code switch
        {
            _ when code.Contains("not_listed") || code.Contains("wic_missing") || code.Contains("not_enumerated") =>
                Loc.Get("Issue_NotListed"),
            _ when code.Contains("conflict") || code.Contains("other_decoder") || code.Contains("overlap") =>
                Loc.Get("Issue_Conflict"),
            _ when code.Contains("dll") || code.Contains("missing_file") =>
                Loc.Get("Issue_Dll"),
            _ when code.Contains("runtime") =>
                Loc.Get("Issue_Runtime"),
            _ when code.Contains("plugin") =>
                Loc.Get("Issue_Plugin"),
            _ when code.Contains("cache") || code.Contains("thumbnail") =>
                Loc.Get("Issue_Cache"),
            _ when code.Contains("state") || code.Contains("install_json") =>
                Loc.Get("Issue_State"),
            _ => null,
        };
        if (text is not null) return text;
        return issue.Level switch
        {
            IssueSeverity.Error => Loc.Get("Issue_Error"),
            IssueSeverity.Warning => Loc.Get("Issue_Warning"),
            _ => Loc.Get("Issue_Info"),
        };
    }
}
