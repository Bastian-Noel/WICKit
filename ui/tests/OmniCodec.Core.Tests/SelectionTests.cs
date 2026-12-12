namespace OmniCodec.Core.Tests;

public class SelectionTests
{
    private static SelectionModel Model() => new(CliJson.ParseStatus(ContractTests.SampleStatus).Value!);
    private static ModuleItem Mod(SelectionModel m, string id) => m.Modules.Single(x => x.Id == id);
    private static ExtensionItem Ext(SelectionModel m, string ext) => m.Extensions.Single(x => x.Ext == ext);

    [Fact]
    public void Initial_state_matches_what_is_installed()
    {
        var m = Model();
        Assert.True(m.ComputeDiff().IsEmpty);
        Assert.Empty(SelectionModel.BuildCommands(m.ComputeDiff()));
        Assert.True(Mod(m, "web").IsEnabled);
        Assert.False(Mod(m, "heif").IsEnabled);
        Assert.True(Ext(m, ".jxl").IsChecked);
        Assert.False(Ext(m, ".webp").IsChecked);
        Assert.True(Ext(m, ".avif").IsChecked);   // proposal for a module not installed
    }

    [Fact]
    public void Enabling_a_module_installs_its_default_selection_without_ext_arguments()
    {
        var m = Model();
        Mod(m, "heif").IsEnabled = true;
        var d = m.ComputeDiff();
        Assert.Equal(["heif"], d.ModulesAdded);
        Assert.Equal(["heif"], d.ModulesToInstall);
        Assert.Equal([".avif"], d.ExtensionsAdded);
        Assert.Empty(d.ExtensionsRemoved);
        Assert.Empty(d.ExtensionArguments);
        var c = Assert.Single(SelectionModel.BuildCommands(d));
        Assert.Equal(["install", "--modules", "heif", "--json"], c.Args);
        Assert.True(c.RequiresElevation);
    }

    [Fact]
    public void Extension_changes_become_plus_and_minus_against_the_defaults()
    {
        var m = Model();
        Ext(m, ".webp").IsChecked = true;    // default false -> +
        Ext(m, ".flif").IsChecked = false;   // default true  -> -
        var d = m.ComputeDiff();
        Assert.Empty(d.ModulesAdded);
        Assert.Equal(["web"], d.ModulesToInstall);
        Assert.Equal([".webp"], d.ExtensionsAdded);
        Assert.Equal([".flif"], d.ExtensionsRemoved);
        Assert.Equal(["+.webp", "-.flif"], d.ExtensionArguments);
        Assert.Equal(["install", "--modules", "web", "--ext", "+.webp,-.flif", "--json"],
            SelectionModel.BuildCommands(d).Single().Args);
    }

    [Fact]
    public void Disabling_an_installed_module_uninstalls_it_before_installs()
    {
        var m = Model();
        Mod(m, "web").IsEnabled = false;
        Mod(m, "layers").IsEnabled = true;
        var d = m.ComputeDiff();
        Assert.Equal(["web"], d.ModulesRemoved);
        Assert.Equal([".flif", ".jxl"], d.ExtensionsRemoved);
        Assert.Equal([".psd"], d.ExtensionsAdded);
        var cmds = SelectionModel.BuildCommands(d);
        Assert.Equal(2, cmds.Count);
        Assert.Equal(["uninstall", "--modules", "web", "--json"], cmds[0].Args);
        Assert.Equal(["install", "--modules", "layers", "--json"], cmds[1].Args);
    }

    [Fact]
    public void Unchecking_every_extension_removes_the_module()
    {
        var m = Model();
        Ext(m, ".jxl").IsChecked = false;
        Ext(m, ".flif").IsChecked = false;
        var d = m.ComputeDiff();
        Assert.Equal(["web"], d.ModulesRemoved);
        Assert.Empty(d.ModulesToInstall);
    }

    [Fact]
    public void Going_back_to_the_initial_state_gives_an_empty_diff()
    {
        var m = Model();
        Ext(m, ".flif").IsChecked = false;
        Mod(m, "heif").IsEnabled = true;
        Assert.False(m.ComputeDiff().IsEmpty);
        m.ResetToCurrent();
        Assert.True(m.ComputeDiff().IsEmpty);
    }

