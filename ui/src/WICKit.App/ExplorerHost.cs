using System.Runtime.InteropServices;

namespace WICKit.App;

/// <summary>The shell's own folder view (IExplorerBrowser) in a dedicated top-level window, so the thumbnails shown are
/// exactly the ones Explorer shows (WIC decoders and thumbnail cache included). A view cannot be embedded in the
/// WinUI 3 window: its XAML content is composed over every child window, and parenting the view to the XAML island makes
/// WinUI fail fast. The window is plain Win32 (no XAML), owned by the main window, and resizes its view itself.
/// Classic COM interop (the app is not trimmed). GUIDs and vtable order checked against the Windows SDK headers
/// ShObjIdl.h / ShObjIdl_core.h (10.0.26100.0), see docs/notes/ui.md.</summary>
internal sealed class ExplorerHost : IDisposable
{
    // ShObjIdl.h: class DECLSPEC_UUID("71f96385-ddd6-48d3-a0c1-ae06e8b055fb") ExplorerBrowser (CLSID_ExplorerBrowser)
    private static readonly Guid ClsidExplorerBrowser = new("71f96385-ddd6-48d3-a0c1-ae06e8b055fb");

    private const uint FvmThumbnail = 5;        // FOLDERVIEWMODE FVM_THUMBNAIL
    // FOLDERFLAGS: no column header strip and no grouping in the thumbnail view (it showed Explorer's sort header
    // "Nom, Date, Type…"), selection kept when the view loses focus, and the user's own saved Explorer view state
    // for this folder ignored (it gave an odd sort order).
    private const uint FwfNoGrouping = 0x100000, FwfNoHeaderInAllViews = 0x1000000, FwfShowSelAlways = 0x2000,
        FwfNoBrowserViewState = 0x10000000;
    private const uint FwfPreview = FwfNoGrouping | FwfNoHeaderInAllViews | FwfShowSelAlways | FwfNoBrowserViewState;
    private const uint EboAlwaysNavigate = 0x4, EboNoTravelLog = 0x8, EboNoBorder = 0x40;

    private const string ClassName = "WICKit.PreviewWindow";
    private const uint WsOverlappedWindow = 0x00CF0000, WsVisible = 0x10000000, WsClipChildren = 0x02000000;
    private const uint WmDestroy = 0x2, WmSize = 0x5, WmClose = 0x10, WmSettingChange = 0x1A;
    private const int SwRestore = 9, CwUseDefault = unchecked((int)0x80000000);

    private static WndProc? s_proc;      // kept alive for the window class
    private static bool s_registered;

    private readonly IntPtr _owner;
    private IntPtr _hwnd;
    private IExplorerBrowser? _browser;
    private bool _dark;

    public ExplorerHost(IntPtr ownerWindow) => _owner = ownerWindow;

    public bool IsOpen => _hwnd != IntPtr.Zero;

    /// <summary>Raised when the user closes the window.</summary>
    public event EventHandler? Closed;

    /// <summary>Opens the window on <paramref name="folder"/> (or brings it to the front and navigates again). Returns an
    /// error text, or null.</summary>
    public string? Open(string folder, bool dark)
    {
        _dark = dark;
        if (_hwnd == IntPtr.Zero)
        {
            var error = CreateWindowAndView();
            if (error is not null) return error;
        }
        else
        {
            ShowWindow(_hwnd, SwRestore);
            SetForegroundWindow(_hwnd);
        }
        ApplyTheme();
        return Browse(folder);
    }

    /// <summary>Navigates to a file-system folder (reloads it when it is already shown). Returns an error text, or null.</summary>
    public string? Browse(string folder)
    {
        if (_browser is null) return "La vue de l'Explorateur n'est pas créée.";
        if (!Directory.Exists(folder)) return $"Le dossier « {folder} » n'existe pas.";
        var hr = SHParseDisplayName(folder, IntPtr.Zero, out var pidl, 0, out _);
        if (hr != 0 || pidl == IntPtr.Zero) return $"Windows ne reconnaît pas le dossier « {folder} » (0x{hr:X8}).";
        try
        {
            hr = _browser.BrowseToIDList(pidl, 0);   // SBSP_ABSOLUTE
            ApplyTheme();
            return hr == 0 ? null : $"L'Explorateur n'a pas pu ouvrir « {folder} » (0x{hr:X8}).";
        }
        finally
        {
            Marshal.FreeCoTaskMem(pidl);
        }
    }

