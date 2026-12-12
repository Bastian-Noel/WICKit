using System.Text.Json;

namespace WICKit.Core;

/// <summary>One wickit.exe invocation (arguments after the executable).</summary>
public sealed record CliCommand(IReadOnlyList<string> Args, bool RequiresElevation, string Description)
{
    public override string ToString() => "wickit " + string.Join(' ', Args);
}

public enum CliOutcome
{
    Success,
    /// <summary>The CLI answered with "ok": false.</summary>
    Failed,
    /// <summary>The user refused the UAC prompt.</summary>
    ElevationRefused,
    CliMissing,
    MalformedOutput,
    /// <summary>Exit code 2: the CLI did not understand the arguments.</summary>
    BadArguments,
    /// <summary>No JSON and a failure exit code.</summary>
    Crashed,
    /// <summary>The command could not be started (bad path characters, launcher error).</summary>
    LaunchFailed,
    /// <summary>The caller cancelled the operation (the process was killed).</summary>
    Cancelled,
}

/// <summary>Result of one command: outcome, parsed report and a French message for the UI.</summary>
public sealed class CliResult<T> where T : class
{
    public required CliCommand Command { get; init; }
    public required CliOutcome Outcome { get; init; }
    public T? Report { get; init; }
    public int? ExitCode { get; init; }
    /// <summary>"error" field of the JSON, when present.</summary>
    public string? ErrorCode { get; init; }
    /// <summary>"message" field of the JSON, parse error, or launcher error.</summary>
    public string? Detail { get; init; }
    public string Stderr { get; init; } = "";
    public bool Elevated { get; init; }
    public bool Success => Outcome == CliOutcome.Success;
    public string Message => Messages.For(this);
}

/// <summary>Raw output of one process run.</summary>
public sealed record RawRun(int? ExitCode, string Stdout, string Stderr);

/// <summary>Thrown by a launcher when the UAC prompt was refused.</summary>
public sealed class ElevationRefusedException() : Exception("UAC prompt refused");

/// <summary>Thrown by a launcher when the executable does not exist.</summary>
public sealed class CliNotFoundException(string path) : Exception($"not found: {path}");

/// <summary>Starts processes; replaced by tests.</summary>
public interface IProcessLauncher
{
    /// <summary>True when this process already has an elevated token.</summary>
    bool IsElevated { get; }

    /// <summary>Runs <paramref name="exe"/> without elevation, output redirected.</summary>
    Task<RawRun> RunAsync(string exe, IReadOnlyList<string> args, IProgress<ProgressLine>? progress, CancellationToken ct);

    /// <summary>Runs every command line of <paramref name="batch"/> in one elevated process (one UAC prompt).</summary>
    Task<IReadOnlyList<RawRun>> RunElevatedAsync(string exe, IReadOnlyList<IReadOnlyList<string>> batch,
        IProgress<ProgressLine>? progress, CancellationToken ct);
}

/// <summary>Builders for the write commands the UI issues besides install / uninstall of selections.</summary>
public static class CliCommands
{
    /// <summary><c>runtime install --from &lt;package&gt;</c>: copies the package into the runtime folder.</summary>
    public static CliCommand UpdateRuntime(string packageDirectory) =>
        new(["runtime", "install", "--from", packageDirectory, "--json"], true, "Mise à jour du runtime");

    /// <summary><c>uninstall --all --install-dir &lt;dir&gt;</c>: removes an older installation.</summary>
    public static CliCommand RemovePreviousInstall(string installDirectory) =>
        new(["uninstall", "--all", "--install-dir", installDirectory, "--json"], true, "Retrait de l'ancienne installation");

    /// <summary><c>install --icons</c>: registers the icon pack for the installed extensions that have no icon.</summary>
    public static CliCommand IconsInstall { get; } =
        new(["install", "--icons", "--json"], true, "Icônes pour les fichiers");

    /// <summary><c>install --icons --replace-icons</c>: also replaces the icons programs already provide (all, or the list).</summary>
    public static CliCommand IconsInstallReplacing(IReadOnlyCollection<string>? extensions = null) =>
        new(["install", "--icons", extensions is { Count: > 0 } ? "--replace-icons=" + string.Join(',', extensions) : "--replace-icons", "--json"],
            true, "Remplacement des icônes existantes");

