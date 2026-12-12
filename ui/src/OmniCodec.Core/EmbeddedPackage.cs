using System.IO.Compression;
using System.Reflection;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace OmniCodec.Core;

/// <summary>Contents of the package embedded in OmniCodec.exe (docs/INSTALLER.md §10.1): the version and the
/// SHA-256 of every file, keyed by its path in the package ("tools/omnicodec.exe", "modules/img_raw.dll"…).</summary>
public sealed record PackageManifest(
    [property: JsonPropertyName("version")] string Version,
    [property: JsonPropertyName("files")] IReadOnlyDictionary<string, string> Files);

/// <summary>The runtime package (CLI + module DLLs) carried inside the single OmniCodec.exe, as two manifest
/// resources written by ui/tools/publish-app.ps1. It is only used to install or update the runtime (§10.4):
/// extracted to a new folder, checked against the manifest, and checked again right before the elevated CLI
/// starts from it.</summary>
public static class EmbeddedPackage
{
    public const string ZipResource = "OmniCodec.package.zip";
    public const string FolderPrefix = "OmniCodec-package-";
    /// <summary>Kept open (no sharing) while the app runs: a folder whose lock can be opened is left over.</summary>
    public const string LockFile = ".omnicodec-in-use";
    public const string ManifestResource = "OmniCodec.package.json";

    /// <summary>Upper bound of the uncompressed package (a zip bomb must not fill the disk).</summary>
    public const long MaxTotalBytes = 2L << 30;

    private static readonly string[] AllowedRoots = ["tools/", "modules/", "icons/"];

    /// <summary>The manifest embedded in <paramref name="assembly"/>, or null when the app was built without a
    /// package (development builds).</summary>
    public static PackageManifest? ReadManifest(Assembly assembly)
    {
        using var stream = assembly.GetManifestResourceStream(ManifestResource);
        return stream is null ? null : ParseManifest(stream);
    }

    public static PackageManifest ParseManifest(Stream stream)
    {
        var manifest = JsonSerializer.Deserialize<PackageManifest>(stream)
                       ?? throw new InvalidDataException("empty package manifest");
        if (string.IsNullOrWhiteSpace(manifest.Version) || manifest.Files is null || manifest.Files.Count == 0)
            throw new InvalidDataException("package manifest without version or files");
        foreach (var (name, hash) in manifest.Files)
        {
            CheckEntryName(name);
            if (hash is null || hash.Length != 64 || !hash.All(Uri.IsHexDigit))
                throw new InvalidDataException($"bad SHA-256 for {name}");
        }
        if (!manifest.Files.ContainsKey("tools/" + CliLocator.ExeName))
            throw new InvalidDataException("the package has no tools/" + CliLocator.ExeName);
        return manifest;
    }

    /// <summary>Extracts the package embedded in <paramref name="assembly"/> under <paramref name="tempRoot"/>
    /// (default: %TEMP%), or returns null when there is none.</summary>
    public static ExtractedPackage? Extract(Assembly assembly, string? tempRoot = null)
    {
        var manifest = ReadManifest(assembly);
        if (manifest is null) return null;
        using var zip = assembly.GetManifestResourceStream(ZipResource)
                        ?? throw new InvalidDataException("package manifest without its zip");
        return Extract(zip, manifest, tempRoot ?? Path.GetTempPath());
    }