    public void SetDark(bool dark)
    {
        _dark = dark;
        ApplyTheme();
    }

    private string? CreateWindowAndView()
    {
        IExplorerBrowser? browser = null;
        try
        {
            Register();
            int w = 1100, h = 720, x = CwUseDefault, y = CwUseDefault;
            if (GetWindowRect(_owner, out var o))   // centred over the main window
            {
                w = Math.Min(w, Math.Max(600, o.Right - o.Left - 40));
                h = Math.Min(h, Math.Max(400, o.Bottom - o.Top - 40));
                x = o.Left + (o.Right - o.Left - w) / 2;
                y = o.Top + (o.Bottom - o.Top - h) / 2;
            }
            _hwnd = CreateWindowEx(0, ClassName, "Aperçu des exemples - WICKit", WsOverlappedWindow | WsClipChildren,
                x, y, w, h, _owner, IntPtr.Zero, GetModuleHandle(null), IntPtr.Zero);
            if (_hwnd == IntPtr.Zero) throw new COMException("La fenêtre d'aperçu n'a pas pu être créée.", Marshal.GetHRForLastWin32Error());
            var type = Type.GetTypeFromCLSID(ClsidExplorerBrowser)
                       ?? throw new COMException("CLSID_ExplorerBrowser n'est pas enregistré.");
            browser = (IExplorerBrowser)Activator.CreateInstance(type)!;
            GetClientRect(_hwnd, out var client);
            var bounds = new NativeRect(0, 0, Math.Max(1, client.Right), Math.Max(1, client.Bottom));
            var settings = new FolderSettings { ViewMode = FvmThumbnail, Flags = FwfPreview };
            Check(browser.Initialize(_hwnd, ref bounds, ref settings), "Initialize");
            // No travel log; navigating again to the same folder reloads it (used by "Actualiser").
            Check(browser.SetOptions(EboAlwaysNavigate | EboNoTravelLog | EboNoBorder), "SetOptions");
            browser.SetEmptyText("Aucun fichier dans ce dossier.");
            _browser = browser;
            Hosts[_hwnd] = this;
            ShowWindow(_hwnd, SwRestore);
            SetForegroundWindow(_hwnd);
            return null;
        }
        catch (Exception e) when (e is COMException or InvalidCastException or InvalidOperationException or TypeLoadException)
        {
            ReleaseQuietly(browser, destroy: browser is not null);
            _browser = null;
            if (_hwnd != IntPtr.Zero) { var h = _hwnd; _hwnd = IntPtr.Zero; DestroyWindow(h); }
            return e.Message;
        }
    }

    private static void Register()
    {
        if (s_registered) return;
        s_proc = WindowProcedure;
        var wc = new WndClassEx
        {
            Size = (uint)Marshal.SizeOf<WndClassEx>(),
            WndProc = Marshal.GetFunctionPointerForDelegate(s_proc),
            Instance = GetModuleHandle(null),
            Cursor = LoadCursor(IntPtr.Zero, (IntPtr)32512),   // IDC_ARROW
            ClassName = ClassName,
        };
        if (RegisterClassEx(ref wc) == 0) throw new COMException("La classe de fenêtre d'aperçu n'a pas pu être enregistrée.", Marshal.GetHRForLastWin32Error());
        s_registered = true;
    }

    private static readonly Dictionary<IntPtr, ExplorerHost> Hosts = [];

    private static IntPtr WindowProcedure(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam)
    {
        Hosts.TryGetValue(hwnd, out var host);
        switch (msg)
        {
            case WmSize when host?._browser is not null:
                GetClientRect(hwnd, out var r);
                host._browser.SetRect(IntPtr.Zero, new NativeRect(0, 0, Math.Max(1, r.Right), Math.Max(1, r.Bottom)));
                return IntPtr.Zero;
            case WmClose:
                host?.Teardown();
                return IntPtr.Zero;
            case WmSettingChange:
                break;
        }
        return DefWindowProc(hwnd, msg, wParam, lParam);
    }

