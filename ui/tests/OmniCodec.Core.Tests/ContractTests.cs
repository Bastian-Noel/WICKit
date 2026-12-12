namespace OmniCodec.Core.Tests;

public class ContractTests
{
    internal const string SampleStatus = """
    {
      "schema": 1,
      "version": "0.3.0",
      "future_field": { "anything": [1, 2] },
      "runtime": { "installed": true, "path": "C:\\Program Files\\OmniCodec", "version": "0.3.0" },
      "modules": [
        {
          "id": "web", "name": "WebP, JPEG XL, FLIF", "dll": "img_web.dll", "present": true, "installed": true,
          "formats": [
            { "id": "webp", "name": "WebP", "implemented": true, "available": true,
              "extensions": [ { "ext": ".webp", "default": false, "selected": false,
                                "windows_decoder": "Microsoft WebP Decoder", "wic_choice": "Microsoft WebP Decoder" } ] },
            { "id": "jxl", "name": "JPEG XL", "implemented": true, "available": true,
              "extensions": [ { "ext": ".JXL", "default": true, "selected": true,
                                "windows_decoder": null, "wic_choice": "OmniCodec JPEG XL Decoder" } ] },
            { "id": "flif", "name": "FLIF", "implemented": true, "available": true,
              "extensions": [ { "ext": ".flif", "default": true, "selected": true, "windows_decoder": null, "wic_choice": null } ] }
          ]
        },
        {
          "id": "heif", "name": "HEIC, AVIF", "dll": "img_heif.dll", "present": true, "installed": false,
          "formats": [
            { "id": "heic", "name": "HEIC", "implemented": true, "available": false,
              "extensions": [ { "ext": ".heic", "default": true, "selected": false, "windows_decoder": null, "wic_choice": null } ] },
            { "id": "avif", "name": "AVIF", "implemented": true, "available": true,
              "extensions": [ { "ext": ".avif", "default": true, "selected": true, "windows_decoder": null, "wic_choice": null } ] }
          ]
        },
        {
          "id": "layers", "name": "PSD, XCF", "dll": "img_layers.dll", "present": true, "installed": false,
          "formats": [
            { "id": "psd", "name": "Photoshop", "implemented": true, "available": true,
              "extensions": [ { "ext": ".psd", "default": true, "selected": true, "windows_decoder": null, "wic_choice": null } ] },
            { "id": "xcf", "name": "GIMP XCF", "implemented": false, "available": true,
              "extensions": [ { "ext": ".xcf", "default": false, "selected": false, "windows_decoder": null, "wic_choice": null } ] }
          ]
        },
        {
          "id": "vector", "name": "SVG", "dll": "img_vector.dll", "present": false, "installed": false,
          "formats": [
            { "id": "svg", "name": "SVG", "implemented": true, "available": true,
              "extensions": [ { "ext": ".svg", "default": true, "selected": true, "windows_decoder": null, "wic_choice": null } ] }
          ]
        }
      ],
      "icons": { "enabled": false }
    }
    """;

    [Fact]
    public void Status_reports_replaced_icons_and_the_context_menu()
    {
        var r = CliJson.ParseStatus("{\"schema\": 1, \"icons\": {\"enabled\": true, \"replaced\": [\".psd\"], \"replace\": {\"all\": false, \"extensions\": [\".psd\"]}}, \"context_menu\": {\"enabled\": true, \"extensions\": [\".tga\"], \"exe\": \"C:\\\\x\\\\omniconvert.exe\"}}");
        Assert.True(r.Success);
        Assert.Equal([".psd"], r.Value!.Icons.Replaced);
        Assert.False(r.Value.Icons.Replace.All);
        Assert.Equal([".psd"], r.Value.Icons.Replace.Extensions);
        Assert.True(r.Value.ContextMenu.Enabled);
        Assert.Equal([".tga"], r.Value.ContextMenu.Extensions);
        var old = CliJson.ParseStatus("{\"schema\": 1}");
        Assert.False(old.Value!.ContextMenu.Enabled);
        Assert.Empty(old.Value.Icons.Replaced);
        Assert.Equal(["install", "--icons", "--replace-icons=.psd,.ai", "--json"], CliCommands.IconsInstallReplacing([".psd", ".ai"]).Args);
        Assert.Equal(["install", "--icons", "--replace-icons", "--json"], CliCommands.IconsInstallReplacing().Args);
    }

    [Fact]
    public void Status_icons_section_lists_the_extensions_that_got_an_icon()
    {
        var r = CliJson.ParseStatus("{\"schema\": 1, \"icons\": {\"enabled\": true, \"extensions\": [\".psd\", \".tga\"], \"dir\": \"C:\\\\Icons\"}}");
        Assert.True(r.Success);
        Assert.True(r.Value!.Icons.Enabled);
        Assert.Equal([".psd", ".tga"], r.Value.Icons.Extensions);
        Assert.Equal(@"C:\Icons", r.Value.Icons.Dir);
        var old = CliJson.ParseStatus("{\"schema\": 1, \"icons\": {\"enabled\": false}}");
        Assert.Empty(old.Value!.Icons.Extensions);
    }

