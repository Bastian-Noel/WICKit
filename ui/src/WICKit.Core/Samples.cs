using System.IO.Compression;
using System.Security.Cryptography;

namespace WICKit.Core;

/// <summary>The zip is not the expected one (its SHA-256 differs): corrupted download or tampered file.</summary>
public sealed class SamplesHashMismatchException(string message) : Exception(message);

/// <summary>What is installed in the sample folder.</summary>
public readonly record struct SamplesState(bool Installed, int FileCount);

/// <summary>The optional "sample files" pack of the Preview page: one image per format, installed in
/// %LOCALAPPDATA%\WICKit\Exemples (no elevation). The zip is untrusted: its SHA-256 is checked when known, every
/// entry name is validated, sizes are bounded, and the content is extracted next to the target then swapped in, so a
/// failed install leaves the previous samples untouched.</summary>
public sealed class SamplesStore
{
    /// <summary>Download location (GitHub release asset) and SHA-256 of the pack.</summary>
    public const string PackName = "wickit-samples-1.zip";
    public const string DownloadUrl = "https://github.com/Bastian-Noel/WICKit/releases/download/samples-1/" + PackName;
    public const string DownloadSha256 = "5ca2f906b55e04a60a58b66814adb5ee794901748bfb5234892f79aed19a7eb6";

    /// <summary>Share of the progress bar given to the download (the rest is the extraction).</summary>
    internal const double DownloadShare = 0.7;
    public const double DownloadFraction = DownloadShare;

    public const string ManifestName = "manifest.json";
    public const int MaxEntries = 200;
    public const long MaxFileBytes = 64L << 20;
    public const long MaxTotalBytes = 160L << 20;
    public const long MaxZipBytes = 120L << 20;

    /// <summary>Image extensions of formats.toml (video excluded); the zip may hold nothing else but its manifest.</summary>
    private static readonly HashSet<string> ImageExtensions = new(StringComparer.OrdinalIgnoreCase)
    {
        ".3fr", ".ai", ".arw", ".avif", ".bpg", ".cr2", ".cr3", ".crw", ".dcr", ".dng", ".dpx", ".eps", ".epsf", ".epsi",
        ".erf", ".exr", ".flif", ".hdr", ".heic", ".heif", ".hif", ".icb", ".iiq", ".j2c", ".j2k", ".jhc", ".jp2", ".jpc",
        ".jpf", ".jpx", ".jxl", ".kdc", ".kra", ".mef", ".mos", ".nef", ".nrw", ".ora", ".orf", ".pam", ".pbm", ".pcx",
        ".pef", ".pgm", ".pic", ".pnm", ".ppm", ".psb", ".psd", ".raf", ".rgbe", ".rw2", ".rwl", ".sr2", ".srf", ".srw",
        ".svg", ".svgz", ".tga", ".vda", ".vst", ".webp", ".xcf", ".xpm",
    };

    public string Folder { get; }

    public SamplesStore(string? folder = null) => Folder = folder ?? DefaultFolder;

