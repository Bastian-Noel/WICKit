namespace OmniCodec.Core;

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

/// <summary>A Microsoft codec package of the Store that OmniCodec knows by its exact package family name.</summary>
public sealed record KnownStorePackage(string Name, string Title, StoreCodecKind Kind, string Covers, string StopsWorking,
    IReadOnlyList<string> DecoderKeywords);

/// <summary>An installed known package, with what OmniCodec does about it.</summary>
public sealed record StoreCodec(KnownStorePackage Package, InstalledPackage Installed, IReadOnlyList<string> TakenOver,
    IReadOnlyList<string> NotTakenOver)
{
    public string Title => Package.Title;
    public string Version => Installed.Version;
    public string FullName => Installed.FullName;

    /// <summary>Sentence on what OmniCodec does for the formats of this package ("" when it covers none).</summary>
    public string TakeoverText =>
        Package.Kind == StoreCodecKind.Video ? "OmniCodec ne remplace pas ce composant : il ne lit pas les vidéos (miniatures et propriétés seulement)."
        : TakenOver.Count > 0 && NotTakenOver.Count == 0 ? $"OmniCodec prend le relais pour {Join(TakenOver)} : vous pouvez retirer ce composant sans perdre ce format."
        : TakenOver.Count > 0 ? $"OmniCodec prend le relais pour {Join(TakenOver)} ; Windows utilise encore ce composant pour {Join(NotTakenOver)}."
        : NotTakenOver.Count > 0 ? $"OmniCodec n'a pas encore pris le relais : Windows utilise ce composant pour {Join(NotTakenOver)}."
        : "OmniCodec ne remplace pas encore ce composant.";

    public string ConfirmText =>
        $"« {Title} » sera retiré de votre compte Windows (les autres comptes ne sont pas touchés). {Package.StopsWorking}" +
        (Package.Kind == StoreCodecKind.Image && TakenOver.Count > 0 ? $"\n\nOmniCodec continue d'ouvrir {Join(TakenOver)}." : "") +
        "\n\nVous pourrez le réinstaller gratuitement depuis le Microsoft Store.";

    private static string Join(IReadOnlyList<string> exts) =>
        string.Join(", ", exts.Take(8)) + (exts.Count > 8 ? $" et {exts.Count - 8} autres" : "");
}

/// <summary>Image and video extensions published by Microsoft for the Store. Package names were read with
/// <c>Get-AppxPackage</c> on a Windows 11 machine; only these exact names can be removed by the app.</summary>
public sealed class StoreCodecService(IPackageSource packages)
{
    public static readonly IReadOnlyList<KnownStorePackage> Known =
    [
        new("Microsoft.HEIFImageExtension", "Extensions d'image HEIF", StoreCodecKind.Image,
            "images HEIF et HEIC",
            "Les photos HEIF/HEIC ne s'ouvriront plus ni n'auront de miniature dans l'Explorateur, Photos ou Paint, sauf si OmniCodec les gère.",
            ["HEIF", "HEIC"]),
        new("Microsoft.WebpImageExtension", "Extensions d'image WebP", StoreCodecKind.Image,
            "images WebP",
            "Les images WebP ne s'ouvriront plus ni n'auront de miniature dans l'Explorateur, Photos ou Paint, sauf si OmniCodec les gère.",
            ["WebP"]),
        new("Microsoft.RawImageExtension", "Extension d'image RAW", StoreCodecKind.Image,
            "photos RAW d'appareils photo",
            "Les photos RAW (NEF, ARW, CR2…) ne s'ouvriront plus ni n'auront de miniature avec le décodeur de Microsoft, sauf si OmniCodec les gère.",
            ["Raw Image", "RAW"]),
        new("Microsoft.HEVCVideoExtension", "Extensions vidéo HEVC", StoreCodecKind.Video,
            "vidéos HEVC (H.265)",
            "Les vidéos HEVC (H.265) n'auront plus de miniature, et plusieurs applications ne pourront plus les lire.", []),
        new("Microsoft.AV1VideoExtension", "Extension vidéo AV1", StoreCodecKind.Video,
            "vidéos AV1",
            "Les vidéos AV1 n'auront plus de miniature, et plusieurs applications ne pourront plus les lire.", []),
        new("Microsoft.VP9VideoExtensions", "Extensions vidéo VP9", StoreCodecKind.Video,
            "vidéos VP9",
            "Les vidéos VP9 n'auront plus de miniature, et plusieurs applications ne pourront plus les lire.", []),
        new("Microsoft.WebMediaExtensions", "Extensions de médias web", StoreCodecKind.Video,
            "formats audio et vidéo du web",
            "Les formats audio et vidéo du web pris en charge par ce composant ne seront plus lus ni affichés par Windows.", []),
        new("Microsoft.MPEG2VideoExtension", "Extension vidéo MPEG-2", StoreCodecKind.Video,
            "vidéos MPEG-2",
            "Les vidéos MPEG-2 n'auront plus de miniature, et plusieurs applications ne pourront plus les lire.", []),
        new("Microsoft.AVCEncoderVideoExtension", "Extension d'encodage vidéo H.264", StoreCodecKind.Video,
            "encodage vidéo H.264 (AVC)",
            "Les applications ne pourront plus enregistrer ou exporter en H.264 avec ce composant.", []),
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

    /// <summary>Extensions that the package decodes today (by decoder name) split by who WIC picks: OmniCodec or not.</summary>
    internal static (List<string> Taken, List<string> NotTaken) Classify(KnownStorePackage known, IEnumerable<ExtensionInfo> extensions)
    {
        var taken = new List<string>();
        var notTaken = new List<string>();
        if (known.DecoderKeywords.Count == 0) return (taken, notTaken);
        foreach (var e in extensions.OrderBy(e => e.Ext, StringComparer.Ordinal))
        {
            bool microsoftHasIt = Mentions(known, e.WindowsDecoder);
            bool picked = e.WicChoice?.StartsWith("OmniCodec", StringComparison.OrdinalIgnoreCase) == true;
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
            return "Ce composant n'est pas dans la liste des extensions Microsoft gérées par OmniCodec : rien n'a été retiré.";
        return await packages.RemoveAsync(pkg.FullName, ct);
    }
}
