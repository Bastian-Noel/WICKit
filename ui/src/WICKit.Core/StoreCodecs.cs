namespace WICKit.Core;

/// <summary>A package of the current user, as listed by the system.</summary>
public sealed record InstalledPackage(string Name, string FullName, string Version);

/// <summary>Lists and removes packages of the current user. The real implementation (in the app) wraps
/// Windows.Management.Deployment.PackageManager; tests use a fake and never touch a real package.</summary>
public interface IPackageSource
{
    Task<IReadOnlyList<InstalledPackage>> ListAsync(CancellationToken ct = default);
    /// <summary>Removes the package for the current user only (no elevation). Returns an error text, or null on success.</summary>
    Task<string?> RemoveAsync(string fullName, CancellationToken ct = default);
}

public enum StoreCodecKind { Image, Video }

/// <summary>A Microsoft codec package of the Store that WICKit knows by its exact package family name.</summary>
public sealed record KnownStorePackage(string Name, StoreCodecKind Kind,
    IReadOnlyList<string> DecoderKeywords, string? StoreId = null, StoreAdvice Advice = StoreAdvice.Video)
{
    /// <summary>Title of the package in the Store, in the language of the app.</summary>
    public string Title => Loc.Get($"Store_{Name}_Title");

    /// <summary>What it opens ("HEIF and HEIC images"), for "Handles: …".</summary>
    public string Covers => Loc.Get($"Store_{Name}_Covers");

    /// <summary>What stops working once the package is removed.</summary>
    public string StopsWorking => Loc.Get($"Store_{Name}_Stops");

    /// <summary>Link that opens the Store page of the package (<c>ms-windows-store://pdp</c>, product id read on
    /// apps.microsoft.com); a Store search by name when the id is not known.</summary>
    public Uri StoreUri => StoreId is { Length: > 0 }
        ? new Uri("ms-windows-store://pdp/?productid=" + StoreId)
        : new Uri("ms-windows-store://search/?query=" + Uri.EscapeDataString(Title));
}

/// <summary>What WICKit advises about getting a package that is not installed.</summary>
public enum StoreAdvice
{
    /// <summary>Useful, put forward (HEVC: needed to open HEIC photos).</summary>
    Recommended,
    /// <summary>Only useful together with HEVC (HEIF).</summary>
    WithHevc,
    /// <summary>WICKit handles these formats itself: not offered (WebP, RAW).</summary>
    NotNeeded,
    /// <summary>Video extension, offered "to play videos in Films &amp; TV".</summary>
    Video,
}

/// <summary>One line of the Store section: a known package, installed or not.</summary>
public sealed record StoreEntry(KnownStorePackage Package, StoreCodec? Installed)
{
    public bool IsInstalled => Installed is not null;
    public bool CanGet => !IsInstalled && Package.Advice != StoreAdvice.NotNeeded;
    public bool Highlighted => !IsInstalled && Package.Advice == StoreAdvice.Recommended;

    /// <summary>Advice sentence for a package that is not installed ("" when installed).</summary>
    public string AdviceText => IsInstalled ? "" : Package.Advice switch
    {
        StoreAdvice.Recommended => Loc.Get("Store_Advice_Recommended"),
        StoreAdvice.WithHevc => Loc.Get("Store_Advice_WithHevc"),
        StoreAdvice.NotNeeded => Loc.Get("Store_Advice_NotNeeded"),
        _ => Loc.Get("Store_Advice_Video"),
    };
}

