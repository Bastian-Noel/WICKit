namespace OmniCodec.Core.Tests;

public class ModuleCatalogTests
{
    [Theory]
    [InlineData("legacy", "Anciens formats d'image")]
    [InlineData("heif", "Photos iPhone (HEIC) et AVIF")]
    [InlineData("vector", "Dessins vectoriels (SVG, EPS, AI)")]
    [InlineData("LAYERS", "Fichiers Photoshop, GIMP, Krita")]
    public void Known_modules_get_a_usage_oriented_title(string id, string title)
    {
        var d = ModuleCatalog.Describe(id, "Nom technique");
        Assert.Equal(title, d.Title);
        Assert.False(string.IsNullOrWhiteSpace(d.Summary));
    }

    [Fact]
    public void Every_known_module_has_a_title_and_a_sentence_without_jargon()
    {
        foreach (var id in ModuleCatalog.Order)
        {
            var d = ModuleCatalog.Describe(id, null);
            Assert.NotEqual(id, d.Title);
            Assert.False(string.IsNullOrWhiteSpace(d.Summary));
            foreach (var word in new[] { "DLL", "paquet", "compilé", "module" })
                Assert.DoesNotContain(word, d.Title + " " + d.Summary, StringComparison.OrdinalIgnoreCase);
        }
    }

    [Fact]
    public void Unknown_module_falls_back_to_the_cli_name_then_the_id()
    {
        Assert.Equal("Truevision TGA", ModuleCatalog.Describe("future", "Truevision TGA").Title);
        Assert.Equal("", ModuleCatalog.Describe("future", "Truevision TGA").Summary);
        Assert.Equal("future", ModuleCatalog.Describe("future", "  ").Title);
        Assert.Equal("future", ModuleCatalog.Describe("future", null).Title);
    }

    [Fact]
    public void Extension_preview_is_truncated_with_the_number_left_out()
    {
        Assert.Equal(".tga .pcx", ModuleCatalog.PreviewExtensions([".tga", ".pcx"]));
        Assert.Equal("", ModuleCatalog.PreviewExtensions([]));
        Assert.Equal(".a .b .c +2", ModuleCatalog.PreviewExtensions([".a", ".b", ".c", ".d", ".e"], 3));
        Assert.Equal(".a .b", ModuleCatalog.PreviewExtensions([".a", ".b", ".A"], 3));   // duplicates ignored
    }

    private static SelectionModel ModelOf(params (string Id, bool Present, bool Installed)[] modules)
    {
        string Mod((string Id, bool Present, bool Installed) m) =>
            $$"""{ "id": "{{m.Id}}", "name": "Tech {{m.Id}}", "dll": "img_{{m.Id}}.dll", "present": {{m.Present.ToString().ToLowerInvariant()}}, "installed": {{m.Installed.ToString().ToLowerInvariant()}}, "formats": [] }""";
        var json = $$"""{ "schema": 1, "version": "1", "runtime": { "installed": true }, "modules": [ {{string.Join(",", modules.Select(Mod))}} ] }""";
        return new SelectionModel(CliJson.ParseStatus(json).Value!);
    }

    [Fact]
    public void Unavailable_modules_go_last_and_each_group_follows_the_catalog_order()
    {
        var m = ModelOf(("video", false, false), ("vector", true, false), ("zzz", true, false),
            ("raw", false, false), ("web", true, true), ("legacy", true, false), ("aaa", false, false));
        Assert.Equal(["legacy", "web", "vector", "zzz"], m.AvailableModules.Select(x => x.Id));
        Assert.Equal(["raw", "video", "aaa"], m.UnavailableModules.Select(x => x.Id));
        Assert.Equal(["legacy", "web", "vector", "zzz", "raw", "video", "aaa"], m.Modules.Select(x => x.Id));
    }

    [Fact]
    public void Installed_module_with_a_missing_file_stays_in_the_usable_group()
    {
        var m = ModelOf(("web", false, true), ("raw", false, false));
        Assert.Equal(["web"], m.AvailableModules.Select(x => x.Id));
        Assert.Equal("Activé (fichier introuvable)", m.Modules[0].StateText);
    }

    [Fact]
    public void State_texts_and_titles_hide_technical_words()
    {
        var m = ModelOf(("web", true, true), ("heif", true, false), ("video", false, false));
        var web = m.Modules.Single(x => x.Id == "web");
        var heif = m.Modules.Single(x => x.Id == "heif");
        var video = m.Modules.Single(x => x.Id == "video");
        Assert.Equal("Activé", web.StateText);
        Assert.Equal("Non activé", heif.StateText);
        Assert.Equal("Pas inclus dans cette version", video.StateText);
        Assert.True(video.IsUnavailable);
        Assert.Equal("Images web modernes (WebP, JPEG XL)", web.Title);
        Assert.Contains("img_web.dll", web.TechnicalInfo);   // only for a tooltip
    }
}
