namespace OmniCodec.Core.Tests;

/// <summary>Fake package source: nothing real is ever listed or removed.</summary>
internal sealed class FakePackages(params InstalledPackage[] installed) : IPackageSource
{
    public List<string> Removed { get; } = [];
    public string? Error { get; set; }
    public Task<IReadOnlyList<InstalledPackage>> ListAsync(CancellationToken ct = default) =>
        Task.FromResult<IReadOnlyList<InstalledPackage>>(installed.Where(p => !Removed.Contains(p.FullName)).ToList());
    public Task<string?> RemoveAsync(string fullName, CancellationToken ct = default)
    {
        if (Error is null) Removed.Add(fullName);
        return Task.FromResult(Error);
    }
}

public sealed class StoreCodecsTests
{
    private static InstalledPackage Pkg(string name) => new(name, name + "_1.0.0.0_x64__8wekyb3d8bbwe", "1.0.0.0");

    private static StatusReport Status(params (string Ext, string? Windows, string? Choice)[] exts) => new()
    {
        Modules = [new ModuleInfo { Id = "m", Installed = true, Formats = [new FormatInfo
        {
            Id = "f", Extensions = exts.Select(e => new ExtensionInfo { Ext = e.Ext, WindowsDecoder = e.Windows, WicChoice = e.Choice }).ToList(),
        }] }],
    };

    [Fact]
    public async Task Lists_only_known_installed_packages()
    {
        var svc = new StoreCodecService(new FakePackages(Pkg("Microsoft.WebpImageExtension"), Pkg("Microsoft.WindowsCalculator"),
            Pkg("Microsoft.HEVCVideoExtension")));
        var list = await svc.ListAsync(null);
        Assert.Equal(["Microsoft.WebpImageExtension", "Microsoft.HEVCVideoExtension"], list.Select(c => c.Package.Name));
    }

    [Fact]
    public async Task Says_when_OmniCodec_takes_over()
    {
        var svc = new StoreCodecService(new FakePackages(Pkg("Microsoft.WebpImageExtension")));
        var status = Status((".webp", "WebP Decoder", "OmniCodec WebP Decoder"));
        var c = (await svc.ListAsync(status)).Single();
        Assert.Equal([".webp"], c.TakenOver);
        Assert.Empty(c.NotTakenOver);
        Assert.Contains("prend le relais pour .webp", c.TakeoverText);
        Assert.Contains("OmniCodec continue d'ouvrir .webp", c.ConfirmText);
    }

    [Fact]
    public async Task Says_when_Windows_still_uses_the_package()
    {
        var svc = new StoreCodecService(new FakePackages(Pkg("Microsoft.WebpImageExtension")));
        var status = Status((".webp", "WebP Decoder", "WebP Decoder"));
        var c = (await svc.ListAsync(status)).Single();
        Assert.Empty(c.TakenOver);
        Assert.Equal([".webp"], c.NotTakenOver);
        Assert.Contains("n'a pas encore pris le relais", c.TakeoverText);
        Assert.DoesNotContain("OmniCodec continue", c.ConfirmText);
    }

    [Fact]
    public async Task Video_packages_never_claim_a_takeover()
    {
        var svc = new StoreCodecService(new FakePackages(Pkg("Microsoft.AV1VideoExtension")));
        var c = (await svc.ListAsync(Status((".av1", "AV1", "OmniCodec AV1")))).Single();
        Assert.Empty(c.TakenOver);
        Assert.Contains("ne remplace pas ce composant", c.TakeoverText);
        Assert.Contains("réinstaller", c.ConfirmText);
    }

    [Fact]
    public async Task Removes_a_known_package_for_the_current_user()
    {
        var fake = new FakePackages(Pkg("Microsoft.WebpImageExtension"));
        var svc = new StoreCodecService(fake);
        var full = (await svc.ListAsync(null)).Single().FullName;
        Assert.Null(await svc.RemoveAsync(full));
        Assert.Equal([full], fake.Removed);
        Assert.Empty(await svc.ListAsync(null));
    }

    [Fact]
    public async Task Refuses_any_other_package()
    {
        var other = Pkg("Microsoft.WindowsCalculator");
        var fake = new FakePackages(other, Pkg("Microsoft.WebpImageExtension"));
        var svc = new StoreCodecService(fake);
        Assert.NotNull(await svc.RemoveAsync(other.FullName));
        Assert.NotNull(await svc.RemoveAsync("not-installed_1.0_x64__x"));
        Assert.Empty(fake.Removed);
    }

    [Fact]
    public async Task Reports_a_removal_failure()
    {
        var fake = new FakePackages(Pkg("Microsoft.WebpImageExtension")) { Error = "refusé" };
        var svc = new StoreCodecService(fake);
        Assert.Equal("refusé", await svc.RemoveAsync((await svc.ListAsync(null)).Single().FullName));
    }

