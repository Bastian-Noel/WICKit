namespace WICKit.Core.Tests;

/// <summary>Component puzzle pieces, pre-selection, select all / none, runtime copy before activation (Formats page) and
/// the icon pack choices ("Icônes et aperçu" page).</summary>
public class FormatsViewAndIconsTests
{
    private static string Vector(bool installedModule, string missing) => $$"""
    { "schema": 1, "runtime": { "installed": false },
      "icons": { "enabled": false, "extensions": [], "replaced": [], "replace": { "all": false, "extensions": [] }, "excluded": [] },
      "modules": [
        { "id": "legacy", "dll": "img_legacy.dll", "present": true, "installed": false,
          "formats": [ { "id": "tga", "name": "TGA", "implemented": true, "available": true,
            "extensions": [ { "ext": ".tga", "default": true, "catalog_default": true, "selected": true, "has_icon": true },
                            { "ext": ".jpg", "default": true, "catalog_default": true, "selected": true, "has_icon": false } ] } ] },
        { "id": "vector", "dll": "img_vector.dll", "present": true, "installed": {{installedModule.ToString().ToLowerInvariant()}},
          "formats": [
            { "id": "svg", "name": "SVG", "implemented": true, "available": true,
              "extensions": [ { "ext": ".svg", "default": true, "catalog_default": true, "selected": {{installedModule.ToString().ToLowerInvariant()}} } ] },
            { "id": "eps", "name": "EPS", "implemented": true, "available": true,
              "requires_external": ["ghostscript"], "external_missing": [{{missing}}],
              "extensions": [ { "ext": ".eps", "default": true, "catalog_default": true, "selected": false },
                              { "ext": ".epsf", "default": true, "catalog_default": true, "selected": false } ] } ] }
      ] }
    """;

    private static SelectionModel Model(string json) => new(CliJson.ParseStatus(json).Value!);
    private static ModuleItem Mod(SelectionModel m, string id) => m.Modules.Single(x => x.Id == id);
    private static ExtensionItem Ext(SelectionModel m, string ext) => m.Extensions.Single(x => x.Ext == ext);

    [Fact]
    public void Missing_component_shows_a_red_puzzle_on_the_card_and_only_on_the_extensions_that_need_it()
    {
        var m = Model(Vector(false, "\"ghostscript\""));
        var card = Mod(m, "vector");
        Assert.True(card.ShowComponentMissing);
        Assert.False(card.ShowComponentOk);
        Assert.Equal("Nécessite Ghostscript — manquant", card.ComponentTooltip);
        Assert.True(Ext(m, ".eps").ShowComponentMissing);
        Assert.True(Ext(m, ".epsf").ShowComponentMissing);
        Assert.False(Ext(m, ".svg").ShowComponentMissing);
        Assert.False(Ext(m, ".svg").ShowComponentOk);
        Assert.False(Mod(m, "legacy").ShowComponentMissing);
        Assert.False(Ext(m, ".tga").ShowComponentOk);
    }

    [Fact]
    public void Present_component_shows_a_green_puzzle()
    {
        var m = Model(Vector(false, ""));
        Assert.True(Mod(m, "vector").ShowComponentOk);
        Assert.False(Mod(m, "vector").ShowComponentMissing);
        Assert.Equal("Nécessite Ghostscript — installé", Ext(m, ".eps").ComponentTooltip);
        Assert.True(Ext(m, ".eps").ShowComponentOk);
        Assert.False(Ext(m, ".svg").ShowComponentOk);
    }

    [Fact]
    public void When_every_extension_of_the_card_needs_the_component_only_the_card_shows_it()
    {
        const string json = """
        { "schema": 1, "modules": [ { "id": "vector", "present": true, "installed": false,
          "formats": [ { "id": "eps", "name": "EPS", "implemented": true, "available": true,
            "requires_external": ["ghostscript"], "external_missing": ["ghostscript"],
            "extensions": [ { "ext": ".eps", "default": true, "selected": false } ] } ] } ] }
        """;
        var m = Model(json);
        Assert.True(Mod(m, "vector").ShowComponentMissing);
        Assert.False(Ext(m, ".eps").ShowComponentMissing);
        Assert.False(Ext(m, ".eps").ShowComponentOk);
    }

    [Fact]
    public void Card_preview_of_extensions_has_no_count()
    {
        var text = Mod(Model(Vector(false, "")), "vector").ExtensionsPreview;
        Assert.DoesNotContain("+", text);
        Assert.Equal(".a .b …", ModuleCatalog.PreviewExtensions([".a", ".b", ".c"], 2, showCount: false));
        Assert.Equal(".a .b +1", ModuleCatalog.PreviewExtensions([".a", ".b", ".c"], 2));
    }

    [Fact]
    public void Recommended_selection_is_prechecked_only_when_nothing_is_active()
    {
        var none = Model(Vector(false, ""));
        Assert.True(none.PreselectRecommendedIfNoneActive());
        Assert.True(Ext(none, ".tga").IsChecked);
        Assert.True(Mod(none, "legacy").IsEnabled);
        Assert.False(none.ComputeDiff().IsEmpty);   // pending changes, to confirm with Apply

        var some = Model(Vector(true, ""));
        Assert.False(some.PreselectRecommendedIfNoneActive());
        Assert.True(some.ComputeDiff().IsEmpty);     // the installed state, untouched
        Assert.False(Mod(some, "legacy").IsEnabled);
    }

