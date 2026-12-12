namespace OmniCodec.Core.Tests;

/// <summary>Search state, module switch, external components and change count of the Formats page.</summary>
public class FormatsPageLogicTests
{
    // vector: eps needs Ghostscript (missing); ai does not. legacy: tga. raw: a format Windows already decodes,
    // one not recommended by the catalog (default=false). Everything uninstalled.
    private const string Json = """
    { "schema": 1, "runtime": { "installed": true },
      "modules": [
        { "id": "legacy", "dll": "img_legacy.dll", "present": true, "installed": false,
          "formats": [ { "id": "tga", "name": "Truevision TGA", "implemented": true, "available": true,
            "extensions": [ { "ext": ".tga", "default": true, "catalog_default": true, "selected": true },
                            { "ext": ".icb", "default": true, "catalog_default": true, "selected": true } ] } ] },
        { "id": "raw", "dll": "img_raw.dll", "present": true, "installed": false,
          "formats": [
            { "id": "cr2", "name": "Canon CR2", "implemented": true, "available": true,
              "extensions": [ { "ext": ".cr2", "default": false, "catalog_default": true, "selected": false,
                                "windows_decoder": "Microsoft Raw Image Decoder" },
                              { "ext": ".dng", "default": true, "catalog_default": true, "selected": true } ] },
            { "id": "odd", "name": "Odd format", "implemented": true, "available": true,
              "extensions": [ { "ext": ".odd", "default": false, "catalog_default": false, "selected": false } ] } ] },
        { "id": "vector", "dll": "img_vector.dll", "present": true, "installed": true,
          "formats": [
            { "id": "svg", "name": "SVG", "implemented": true, "available": true,
              "extensions": [ { "ext": ".svg", "default": true, "catalog_default": true, "selected": true } ] },
            { "id": "eps", "name": "Encapsulated PostScript", "implemented": true, "available": true,
              "requires_external": ["ghostscript"], "external_missing": ["ghostscript"],
              "extensions": [ { "ext": ".eps", "default": false, "catalog_default": true, "selected": false },
                              { "ext": ".epsf", "default": false, "catalog_default": true, "selected": false } ] } ] }
      ] }
    """;

    private static SelectionModel Model(string? json = null) => new(CliJson.ParseStatus(json ?? Json).Value!);
    private static ModuleItem Mod(SelectionModel m, string id) => m.Modules.Single(x => x.Id == id);
    private static ExtensionItem Ext(SelectionModel m, string ext) => m.Extensions.Single(x => x.Ext == ext);

    [Fact]
    public void Switch_checks_everything_except_windows_handled_and_not_recommended()
    {
        var m = Model();
        // Start from nothing checked, as when the user unchecked everything before switching on.
        foreach (var e in Mod(m, "raw").Extensions) e.IsChecked = false;
        Mod(m, "raw").IsEnabled = true;
        Assert.True(Ext(m, ".dng").IsChecked);
        Assert.False(Ext(m, ".cr2").IsChecked);   // Windows already decodes it
        Assert.False(Ext(m, ".odd").IsChecked);   // default = false in formats.toml
    }

    [Fact]
    public void Windows_handled_extension_can_be_checked_by_hand_and_is_sent_as_plus_ext()
    {
        var m = Model();
        Mod(m, "raw").IsEnabled = true;
        var cr2 = Ext(m, ".cr2");
        Assert.True(cr2.IsEnabled);
        cr2.IsChecked = true;
        Assert.Contains(cr2.Badges, b => b.Text == "Remplace le décodeur de Windows");
        var d = m.ComputeDiff();
        Assert.Contains("+.cr2", d.ExtensionArguments);
        var cmd = SelectionModel.BuildCommands(d).Single();
        Assert.Contains("+.cr2", cmd.Args[Array.IndexOf(cmd.Args.ToArray(), "--ext") + 1]);
        cr2.IsChecked = false;
        Assert.Contains(cr2.Badges, b => b.Text.StartsWith("Déjà géré par Windows"));
    }

    [Fact]
    public void Checking_an_extension_that_needs_a_missing_component_shows_the_badge_and_blocks_it()
    {
        var m = Model();
        var eps = Ext(m, ".eps");
        Assert.Empty(eps.Badges);
        eps.IsChecked = true;
        var badge = Assert.Single(eps.Badges);
        Assert.Equal("⚠ Nécessite Ghostscript", badge.Text);
        Assert.Equal(BadgeKind.Missing, badge.Kind);

        var d = m.ComputeDiff();
        var blocked = Assert.Single(d.Blocked);
        Assert.Equal((".eps", "ghostscript", "vector"), (blocked.Ext, blocked.Component, blocked.Module));

        // Going on without the component: no +.eps for the CLI (it would refuse), nothing to apply.
        var without = m.ComputeDiff(excludeBlocked: true);
        Assert.True(without.IsEmpty);
        Assert.Empty(SelectionModel.BuildCommands(without));
        Assert.Empty(without.ExtensionArguments);
    }

