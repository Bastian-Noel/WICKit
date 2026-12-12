namespace OmniCodec.Core;

/// <summary>
/// Logo of a format on the Formats page: the PNG files of assets/icons/source (copied to the app's
/// Assets\Logos). The icon files registered in Windows are decided by formats.toml (field "icon"); this
/// table only chooses the picture shown on the cards and follows the same families.
/// </summary>
public static class FormatLogos
{
    /// <summary>Logos shown in a card header.</summary>
    public const int CardMax = 4;

    /// <summary>Every logo shipped in Assets\Logos (jpeg and png are left out: Windows draws those itself).</summary>
    public static IReadOnlyList<string> All { get; } =
    [
        "ai", "avif", "bpg", "dng", "dpx", "eps", "exr", "flif", "hdr", "heic", "heif", "jp2", "jxl", "kra", "ora", "pam",
        "pbm", "pcx", "pgm", "ppm", "psb", "psd", "raw", "svg", "tga", "webp", "xcf", "xpm",
    ];

    /// <summary>Logo of a formats.toml format id ("raw_canon" → "raw", "j2k" → "jp2"), null when it has none (video).</summary>
    public static string? For(string formatId)
    {
        var id = formatId.ToLowerInvariant();
        if (id == "raw_dng") return "dng";
        if (id.StartsWith("raw_", StringComparison.Ordinal)) return "raw";
        if (id == "j2k") return "jp2";
        return All.Contains(id) ? id : null;
    }

    /// <summary>ms-appx URI of a logo, null for null.</summary>
    public static string? Uri(string? logo) => logo is null ? null : $"ms-appx:///Assets/Logos/{logo}.png";

    /// <summary>First distinct logos of a list of format ids, in order, at most <paramref name="max"/>.</summary>
    public static IReadOnlyList<string> CardLogos(IEnumerable<string> formatIds, int max = CardMax) =>
        formatIds.Select(For).OfType<string>().Distinct().Take(max).ToList();
}
