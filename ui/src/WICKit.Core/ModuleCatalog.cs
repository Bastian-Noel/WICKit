namespace WICKit.Core;

/// <summary>User-facing title and one-sentence description of a module.</summary>
public sealed record ModuleDescription(string Title, string Summary);

/// <summary>
/// Plain-language labels of the CLI modules, keyed by module id. The CLI only knows technical names
/// ("Truevision TGA, ZSoft PCX, ..."); the Formats page shows these instead.
/// </summary>
public static class ModuleCatalog
{
    // Titles and sentences are read from the resources (Module_<id>_Title / _Summary) when asked, so that the
    // language chosen at start-up applies.
    private static readonly string[] Known = ["legacy", "web", "heif", "raw", "pro", "layers", "vector", "video", "video_pro"];

    private static readonly Dictionary<string, (string Name, string NeededFor)> Components =
        new(StringComparer.OrdinalIgnoreCase)
        {
            ["ghostscript"] = ("Ghostscript", "Component_ghostscript_NeededFor"),
        };

    /// <summary>Display name of an external component ("ghostscript" → "Ghostscript"); the id itself when unknown.</summary>
    public static string ComponentName(string id) => Components.TryGetValue(id, out var c) ? c.Name : id;

    /// <summary>"EPS, old Illustrator files": what a component is needed for, or null when unknown.</summary>
    public static string? ComponentNeededFor(string id) => Components.TryGetValue(id, out var c) ? Loc.Get(c.NeededFor) : null;

    /// <summary>"Needed for: …" line of an external component; falls back to the titles of its modules.</summary>
    public static string ComponentUsage(string id, IEnumerable<string> moduleIds)
    {
        if (ComponentNeededFor(id) is { } text) return Loc.Format("Component_NeededFor", text);
        var titles = moduleIds.Select(m => Describe(m, null).Title).ToList();
        return titles.Count == 0 ? "" : Loc.Format("Component_NeededFor", string.Join(", ", titles));
    }

    /// <summary>Known module ids, in display order.</summary>
    public static IReadOnlyList<string> Order { get; } = Known;

    /// <summary>Position of <paramref name="id"/> in the display order; unknown ids sort after the known ones.</summary>
    public static int OrderOf(string id)
    {
        for (int i = 0; i < Known.Length; i++)
            if (string.Equals(Known[i], id, StringComparison.OrdinalIgnoreCase)) return i;
        return int.MaxValue;
    }

    /// <summary>Description of <paramref name="id"/>; for an unknown id, the CLI name and no sentence.</summary>
    public static ModuleDescription Describe(string id, string? cliName)
    {
        foreach (var knownId in Known)
            if (string.Equals(knownId, id, StringComparison.OrdinalIgnoreCase))
                return new ModuleDescription(Loc.Get($"Module_{knownId}_Title"), Loc.Get($"Module_{knownId}_Summary"));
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
