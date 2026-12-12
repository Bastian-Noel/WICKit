using System.Text.RegularExpressions;

namespace OmniCodec.Core.Tests;

public class FormatLogosTests
{
    [Theory]
    [InlineData("psd", "psd")]
    [InlineData("raw_canon", "raw")]
    [InlineData("raw_dng", "dng")]
    [InlineData("j2k", "jp2")]
    [InlineData("heic", "heic")]
    [InlineData("RAW_Sony", "raw")]
    public void Format_ids_map_to_their_family_logo(string id, string logo) => Assert.Equal(logo, FormatLogos.For(id));

    [Theory]
    [InlineData("mkv")]
    [InlineData("jpeg")]
    [InlineData("png")]
    [InlineData("nope")]
    public void Formats_without_logo_get_none(string id)
    {
        Assert.Null(FormatLogos.For(id));
        Assert.Null(FormatLogos.Uri(FormatLogos.For(id)));
    }

    [Fact]
    public void Card_logos_are_distinct_and_limited()
    {
        var logos = FormatLogos.CardLogos(["raw_canon", "raw_nikon", "raw_dng", "raw_sony", "exr", "hdr", "mkv"]);
        Assert.Equal(["raw", "dng", "exr", "hdr"], logos);
        Assert.Equal(["psd"], FormatLogos.CardLogos(["mkv", "psd"]));
    }

    [Fact]
    public void Every_logo_exists_as_a_png_and_every_catalog_format_with_an_icon_is_covered()
    {
        var root = new DirectoryInfo(AppContext.BaseDirectory);
        while (root is not null && !File.Exists(Path.Combine(root.FullName, "formats.toml"))) root = root.Parent;
        Assert.NotNull(root);
        var source = Path.Combine(root!.FullName, "assets", "icons", "source");
        foreach (var logo in FormatLogos.All)
            Assert.NotEmpty(Directory.GetFiles(source, logo + ".png", SearchOption.AllDirectories));

        // formats.toml: every format with `icon = "x"` shows the same family logo on its card (".psb" is an extension override).
        var toml = File.ReadAllText(Path.Combine(root.FullName, "formats.toml"));
        string? id = null;
        foreach (var line in toml.Split('\n'))
        {
            if (Regex.Match(line, "^id = \"(\\w+)\"") is { Success: true } m) id = m.Groups[1].Value;
            if (Regex.Match(line, "^icon = \"(\\w+)\"") is { Success: true } i)
                Assert.Equal(i.Groups[1].Value, FormatLogos.For(id!));
        }
    }
}
