using System.Globalization;

namespace WICKit.Core;

/// <summary>The interface languages of the app and the choice of the one to use (docs/DECISIONS.md, 2026-12 i18n).</summary>
public static class Languages
{
    /// <summary>Codes of the supported languages; the first one is the fallback (English, the reference).</summary>
    public static IReadOnlyList<string> Supported { get; } = ["en", "fr", "es", "de", "it", "pt"];

    public const string Fallback = "en";

    /// <summary>Each language written in itself (never translated).</summary>
    public static string NativeName(string code) => code switch
    {
        "en" => "English",
        "fr" => "Français",
        "es" => "Español",
        "de" => "Deutsch",
        "it" => "Italiano",
        "pt" => "Português",
        _ => code,
    };

    /// <summary>"fr-CA" → "fr", "pt_BR" → "pt", "de" → "de"; null when the language is not supported.</summary>
    public static string? FromTag(string? tag)
    {
        if (string.IsNullOrWhiteSpace(tag)) return null;
        var end = tag.IndexOfAny(['-', '_']);
        var language = (end < 0 ? tag : tag[..end]).Trim().ToLowerInvariant();
        return Supported.Contains(language) ? language : null;
    }

    /// <summary>Language to use: <paramref name="forced"/> when it is a supported code ("auto", empty or unknown
    /// means the automatic choice), else the first of <paramref name="preferred"/> (Windows languages, most
    /// wanted first) that is supported, else English.</summary>
    public static string Resolve(string? forced, IEnumerable<string> preferred)
    {
        if (FromTag(forced) is { } code && string.Equals(forced!.Trim(), code, StringComparison.OrdinalIgnoreCase)) return code;
        foreach (var tag in preferred)
            if (FromTag(tag) is { } found) return found;
        return Fallback;
    }

    /// <summary>The Windows display language, then the user's preferred languages in order.</summary>
    public static IReadOnlyList<string> WindowsPreferred()
    {
        var list = new List<string> { CultureInfo.CurrentUICulture.Name };
        try { list.AddRange(Windows.System.UserProfile.GlobalizationPreferences.Languages); }
        catch (Exception e) when (e is InvalidOperationException or System.Runtime.InteropServices.COMException or TypeLoadException) { }
        return list;
    }

    /// <summary>Language of this machine for the automatic choice.</summary>
    public static string ResolveForWindows(string? forced) => Resolve(forced, forced is null or "" or "auto" ? WindowsPreferred() : []);
}