/// <summary>An installed known package, with what WICKit does about it.</summary>
public sealed record StoreCodec(KnownStorePackage Package, InstalledPackage Installed, IReadOnlyList<string> TakenOver,
    IReadOnlyList<string> NotTakenOver)
{
    public string Title => Package.Title;
    public string Version => Installed.Version;
    public string FullName => Installed.FullName;

    /// <summary>Image package whose every format that Windows used it for is now opened by WICKit: removing it loses
    /// nothing. This is what "Tout désinstaller" removes.</summary>
    public bool IsReplaced => Package.Kind == StoreCodecKind.Image && TakenOver.Count > 0 && NotTakenOver.Count == 0;

    /// <summary>Sentence on what WICKit does for the formats of this package ("" when it covers none).</summary>
    public string TakeoverText =>
        Package.Kind == StoreCodecKind.Video ? Loc.Get("Store_Takeover_Video")
        : TakenOver.Count > 0 && NotTakenOver.Count == 0 ? Loc.Format("Store_Takeover_All", Join(TakenOver))
        : TakenOver.Count > 0 ? Loc.Format("Store_Takeover_Some", Join(TakenOver), Join(NotTakenOver))
        : NotTakenOver.Count > 0 ? Loc.Format("Store_Takeover_None", Join(NotTakenOver))
        : Loc.Get("Store_Takeover_NotYet");

    public string ConfirmText =>
        Loc.Format("Store_Confirm_Intro", Title, Package.StopsWorking) +
        (Package.Kind == StoreCodecKind.Image && TakenOver.Count > 0 ? "\n\n" + Loc.Format("Store_Confirm_KeepsOpening", Join(TakenOver)) : "") +
        "\n\n" + Loc.Get("Store_Confirm_Reinstall");

    internal static string Join(IReadOnlyList<string> exts) =>
        string.Join(", ", exts.Take(8)) + (exts.Count > 8 ? " " + Loc.Format("Store_AndOthers", exts.Count - 8) : "");
}

/// <summary>Image and video extensions published by Microsoft for the Store. Package names were read with
/// <c>Get-AppxPackage</c> on a Windows 11 machine; only these exact names can be removed by the app.</summary>
public sealed class StoreCodecService(IPackageSource packages)
{
    public static readonly IReadOnlyList<KnownStorePackage> Known =
    [
        new("Microsoft.HEIFImageExtension", StoreCodecKind.Image, ["HEIF", "HEIC"], "9PMMSR1CGPWG", StoreAdvice.WithHevc),
        new("Microsoft.WebpImageExtension", StoreCodecKind.Image, ["WebP"], "9PG2DK419DRG", StoreAdvice.NotNeeded),
        new("Microsoft.RawImageExtension", StoreCodecKind.Image, ["Raw Image", "RAW"], "9NCTDW2W1BH8", StoreAdvice.NotNeeded),
        new("Microsoft.HEVCVideoExtension", StoreCodecKind.Video, [], "9NMZLZ57R3T7", StoreAdvice.Recommended),
        new("Microsoft.AV1VideoExtension", StoreCodecKind.Video, [], "9MVZQVXJBQ9V", StoreAdvice.Video),
        new("Microsoft.VP9VideoExtensions", StoreCodecKind.Video, [], "9N4D0MSMP0PT", StoreAdvice.Video),
        new("Microsoft.WebMediaExtensions", StoreCodecKind.Video, [], "9N5TDP8VCMHS", StoreAdvice.Video),
        new("Microsoft.MPEG2VideoExtension", StoreCodecKind.Video, [], "9N95Q1ZZPMH4", StoreAdvice.Video),
        new("Microsoft.AVCEncoderVideoExtension", StoreCodecKind.Video, []),
    ];

    /// <summary>The known packages installed for the current user, in the order of <see cref="Known"/>.</summary>
    public async Task<IReadOnlyList<StoreCodec>> ListAsync(StatusReport? status, CancellationToken ct = default)
    {
        var installed = await packages.ListAsync(ct);
        var extensions = status?.Modules.SelectMany(m => m.Formats).SelectMany(f => f.Extensions).ToList() ?? [];
        var result = new List<StoreCodec>();
        foreach (var known in Known)
        {
            var pkg = installed.FirstOrDefault(p => string.Equals(p.Name, known.Name, StringComparison.OrdinalIgnoreCase));
            if (pkg is null) continue;
            var (taken, notTaken) = Classify(known, extensions);
            result.Add(new StoreCodec(known, pkg, taken, notTaken));
        }
        return result;
    }

