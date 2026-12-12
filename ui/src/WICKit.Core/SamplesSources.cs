namespace WICKit.Core;

/// <summary>Where the sample pack comes from: a download (HTTPS) or a zip found on disk. The SHA-256 is always known.</summary>
/// <param name="Fallback">Local zip used when the download cannot be reached (development), or null.</param>
public sealed record SamplesSource(string Location, string Sha256, bool IsRemote, SamplesSource? Fallback = null)
{
    /// <summary>Sentence for the UI.</summary>
    public string Describe() => IsRemote ? Loc.Get("Samples_FromGithub") : Loc.Format("Samples_FromFolder", Path.GetDirectoryName(Location));
}

/// <summary>Finds the sample pack without asking the user anything (docs/INSTALLER.md §10.5): the GitHub download
/// by default, with as fallback (development) a local <c>wickit-samples-1.zip</c> or <c>exemples-&lt;version&gt;.zip</c>
/// next to its <c>.sha256</c>, next to the exe or in a <c>builds\app</c> folder above the exe or the working folder.
/// Without a download address the local zip is the source.</summary>
public static class SamplesSources
{
    public const string FileNameFormat = "exemples-{0}.zip";
    private const int MaxLevelsUp = 8;

    public static string ZipName(string version) => string.Format(FileNameFormat, version);

    public static SamplesSource? Locate(string version, string appDirectory, string? workDirectory = null,
        string downloadUrl = SamplesStore.DownloadUrl, string downloadSha256 = SamplesStore.DownloadSha256)
    {
        var local = LocateLocal(version, appDirectory, workDirectory);
        if (downloadUrl.StartsWith("https://", StringComparison.OrdinalIgnoreCase) && SamplesStore.IsSha256(downloadSha256))
            return new SamplesSource(downloadUrl, downloadSha256, IsRemote: true, Fallback: local);
        return local;
    }

    private static SamplesSource? LocateLocal(string version, string appDirectory, string? workDirectory)
    {
        foreach (var dir in CandidateFolders(appDirectory, workDirectory))
            foreach (var name in new[] { SamplesStore.PackName, ZipName(version) })
            {
                try
                {
                    var zip = Path.Combine(dir, name);
                    if (File.Exists(zip) && ReadSha256(zip) is { } sha) return new SamplesSource(zip, sha, IsRemote: false);
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException) { }
            }
        return null;
    }

    private static IEnumerable<string> CandidateFolders(string appDirectory, string? workDirectory)
    {
        yield return appDirectory;
        foreach (var start in new[] { appDirectory, workDirectory })
        {
            if (string.IsNullOrWhiteSpace(start)) continue;
            var dir = new DirectoryInfo(start);
            for (int i = 0; i < MaxLevelsUp && dir is not null; i++, dir = dir.Parent)
                yield return Path.Combine(dir.FullName, "builds", "app");
        }
    }

    /// <summary>SHA-256 from <c>&lt;zip&gt;.sha256</c> or <c>&lt;zip without .zip&gt;.sha256</c> (first word of the
    /// first line, the "sha256sum" format); null when absent or not a SHA-256.</summary>
    public static string? ReadSha256(string zipPath)
    {
        foreach (var file in new[] { zipPath + ".sha256", Path.ChangeExtension(zipPath, ".sha256") })
        {
            if (!File.Exists(file)) continue;
            var first = File.ReadLines(file).Select(l => l.Trim()).FirstOrDefault(l => l.Length > 0);
            var word = first?.Split([' ', '\t', '*'], StringSplitOptions.RemoveEmptyEntries).FirstOrDefault();
            if (word is not null && SamplesStore.IsSha256(word)) return word.ToUpperInvariant();
        }
        return null;
    }
}