    [Fact]
    public void Known_names_are_unique_and_official()
    {
        Assert.Equal(StoreCodecService.Known.Count, StoreCodecService.Known.Select(k => k.Name).Distinct().Count());
        Assert.All(StoreCodecService.Known, k => Assert.StartsWith("Microsoft.", k.Name));
    }
}

public sealed class StatusSummaryTests
{
    [Fact]
    public void Counts_active_formats_of_installed_modules()
    {
        var report = new StatusReport
        {
            Version = "0.3.0",
            Runtime = new RuntimeInfo { Installed = true, Mode = "portable", Version = "0.3.0" },
            Modules =
            [
                new ModuleInfo { Id = "a", Installed = true, Formats =
                [
                    new FormatInfo { Extensions = [new ExtensionInfo { Ext = ".a", Selected = true }, new ExtensionInfo { Ext = ".b", Selected = true }] },
                    new FormatInfo { Extensions = [new ExtensionInfo { Ext = ".c", Selected = false }] },
                ] },
                new ModuleInfo { Id = "b", Installed = false, Formats = [new FormatInfo { Extensions = [new ExtensionInfo { Ext = ".d", Selected = true }] }] },
            ],
        };
        Assert.Equal(new StatusSummary(true, "Portable", "0.3.0", 1, 2), StatusSummary.From(report));
    }

    [Fact]
    public void Not_installed_and_unknown()
    {
        Assert.False(StatusSummary.From(new StatusReport()).Installed);
        Assert.Equal("Inconnu", StatusSummary.From(null).ModeLabel);
    }
}

public sealed class SamplesSourcesTests : IDisposable
{
    private readonly string _root = Path.Combine(Path.GetTempPath(), "omni-ui-tests", "src-" + Guid.NewGuid().ToString("N")[..10]);
    private static readonly string Sha = new('a', 64);

    public SamplesSourcesTests() => Directory.CreateDirectory(_root);
    public void Dispose() { try { Directory.Delete(_root, true); } catch (IOException) { } }

    private string Put(string dir, bool sha = true, string version = "9.9.9")
    {
        Directory.CreateDirectory(dir);
        var zip = Path.Combine(dir, $"exemples-{version}.zip");
        File.WriteAllText(zip, "zip");
        if (sha) File.WriteAllText(zip + ".sha256", Sha + "  exemples-" + version + ".zip\n");
        return zip;
    }

    [Fact]
    public void Finds_the_zip_next_to_the_exe()
    {
        var zip = Put(Path.Combine(_root, "app"));
        var s = SamplesSources.Locate("9.9.9", Path.Combine(_root, "app"), downloadUrl: "", downloadSha256: "");
        Assert.Equal(new SamplesSource(zip, Sha.ToUpperInvariant(), false), s);
    }

    [Fact]
    public void Finds_builds_app_above_the_exe_or_the_working_folder()
    {
        var zip = Put(Path.Combine(_root, "builds", "app"));
        var deep = Path.Combine(_root, "branches", "x", "ui", "bin");
        Directory.CreateDirectory(deep);
        Assert.Equal(zip, SamplesSources.Locate("9.9.9", deep, null, "", "")?.Location);
        var elsewhere = Path.Combine(_root, "other");
        Directory.CreateDirectory(elsewhere);
        Assert.Equal(zip, SamplesSources.Locate("9.9.9", elsewhere, Path.Combine(_root, "branches"), "", "")?.Location);
    }

    [Fact]
    public void A_zip_without_sha256_or_of_another_version_is_ignored()
    {
        Put(Path.Combine(_root, "a"), sha: false);
        Put(Path.Combine(_root, "b"), version: "1.0.0");
        Assert.Null(SamplesSources.Locate("9.9.9", Path.Combine(_root, "a"), Path.Combine(_root, "b"), "", ""));
    }

    [Fact]
    public void Accepts_the_name_without_zip_for_the_hash_file()
    {
        var zip = Put(Path.Combine(_root, "a"), sha: false);
        File.WriteAllText(Path.ChangeExtension(zip, ".sha256"), Sha);
        Assert.NotNull(SamplesSources.Locate("9.9.9", Path.Combine(_root, "a"), null, "", ""));
    }

    [Fact]
    public void A_configured_download_wins_and_none_means_no_source()
    {
        Put(Path.Combine(_root, "app"));
        var s = SamplesSources.Locate("9.9.9", Path.Combine(_root, "app"), null, "https://example.invalid/e.zip", Sha);
        Assert.True(s!.IsRemote);
        Assert.Null(SamplesSources.Locate("9.9.9", Path.Combine(_root, "nothing"), null, "", ""));
    }
}