    /// <summary>WICKIT_SAMPLES overrides the folder (tests and screenshots).</summary>
    public static string DefaultFolder =>
        Environment.GetEnvironmentVariable("WICKIT_SAMPLES") is { Length: > 0 } custom ? custom :
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "WICKit", "Exemples");

    public static bool DownloadAvailable => DownloadUrl.StartsWith("https://", StringComparison.OrdinalIgnoreCase) && IsSha256(DownloadSha256);

    public SamplesState GetState()
    {
        try
        {
            if (!Directory.Exists(Folder)) return new SamplesState(false, 0);
            int n = Directory.EnumerateFiles(Folder).Count(f => ImageExtensions.Contains(Path.GetExtension(f)));
            return new SamplesState(n > 0, n);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return new SamplesState(false, 0); }
    }

    public void Remove()
    {
        if (Directory.Exists(Folder)) Directory.Delete(Folder, true);
    }

    /// <summary>Installs a zip chosen by the user. <paramref name="expectedSha256"/> is checked when given.</summary>
    public void InstallFromFile(string zipPath, string? expectedSha256 = null, IProgress<double>? progress = null)
    {
        using var stream = new FileStream(zipPath, FileMode.Open, FileAccess.Read, FileShare.Read);
        Install(stream, expectedSha256, progress);
    }

    /// <summary>Installs from a source found by <see cref="SamplesSources"/>: a local zip, or the download. Progress is
    /// a fraction 0..1 (download first, then extraction).</summary>
    public async Task InstallFromSourceAsync(SamplesSource source, IProgress<double>? progress = null, HttpClient? client = null,
        CancellationToken ct = default)
    {
        if (!source.IsRemote)
        {
            await Task.Run(() => InstallFromFile(source.Location, source.Sha256, progress), ct);
            return;
        }
        try
        {
            await DownloadAndInstallAsync(source.Location, source.Sha256, client, ct, progress);
        }
        catch (Exception e) when (source.Fallback is not null && SamplesMessages.IsNetworkFailure(e))
        {
            // Development builds: a local zip stands in when the download is not reachable (offline, release not published).
            await Task.Run(() => InstallFromFile(source.Fallback.Location, source.Fallback.Sha256, progress), ct);
        }
    }

    /// <summary>Downloads the pack (HTTPS, constants above) and installs it. Throws InvalidOperationException when
    /// no download is configured.</summary>
    public async Task DownloadAndInstallAsync(HttpClient? client = null, CancellationToken ct = default)
    {
        if (!DownloadAvailable) throw new InvalidOperationException("no download is configured");
        await DownloadAndInstallAsync(DownloadUrl, DownloadSha256, client, ct);
    }

    internal async Task DownloadAndInstallAsync(string url, string sha256, HttpClient? client, CancellationToken ct,
        IProgress<double>? progress = null)
    {
        if (!url.StartsWith("https://", StringComparison.OrdinalIgnoreCase)) throw new InvalidDataException("HTTPS only");
        if (!IsSha256(sha256)) throw new InvalidDataException("a SHA-256 is required to download");
        var own = client is null;
        client ??= new HttpClient { Timeout = TimeSpan.FromMinutes(5) };
        var tmp = Path.Combine(Path.GetTempPath(), "wickit-samples-" + Guid.NewGuid().ToString("N") + ".zip");
        try
        {
            using (var response = await client.GetAsync(url, HttpCompletionOption.ResponseHeadersRead, ct))
            {
                response.EnsureSuccessStatusCode();
                var expected = response.Content.Headers.ContentLength;
                if (expected > MaxZipBytes) throw new InvalidDataException("download too large");
                await using var input = await response.Content.ReadAsStreamAsync(ct);
                await using var output = new FileStream(tmp, FileMode.CreateNew, FileAccess.Write, FileShare.None);
                var buffer = new byte[81920];
                long total = 0;
                int read;
                while ((read = await input.ReadAsync(buffer, ct)) > 0)
                {
                    total += read;
                    if (total > MaxZipBytes) throw new InvalidDataException("download too large");
                    await output.WriteAsync(buffer.AsMemory(0, read), ct);
                    if (expected > 0) progress?.Report(DownloadShare * total / expected.Value);
                }
            }
            var extraction = progress is null ? null : new Progress<double>(f => progress.Report(DownloadShare + (1 - DownloadShare) * f));
            await Task.Run(() => InstallFromFile(tmp, sha256, extraction), ct);
        }
        finally
        {
            if (own) client.Dispose();
            try { File.Delete(tmp); } catch (IOException) { }
        }
    }

    /// <summary>Checks the zip, extracts it beside <see cref="Folder"/>, then replaces the old folder.
    /// InvalidDataException on any problem; nothing is changed then.</summary>
    public void Install(Stream zip, string? expectedSha256 = null, IProgress<double>? progress = null)
    {
        if (!zip.CanSeek) throw new ArgumentException("seekable stream required", nameof(zip));
        if (zip.Length > MaxZipBytes) throw new InvalidDataException("zip too large");
        if (expectedSha256 is not null)
        {
            if (!IsSha256(expectedSha256)) throw new InvalidDataException("bad SHA-256 value");
            zip.Position = 0;
            if (!string.Equals(Convert.ToHexString(SHA256.HashData(zip)), expectedSha256, StringComparison.OrdinalIgnoreCase))
                throw new SamplesHashMismatchException("SHA-256 of the zip differs from the expected one");
        }
        zip.Position = 0;

        var full = Path.GetFullPath(Folder);
        var parent = Path.GetDirectoryName(full.TrimEnd(Path.DirectorySeparatorChar))
                     ?? throw new InvalidDataException("bad sample folder");
        Directory.CreateDirectory(parent);
        var suffix = Convert.ToHexString(RandomNumberGenerator.GetBytes(4));
        var staging = full.TrimEnd(Path.DirectorySeparatorChar) + ".new-" + suffix;
        var backup = full.TrimEnd(Path.DirectorySeparatorChar) + ".old-" + suffix;
        Directory.CreateDirectory(staging);
        try
        {
            Extract(zip, staging, progress);
            if (Directory.Exists(full)) Directory.Move(full, backup);
            try { Directory.Move(staging, full); }
            catch
            {
                if (Directory.Exists(backup) && !Directory.Exists(full)) Directory.Move(backup, full);
                throw;
            }
            if (Directory.Exists(backup)) TryDelete(backup);
        }
        catch
        {
            TryDelete(staging);
            throw;
        }
    }

    private static void Extract(Stream zip, string dir, IProgress<double>? progress = null)
    {
        using var archive = new ZipArchive(zip, ZipArchiveMode.Read, leaveOpen: true);
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        long total = 0;
        int images = 0;
        long declared = Math.Max(1, archive.Entries.Sum(e => Math.Max(0, e.Length)));
        long done = 0;
        foreach (var entry in archive.Entries)
        {
            var name = entry.FullName;
            if (name.EndsWith('/')) throw new InvalidDataException("folders are not allowed in the sample pack");
            CheckName(name);
            if (!seen.Add(name)) throw new InvalidDataException($"{name} appears twice");
            if (seen.Count > MaxEntries) throw new InvalidDataException("too many files");
            if (entry.Length < 0 || entry.Length > MaxFileBytes) throw new InvalidDataException($"{name} is too large");
            total += entry.Length;
            if (total > MaxTotalBytes) throw new InvalidDataException("pack too large");
            if (!name.Equals(ManifestName, StringComparison.OrdinalIgnoreCase)) images++;

            var target = Path.GetFullPath(Path.Combine(dir, name));
            if (!target.StartsWith(Path.GetFullPath(dir) + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException($"{name} leaves the folder");
            using var input = entry.Open();
            using var output = new FileStream(target, FileMode.CreateNew, FileAccess.Write, FileShare.None);
            var buffer = new byte[81920];
            long written = 0;
            int read;
            while ((read = input.Read(buffer, 0, buffer.Length)) > 0)
            {
                written += read;   // the declared size may lie: count what is really written
                if (written > MaxFileBytes) throw new InvalidDataException($"{name} is too large");
                output.Write(buffer, 0, read);
                done += read;
                progress?.Report(Math.Min(1.0, (double)done / declared));
            }
        }
        if (images == 0) throw new InvalidDataException("the pack holds no image");
    }

    /// <summary>Plain file name (no folder, no "..", no stream, no reserved characters), known image extension
    /// or the manifest.</summary>
    internal static void CheckName(string name)
    {
        bool ok = !string.IsNullOrEmpty(name) && name.Length <= 120
                  && name.IndexOfAny(['/', '\\', ':']) < 0 && name.IndexOfAny(Path.GetInvalidFileNameChars()) < 0
                  && name.Trim() == name && !name.EndsWith('.') && !name.Contains("..")
                  && (name.Equals(ManifestName, StringComparison.OrdinalIgnoreCase) || ImageExtensions.Contains(Path.GetExtension(name)));
        if (!ok) throw new InvalidDataException($"invalid file name in the sample pack: {name}");
    }

    internal static bool IsSha256(string s) => s.Length == 64 && s.All(Uri.IsHexDigit);

    private static void TryDelete(string dir)
    {
        try { if (Directory.Exists(dir)) Directory.Delete(dir, true); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }
}