    /// <summary>Extracts every file of <paramref name="manifest"/> from <paramref name="zip"/> into a new folder
    /// with a random name. The zip must hold exactly the manifest's files, under tools/ and modules/, each with
    /// its SHA-256. On any mismatch nothing is left on disk and InvalidDataException is thrown.</summary>
    public static ExtractedPackage Extract(Stream zip, PackageManifest manifest, string tempRoot)
    {
        var dir = Path.Combine(Path.GetFullPath(tempRoot), FolderPrefix + Convert.ToHexString(RandomNumberGenerator.GetBytes(8)));
        Directory.CreateDirectory(dir);
        FileStream? inUse = null;
        try
        {
            inUse = new FileStream(Path.Combine(dir, LockFile), FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None,
                                   1, FileOptions.DeleteOnClose);
            using var archive = new ZipArchive(zip, ZipArchiveMode.Read, leaveOpen: true);
            var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            long total = 0;
            foreach (var entry in archive.Entries)
            {
                var name = entry.FullName.Replace('\\', '/');
                if (name.EndsWith('/')) continue; // folder entry
                CheckEntryName(name);
                if (!manifest.Files.TryGetValue(name, out var expected))
                    throw new InvalidDataException($"{name} is in the package but not in its manifest");
                if (!seen.Add(name)) throw new InvalidDataException($"{name} appears twice in the package");
                total += entry.Length;
                if (entry.Length < 0 || total > MaxTotalBytes) throw new InvalidDataException("package too large");

                var target = Path.GetFullPath(Path.Combine(dir, name.Replace('/', Path.DirectorySeparatorChar)));
                if (!target.StartsWith(dir + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException($"{name} leaves the package folder");
                Directory.CreateDirectory(Path.GetDirectoryName(target)!);
                using (var input = entry.Open())
                using (var output = new FileStream(target, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                {
                    CopyAtMost(input, output, entry.Length);
                }
                if (!string.Equals(HashFile(target), expected, StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException($"{name}: SHA-256 differs from the manifest");
            }
            var missing = manifest.Files.Keys.Where(k => !seen.Contains(k)).ToList();
            if (missing.Count > 0) throw new InvalidDataException("missing from the package: " + string.Join(", ", missing));
            return new ExtractedPackage(dir, manifest, inUse);
        }
        catch
        {
            inUse?.Dispose();
            TryDelete(dir);
            throw;
        }
    }

    /// <summary>Relative path with forward slashes, under tools/, modules/ or icons/, no "." or ".." segment, no drive,
    /// no stream name.</summary>
    internal static void CheckEntryName(string name)
    {
        bool ok = !string.IsNullOrEmpty(name) && name.Length < 260
                  && AllowedRoots.Any(r => name.StartsWith(r, StringComparison.OrdinalIgnoreCase))
                  && !name.Contains('\\') && !name.Contains(':') && !name.StartsWith('/')
                  && name.Split('/').All(s => s.Length > 0 && s != "." && s != ".." && s.Trim() == s && !s.EndsWith('.'))
                  && name.IndexOfAny(Path.GetInvalidPathChars()) < 0;
        if (!ok) throw new InvalidDataException($"invalid file name in the package: {name}");
    }

    internal static string HashFile(string path)
    {
        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
        return Convert.ToHexString(SHA256.HashData(stream));
    }

    /// <summary>Copies at most <paramref name="declared"/> bytes: a size header that lies cannot write more.</summary>
    private static void CopyAtMost(Stream input, Stream output, long declared)
    {
        var buffer = new byte[81920];
        long written = 0;
        int read;
        while ((read = input.Read(buffer, 0, buffer.Length)) > 0)
        {
            written += read;
            if (written > declared) throw new InvalidDataException("zip entry larger than declared");
            output.Write(buffer, 0, read);
        }
    }

    internal static bool TryDelete(string dir)
    {
        try
        {
            Directory.Delete(dir, recursive: true);
            return true;
        }
        catch (DirectoryNotFoundException) { return true; }
        catch (IOException) { return false; }
        catch (UnauthorizedAccessException) { return false; }
    }

    /// <summary>Deletes the package folders that earlier runs left in <paramref name="tempRoot"/> (a CLI still
    /// running at exit, a crash). A folder whose lock file is held belongs to a running app and is kept.
    /// Returns the number of folders deleted.</summary>
    public static int DeleteLeftovers(string? tempRoot = null)
    {
        int deleted = 0;
        try
        {
            foreach (var dir in Directory.EnumerateDirectories(tempRoot ?? Path.GetTempPath(), FolderPrefix + "*"))
            {
                var lockPath = Path.Combine(dir, LockFile);
                try
                {
                    if (File.Exists(lockPath))
                    {
                        // Opening without sharing fails while the owning app holds it.
                        using (new FileStream(lockPath, FileMode.Open, FileAccess.ReadWrite, FileShare.None)) { }
                    }
                }
                catch (IOException) { continue; }
                catch (UnauthorizedAccessException) { continue; }
                if (TryDelete(dir)) deleted++;
            }
        }
        catch (IOException) { }
        catch (UnauthorizedAccessException) { }
        return deleted;
    }
}

/// <summary>A package extracted by <see cref="EmbeddedPackage.Extract(Stream, PackageManifest, string)"/>; the
/// folder is deleted on Dispose.</summary>
public sealed class ExtractedPackage : IDisposable
{
    private FileStream? _inUse;

    internal ExtractedPackage(string directory, PackageManifest manifest, FileStream? inUse)
    {
        Directory = directory;
        Manifest = manifest;
        _inUse = inUse;
    }

    /// <summary>Folder holding tools\ and modules\: the argument of <c>runtime install --from</c>.</summary>
    public string Directory { get; }
    public PackageManifest Manifest { get; }
    public string CliPath => Path.Combine(Directory, "tools", CliLocator.ExeName);

    /// <summary>True when every file still has its manifest SHA-256 and no file was added. Called right before
    /// an elevated command starts the CLI from this folder (%TEMP% is writable without elevation).</summary>
    public bool Verify()
    {
        try
        {
            var files = System.IO.Directory.GetFiles(Directory, "*", SearchOption.AllDirectories)
                .Where(f => !string.Equals(Path.GetFileName(f), EmbeddedPackage.LockFile, StringComparison.OrdinalIgnoreCase)
                            || !string.Equals(Path.GetDirectoryName(f), Directory, StringComparison.OrdinalIgnoreCase))
                .ToList();
            if (files.Count != Manifest.Files.Count) return false;
            foreach (var (name, hash) in Manifest.Files)
            {
                var path = Path.Combine(Directory, name.Replace('/', Path.DirectorySeparatorChar));
                if (!File.Exists(path) || !string.Equals(EmbeddedPackage.HashFile(path), hash, StringComparison.OrdinalIgnoreCase))
                    return false;
            }
            return true;
        }
        catch (IOException) { return false; }
        catch (UnauthorizedAccessException) { return false; }
    }

    /// <summary>Releases the lock and deletes the folder, retrying for about two seconds while a CLI started
    /// from it finishes; what is still locked is deleted by <see cref="EmbeddedPackage.DeleteLeftovers"/> at
    /// the next start.</summary>
    public void Dispose()
    {
        _inUse?.Dispose();
        _inUse = null;
        for (int attempt = 0; attempt < 8 && !EmbeddedPackage.TryDelete(Directory); attempt++)
            Thread.Sleep(250);
    }
}

/// <summary>What the embedded package is, compared with the installed runtime (docs/INSTALLER.md §10.4).</summary>
public enum PackageVsRuntime
{
    /// <summary>No embedded package, no runtime, or a version that cannot be read.</summary>
    Unknown,
    NotInstalled,
    Same,
    /// <summary>The exe carries a newer runtime: offer « Mettre à jour ».</summary>
    Newer,
    /// <summary>A newer version is installed: warn, never downgrade without confirmation.</summary>
    Older,
}

public static class VersionText
{
    /// <summary>SemVer comparison: "1.2.3" (1 to 4 numbers), then "-pre.release" (a pre-release is lower than the
    /// release), with "+build" ignored. Null when either cannot be read.</summary>
    public static int? Compare(string? a, string? b)
    {
        static (Version Core, string[] Pre)? Parse(string? s)
        {
            if (string.IsNullOrWhiteSpace(s)) return null;
            var noBuild = s.Trim().Split('+')[0];
            int dash = noBuild.IndexOf('-');
            var core = dash < 0 ? noBuild : noBuild[..dash];
            var pre = dash < 0 ? [] : noBuild[(dash + 1)..].Split('.');
            if (!core.Contains('.')) core += ".0";
            if (!Version.TryParse(core, out var v)) return null;
            return (new Version(v.Major, v.Minor, Math.Max(v.Build, 0), Math.Max(v.Revision, 0)), pre);
        }
        if (Parse(a) is not { } va || Parse(b) is not { } vb) return null;
        int c = va.Core.CompareTo(vb.Core);
        if (c != 0) return c;
        if (va.Pre.Length == 0 || vb.Pre.Length == 0) return vb.Pre.Length.CompareTo(va.Pre.Length);
        for (int i = 0; i < Math.Min(va.Pre.Length, vb.Pre.Length); i++)
        {
            bool na = long.TryParse(va.Pre[i], out var x), nb = long.TryParse(vb.Pre[i], out var y);
            c = na && nb ? x.CompareTo(y) : na ? -1 : nb ? 1 : string.CompareOrdinal(va.Pre[i], vb.Pre[i]);
            if (c != 0) return Math.Sign(c);
        }
        return va.Pre.Length.CompareTo(vb.Pre.Length);
    }

    public static PackageVsRuntime Classify(string? packageVersion, bool runtimeInstalled, string? runtimeVersion)
    {
        if (packageVersion is null) return PackageVsRuntime.Unknown;
        if (!runtimeInstalled) return PackageVsRuntime.NotInstalled;
        return Compare(packageVersion, runtimeVersion) switch
        {
            null => PackageVsRuntime.Unknown,
            0 => PackageVsRuntime.Same,
            > 0 => PackageVsRuntime.Newer,
            _ => PackageVsRuntime.Older,
        };
    }
}
