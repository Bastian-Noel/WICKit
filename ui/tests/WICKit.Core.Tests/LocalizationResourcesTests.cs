using System.Reflection;
using System.Text.RegularExpressions;
using WICKit.Core;

namespace WICKit.Core.Tests;

/// <summary>The text files of the six languages (WICKit.Core\Resources\Strings*.resx) are complete and consistent.</summary>
public partial class LocalizationResourcesTests
{
    private static readonly string[] Codes = [.. Languages.Supported];

    private static string RepoRoot => typeof(LocalizationResourcesTests).Assembly.GetCustomAttributes<AssemblyMetadataAttribute>()
        .First(a => a.Key == "RepoRoot").Value!;

    [GeneratedRegex(@"\{(\d+)[^}]*\}")]
    private static partial Regex Placeholder();

    private static string[] Placeholders(string text) =>
        [.. Placeholder().Matches(text).Select(m => m.Groups[1].Value).Distinct().Order()];

    [Fact]
    public void Every_language_has_exactly_the_keys_of_english()
    {
        var reference = Loc.Keys("en").ToHashSet();
        Assert.True(reference.Count > 300, "the English reference file is not loaded");
        foreach (var code in Codes.Where(c => c != "en"))
        {
            var keys = Loc.Keys(code).ToHashSet();
            Assert.Empty(reference.Except(keys).Order());   // missing from the language
            Assert.Empty(keys.Except(reference).Order());   // not in English: stale
        }
    }

    [Fact]
    public void No_text_is_empty_and_placeholders_match_english()
    {
        foreach (var key in Loc.Keys("en"))
        {
            var english = Loc.TextIn("en", key)!;
            Assert.False(string.IsNullOrWhiteSpace(english), $"en/{key} is empty");
            foreach (var code in Codes.Where(c => c != "en"))
            {
                var text = Loc.TextIn(code, key);
                Assert.False(string.IsNullOrWhiteSpace(text), $"{code}/{key} is empty");
                Assert.True(Placeholders(english).SequenceEqual(Placeholders(text!)), $"{code}/{key}: placeholders differ from English");
                Assert.Equal(english.Contains('\n'), text!.Contains('\n'));
            }
        }
    }

    [Fact]
    public void Plurals_come_in_pairs()
    {
        var keys = Loc.Keys("en").ToHashSet();
        foreach (var key in keys.Where(k => k.EndsWith("_One")))
            Assert.Contains(key[..^4] + "_Other", keys);
        foreach (var key in keys.Where(k => k.EndsWith("_Other")))
            Assert.Contains(key[..^6] + "_One", keys);
    }

    [Fact]
    public void Texts_are_translated_not_copied()
    {
        Assert.Equal("Cancel", Loc.TextIn("en", "Common_Cancel"));
        Assert.Equal("Annuler", Loc.TextIn("fr", "Common_Cancel"));
        Assert.Equal("Abbrechen", Loc.TextIn("de", "Common_Cancel"));
        Assert.NotEqual(Loc.TextIn("en", "Status_NoIssue"), Loc.TextIn("fr", "Status_NoIssue"));
    }

    /// <summary>Every key the code or the XAML asks for exists (a typo would show the key itself on screen).</summary>
    [Fact]
    public void Every_key_used_in_the_sources_exists()
    {
        var src = Path.Combine(RepoRoot, "ui", "src");
        var keys = Loc.Keys("en").ToHashSet();
        var dynamic = new Regex(@"^(Module_.+_(Title|Summary)|Store_Microsoft\..+_(Title|Covers|Stops)|Component_.+_NeededFor)$");
        var missing = new List<string>();
        foreach (var file in Directory.EnumerateFiles(src, "*.*", SearchOption.AllDirectories)
                     .Where(f => (f.EndsWith(".cs") || f.EndsWith(".xaml")) && !f.Contains($"{Path.DirectorySeparatorChar}obj{Path.DirectorySeparatorChar}")
                                 && !f.Contains($"{Path.DirectorySeparatorChar}bin{Path.DirectorySeparatorChar}")))
        {
            var text = File.ReadAllText(file);
            foreach (Match call in Regex.Matches(text, @"Loc\.(Get|Format|Plural)\(([^;]*)"))
                foreach (Match literal in Regex.Matches(call.Groups[2].Value, "\"([A-Z][A-Za-z0-9]*_[A-Za-z0-9_.]+)\""))
                {
                    var key = literal.Groups[1].Value;
                    // A Plural call names the base key of a _One / _Other pair.
                    if (!keys.Contains(key) && !(keys.Contains(key + "_One") && keys.Contains(key + "_Other")))
                        missing.Add($"{Path.GetFileName(file)}: {key}");
                }
            foreach (Match m in Regex.Matches(text, @"Loc Key=([A-Za-z0-9_]+)"))
                if (!keys.Contains(m.Groups[1].Value)) missing.Add($"{Path.GetFileName(file)}: {m.Groups[1].Value}");
        }
        Assert.Empty(missing.Where(m => !dynamic.IsMatch(m[(m.IndexOf(": ") + 2)..])).Distinct());
    }

    [Fact]
    public void Dynamic_keys_exist_for_every_module_and_store_package()
    {
        var keys = Loc.Keys("en").ToHashSet();
        foreach (var id in ModuleCatalog.Order)
        {
            Assert.Contains($"Module_{id}_Title", keys);
            Assert.Contains($"Module_{id}_Summary", keys);
        }
        foreach (var package in StoreCodecService.Known)
        {
            Assert.Contains($"Store_{package.Name}_Title", keys);
            Assert.Contains($"Store_{package.Name}_Covers", keys);
            Assert.Contains($"Store_{package.Name}_Stops", keys);
        }
        Assert.Contains("Component_ghostscript_NeededFor", keys);
    }
}
