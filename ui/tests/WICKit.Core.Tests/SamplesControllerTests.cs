using System.IO.Compression;
using System.Net;
using System.Security.Cryptography;

namespace WICKit.Core.Tests;

public sealed class SamplesControllerTests : IDisposable
{
    private readonly string _root = Path.Combine(Path.GetTempPath(), "wickit-ui-tests", "sc-" + Guid.NewGuid().ToString("N")[..10]);

    public SamplesControllerTests() => Directory.CreateDirectory(_root);
    public void Dispose() { try { Directory.Delete(_root, true); } catch (IOException) { } }

    private string MakeZip(string name = "pack.zip")
    {
        var path = Path.Combine(_root, name);
        using var zip = ZipFile.Open(path, ZipArchiveMode.Create);
        foreach (var n in new[] { "a.tga", "b.webp" })
            using (var w = zip.CreateEntry(n).Open()) w.Write(new byte[2000]);
        return path;
    }

    private static string Sha(string path) => Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(path)));

    private sealed class Handler(Func<HttpResponseMessage> respond) : HttpMessageHandler
    {
        protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken ct) => Task.FromResult(respond());
    }

    private static HttpClient Client(Func<HttpResponseMessage> respond) => new(new Handler(respond));

    private SamplesController Controller(SamplesSource? source, out SamplesStore store)
    {
        store = new SamplesStore(Path.Combine(_root, "Exemples"));
        return new SamplesController(store, () => source);
    }

    [Fact]
    public void Starts_absent_with_a_source_ready_to_install()
    {
        var local = new SamplesSource(MakeZip(), "0", false);
        var c = Controller(local, out _);
        Assert.Equal(SamplesPhase.Absent, c.Phase);
        Assert.True(c.CanInstall);
        Assert.False(c.IsBusy);
    }

    [Fact]
    public void Without_a_source_nothing_can_be_installed()
    {
        var c = Controller(null, out _);
        Assert.False(c.CanInstall);
    }

    [Fact]
    public async Task Local_install_then_remove_goes_back_to_the_initial_state()
    {
        var zip = MakeZip();
        var c = Controller(new SamplesSource(zip, Sha(zip), false), out var store);
        var phases = new List<SamplesPhase>();
        c.Changed += (_, _) => phases.Add(c.Phase);
        await c.InstallAsync();
        Assert.Equal(SamplesPhase.Installed, c.Phase);
        Assert.Equal(2, c.FileCount);
        Assert.Null(c.Error);
        Assert.Contains(SamplesPhase.Installing, phases);
        Assert.False(c.CanInstall);

        c.Remove();
        Assert.Equal(SamplesPhase.Absent, c.Phase);
        Assert.Equal(0, c.FileCount);
        Assert.False(Directory.Exists(store.Folder));
        Assert.True(c.CanInstall);   // the download button is back
    }

    [Fact]
    public async Task Remote_install_downloads_verifies_and_installs()
    {
        var zip = MakeZip();
        var bytes = File.ReadAllBytes(zip);
        var c = Controller(new SamplesSource("https://example.test/p.zip", Sha(zip), true), out _);
        var seen = new List<SamplesPhase>();
        c.Changed += (_, _) => seen.Add(c.Phase);
        await c.InstallAsync(Client(() => new HttpResponseMessage(HttpStatusCode.OK) { Content = new ByteArrayContent(bytes) }));
        Assert.Equal(SamplesPhase.Installed, c.Phase);
        Assert.Contains(SamplesPhase.Downloading, seen);
    }

    [Fact]
    public async Task A_bad_hash_is_reported_and_nothing_is_installed()
    {
        var zip = MakeZip();
        var c = Controller(new SamplesSource("https://example.test/p.zip", new string('0', 64), true), out var store);
        await c.InstallAsync(Client(() => new HttpResponseMessage(HttpStatusCode.OK) { Content = new ByteArrayContent(File.ReadAllBytes(zip)) }));
        Assert.Equal(SamplesPhase.Absent, c.Phase);
        Assert.Contains("SHA-256", c.Error);
        Assert.False(Directory.Exists(store.Folder));
        Assert.True(c.CanInstall);   // can retry
    }

    [Fact]
    public async Task No_network_is_reported_cleanly()
    {
        var c = Controller(new SamplesSource("https://example.test/p.zip", new string('a', 64), true), out _);
        await c.InstallAsync(Client(() => throw new HttpRequestException("no route")));
        Assert.Equal(SamplesPhase.Absent, c.Phase);
        Assert.Contains("connexion", c.Error);
    }

    [Fact]
    public async Task A_missing_release_says_it_is_not_published_yet()
    {
        var c = Controller(new SamplesSource("https://example.test/p.zip", new string('a', 64), true), out _);
        await c.InstallAsync(Client(() => new HttpResponseMessage(HttpStatusCode.NotFound)));
        Assert.Contains("pas encore publiés", c.Error);
    }

    [Fact]
    public async Task A_local_zip_stands_in_when_the_download_fails()
    {
        var zip = MakeZip();
        var local = new SamplesSource(zip, Sha(zip), false);
        var c = Controller(new SamplesSource("https://example.test/p.zip", new string('a', 64), true, local), out _);
        await c.InstallAsync(Client(() => new HttpResponseMessage(HttpStatusCode.NotFound)));
        Assert.Equal(SamplesPhase.Installed, c.Phase);
        Assert.Null(c.Error);
    }

    [Fact]
    public void Locate_prefers_the_download_and_keeps_the_local_zip_as_fallback()
    {
        var zip = MakeZip(SamplesStore.PackName);
        File.WriteAllText(zip + ".sha256", Sha(zip) + "  " + SamplesStore.PackName);
        var source = SamplesSources.Locate("9.9.9", _root, null, SamplesStore.DownloadUrl, SamplesStore.DownloadSha256);
        Assert.NotNull(source);
        Assert.True(source!.IsRemote);
        Assert.Equal(SamplesStore.DownloadUrl, source.Location);
        Assert.Equal(zip, source.Fallback?.Location);
        // No download configured: the local zip is the source.
        var local = SamplesSources.Locate("9.9.9", _root, null, "", "");
        Assert.False(local!.IsRemote);
    }

    [Fact]
    public void Formats_view_values_keep_their_stored_numbers()
    {
        // Settings written by the former Cards/List switch (0 and 1) still load as Detailed/Compact.
        var path = Path.Combine(_root, "s.json");
        File.WriteAllText(path, "{\"FormatsView\": 1}");
        Assert.Equal(FormatsView.Compact, AppSettings.Load(path).FormatsView);
        File.WriteAllText(path, "{\"FormatsView\": 0}");
        Assert.Equal(FormatsView.Detailed, AppSettings.Load(path).FormatsView);
    }
}
