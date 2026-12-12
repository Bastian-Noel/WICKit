using System.ComponentModel;
using System.Diagnostics;
using System.Security.AccessControl;
using System.Security.Principal;
using System.Text;

namespace WICKit.Core;

/// <summary>Real launcher. Elevated runs use ShellExecute "runas" on cmd.exe, which redirects the CLI's
/// stdout/stderr into files (ShellExecute cannot redirect handles). Only that one command line is elevated,
/// never the app.</summary>
public sealed class ProcessLauncher : IProcessLauncher
{
    private const int ErrorCancelled = 1223;   // ERROR_CANCELLED: the user refused the UAC prompt
    private const int ErrorFileNotFound = 2;
    private const int ErrorPathNotFound = 3;
    private readonly bool _useRunas;
    private readonly IReadOnlyDictionary<string, string>? _environment;

    /// <param name="useRunas">False only in tests: the "elevated" batch then runs through the same
    /// cmd.exe redirection but without the UAC prompt.</param>
    /// <param name="environment">Extra variables for non-runas runs (tests).</param>
    public ProcessLauncher(bool useRunas = true, IReadOnlyDictionary<string, string>? environment = null,
        IReadOnlyDictionary<string, string>? elevatedEnvironment = null)
    {
        _useRunas = useRunas;
        _environment = environment;
        ElevatedEnvironment = elevatedEnvironment;
    }

    /// <summary>Extra variables for the simulated elevated batch (tests, useRunas = false).</summary>
    public IReadOnlyDictionary<string, string>? ElevatedEnvironment { get; }

    /// <summary>True when this process is already elevated. Tests set it: CI runners run as administrators.</summary>
    public bool IsElevated { get; init; } = DetectElevation();

    public string? TempRoot { get; init; }

    public async Task<RawRun> RunAsync(string exe, IReadOnlyList<string> args, IProgress<ProgressLine>? progress,
        CancellationToken ct)
    {
        var psi = new ProcessStartInfo(exe)
        {
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8,
            StandardErrorEncoding = Encoding.UTF8,
            WorkingDirectory = Path.GetDirectoryName(exe) ?? "",
        };
        foreach (var a in args) psi.ArgumentList.Add(a);
        if (_environment is not null)
            foreach (var (k, v) in _environment) psi.Environment[k] = v;

        using var process = new Process { StartInfo = psi };
        try
        {
            process.Start();
        }
        catch (Win32Exception e) when (e.NativeErrorCode is ErrorFileNotFound or ErrorPathNotFound)
        {
            throw new CliNotFoundException(exe);
        }

        var stderr = new StringBuilder();
        var stdoutTask = process.StandardOutput.ReadToEndAsync(ct);
        var stderrTask = Task.Run(async () =>
        {
            string? line;
            while ((line = await process.StandardError.ReadLineAsync(ct).ConfigureAwait(false)) is not null)
            {
                var p = CliJson.ParseProgressLine(line);
                if (p is not null) progress?.Report(p);
                else stderr.AppendLine(line);
            }
        }, ct);
        try
        {
            await process.WaitForExitAsync(ct).ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            try { process.Kill(entireProcessTree: true); } catch (InvalidOperationException) { }
            throw;
        }
        var stdout = await stdoutTask.ConfigureAwait(false);
        await stderrTask.ConfigureAwait(false);
        return new RawRun(process.ExitCode, stdout, stderr.ToString());
    }

    public async Task<IReadOnlyList<RawRun>> RunElevatedAsync(string exe, IReadOnlyList<IReadOnlyList<string>> batch,
        IProgress<ProgressLine>? progress, CancellationToken ct)
    {
        if (!File.Exists(exe)) throw new CliNotFoundException(exe);
        var dir = CreateExchangeFolder();
        try
        {
            var files = Enumerable.Range(0, batch.Count)
                .Select(i => (Out: Path.Combine(dir, $"out{i}.json"), Err: Path.Combine(dir, $"err{i}.txt"), Code: Path.Combine(dir, $"code{i}.txt")))
                .ToList();
            var line = BuildBatchCommandLine(exe, batch, files);

            var psi = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "cmd.exe"), line)
            {
                WorkingDirectory = Path.GetDirectoryName(exe) ?? Environment.SystemDirectory,
            };
            if (_useRunas)
            {
                psi.UseShellExecute = true;
                psi.Verb = "runas";
                psi.WindowStyle = ProcessWindowStyle.Hidden;
            }
            else
            {
                psi.UseShellExecute = false;
                psi.CreateNoWindow = true;
                if (_environment is not null) foreach (var (k, v) in _environment) psi.Environment[k] = v;
                if (ElevatedEnvironment is not null) foreach (var (k, v) in ElevatedEnvironment) psi.Environment[k] = v;
            }

            Process? process;
            try
            {
                process = Process.Start(psi);
            }
            catch (Win32Exception e) when (e.NativeErrorCode == ErrorCancelled)
            {
                throw new ElevationRefusedException();
            }
            if (process is null) throw new InvalidOperationException("cmd.exe was not started");

