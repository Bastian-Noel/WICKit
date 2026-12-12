namespace OmniCodec.Core;

/// <summary>The few facts shown at the top of the État page, computed from <c>omnicodec status</c>.</summary>
public sealed record StatusSummary(bool Installed, string ModeLabel, string? Version, int ActiveFormats, int ActiveExtensions)
{
    public static StatusSummary From(StatusReport? report)
    {
        if (report is null) return new StatusSummary(false, "Inconnu", null, 0, 0);
        var rt = report.Runtime;
        var mode = !rt.Installed ? "—"
            : string.Equals(rt.Mode, "portable", StringComparison.OrdinalIgnoreCase) ? "Portable"
            : string.Equals(rt.Mode, "installer", StringComparison.OrdinalIgnoreCase) ? "Installé" : "Installé";
        // An "active" format has at least one extension that OmniCodec registered (module installed, extension selected).
        var active = report.Modules.Where(m => m.Installed)
            .SelectMany(m => m.Formats)
            .Select(f => f.Extensions.Count(e => e.Selected))
            .Where(n => n > 0)
            .ToList();
        return new StatusSummary(rt.Installed, mode, rt.Version, active.Count, active.Sum());
    }
}