    /// <summary><c>install --icons --replace-icons=none</c>: gives the programs' icons back, keeps ours where there was none.</summary>
    public static CliCommand IconsStopReplacing { get; } =
        new(["install", "--icons", "--replace-icons=none", "--json"], true, "Retour aux icônes d'origine");

    /// <summary><c>install --context-menu</c>: "Convert to PNG / JPEG" in the Explorer menu of our extensions.</summary>
    public static CliCommand MenuInstall { get; } =
        new(["install", "--context-menu", "--json"], true, "Menu contextuel de conversion");

    /// <summary><c>uninstall --context-menu</c>.</summary>
    public static CliCommand MenuRemove { get; } =
        new(["uninstall", "--context-menu", "--json"], true, "Retrait du menu contextuel");

    /// <summary><c>install --open-with</c>: WICKit in the "Open with" list of image extensions (Installer mode).</summary>
    public static CliCommand OpenWithInstall { get; } =
        new(["install", "--open-with", "--json"], true, "Ajout à « Ouvrir avec »");

    /// <summary><c>uninstall --open-with</c>.</summary>
    public static CliCommand OpenWithRemove { get; } =
        new(["uninstall", "--open-with", "--json"], true, "Retrait de « Ouvrir avec »");

    /// <summary><c>uninstall --icons</c>: removes the icon pack, nothing else.</summary>
    public static CliCommand IconsRemove { get; } =
        new(["uninstall", "--icons", "--json"], true, "Retrait des icônes");

    /// <summary><c>uninstall --orphans</c>: removes registrations no install.json describes.</summary>
    public static CliCommand UninstallOrphans { get; } =
        new(["uninstall", "--orphans", "--json"], true, "Nettoyage des enregistrements orphelins");
}

/// <summary>Runs wickit.exe and turns its JSON into results (CLAUDE.md §10.1: the app holds no
/// registration logic). Never blocks the calling thread.</summary>
public sealed class CliRunner(Func<string?> locateCli, IProcessLauncher launcher)
{
    public const string ElevationRequired = "elevation_required";

    public IProcessLauncher Launcher => launcher;

    public Task<CliResult<StatusReport>> GetStatusAsync(CancellationToken ct = default) =>
        RunReadAsync(new CliCommand(["status", "--json"], false, "État"), CliJson.ParseStatus, ct);

    public Task<CliResult<DoctorReport>> GetDoctorAsync(CancellationToken ct = default) =>
        RunReadAsync(new CliCommand(["doctor", "--json"], false, "Diagnostic"), CliJson.ParseDoctor, ct);

    public Task<CliResult<FetchList>> GetFetchListAsync(CancellationToken ct = default) =>
        RunReadAsync(new CliCommand(["fetch", "--list", "--json"], false, "Composants externes"), CliJson.ParseFetchList, ct);

    /// <summary>Runs <c>fetch &lt;sdk&gt;</c> (no elevation): the CLI opens the official page, waits for the download
    /// in the Downloads folder and verifies the file, or verifies <paramref name="file"/> directly. It never runs the
    /// file. <paramref name="openBrowser"/> false keeps the page closed (the user copied the link and opens it elsewhere).
    /// Cancelling kills the process and returns <see cref="CliOutcome.Cancelled"/>.</summary>
    public async Task<CliResult<FetchResult>> FetchAsync(string sdk, string? file = null, CancellationToken ct = default,
        IProgress<(double Progress, string Step)>? progress = null, bool openBrowser = true)
    {
        var args = new List<string> { "fetch", sdk };
        if (!openBrowser && file is null) args.Add("--no-open");
        if (file is not null) { args.Add("--file"); args.Add(file); }
        args.Add("--json");
        if (progress is not null && file is null) args.Add("--progress");
        var command = new CliCommand(args, false, "Composant externe " + sdk);
        if (string.IsNullOrWhiteSpace(sdk) || sdk.StartsWith('-'))
            return new CliResult<FetchResult> { Command = command, Outcome = CliOutcome.BadArguments, Detail = "invalid sdk id" };

        var exe = locateCli();
        if (exe is null || !File.Exists(exe)) return Missing<FetchResult>(command, exe);
        IProgress<ProgressLine>? lines = progress is null ? null
            : new SyncProgress<ProgressLine>(p => progress.Report((p.Progress, p.Step ?? "")));
        try
        {
            var run = await launcher.RunAsync(exe, args, lines, ct).ConfigureAwait(false);
            return Interpret(command, run, CliJson.ParseFetchResult, launcher.IsElevated);
        }
        catch (OperationCanceledException)
        {
            return new CliResult<FetchResult> { Command = command, Outcome = CliOutcome.Cancelled };
        }
        catch (CliNotFoundException)
        {
            return Missing<FetchResult>(command, exe);
        }
        catch (Exception e) when (e is InvalidOperationException or IOException or System.ComponentModel.Win32Exception)
        {
            return new CliResult<FetchResult> { Command = command, Outcome = CliOutcome.LaunchFailed, Detail = e.Message };
        }
    }