            using (process)
            {
                // Poll the stderr files for progress lines while the elevated batch runs.
                while (!process.HasExited)
                {
                    try { await Task.Delay(200, ct).ConfigureAwait(false); }
                    catch (OperationCanceledException) { break; }   // an elevated process cannot be killed from here
                    if (progress is not null) ReportLastProgress(files.Select(f => f.Err), progress);
                }
                await process.WaitForExitAsync(CancellationToken.None).ConfigureAwait(false);
            }

            var runs = new List<RawRun>();
            foreach (var f in files)
            {
                if (!File.Exists(f.Out) && !File.Exists(f.Code)) break;   // not reached (an earlier command failed)
                int? code = int.TryParse(ReadShared(f.Code).Trim(), out var c) ? c : null;
                runs.Add(new RawRun(code, ReadShared(f.Out), StripProgress(ReadShared(f.Err))));
            }
            return runs;
        }
        finally
        {
            try { Directory.Delete(dir, recursive: true); } catch (IOException) { } catch (UnauthorizedAccessException) { }
        }
    }

    /// <summary>cmd.exe arguments: <c>/d /v:on /s /c "seg1 &amp; if !errorlevel! equ 0 (seg2)"</c>, each segment
    /// <c>("exe" args 1&gt;"out" 2&gt;"err") &amp; &gt;"code" echo !errorlevel!</c>. Delayed expansion reads each exit code
    /// when the segment runs. Characters cmd would still interpret inside quotes (% ! ") are refused.</summary>
    internal static string BuildBatchCommandLine(string exe, IReadOnlyList<IReadOnlyList<string>> batch,
        IReadOnlyList<(string Out, string Err, string Code)> files)
    {
        var segments = new List<string>();
        for (int i = 0; i < batch.Count; i++)
        {
            var sb = new StringBuilder();
            sb.Append('(').Append(Quote(exe));
            foreach (var a in batch[i]) sb.Append(' ').Append(QuoteArg(a));
            sb.Append(" 1>").Append(Quote(files[i].Out)).Append(" 2>").Append(Quote(files[i].Err)).Append(')');
            // Redirection first: "echo 0>file" would read "0>" as a handle redirection.
            sb.Append(" & >").Append(Quote(files[i].Code)).Append(" echo !errorlevel!");
            segments.Add(sb.ToString());
        }
        // Chain: run segment i+1 only when segment i exited with 0.
        var line = segments[^1];
        for (int i = segments.Count - 2; i >= 0; i--)
            line = $"{segments[i]} & if !errorlevel! equ 0 ({line})";
        return $"/d /v:on /s /c \"{line}\"";
    }

    private static string Quote(string path)
    {
        if (path.IndexOfAny(['"', '%', '!', '\r', '\n']) >= 0)
            throw new ArgumentException($"Chemin non pris en charge pour une commande élevée (caractère % ! ou \") : {path}");
        return "\"" + path + "\"";
    }

    private static string QuoteArg(string arg)
    {
        if (arg.Length > 0 && arg.All(ch => char.IsAsciiLetterOrDigit(ch) || ch is '-' or '_' or '.' or ',' or '+' or ':' or '\\' or '/'))
            return arg;
        return Quote(arg);
    }

    private static void ReportLastProgress(IEnumerable<string> errFiles, IProgress<ProgressLine> progress)
    {
        ProgressLine? last = null;
        foreach (var f in errFiles)
        {
            if (!File.Exists(f)) continue;
            foreach (var l in ReadShared(f).Split('\n'))
                last = CliJson.ParseProgressLine(l) ?? last;
        }
        if (last is not null) progress.Report(last);
    }

    private static string StripProgress(string stderr) =>
        string.Join('\n', stderr.Split('\n').Where(l => CliJson.ParseProgressLine(l) is null)).Trim();

    private static string ReadShared(string path)
    {
        try
        {
            using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            using var sr = new StreamReader(fs, Encoding.UTF8, detectEncodingFromByteOrderMarks: true);
            return sr.ReadToEnd();
        }
        catch (IOException) { return ""; }
        catch (UnauthorizedAccessException) { return ""; }
    }

    /// <summary>Private folder for the result files. When elevation uses another administrator account
    /// (over-the-shoulder prompt), that account must be able to write here: Administrators get write access.</summary>
    private string CreateExchangeFolder()
    {
        var root = TempRoot ?? Path.Combine(Path.GetTempPath(), "WICKit");
        var dir = Path.Combine(root, "run-" + Guid.NewGuid().ToString("N")[..12]);
        var info = Directory.CreateDirectory(dir);
        if (_useRunas)
        {
            try
            {
                var acl = info.GetAccessControl();
                acl.AddAccessRule(new FileSystemAccessRule(
                    new SecurityIdentifier(WellKnownSidType.BuiltinAdministratorsSid, null),
                    FileSystemRights.Modify, InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit,
                    PropagationFlags.None, AccessControlType.Allow));
                info.SetAccessControl(acl);
            }
            catch (UnauthorizedAccessException) { }
            catch (InvalidOperationException) { }
        }
        return dir;
    }

    private static bool DetectElevation()
    {
        using var id = WindowsIdentity.GetCurrent();
        return new WindowsPrincipal(id).IsInRole(WindowsBuiltInRole.Administrator);
    }
}
