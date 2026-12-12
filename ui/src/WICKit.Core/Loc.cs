using System.Globalization;
using System.Resources;

[assembly: System.Resources.NeutralResourcesLanguage("en")]

namespace WICKit.Core;

/// <summary>Texts of the interface, read from Resources\Strings*.resx (English is the reference; one file per language).
/// The language is chosen once at start-up (<see cref="Initialize"/>): changing it asks for a restart.</summary>
public static class Loc
{
    private static readonly ResourceManager Manager = new("WICKit.Core.Resources.Strings", typeof(Loc).Assembly);
    private static CultureInfo _culture = new("en");

    /// <summary>Code of the language in use ("en", "fr", …).</summary>
    public static string Code => _culture.TwoLetterISOLanguageName;

    /// <summary>Uses the language wanted in the settings ("auto", empty or unknown: the Windows language), and returns its code.</summary>
    public static string Initialize(string? setting)
    {
        var code = Languages.ResolveForWindows(setting);
        Use(code);
        return code;
    }

    /// <summary>Uses <paramref name="code"/> (a supported language) for the texts and, for the app, as UI culture.</summary>
    public static void Use(string code)
    {
        _culture = new CultureInfo(Languages.Supported.Contains(code) ? code : Languages.Fallback);
        CultureInfo.DefaultThreadCurrentUICulture = _culture;
        CultureInfo.CurrentUICulture = _culture;
    }

    /// <summary>The text of <paramref name="key"/> (the key itself when it does not exist: visible, never a crash).</summary>
    public static string Get(string key) => Manager.GetString(key, _culture) ?? key;

    /// <summary>The text of <paramref name="key"/> in <paramref name="code"/>, without any change of the language in use (tests).
    /// Null when the language file has no such key (no fall-back to English here).</summary>
    public static string? TextIn(string code, string key) =>
        Manager.GetResourceSet(code == "en" ? CultureInfo.InvariantCulture : new CultureInfo(code), createIfNotExists: true, tryParents: false)
            ?.GetString(key);

    /// <summary>The text of <paramref name="key"/> with {0}, {1}… replaced.</summary>
    public static string Format(string key, params object?[] args) => string.Format(CultureInfo.CurrentCulture, Get(key), args);

    /// <summary>The text of <paramref name="key"/>_One or <paramref name="key"/>_Other, by <paramref name="count"/>; {0} is the count.</summary>
    public static string Plural(string key, long count, params object?[] args) =>
        string.Format(CultureInfo.CurrentCulture, Get(key + (count == 1 ? "_One" : "_Other")), [count, .. args]);

    /// <summary>Every key of the neutral (English) file, for the tests.</summary>
    public static IEnumerable<string> Keys(string code)
    {
        var set = Manager.GetResourceSet(code == "en" ? CultureInfo.InvariantCulture : new CultureInfo(code), createIfNotExists: true, tryParents: false);
        return set is null ? [] : set.Cast<System.Collections.DictionaryEntry>().Select(e => (string)e.Key);
    }
}