    [Fact]
    public void Status_parses_contract_sample_and_ignores_extra_fields()
    {
        var r = CliJson.ParseStatus(SampleStatus);
        Assert.True(r.Success, r.Error);
        var s = r.Value!;
        Assert.Equal(1, s.Schema);
        Assert.Equal("0.3.0", s.Version);
        Assert.True(s.Runtime.Installed);
        Assert.Equal(@"C:\Program Files\OmniCodec", s.Runtime.Path);
        Assert.Equal(4, s.Modules.Count);
        var web = s.Modules[0];
        Assert.Equal("img_web.dll", web.Dll);
        Assert.True(web.Installed);
        Assert.Equal("Microsoft WebP Decoder", web.Formats[0].Extensions[0].WindowsDecoder);
        Assert.Equal(".jxl", web.Formats[1].Extensions[0].Ext);   // normalized to lowercase
        Assert.Null(web.Formats[2].Extensions[0].WicChoice);
        Assert.False(s.Modules[1].Formats[0].Available);
        Assert.False(s.Modules[2].Formats[1].Implemented);
        Assert.False(s.Icons.Enabled);
    }

    [Theory]
    [InlineData(null)]
    [InlineData("")]
    [InlineData("   ")]
    [InlineData("not json")]
    [InlineData("[1, 2]")]
    [InlineData("{\"modules\": []}")]                       // no schema
    [InlineData("{\"schema\": 1, \"modules\": [ {\"id\": ")] // truncated
    [InlineData("{\"schema\": 1, \"modules\": 3}")]          // wrong type
    [InlineData("{\"schema\": 1, \"modules\": [ {\"name\": \"x\"} ]}")] // module without id
    public void Status_rejects_malformed_documents(string? text)
    {
        var r = CliJson.ParseStatus(text);
        Assert.False(r.Success);
        Assert.False(string.IsNullOrEmpty(r.Error));
    }

    [Fact]
    public void Status_accepts_bom_and_missing_optional_parts()
    {
        var r = CliJson.ParseStatus("\uFEFF {\"schema\": 1, \"modules\": [ {\"id\": \"web\", \"formats\": [ {\"id\": \"webp\", \"extensions\": [ {\"ext\": \"WEBP\"} ]} ]} ]}\n");
        Assert.True(r.Success, r.Error);
        var e = r.Value!.Modules[0].Formats[0].Extensions[0];
        Assert.Equal(".webp", e.Ext);
        Assert.True(r.Value.Modules[0].Formats[0].Implemented);   // default when absent
        Assert.False(r.Value.Runtime.Installed);
    }

    [Fact]
    public void Doctor_parses_issues_and_severities()
    {
        var r = CliJson.ParseDoctor("""
        { "schema": 1, "ok": false, "issues": [
          { "severity": "error", "code": "wic_not_listed", "message": "WIC ne liste pas .cr3", "ext": ".cr3" },
          { "severity": "WARNING", "code": "plugin_missing", "message": "Plugin HEVC absent", "ext": null },
          { "severity": "something-new", "code": "x", "message": "y" } ] }
        """);
        Assert.True(r.Success, r.Error);
        Assert.False(r.Value!.Ok);
        Assert.Equal([IssueSeverity.Error, IssueSeverity.Warning, IssueSeverity.Info], r.Value.Issues.Select(i => i.Level));
        Assert.Equal(".cr3", r.Value.Issues[0].Ext);
        Assert.Null(r.Value.Issues[1].Ext);
    }

    [Fact]
    public void Command_result_parses()
    {
        var r = CliJson.ParseCommand("""{ "schema": 1, "ok": true, "error": null, "message": "Terminé", "changed": [".webp", ".jxl"] }""");
        Assert.True(r.Success);
        Assert.True(r.Value!.Ok);
        Assert.Equal([".webp", ".jxl"], r.Value.Changed);
        var nullChanged = CliJson.ParseCommand("""{ "schema": 1, "ok": false, "error": "elevation_required", "changed": null }""");
        Assert.True(nullChanged.Success);
        Assert.Empty(nullChanged.Value!.Changed);
        Assert.Equal("elevation_required", nullChanged.Value.Error);
    }

    [Theory]
    [InlineData("{\"progress\": 0.42, \"step\": \"Copie\"}", 0.42, "Copie")]
    [InlineData("  {\"progress\": 1.5}  ", 1.0, null)]
    [InlineData("{\"progress\": -1, \"step\": 3}", 0.0, null)]
    public void Progress_lines_are_parsed(string line, double value, string? step)
    {
        var p = CliJson.ParseProgressLine(line);
        Assert.NotNull(p);
        Assert.Equal(value, p!.Progress, 3);
        Assert.Equal(step, p.Step);
    }

    [Theory]
    [InlineData("installation de img_web.dll")]
    [InlineData("{\"step\": \"x\"}")]
    [InlineData("{\"progress\": \"half\"}")]
    [InlineData("{broken")]
    [InlineData("")]
    public void Other_stderr_lines_are_not_progress(string line) => Assert.Null(CliJson.ParseProgressLine(line));
}
