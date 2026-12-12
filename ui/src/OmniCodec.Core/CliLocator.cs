namespace OmniCodec.Core;

/// <summary>Finds omnicodec.exe: the path chosen in Paramètres, then next to the app, then the package layout
/// (app in package\app, CLI in package\tools), then the runtime folder (C:\Program Files\OmniCodec).</summary>
public static class CliLocator
{
    public const string ExeName = "omnicodec.exe";

    public static IReadOnlyList<string> Candidates(string appDirectory, string? programFiles = null)
    {
        programFiles ??= Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles);
        var list = new List<string>
        {
            Path.Combine(appDirectory, ExeName),
            Path.Combine(appDirectory, "tools", ExeName),
        };
        var parent = Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(appDirectory));
        if (parent is not null) list.Add(Path.Combine(parent, "tools", ExeName));
        // The runtime keeps the CLI in tools\. Its root holds the installed app, OmniCodec.exe, which a
        // case-insensitive "omnicodec.exe" would find: starting it as the CLI opened one app window per status
        // call (seen 2026-12-12, dozens of windows).
        if (!string.IsNullOrEmpty(programFiles))
            list.Add(Path.Combine(programFiles, "OmniCodec", "tools", ExeName));
        return list;
    }

    /// <summary>Never returns the running app itself: the app is built as OmniCodec.exe and file names are
    /// case-insensitive, so "<app folder>\omnicodec.exe" can be the app. Starting it as the CLI would start
    /// another app, which would start another one, without end.</summary>
    public static string? Locate(string? configuredPath, string appDirectory, string? programFiles = null,
                                 string? selfPath = null)
    {
        selfPath ??= Environment.ProcessPath;
        bool usable(string path) => File.Exists(path) && !IsSelf(path, selfPath);
        if (!string.IsNullOrWhiteSpace(configuredPath))
            return usable(configuredPath) ? Path.GetFullPath(configuredPath) : null;
        return Candidates(appDirectory, programFiles).FirstOrDefault(usable);
    }

    private static bool IsSelf(string path, string? selfPath) =>
        !string.IsNullOrEmpty(selfPath)
        && string.Equals(Path.GetFullPath(path), Path.GetFullPath(selfPath), StringComparison.OrdinalIgnoreCase);

    /// <summary>Package folder given to <c>runtime install --from</c>: the folder holding tools\ and modules\
    /// when the CLI sits in tools\, else the CLI's own folder.</summary>
    public static string PackageDirectoryOf(string cliPath)
    {
        var dir = Path.GetDirectoryName(Path.GetFullPath(cliPath))!;
        if (string.Equals(Path.GetFileName(dir), "tools", StringComparison.OrdinalIgnoreCase))
            return Path.GetDirectoryName(dir) ?? dir;
        return dir;
    }

    /// <summary>True when the CLI runs from the installed runtime (then "Installer le runtime" makes no sense).</summary>
    public static bool IsInRuntimeFolder(string cliPath, string? runtimePath)
    {
        if (string.IsNullOrWhiteSpace(runtimePath)) return false;
        var root = Path.TrimEndingDirectorySeparator(Path.GetFullPath(runtimePath)) + Path.DirectorySeparatorChar;
        return Path.GetFullPath(cliPath).StartsWith(root, StringComparison.OrdinalIgnoreCase);
    }
}
