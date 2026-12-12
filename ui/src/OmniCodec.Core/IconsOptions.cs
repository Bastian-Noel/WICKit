using System.Text.RegularExpressions;

namespace OmniCodec.Core;

/// <summary>What the "Icônes et aperçu" page lets the user choose for the icon pack (docs/WINDOWS_INTEGRATION.md §6.4).</summary>
/// <param name="Enabled">The pack is registered.</param>
/// <param name="ReplaceApps">The icon a program already provides is replaced too (otherwise only files with no icon get one).</param>
/// <param name="Excluded">Extensions left out of the pack, lower case with the dot.</param>
public sealed record IconsChoice(bool Enabled, bool ReplaceApps, IReadOnlySet<string> Excluded)
{
    public bool SameAs(IconsChoice other) =>
        Enabled == other.Enabled && ReplaceApps == other.ReplaceApps && Excluded.SetEquals(other.Excluded);
}

public static class IconsOptions
{
    private static readonly Regex ExtPattern = new(@"^\.[a-z0-9_+\-]+$", RegexOptions.CultureInvariant);

    /// <summary>The registered state when the pack is on (the CLI is the truth), else what the user chose last time.</summary>
    public static IconsChoice Current(IconsInfo? icons, AppSettings settings) =>
        icons is { Enabled: true }
            ? new IconsChoice(true, icons.Replace.All || icons.Replace.Extensions.Count > 0 || icons.Replaced.Count > 0,
                Lower(icons.Excluded))
            : new IconsChoice(false, settings.IconsReplaceApps, Lower(settings.IconsExcluded));

    /// <summary>Every extension that has a logo in the pack, sorted, whatever the installed modules (the list shows
    /// the full set so that the choice is made once).</summary>
    public static IReadOnlyList<string> AllExtensions(StatusReport report) =>
        report.Modules.SelectMany(m => m.Formats).SelectMany(f => f.Extensions)
            .Where(e => e.HasIcon != false)
            .Select(e => e.Ext.ToLowerInvariant()).Distinct(StringComparer.Ordinal)
            .OrderBy(e => e, StringComparer.Ordinal).ToList();

    /// <summary>The commands that bring the registered state to <paramref name="desired"/>: nothing when equal, the
    /// removal of the pack when switched off, else one <c>install --icons</c> carrying the replacement mode and the
    /// excluded extensions (so one administrator prompt, and the choice is kept for later updates).</summary>
    public static IReadOnlyList<CliCommand> Build(IconsChoice current, IconsChoice desired)
    {
        if (!desired.Enabled) return current.Enabled ? [CliCommands.IconsRemove] : [];
        if (current.Enabled && current.SameAs(desired)) return [];
        var excluded = desired.Excluded.OrderBy(e => e, StringComparer.Ordinal).ToList();
        foreach (var e in excluded)
            if (!ExtPattern.IsMatch(e)) throw new ArgumentException($"Identifiant refusé dans une commande : « {e} ».");
        return
        [
            new CliCommand(
                ["install", "--icons",
                 desired.ReplaceApps ? "--replace-icons" : "--replace-icons=none",
                 excluded.Count > 0 ? "--icons-exclude=" + string.Join(',', excluded) : "--icons-exclude=none",
                 "--json"],
                true, "Icônes pour les fichiers"),
        ];
    }

    private static HashSet<string> Lower(IEnumerable<string> values) =>
        values.Select(v => v.ToLowerInvariant()).ToHashSet(StringComparer.Ordinal);
}

/// <summary>One extension checkbox of the icon list: checked = the extension gets an OmniCodec icon.</summary>
public sealed class IconExtensionItem : Observable
{
    private bool _isChecked;

    public IconExtensionItem(string ext, bool isChecked)
    {
        Ext = ext;
        _isChecked = isChecked;
    }

    public string Ext { get; }

    public bool IsChecked
    {
        get => _isChecked;
        set => Set(ref _isChecked, value);
    }

    public string AccessibleName => $"Icône pour les fichiers {Ext}";
}