    [Fact]
    public void Unselectable_extensions_cannot_be_checked()
    {
        var m = Model();
        var heic = Ext(m, ".heic");   // plugin missing
        var xcf = Ext(m, ".xcf");     // not implemented
        var svg = Ext(m, ".svg");     // module absent from the package
        foreach (var e in new[] { heic, xcf, svg })
        {
            e.IsChecked = true;
            Assert.False(e.IsChecked);
            Assert.False(e.Selectable);
        }
        Mod(m, "vector").IsEnabled = true;
        Assert.False(Mod(m, "vector").IsEnabled);
        Assert.False(Mod(m, "vector").CanToggle);
        Assert.Equal("Composant manquant", heic.Format.Badges.Single().Text);
        Assert.Equal("Pas encore disponible", xcf.Format.Badges.Single().Text);
        Assert.Equal("Pas inclus dans cette version", Mod(m, "vector").StateText);
    }

    [Fact]
    public void Recommended_selection_uses_defaults_and_skips_unusable_modules()
    {
        var m = Model();
        Ext(m, ".webp").IsChecked = true;
        m.ApplyRecommended();
        Assert.False(Ext(m, ".webp").IsChecked);   // Windows already handles it: default false
        Assert.True(Ext(m, ".jxl").IsChecked);
        Assert.True(Mod(m, "heif").IsEnabled);
        Assert.True(Mod(m, "layers").IsEnabled);
        Assert.False(Mod(m, "vector").IsEnabled);
        Assert.False(Ext(m, ".heic").IsChecked);
        var d = m.ComputeDiff();
        Assert.Equal(["heif", "layers"], d.ModulesAdded);
        Assert.Equal(["heif", "layers"], d.ModulesToInstall);   // web unchanged
        Assert.Empty(d.ExtensionArguments);
    }

    [Fact]
    public void Bulk_operations_raise_one_change_event()
    {
        var m = Model();
        int n = 0;
        m.Changed += (_, _) => n++;
        m.ApplyRecommended();
        Assert.Equal(1, n);
        Ext(m, ".jxl").IsChecked = false;
        Assert.Equal(2, n);
    }

    [Fact]
    public void Badges_describe_the_decoder_situation()
    {
        var m = Model();
        Assert.Equal("Déjà géré par Windows (Microsoft WebP Decoder)", Ext(m, ".webp").Badges.Single().Text);
        Assert.Equal(BadgeKind.OmniCodec, Ext(m, ".jxl").Badges.Single().Kind);
        Assert.Equal("Géré par OmniCodec", Ext(m, ".jxl").Badges.Single().Text);
        Assert.Empty(Ext(m, ".flif").Badges);
        Assert.Contains(".webp", Ext(m, ".webp").AccessibleName);
    }

    [Theory]
    [InlineData(".webp", new[] { "web" }, new[] { ".webp" })]
    [InlineData(".PSD", new[] { "layers" }, new[] { ".psd" })]
    [InlineData("heif", new[] { "heif" }, new[] { ".heic", ".avif" })]   // module id: everything inside
    [InlineData("photoshop", new[] { "layers" }, new[] { ".psd", ".xcf" })]   // plain-language module title
    [InlineData("iphone", new[] { "heif" }, new[] { ".heic", ".avif" })]
    [InlineData("gimp xcf", new[] { "layers" }, new[] { ".xcf" })]        // format name
    [InlineData("zzz", new string[0], new string[0])]
    public void Search_filters_modules_formats_and_extensions(string query, string[] modules, string[] exts)
    {
        var m = Model();
        m.Filter(query);
        Assert.Equal(modules, m.Modules.Where(x => x.IsVisible).Select(x => x.Id));
        Assert.Equal(exts, m.Extensions.Where(x => x.IsVisible && x.Format.IsVisible && x.Module.IsVisible).Select(x => x.Ext));
        m.Filter("");
        Assert.All(m.Extensions, e => Assert.True(e.IsVisible));
    }

    [Fact]
    public void Identifiers_that_are_unsafe_on_a_command_line_are_refused()
    {
        var status = new StatusReport
        {
            Schema = 1,
            Modules =
            [
                new ModuleInfo
                {
                    Id = "web&calc", Present = true,
                    Formats = [new FormatInfo { Id = "x", Extensions = [new ExtensionInfo { Ext = ".x", Default = true, Selected = true }] }],
                },
            ],
        };
        var m = new SelectionModel(status);
        m.Modules[0].IsEnabled = true;
        Assert.Throws<ArgumentException>(() => SelectionModel.BuildCommands(m.ComputeDiff()));
    }
}
