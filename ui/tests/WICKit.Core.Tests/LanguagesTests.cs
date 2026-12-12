using WICKit.Core;

namespace WICKit.Core.Tests;

/// <summary>Choice of the interface language: forced choice, Windows languages in order, English otherwise.</summary>
public class LanguagesTests
{
    [Theory]
    [InlineData("fr-FR", "fr")]
    [InlineData("fr-CA", "fr")]
    [InlineData("pt-BR", "pt")]
    [InlineData("pt-PT", "pt")]
    [InlineData("de-CH", "de")]
    [InlineData("es-MX", "es")]
    [InlineData("it-IT", "it")]
    [InlineData("en-GB", "en")]
    [InlineData("ja-JP", "en")]
    [InlineData("zh-Hans-CN", "en")]
    [InlineData("", "en")]
    public void The_first_windows_language_decides(string windows, string expected) =>
        Assert.Equal(expected, Languages.Resolve(null, [windows]));

    [Fact]
    public void An_empty_list_gives_english() => Assert.Equal("en", Languages.Resolve(null, []));

    [Fact]
    public void An_unsupported_first_language_is_skipped_for_the_next_supported_one() =>
        Assert.Equal("de", Languages.Resolve(null, ["ja-JP", "ko-KR", "de-AT", "fr-FR"]));

    [Fact]
    public void Nothing_supported_in_the_list_gives_english() => Assert.Equal("en", Languages.Resolve(null, ["ja-JP", "ru-RU"]));

    [Theory]
    [InlineData("de")]
    [InlineData("pt")]
    [InlineData("it")]
    public void A_forced_choice_wins_over_windows(string forced) =>
        Assert.Equal(forced, Languages.Resolve(forced, ["fr-FR", "en-US"]));

    [Theory]
    [InlineData(null)]
    [InlineData("")]
    [InlineData("auto")]
    [InlineData("xx")]
    [InlineData("ja")]
    public void No_or_unknown_choice_follows_windows(string? forced) =>
        Assert.Equal("es", Languages.Resolve(forced, ["es-ES", "fr-FR"]));

    [Fact]
    public void Tags_are_matched_without_the_region_and_in_any_case()
    {
        Assert.Equal("fr", Languages.FromTag("FR_ca"));
        Assert.Equal("pt", Languages.FromTag("pt"));
        Assert.Null(Languages.FromTag("frx"));
        Assert.Null(Languages.FromTag(null));
    }

    [Fact]
    public void Every_language_has_its_own_name_and_english_is_the_fallback()
    {
        Assert.Equal(["en", "fr", "es", "de", "it", "pt"], Languages.Supported);
        Assert.Equal("Deutsch", Languages.NativeName("de"));
        Assert.Equal("Português", Languages.NativeName("pt"));
        Assert.Equal("en", Languages.Fallback);
    }

    [Fact]
    public void The_language_of_windows_is_always_a_supported_one() =>
        Assert.Contains(Languages.ResolveForWindows(null), Languages.Supported);

    [Fact]
    public void Settings_remember_the_language()
    {
        var path = Path.Combine(Path.GetTempPath(), "wickit-lang-" + Guid.NewGuid().ToString("N") + ".json");
        try
        {
            new AppSettings { Language = "de" }.Save(path);
            Assert.Equal("de", AppSettings.Load(path).Language);
            new AppSettings().Save(path);
            Assert.Null(AppSettings.Load(path).Language);
        }
        finally { File.Delete(path); }
    }
}