    /// <summary><c>uninstall --orphans</c>, elevated per command like every write.</summary>
    public Task<IReadOnlyList<CliResult<CommandReport>>> UninstallOrphansAsync(IProgress<ProgressLine>? progress = null,
        CancellationToken ct = default) => RunWriteAsync([CliCommands.UninstallOrphans], progress, ct);

    /// <summary>Runs write commands in order. Each one is first tried without elevation; when the CLI answers
    /// "elevation_required", it and the remaining ones run elevated in a single batch (one UAC prompt).
    /// Stops at the first failure.</summary>
    public async Task<IReadOnlyList<CliResult<CommandReport>>> RunWriteAsync(IReadOnlyList<CliCommand> commands,
        IProgress<ProgressLine>? progress = null, CancellationToken ct = default)
    {
        var results = new List<CliResult<CommandReport>>();
        var exe = locateCli();
        if (exe is null || !File.Exists(exe))
        {
            if (commands.Count > 0) results.Add(Missing<CommandReport>(commands[0], exe));
            return results;
        }

        for (int i = 0; i < commands.Count; i++)
        {
            var args = WithProgress(commands[i].Args, progress);
            CliResult<CommandReport> r;
            try
            {
                if (!launcher.IsElevated && commands[i].RequiresElevation)
                {
                    var trial = await launcher.RunAsync(exe, args, progress, ct).ConfigureAwait(false);
                    r = Interpret(commands[i], trial, CliJson.ParseCommand, elevated: false);
                    if (r.ErrorCode == ElevationRequired)
                    {
                        results.AddRange(await RunElevatedBatchAsync(exe, commands.Skip(i).ToList(), progress, ct)
                            .ConfigureAwait(false));
                        return results;
                    }
                }
                else
                {
                    var run = await launcher.RunAsync(exe, args, progress, ct).ConfigureAwait(false);
                    r = Interpret(commands[i], run, CliJson.ParseCommand, launcher.IsElevated);
                }
            }
            catch (CliNotFoundException)
            {
                r = Missing<CommandReport>(commands[i], exe);
            }
            results.Add(r);
            if (!r.Success) break;
        }
        return results;
    }

    private async Task<List<CliResult<CommandReport>>> RunElevatedBatchAsync(string exe, List<CliCommand> commands,
        IProgress<ProgressLine>? progress, CancellationToken ct)
    {
        var results = new List<CliResult<CommandReport>>();
        try
        {
            var runs = await launcher.RunElevatedAsync(exe, commands.Select(c => WithProgress(c.Args, progress)).ToList(),
                progress, ct).ConfigureAwait(false);
            for (int i = 0; i < commands.Count; i++)
            {
                var run = i < runs.Count ? runs[i] : new RawRun(null, "", "");
                var r = Interpret(commands[i], run, CliJson.ParseCommand, elevated: true);
                results.Add(r);
                if (!r.Success) break;
            }
        }
        catch (ElevationRefusedException)
        {
            results.Add(new CliResult<CommandReport>
            {
                Command = commands[0], Outcome = CliOutcome.ElevationRefused, Elevated = true,
            });
        }
        catch (CliNotFoundException)
        {
            results.Add(Missing<CommandReport>(commands[0], exe));
        }
        catch (Exception e) when (e is ArgumentException or InvalidOperationException or IOException
                                      or UnauthorizedAccessException or System.ComponentModel.Win32Exception)
        {
            results.Add(new CliResult<CommandReport>
            {
                Command = commands[0], Outcome = CliOutcome.LaunchFailed, Detail = e.Message, Elevated = true,
            });
        }
        return results;
    }

