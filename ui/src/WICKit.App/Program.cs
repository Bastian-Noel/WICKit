using System.Diagnostics;
using System.Runtime.InteropServices;
using Microsoft.UI.Dispatching;
using WICKit.Core;

namespace WICKit.App;

/// <summary>Entry point written by hand (DISABLE_XAML_GENERATED_MAIN) so that opening an image from Explorer's
/// "Open with" never starts WinUI: no window flashing, fast start (docs/WINDOWS_INTEGRATION.md §6.7). Everything else is
/// the generated Main of the Windows App SDK template.</summary>
public static class Program
{
    [STAThread]
    public static int Main(string[] args)
    {
        // The only line to change when WICKit gets a viewer of its own.
        if (PhotoViewerLauncher.FileFromArguments(args) is { } file)
        {
            Loc.Initialize(AppSettings.Load().Language); // messages in the user's language
            return PhotoViewerLauncher.Open(file, new Win32Host());
        }

        WinRT.ComWrappersSupport.InitializeComWrappers();
        Microsoft.UI.Xaml.Application.Start(p =>
        {
            var context = new DispatcherQueueSynchronizationContext(DispatcherQueue.GetForCurrentThread());
            SynchronizationContext.SetSynchronizationContext(context);
            new App();
        });
        return 0;
    }

    private sealed class Win32Host : PhotoViewerLauncher.IHost
    {
        public string ProgramFiles => Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles);
        public string System32 => Environment.GetFolderPath(Environment.SpecialFolder.System);
        public string WindowsDirectory => Environment.GetFolderPath(Environment.SpecialFolder.Windows);
        public string CurrentDirectory => Environment.CurrentDirectory;
        public bool FileExists(string path) => File.Exists(path);

        public void Start(ProcessStartInfo info)
        {
            using var p = Process.Start(info);
        }

        public bool AskYesNo(string message) => MessageBoxW(0, message, "WICKit", MbYesNo | MbIconInformation) == IdYes;

        public void ShowError(string message) => MessageBoxW(0, message, "WICKit", MbOk | MbIconWarning);

        private const uint MbOk = 0, MbYesNo = 4, MbIconWarning = 0x30, MbIconInformation = 0x40;
        private const int IdYes = 6;

        [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
        private static extern int MessageBoxW(nint hWnd, string text, string caption, uint type);
    }
}