    /// <summary>Destroys the view and the window and tells the page.</summary>
    private void Teardown()
    {
        var h = _hwnd;
        _hwnd = IntPtr.Zero;
        var b = _browser;
        _browser = null;
        ReleaseQuietly(b, destroy: true);
        if (h != IntPtr.Zero)
        {
            Hosts.Remove(h);
            DestroyWindow(h);
        }
        Closed?.Invoke(this, EventArgs.Empty);
    }

    /// <summary>Closes the window (nothing to do when it is not open).</summary>
    public void Close()
    {
        if (_hwnd != IntPtr.Zero) Teardown();
    }

    public void Dispose() => Close();

    /// <summary>Dark title bar and dark file list when the app is dark (the shell list is light by default). Best effort: it
    /// uses the undocumented uxtheme ordinals 133 and 135 that Explorer-style dark mode relies on; if they are missing the
    /// list simply stays light.</summary>
    private void ApplyTheme()
    {
        if (_hwnd == IntPtr.Zero) return;
        int dark = _dark ? 1 : 0;
        DwmSetWindowAttribute(_hwnd, 20, ref dark, sizeof(int));   // DWMWA_USE_IMMERSIVE_DARK_MODE
        try
        {
            var ux = LoadLibrary("uxtheme.dll");
            if (GetProcAddress(ux, (IntPtr)135) is var setMode && setMode != IntPtr.Zero)
                Marshal.GetDelegateForFunctionPointer<SetPreferredAppModeFn>(setMode)(_dark ? 2 : 3);   // ForceDark / ForceLight
            var allow = GetProcAddress(ux, (IntPtr)133);
            var allowFn = allow != IntPtr.Zero ? Marshal.GetDelegateForFunctionPointer<AllowDarkModeForWindowFn>(allow) : null;
            allowFn?.Invoke(_hwnd, _dark);
            EnumChildWindows(_hwnd, (h, _) =>
            {
                allowFn?.Invoke(h, _dark);
                var name = new System.Text.StringBuilder(64);
                GetClassName(h, name, name.Capacity);
                var cls = name.ToString();
                if (cls == "DirectUIHWND") SetWindowTheme(h, _dark ? "DarkMode_ItemsView" : "ItemsView", null);
                else if (cls is "ScrollBar" or "SHELLDLL_DefView" or "ExplorerBrowserControl") SetWindowTheme(h, _dark ? "DarkMode_Explorer" : "Explorer", null);
                return true;
            }, IntPtr.Zero);
        }
        catch (Exception e) when (e is ArgumentException or MarshalDirectiveException or DllNotFoundException or EntryPointNotFoundException) { }
        InvalidateRect(_hwnd, IntPtr.Zero, true);
    }

    private static void ReleaseQuietly(IExplorerBrowser? b, bool destroy)
    {
        if (b is null) return;
        try { if (destroy) b.Destroy(); }
        catch (COMException) { }
        finally { Marshal.ReleaseComObject(b); }
    }

    private static void Check(int hr, string what)
    {
        if (hr < 0) throw new COMException($"IExplorerBrowser::{what} a échoué (0x{hr:X8}).", hr);
    }

    private delegate IntPtr WndProc(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam);
    private delegate bool EnumProc(IntPtr hwnd, IntPtr param);
    [UnmanagedFunctionPointer(CallingConvention.Winapi)] private delegate int SetPreferredAppModeFn(int mode);
    [UnmanagedFunctionPointer(CallingConvention.Winapi)] private delegate bool AllowDarkModeForWindowFn(IntPtr hwnd, bool allow);

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct WndClassEx
    {
        public uint Size, Style;
        public IntPtr WndProc;
        public int ClsExtra, WndExtra;
        public IntPtr Instance, Icon, Cursor, Background;
        public string? MenuName;
        public string ClassName;
        public IntPtr IconSm;
    }