    private async Task<CliResult<T>> RunReadAsync<T>(CliCommand command, Func<string?, ParseResult<T>> parse,
        CancellationToken ct) where T : class
    {
        var exe = locateCli();
        if (exe is null || !File.Exists(exe)) return Missing<T>(command, exe);
        try
        {
            var run = await launcher.RunAsync(exe, command.Args, null, ct).ConfigureAwait(false);
            return Interpret(command, run, parse, launcher.IsElevated);
        }
        catch (CliNotFoundException)
        {
            return Missing<T>(command, exe);
        }
        catch (Exception e) when (e is InvalidOperationException or IOException or System.ComponentModel.Win32Exception)
        {
            return new CliResult<T> { Command = command, Outcome = CliOutcome.LaunchFailed, Detail = e.Message };
        }
    }

    /// <summary>Maps a raw run to a result. JSON wins over the exit code: the contract prints a document
    /// with "ok": false on failure, and some commands (doctor) may exit non-zero with a valid report.</summary>
    internal static CliResult<T> Interpret<T>(CliCommand command, RawRun run, Func<string?, ParseResult<T>> parse,
        bool elevated) where T : class
    {
        var (okField, error, message) = ReadEnvelope(run.Stdout);
        if (okField == false)
        {
            return new CliResult<T>
            {
                Command = command, Outcome = CliOutcome.Failed, ExitCode = run.ExitCode, ErrorCode = error,
                Detail = message, Stderr = run.Stderr, Elevated = elevated,
            };
        }

        var parsed = parse(run.Stdout);
        if (parsed.Success)
        {
            return new CliResult<T>
            {
                Command = command, Outcome = CliOutcome.Success, Report = parsed.Value, ExitCode = run.ExitCode,
                Detail = message, Stderr = run.Stderr, Elevated = elevated,
            };
        }

        var outcome = run.ExitCode switch
        {
            2 => CliOutcome.BadArguments,
            _ when string.IsNullOrWhiteSpace(run.Stdout) && run.ExitCode is not 0 => CliOutcome.Crashed,
            _ => CliOutcome.MalformedOutput,
        };
        return new CliResult<T>
        {
            Command = command, Outcome = outcome, ExitCode = run.ExitCode, Detail = parsed.Error,
            Stderr = run.Stderr, Elevated = elevated,
        };
    }

    private static (bool? ok, string? error, string? message) ReadEnvelope(string stdout)
    {
        if (string.IsNullOrWhiteSpace(stdout)) return (null, null, null);
        try
        {
            using var doc = JsonDocument.Parse(stdout.Trim().TrimStart('﻿'));
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return (null, null, null);
            bool? ok = root.TryGetProperty("ok", out var o) && o.ValueKind is JsonValueKind.True or JsonValueKind.False
                ? o.GetBoolean() : null;
            string? error = root.TryGetProperty("error", out var e) && e.ValueKind == JsonValueKind.String ? e.GetString() : null;
            string? message = root.TryGetProperty("message", out var m) && m.ValueKind == JsonValueKind.String ? m.GetString() : null;
            return (ok, error, message);
        }
        catch (JsonException)
        {
            return (null, null, null);
        }
    }

    private static IReadOnlyList<string> WithProgress(IReadOnlyList<string> args, IProgress<ProgressLine>? progress) =>
        progress is null || args.Contains("--progress") ? args : [.. args, "--progress"];

    private static CliResult<T> Missing<T>(CliCommand command, string? path) where T : class =>
        new() { Command = command, Outcome = CliOutcome.CliMissing, Detail = path };

    /// <summary>Calls the handler on the reporting thread (unlike Progress&lt;T&gt;, no synchronization context needed).</summary>
    private sealed class SyncProgress<T>(Action<T> handler) : IProgress<T>
    {
        public void Report(T value) => handler(value);
    }
}
