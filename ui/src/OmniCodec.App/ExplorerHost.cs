using System.Runtime.InteropServices;

namespace OmniCodec.App;

/// <summary>Hosts the shell's own folder view (IExplorerBrowser) as a child window of the main window, so the
/// thumbnails shown are exactly the ones Explorer shows (WIC decoders and thumbnail cache included).
/// Classic COM interop (the app is not trimmed). GUIDs and vtable order checked against the Windows SDK
/// headers ShObjIdl.h / ShObjIdl_core.h (10.0.26100.0), see docs/notes/ui.md.</summary>
internal sealed class ExplorerHost : IDisposable
{
    // ShObjIdl.h: class DECLSPEC_UUID("71f96385-ddd6-48d3-a0c1-ae06e8b055fb") ExplorerBrowser (CLSID_ExplorerBrowser)
    private static readonly Guid ClsidExplorerBrowser = new("71f96385-ddd6-48d3-a0c1-ae06e8b055fb");

    private const uint FvmThumbnail = 5;        // FOLDERVIEWMODE FVM_THUMBNAIL
    private const uint FwfNone = 0;             // FOLDERFLAGS FWF_NONE
    private const uint EboAlwaysNavigate = 0x4, EboNoTravelLog = 0x8, EboNoBorder = 0x40;

    private IExplorerBrowser? _browser;
    private readonly IntPtr _parent;

    public ExplorerHost(IntPtr parentWindow) => _parent = parentWindow;

    public bool IsCreated => _browser is not null;

    /// <summary>Creates the view in <paramref name="bounds"/> (client pixels of the parent window).
    /// Returns an HRESULT-like error text on failure, null on success.</summary>
    public string? Create(NativeRect bounds)
    {
        if (_browser is not null) return null;
        IExplorerBrowser? browser = null;
        try
        {
            var type = Type.GetTypeFromCLSID(ClsidExplorerBrowser)
                       ?? throw new COMException("CLSID_ExplorerBrowser n'est pas enregistré.");
            browser = (IExplorerBrowser)Activator.CreateInstance(type)!;
            var settings = new FolderSettings { ViewMode = FvmThumbnail, Flags = FwfNone };
            Check(browser.Initialize(_parent, ref bounds, ref settings), "Initialize");
            // No travel log; navigating again to the same folder reloads it (used by "Actualiser").
            Check(browser.SetOptions(EboAlwaysNavigate | EboNoTravelLog | EboNoBorder), "SetOptions");
            browser.SetEmptyText("Aucun fichier dans ce dossier.");
            _browser = browser;
            return null;
        }
        catch (Exception e) when (e is COMException or InvalidCastException or InvalidOperationException or TypeLoadException)
        {
            ReleaseQuietly(browser, destroy: browser is not null);
            return e.Message;
        }
    }

    public void SetBounds(NativeRect bounds)
    {
        _browser?.SetRect(IntPtr.Zero, bounds);
    }

    /// <summary>Navigates to a file-system folder. Returns an error text, or null.</summary>
    public string? Browse(string folder)
    {
        if (_browser is null) return "La vue de l'Explorateur n'est pas créée.";
        if (!Directory.Exists(folder)) return $"Le dossier « {folder} » n'existe pas.";
        var hr = SHParseDisplayName(folder, IntPtr.Zero, out var pidl, 0, out _);
        if (hr != 0 || pidl == IntPtr.Zero) return $"Windows ne reconnaît pas le dossier « {folder} » (0x{hr:X8}).";
        try
        {
            hr = _browser.BrowseToIDList(pidl, 0);   // SBSP_ABSOLUTE
            return hr == 0 ? null : $"L'Explorateur n'a pas pu ouvrir « {folder} » (0x{hr:X8}).";
        }
        finally
        {
            Marshal.FreeCoTaskMem(pidl);
        }
    }

    /// <summary>Destroys the native view (a destroyed IExplorerBrowser cannot be reused: create a new host call).</summary>
    public void Destroy()
    {
        var b = _browser;
        _browser = null;
        ReleaseQuietly(b, destroy: true);
    }

    public void Dispose() => Destroy();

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