    [StructLayout(LayoutKind.Sequential)] private struct WinRect { public int Left, Top, Right, Bottom; }

    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)] private static extern ushort RegisterClassEx(ref WndClassEx wc);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr CreateWindowEx(uint exStyle, string cls, string title, uint style, int x, int y, int w, int h,
        IntPtr parent, IntPtr menu, IntPtr instance, IntPtr param);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern IntPtr DefWindowProc(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll", SetLastError = true)] private static extern bool DestroyWindow(IntPtr hwnd);
    [DllImport("user32.dll")] private static extern bool ShowWindow(IntPtr hwnd, int cmd);
    [DllImport("user32.dll")] private static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr hwnd, out WinRect r);
    [DllImport("user32.dll")] private static extern bool GetClientRect(IntPtr hwnd, out WinRect r);
    [DllImport("user32.dll")] private static extern IntPtr LoadCursor(IntPtr instance, IntPtr name);
    [DllImport("user32.dll")] private static extern bool EnumChildWindows(IntPtr parent, EnumProc proc, IntPtr param);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetClassName(IntPtr hwnd, System.Text.StringBuilder name, int max);
    [DllImport("user32.dll")] private static extern bool InvalidateRect(IntPtr hwnd, IntPtr rect, bool erase);
    [DllImport("uxtheme.dll", CharSet = CharSet.Unicode)] private static extern int SetWindowTheme(IntPtr hwnd, string? subApp, string? subIdList);
    [DllImport("dwmapi.dll")] private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attribute, ref int value, int size);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] private static extern IntPtr GetModuleHandle(string? name);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] private static extern IntPtr LoadLibrary(string name);
    [DllImport("kernel32.dll")] private static extern IntPtr GetProcAddress(IntPtr module, IntPtr ordinal);
    [DllImport("shell32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern int SHParseDisplayName(string name, IntPtr bindingContext, out IntPtr pidl, uint sfgaoIn, out uint sfgaoOut);

    [StructLayout(LayoutKind.Sequential)]
    public struct NativeRect(int left, int top, int right, int bottom)
    {
        public int Left = left, Top = top, Right = right, Bottom = bottom;
        public readonly int Width => Right - Left;
        public readonly int Height => Bottom - Top;
    }

    // FOLDERSETTINGS { UINT ViewMode; UINT fFlags; }
    [StructLayout(LayoutKind.Sequential)]
    private struct FolderSettings
    {
        public uint ViewMode;
        public uint Flags;
    }

    // IExplorerBrowser, IID {DFD3B6B5-C10C-4BE9-85F6-A66969F402F6}; method order = ShObjIdl_core.h.
    [ComImport, Guid("dfd3b6b5-c10c-4be9-85f6-a66969f402f6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IExplorerBrowser
    {
        [PreserveSig] int Initialize(IntPtr hwndParent, ref NativeRect prc, ref FolderSettings pfs);
        [PreserveSig] int Destroy();
        [PreserveSig] int SetRect(IntPtr phdwp, NativeRect rcBrowser);
        [PreserveSig] int SetPropertyBag([MarshalAs(UnmanagedType.LPWStr)] string pszPropertyBag);
        [PreserveSig] int SetEmptyText([MarshalAs(UnmanagedType.LPWStr)] string pszEmptyText);
        [PreserveSig] int SetFolderSettings(ref FolderSettings pfs);
        [PreserveSig] int Advise(IntPtr psbe, out uint pdwCookie);
        [PreserveSig] int Unadvise(uint dwCookie);
        [PreserveSig] int SetOptions(uint dwFlag);
        [PreserveSig] int GetOptions(out uint pdwFlag);
        [PreserveSig] int BrowseToIDList(IntPtr pidl, uint uFlags);
        [PreserveSig] int BrowseToObject([MarshalAs(UnmanagedType.IUnknown)] object punk, uint uFlags);
        [PreserveSig] int FillFromObject([MarshalAs(UnmanagedType.IUnknown)] object punk, uint dwFlags);
        [PreserveSig] int RemoveAll();
        [PreserveSig] int GetCurrentView(ref Guid riid, out IntPtr ppv);
    }
}
