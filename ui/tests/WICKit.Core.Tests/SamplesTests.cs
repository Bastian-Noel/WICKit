using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;

namespace WICKit.Core.Tests;

public sealed class SamplesTests : IDisposable
{
    private readonly string _root = Path.Combine(Path.GetTempPath(), "wickit-ui-tests", "samples-" + Guid.NewGuid().ToString("N")[..10]);
    private readonly SamplesStore _store;

    public SamplesTests()
    {
        Directory.CreateDirectory(_root);
        _store = new SamplesStore(Path.Combine(_root, "Exemples"));
    }

    public void Dispose() { try { Directory.Delete(_root, true); } catch (IOException) { } }

    private static MemoryStream Zip(params (string Name, string Content)[] entries)
    {
        var ms = new MemoryStream();
        using (var zip = new ZipArchive(ms, ZipArchiveMode.Create, leaveOpen: true))
            foreach (var (name, content) in entries)
            {
                using var w = zip.CreateEntry(name).Open();
                w.Write(Encoding.ASCII.GetBytes(content));
            }
        ms.Position = 0;
        return ms;
    }

    private static string Sha(MemoryStream s) => Convert.ToHexString(SHA256.HashData(s.ToArray()));

    [Fact]
    public void Installs_and_reports_state()
    {
        Assert.Equal(new SamplesState(false, 0), _store.GetState());
        var zip = Zip(("TGA - Truevision.tga", "a"), ("WEBP - WebP.webp", "b"), ("manifest.json", "[]"));
        _store.Install(zip, Sha(zip));
        Assert.Equal(new SamplesState(true, 2), _store.GetState());
        Assert.True(File.Exists(Path.Combine(_store.Folder, "TGA - Truevision.tga")));
    }

    [Fact]
    public void Wrong_hash_installs_nothing()
    {
        var zip = Zip(("a.tga", "a"));
        Assert.Throws<SamplesHashMismatchException>(() => _store.Install(zip, new string('0', 64)));
        Assert.False(Directory.Exists(_store.Folder));
    }

    [Theory]
    [InlineData("../evil.tga")]
    [InlineData("sub/evil.tga")]
    [InlineData("sub\\evil.tga")]
    [InlineData("C:evil.tga")]
    [InlineData("a.tga:stream")]
    [InlineData("run.exe")]
    [InlineData("noext")]
    [InlineData("a..tga")]
    public void Malicious_names_are_refused(string name)
    {
        var zip = Zip(("ok.tga", "x"), (name, "y"));
        Assert.Throws<InvalidDataException>(() => _store.Install(zip));
        Assert.False(Directory.Exists(_store.Folder));
        Assert.Empty(Directory.GetDirectories(_root));
    }

    [Fact]
    public void Zip_without_image_is_refused()
    {
        Assert.Throws<InvalidDataException>(() => _store.Install(Zip(("manifest.json", "[]"))));
    }

    [Fact]
    public void Failed_install_keeps_previous_samples()
    {
        _store.Install(Zip(("old.tga", "x")));
        Assert.Throws<InvalidDataException>(() => _store.Install(Zip(("new.tga", "x"), ("../bad.tga", "y"))));
        Assert.True(File.Exists(Path.Combine(_store.Folder, "old.tga")));
        Assert.Single(Directory.GetDirectories(_root));
    }

    [Fact]
    public void Install_replaces_previous_samples()
    {
        _store.Install(Zip(("old.tga", "x")));
        _store.Install(Zip(("new.webp", "x")));
        Assert.False(File.Exists(Path.Combine(_store.Folder, "old.tga")));
        Assert.Equal(new SamplesState(true, 1), _store.GetState());
        Assert.Single(Directory.GetDirectories(_root));
    }

    [Fact]
    public void Remove_deletes_the_folder()
    {
        _store.Install(Zip(("a.tga", "x")));
        _store.Remove();
        Assert.Equal(new SamplesState(false, 0), _store.GetState());
        _store.Remove();   // nothing left: no error
    }

    [Fact]
    public void Download_points_at_the_github_release_with_a_valid_hash()
    {
        Assert.Equal("https://github.com/Bastian-Noel/WICKit/releases/download/samples-1/wickit-samples-1.zip", SamplesStore.DownloadUrl);
        Assert.EndsWith("/" + SamplesStore.PackName, SamplesStore.DownloadUrl);
        Assert.Equal(64, SamplesStore.DownloadSha256.Length);
        Assert.True(SamplesStore.DownloadAvailable);
    }

    [Fact]
    public async Task Download_requires_https_and_a_hash()
    {
        await Assert.ThrowsAsync<InvalidDataException>(() => _store.DownloadAndInstallAsync("http://x/a.zip", new string('0', 64), null, default));
        await Assert.ThrowsAsync<InvalidDataException>(() => _store.DownloadAndInstallAsync("https://x/a.zip", "", null, default));
    }
}

public sealed class SamplesProgressTests : IDisposable
{
    private readonly string _root = Path.Combine(Path.GetTempPath(), "wickit-ui-tests", "sp-" + Guid.NewGuid().ToString("N")[..10]);
    public SamplesProgressTests() => Directory.CreateDirectory(_root);
    public void Dispose() { try { Directory.Delete(_root, true); } catch (IOException) { } }

    private sealed class Sync(Action<double> a) : IProgress<double> { public void Report(double v) => a(v); }

    [Fact]
    public async Task Installs_a_local_source_and_reports_progress_up_to_one()
    {
        var zipPath = Path.Combine(_root, "exemples-1.0.0.zip");
        using (var zip = ZipFile.Open(zipPath, ZipArchiveMode.Create))
            foreach (var n in new[] { "a.tga", "b.webp" })
                using (var w = zip.CreateEntry(n).Open()) w.Write(new byte[1000]);
        var sha = Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(zipPath)));
        var store = new SamplesStore(Path.Combine(_root, "Exemples"));
        var seen = new List<double>();
        await store.InstallFromSourceAsync(new SamplesSource(zipPath, sha, false), new Sync(seen.Add));
        Assert.Equal(2, store.GetState().FileCount);
        Assert.Equal(1.0, seen.Max());
        Assert.Equal(seen.OrderBy(x => x), seen);
    }

    [Fact]
    public async Task A_wrong_hash_in_the_source_installs_nothing()
    {
        var zipPath = Path.Combine(_root, "e.zip");
        using (var zip = ZipFile.Open(zipPath, ZipArchiveMode.Create))
            using (var w = zip.CreateEntry("a.tga").Open()) w.Write(new byte[10]);
        var store = new SamplesStore(Path.Combine(_root, "Exemples"));
        await Assert.ThrowsAsync<SamplesHashMismatchException>(() => store.InstallFromSourceAsync(new SamplesSource(zipPath, new string('0', 64), false)));
        Assert.False(Directory.Exists(store.Folder));
    }
}