    [Fact]
    public void Select_all_and_select_none()
    {
        var m = Model(Vector(true, ""));
        m.SelectAll();
        Assert.All(m.Modules, x => Assert.True(x.IsEnabled));
        Assert.All(m.Extensions, e => Assert.True(e.IsChecked));
        m.SelectNone();
        Assert.All(m.Modules, x => Assert.False(x.IsEnabled));
        Assert.All(m.Extensions, e => Assert.False(e.IsChecked));
        Assert.Equal(["vector"], m.ComputeDiff().ModulesRemoved);
    }

    [Fact]
    public void Runtime_is_copied_first_in_the_same_batch_when_asked()
    {
        var m = Model(Vector(false, ""));
        Mod(m, "legacy").IsEnabled = true;
        var diff = m.ComputeDiff();
        var plain = SelectionModel.BuildCommands(diff);
        Assert.Equal("install", plain[0].Args[0]);
        var withRuntime = SelectionModel.BuildCommands(diff, @"C:\pkg");
        Assert.Equal(["runtime", "install", "--from", @"C:\pkg", "--json"], withRuntime[0].Args);
        Assert.Equal(plain.Count + 1, withRuntime.Count);
        Assert.All(withRuntime, c => Assert.True(c.RequiresElevation));
        // Nothing to install (only a removal): no copy.
        var removal = Model(Vector(true, ""));
        Mod(removal, "vector").IsEnabled = false;
        Assert.DoesNotContain(SelectionModel.BuildCommands(removal.ComputeDiff(), @"C:\pkg"), c => c.Args[0] == "runtime");
    }

    [Fact]
    public void Activation_can_copy_the_runtime_first_too()
    {
        var m = Model(Vector(true, ""));
        var items = new[] { Ext(m, ".svg") };
        Assert.Single(SelectionModel.BuildActivation(items));
        Assert.Equal("runtime", SelectionModel.BuildActivation(items, @"C:\pkg")[0].Args[0]);
    }

    [Fact]
    public void Icon_extension_list_is_the_full_set_with_a_logo_sorted()
    {
        var report = CliJson.ParseStatus(Vector(false, "")).Value!;
        Assert.Equal([".eps", ".epsf", ".svg", ".tga"], IconsOptions.AllExtensions(report));   // .jpg has no icon
    }

    [Fact]
    public void Icon_commands_carry_mode_and_exclusions_in_one_install()
    {
        var off = new IconsChoice(false, false, new HashSet<string>());
        Assert.Empty(IconsOptions.Build(off, off));
        var on = new IconsChoice(true, false, new HashSet<string>());
        Assert.Equal(["install", "--icons", "--replace-icons=none", "--icons-exclude=none", "--json"],
            IconsOptions.Build(off, on).Single().Args);
        var excluded = new IconsChoice(true, true, new HashSet<string> { ".tga", ".pcx" });
        var c = IconsOptions.Build(on, excluded).Single();
        Assert.Equal(["install", "--icons", "--replace-icons", "--icons-exclude=.pcx,.tga", "--json"], c.Args);
        Assert.True(c.RequiresElevation);
        Assert.Empty(IconsOptions.Build(excluded, new IconsChoice(true, true, new HashSet<string> { ".pcx", ".tga" })));
        Assert.Equal(["uninstall", "--icons", "--json"], IconsOptions.Build(excluded, off).Single().Args);
        Assert.Throws<ArgumentException>(() => IconsOptions.Build(off, new IconsChoice(true, false, new HashSet<string> { ".x y" })));
    }

    [Fact]
    public void Icon_choice_comes_from_the_cli_when_on_and_from_the_settings_when_off()
    {
        var settings = new AppSettings { IconsReplaceApps = true, IconsExcluded = [".TGA"] };
        var off = IconsOptions.Current(new IconsInfo { Enabled = false }, settings);
        Assert.False(off.Enabled);
        Assert.True(off.ReplaceApps);
        Assert.Contains(".tga", off.Excluded);
        var on = IconsOptions.Current(new IconsInfo { Enabled = true, Excluded = [".pcx"] }, settings);
        Assert.True(on.Enabled);
        Assert.False(on.ReplaceApps);
        Assert.Equal([".pcx"], on.Excluded);
    }

    [Fact]
    public void Status_exposes_excluded_icons_and_per_extension_has_icon()
    {
        var report = CliJson.ParseStatus(Vector(false, "")).Value!;
        Assert.Empty(report.Icons.Excluded);
        Assert.False(report.Modules[0].Formats[0].Extensions[1].HasIcon);
        Assert.Null(report.Modules[1].Formats[0].Extensions[0].HasIcon);
    }

    [Fact]
    public void Formats_view_is_remembered_in_the_settings_file()
    {
        var path = Path.Combine(Path.GetTempPath(), "wickit-settings-" + Guid.NewGuid().ToString("N") + ".json");
        try
        {
            Assert.Equal(FormatsView.Detailed, AppSettings.Load(path).FormatsView);
            new AppSettings { FormatsView = FormatsView.Compact, IconsExcluded = [".tga"] }.Save(path);
            var back = AppSettings.Load(path);
            Assert.Equal(FormatsView.Compact, back.FormatsView);
            Assert.Equal([".tga"], back.IconsExcluded);
        }
        finally { File.Delete(path); }
    }
}