    [Fact]
    public void Switch_on_checks_the_extensions_that_need_a_component_too()
    {
        var m = Model(Json.Replace("\"present\": true, \"installed\": true", "\"present\": true, \"installed\": false"));
        foreach (var e in Mod(m, "vector").Extensions) e.IsChecked = false;
        Mod(m, "vector").IsEnabled = true;
        Assert.True(Ext(m, ".eps").IsChecked);
        Assert.True(Ext(m, ".epsf").IsChecked);
        Assert.Equal(2, m.ComputeDiff().Blocked.Count);
    }

    [Fact]
    public void Change_count_counts_extensions_and_is_zero_without_change()
    {
        var m = Model();
        Assert.Equal(0, m.ComputeDiff().ChangeCount);
        Mod(m, "legacy").IsEnabled = true;          // .tga and .icb
        Assert.Equal(2, m.ComputeDiff().ChangeCount);
        Ext(m, ".icb").IsChecked = false;
        Assert.Equal(1, m.ComputeDiff().ChangeCount);
        m.ResetToCurrent();
        Assert.Equal(0, m.ComputeDiff().ChangeCount);
    }

    [Fact]
    public void Search_expands_matching_cards_highlights_and_restores_the_previous_state()
    {
        var m = Model();
        Mod(m, "legacy").IsExpanded = true;
        Mod(m, "raw").IsExpanded = false;
        Mod(m, "vector").IsExpanded = false;

        m.Filter("dng");
        Assert.True(Mod(m, "raw").IsExpanded);
        Assert.False(Mod(m, "legacy").IsExpanded);
        Assert.True(Ext(m, ".dng").IsHighlighted);
        Assert.False(Ext(m, ".cr2").IsHighlighted);
        Assert.False(Ext(m, ".cr2").IsVisible);

        m.Filter("eps");   // the previous search must not be taken for the original state
        Assert.True(Mod(m, "vector").IsExpanded);
        Assert.False(Mod(m, "raw").IsExpanded);
        Assert.True(Ext(m, ".eps").IsHighlighted);

        m.Filter("");
        Assert.True(Mod(m, "legacy").IsExpanded);
        Assert.False(Mod(m, "raw").IsExpanded);
        Assert.False(Mod(m, "vector").IsExpanded);
        Assert.All(m.Extensions, e => { Assert.True(e.IsVisible); Assert.False(e.IsHighlighted); });
    }

    [Fact]
    public void Pending_extensions_become_ready_once_the_component_is_present()
    {
        var pending = new Dictionary<string, List<string>> { ["ghostscript"] = [".eps", ".epsf", ".gone"] };
        Assert.Empty(Model().ReadyPending(pending));   // component still missing

        var present = Json.Replace("\"external_missing\": [\"ghostscript\"]", "\"external_missing\": []");
        var m = Model(present);
        var ready = Assert.Single(m.ReadyPending(pending));
        Assert.Equal("Ghostscript", ready.ComponentName);
        Assert.Equal("EPS", ready.Label);
        Assert.Equal([".eps", ".epsf"], ready.Extensions.Select(e => e.Ext));
        Assert.Equal([".gone"], m.ObsoletePending([".eps", ".gone"]));

        var cmd = Assert.Single(SelectionModel.BuildActivation(ready.Extensions));
        Assert.True(cmd.RequiresElevation);
        Assert.Equal(["install", "--modules", "vector", "--ext", "+.eps,+.epsf", "--json"], cmd.Args);
    }

    [Fact]
    public void Pending_settings_round_trip_and_forget()
    {
        var path = Path.Combine(Path.GetTempPath(), "omni-settings-" + Guid.NewGuid().ToString("N") + ".json");
        try
        {
            var s = new AppSettings();
            s.AddPending("ghostscript", [".eps", ".EPS", ".epsf"]);
            s.Save(path);
            var loaded = AppSettings.Load(path);
            Assert.Equal([".eps", ".epsf"], loaded.PendingComponentExtensions["ghostscript"]);
            loaded.RemovePending("ghostscript", [".eps"]);
            Assert.Equal([".epsf"], loaded.PendingComponentExtensions["ghostscript"]);
            loaded.RemovePending("ghostscript");
            Assert.Empty(loaded.PendingComponentExtensions);
        }
        finally { File.Delete(path); }
    }

    [Fact]
    public void Component_labels_and_usage_line()
    {
        Assert.Equal("Ghostscript", ModuleCatalog.ComponentName("ghostscript"));
        Assert.Equal("Nécessaire pour : EPS, anciens fichiers Illustrator", ModuleCatalog.ComponentUsage("ghostscript", ["vector"]));
        Assert.Equal("Nécessaire pour : Dessins vectoriels (SVG, EPS, AI)", ModuleCatalog.ComponentUsage("other", ["vector"]));
    }

    [Fact]
    public void Fetch_list_reports_a_too_old_copy()
    {
        var list = CliJson.ParseFetchList("""
        { "schema": 1, "ok": true, "sdks": [ { "id": "ghostscript", "installed": false, "too_old": true,
          "version": "9.56.1", "minimum_version": "10.03.1", "detail": "trop ancienne" } ] }
        """).Value!;
        Assert.True(list.Sdks[0].TooOld);
        Assert.Equal("9.56.1", list.Sdks[0].Version);
        Assert.Equal("10.03.1", list.Sdks[0].MinimumVersion);
    }
}
