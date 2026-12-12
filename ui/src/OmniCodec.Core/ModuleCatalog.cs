namespace OmniCodec.Core;

/// <summary>User-facing title and one-sentence description of a module.</summary>
public sealed record ModuleDescription(string Title, string Summary);

/// <summary>
/// Plain-language labels of the CLI modules, keyed by module id. The CLI only knows technical names
/// ("Truevision TGA, ZSoft PCX, ..."); the Formats page shows these instead.
/// </summary>
public static class ModuleCatalog
{
    private static readonly (string Id, ModuleDescription Description)[] Known =
    [
        ("legacy", new("Anciens formats d'image",
            "Images des années 80 et 90 (TGA, PCX, XPM…) : miniatures dans l'Explorateur et ouverture dans Photos ou Paint.")),
        ("web", new("Images web modernes (WebP, JPEG XL)",
            "Les images récentes du web, que Windows n'ouvre pas toujours.")),
        ("heif", new("Photos iPhone (HEIC) et AVIF",
            "Les photos prises avec un iPhone et les images AVIF.")),
        ("raw", new("Photos RAW d'appareil photo",
            "Les fichiers bruts des appareils photo Canon, Nikon, Sony et autres.")),
        ("pro", new("Images de cinéma et HDR (EXR, JPEG 2000, DPX)",
            "Formats utilisés en post-production, en photographie HDR et en imagerie scientifique.")),
        ("layers", new("Fichiers Photoshop, GIMP, Krita",
            "Aperçu des fichiers de retouche à calques (PSD, XCF, KRA…).")),
        ("vector", new("Dessins vectoriels (SVG, EPS, AI)",
            "Logos et illustrations, affichés en miniature dans l'Explorateur.")),
        ("video", new("Vidéos : miniatures et propriétés",
            "Miniature, durée et résolution des vidéos dans l'Explorateur.")),
        ("video_pro", new("Vidéos professionnelles",
            "Miniatures des formats vidéo de tournage et de montage.")),
    ];

    private static readonly Dictionary<string, (string Name, string NeededFor)> Components =
        new(StringComparer.OrdinalIgnoreCase)
        {
            ["ghostscript"] = ("Ghostscript", "EPS, anciens fichiers Illustrator"),
        };

    /// <summary>Display name of an external component ("ghostscript" → "Ghostscript"); the id itself when unknown.</summary>
    public static string ComponentName(string id) => Components.TryGetValue(id, out var c) ? c.Name : id;

    /// <summary>"EPS, anciens fichiers Illustrator": what a component is needed for, or null when unknown.</summary>
    public static string? ComponentNeededFor(string id) => Components.TryGetValue(id, out var c) ? c.NeededFor : null;

    /// <summary>"Nécessaire pour : …" line of an external component; falls back to the titles of its modules.</summary>
    public static string ComponentUsage(string id, IEnumerable<string> moduleIds)
    {
        if (ComponentNeededFor(id) is { } text) return "Nécessaire pour : " + text;
        var titles = moduleIds.Select(m => Describe(m, null).Title).ToList();
        return titles.Count == 0 ? "" : "Nécessaire pour : " + string.Join(", ", titles);
    }

    /// <summary>Known module ids, in display order.</summary>
    public static IReadOnlyList<string> Order { get; } = Known.Select(k => k.Id).ToArray();

    /// <summary>Position of <paramref name="id"/> in the display order; unknown ids sort after the known ones.</summary>
    public static int OrderOf(string id)
    {
        for (int i = 0; i < Known.Length; i++)
            if (string.Equals(Known[i].Id, id, StringComparison.OrdinalIgnoreCase)) return i;
        return int.MaxValue;
    }

    /// <summary>Description of <paramref name="id"/>; for an unknown id, the CLI name and no sentence.</summary>
    public static ModuleDescription Describe(string id, string? cliName)
    {
        foreach (var (knownId, description) in Known)
            if (string.Equals(knownId, id, StringComparison.OrdinalIgnoreCase)) return description;
        return new ModuleDescription(string.IsNullOrWhiteSpace(cliName) ? id : cliName, "");
    }

    /// <summary>
    /// "<c>.tga .pcx .xpm +12</c>": at most <paramref name="max"/> extensions, then the number left out.
    /// </summary>
    public static string PreviewExtensions(IEnumerable<string> extensions, int max = 6, bool showCount = true)
    {
        var list = extensions.Distinct(StringComparer.OrdinalIgnoreCase).ToList();
        if (list.Count <= max) return string.Join(" ", list);
        return string.Join(" ", list.Take(max)) + (showCount ? $" +{list.Count - max}" : " …");
    }
}
