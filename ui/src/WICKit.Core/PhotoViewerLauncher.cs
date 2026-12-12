using System.Diagnostics;

namespace WICKit.Core;

/// <summary>What WICKit.exe does when Explorer opens an image with it (docs/WINDOWS_INTEGRATION.md §6.7): hand the file to
/// the old Windows Photo Viewer, which opens everything WIC decodes, through
/// <c>rundll32.exe "…\Windows Photo Viewer\PhotoViewer.dll", ImageView_Fullscreen &lt;file&gt;</c>.
/// This is the one place to change when WICKit gets a viewer of its own. The decisions are here, without any UI, so
/// they are tested; the host (process start, message box) is a small interface.</summary>
public static class PhotoViewerLauncher
{
    public const int ExitOk = 0;
    public const int ExitFailed = 1;
    public const string EntryPoint = "ImageView_Fullscreen";

    /// <summary>The file Explorer passed: the first argument, unless it is an option (<c>--install</c>…) or empty.</summary>
    public static string? FileFromArguments(IReadOnlyList<string> args)
    {
        if (args.Count == 0) return null;
        var first = args[0].Trim();
        if (first.Length == 0 || first[0] is '-' or '/') return null;
        return first;
    }

    /// <summary>Location of PhotoViewer.dll under <paramref name="programFiles"/>.</summary>
    public static string DllPath(string programFiles) => Path.Combine(programFiles, "Windows Photo Viewer", "PhotoViewer.dll");

    /// <summary>Command of the viewer: no shell (<c>UseShellExecute = false</c>), full path of rundll32. rundll32 hands
    /// the rest of its command line to the entry point as is, so the file name follows unquoted, like the command
    /// Microsoft registers for Photo Viewer itself (a path with spaces stays whole).</summary>
    public static ProcessStartInfo BuildStartInfo(string rundll32, string viewerDll, string fullFilePath) => new(rundll32)
    {
        UseShellExecute = false,
        CreateNoWindow = false,
        Arguments = $"\"{viewerDll}\", {EntryPoint} {fullFilePath}",
    };

    /// <summary>Opens the folder of the file with the file selected (no shell: explorer.exe with /select).</summary>
    public static ProcessStartInfo BuildExplorerStartInfo(string explorer, string fullFilePath) => new(explorer)
    {
        UseShellExecute = false,
        Arguments = $"/select,\"{fullFilePath}\"",
    };

    public static string MissingViewerMessage(string fileName) =>
        $"La Visionneuse de photos Windows n'est pas disponible sur cet ordinateur : WICKit ne peut pas ouvrir « {fileName} ».\n\n"
        + "Voulez-vous ouvrir le dossier du fichier ?";

    public static string MissingFileMessage(string fileName) =>
        $"Le fichier « {fileName} » est introuvable.";

    public static string StartFailedMessage(string fileName, string reason) =>
        $"WICKit n'a pas pu ouvrir « {fileName} » : {reason}\n\nVoulez-vous ouvrir le dossier du fichier ?";

    /// <summary>The effects the launcher needs (real implementation in the app; a fake in the tests).</summary>
    public interface IHost
    {
        string ProgramFiles { get; }
        string System32 { get; }
        string WindowsDirectory { get; }
        string CurrentDirectory { get; }
        bool FileExists(string path);
        /// <summary>Starts a process; throws on failure.</summary>
        void Start(ProcessStartInfo info);
        /// <summary>Simple window with the message and Yes / No; true for Yes.</summary>
        bool AskYesNo(string message);
        void ShowError(string message);
    }

    /// <summary>Opens <paramref name="requested"/> in the old viewer. 0 when the viewer was started; 1 otherwise (after a
    /// message). Never shows a window when everything works.</summary>
    public static int Open(string requested, IHost host)
    {
        string full;
        try { full = Path.GetFullPath(requested, host.CurrentDirectory); }
        catch (Exception e) when (e is ArgumentException or NotSupportedException or PathTooLongException)
        {
            host.ShowError(MissingFileMessage(requested));
            return ExitFailed;
        }
        var name = Path.GetFileName(full);
        if (!host.FileExists(full))
        {
            host.ShowError(MissingFileMessage(name));
            return ExitFailed;
        }
        var dll = DllPath(host.ProgramFiles);
        if (!host.FileExists(dll))
        {
            OfferFolder(host, full, MissingViewerMessage(name));
            return ExitFailed;
        }
        try
        {
            host.Start(BuildStartInfo(Path.Combine(host.System32, "rundll32.exe"), dll, full));
            return ExitOk;
        }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or IOException)
        {
            OfferFolder(host, full, StartFailedMessage(name, e.Message));
            return ExitFailed;
        }
    }

    private static void OfferFolder(IHost host, string fullFilePath, string message)
    {
        if (!host.AskYesNo(message)) return;
        try { host.Start(BuildExplorerStartInfo(Path.Combine(host.WindowsDirectory, "explorer.exe"), fullFilePath)); }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException) { }
    }
}