    /// <summary>Every known package, installed or not, in the order of <see cref="Known"/>.</summary>
    public async Task<IReadOnlyList<StoreEntry>> ListAllAsync(StatusReport? status, CancellationToken ct = default)
    {
        var installed = (await ListAsync(status, ct)).ToDictionary(c => c.Package.Name, StringComparer.OrdinalIgnoreCase);
        return Known.Select(k => new StoreEntry(k, installed.GetValueOrDefault(k.Name))).ToList();
    }

    /// <summary>Text of the confirmation for "Tout désinstaller": what stops working, and what is left alone.</summary>
    public static string RemoveAllConfirmText(IReadOnlyList<StoreCodec> codecs, bool hevcInstalled) =>
        Loc.Get("Store_All_Intro") + "\n" +
        string.Concat(codecs.Select(c => $"\n• {c.Title} : {c.Package.StopsWorking}")) +
        "\n\n" + Loc.Format("Store_AllKeepsOpening", StoreCodec.Join(codecs.SelectMany(c => c.TakenOver).Distinct().OrderBy(e => e, StringComparer.Ordinal).ToList())) +
        "\n\n" + Loc.Get(hevcInstalled ? "Store_AllVideoUntouchedHevc" : "Store_AllVideoUntouched") +
        "\n\n" + Loc.Get("Store_All_Reinstall");

    /// <summary>Removes the packages that WICKit replaces (<see cref="StoreCodec.IsReplaced"/>), one by one.
    /// Returns the error texts (empty when all went well).</summary>
    public async Task<IReadOnlyList<string>> RemoveAllAsync(IReadOnlyList<StoreCodec> codecs, CancellationToken ct = default)
    {
        var errors = new List<string>();
        foreach (var c in codecs.Where(c => c.IsReplaced))
            if (await RemoveAsync(c.FullName, ct) is { } e) errors.Add($"{c.Title} : {e}");
        return errors;
    }

    /// <summary>Extensions that the package decodes today (by decoder name) split by who WIC picks: WICKit or not.</summary>
    internal static (List<string> Taken, List<string> NotTaken) Classify(KnownStorePackage known, IEnumerable<ExtensionInfo> extensions)
    {
        var taken = new List<string>();
        var notTaken = new List<string>();
        if (known.DecoderKeywords.Count == 0) return (taken, notTaken);
        foreach (var e in extensions.OrderBy(e => e.Ext, StringComparer.Ordinal))
        {
            bool microsoftHasIt = Mentions(known, e.WindowsDecoder);
            bool picked = e.WicChoice?.StartsWith("WICKit", StringComparison.OrdinalIgnoreCase) == true;
            if (picked) { if (microsoftHasIt) taken.Add(e.Ext); }
            else if (microsoftHasIt || Mentions(known, e.WicChoice)) notTaken.Add(e.Ext);
        }
        return (taken.Distinct().ToList(), notTaken.Distinct().ToList());
    }

    private static bool Mentions(KnownStorePackage known, string? decoder) =>
        decoder is not null && known.DecoderKeywords.Any(k => decoder.Contains(k, StringComparison.OrdinalIgnoreCase));

    /// <summary>Removes one package for the current user. Only a known package that is installed can be removed.
    /// Returns an error text, or null on success.</summary>
    public async Task<string?> RemoveAsync(string fullName, CancellationToken ct = default)
    {
        var installed = await packages.ListAsync(ct);
        var pkg = installed.FirstOrDefault(p => string.Equals(p.FullName, fullName, StringComparison.OrdinalIgnoreCase));
        if (pkg is null || !Known.Any(k => string.Equals(k.Name, pkg.Name, StringComparison.OrdinalIgnoreCase)))
            return Loc.Get("Store_NotKnown");
        return await packages.RemoveAsync(pkg.FullName, ct);
    }
}
