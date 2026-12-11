using System.ComponentModel;
using System.Diagnostics;
using System.Security.Cryptography;

namespace OmniCodec.Core;

/// <summary>Outcome of <see cref="InstallerLauncher.LaunchAsync"/>.</summary>
public sealed record LaunchOutcome(bool Started, string Message);

/// <summary>Starts the installer of an external component once the user has agreed (the CLI never runs it).
/// The file is hashed again first: only the exact file the CLI verified is started. ShellExecute with the
/// "open" verb lets Windows show its own UAC prompt when the installer asks for administrator rights.</summary>
public static class InstallerLauncher
{
    /// <param name="start">Replaced by tests; null starts the process for real.</param>
    public static async Task<LaunchOutcome> LaunchAsync(FetchResult verified, Func<ProcessStartInfo, Process?>? start = null,
        CancellationToken ct = default)
    {
        if (!verified.CanRunInstaller)
            return new LaunchOutcome(false, "Ce fichier n'a pas été vérifié par OmniCodec : il n'est pas lancé.");
        var path = verified.Next!.Path!;
        if (!Path.IsPathFullyQualified(path) || !File.Exists(path))
            return new LaunchOutcome(false, $"Le fichier « {path} » est introuvable.");
        if (verified.Size > 0 && new FileInfo(path).Length != verified.Size)
            return new LaunchOutcome(false, "Le fichier a changé depuis sa vérification : il n'est pas lancé. Recommencez le téléchargement.");
        if (!string.IsNullOrEmpty(verified.Sha256))
        {
            string actual;
            try
            {
                await using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16, useAsync: true);
                actual = Convert.ToHexString(await SHA256.HashDataAsync(fs, ct).ConfigureAwait(false));
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                return new LaunchOutcome(false, $"Le fichier ne peut pas être relu : {e.Message}");
            }
            if (!string.Equals(actual, verified.Sha256, StringComparison.OrdinalIgnoreCase))
                return new LaunchOutcome(false, "Le fichier a changé depuis sa vérification : il n'est pas lancé. Recommencez le téléchargement.");
        }

        var psi = new ProcessStartInfo(path)
        {
            UseShellExecute = true,
            Verb = "open",
            WorkingDirectory = Path.GetDirectoryName(path) ?? "",
        };
        try
        {
            using var p = (start ?? Process.Start)(psi);
            return new LaunchOutcome(true, "L'installateur est lancé. Terminez son assistant, puis actualisez cette page.");
        }
        catch (Win32Exception e) when (e.NativeErrorCode == 1223)
        {
            return new LaunchOutcome(false, "Autorisation refusée : l'installateur n'a pas été lancé.");
        }
        catch (Exception e) when (e is Win32Exception or InvalidOperationException)
        {
            return new LaunchOutcome(false, $"Impossible de lancer l'installateur : {e.Message}");
        }
    }
}
