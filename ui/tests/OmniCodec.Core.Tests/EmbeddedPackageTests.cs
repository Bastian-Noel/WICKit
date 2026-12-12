using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace OmniCodec.Core.Tests;

public sealed class EmbeddedPackageTests : IDisposable
{
    private readonly string _root = Path.Combine(Path.GetTempPath(), "omni-ui-tests", "pkg-" + Guid.NewGuid().ToString("N")[..10]);

    public EmbeddedPackageTests() => Directory.CreateDirectory(_root);

    public void Dispose() => EmbeddedPackage.TryDelete(_root);

    private static readonly Dictionary<string, byte[]> Files = new()
    {
        ["tools/omnicodec.exe"] = Encoding.ASCII.GetBytes("MZ fake cli"),
        ["modules/img_raw.dll"] = Encoding.ASCII.GetBytes("MZ fake raw module"),
        ["modules/heif-ffmpegdec.dll"] = new byte[5000],
    };

    private static string Sha(byte[] data) => Convert.ToHexString(SHA256.HashData(data));

    private static PackageManifest Manifest(IReadOnlyDictionary<string, byte[]> files) =>
        new("0.3.0", files.ToDictionary(kv => kv.Key, kv => Sha(kv.Value)));

    private static MemoryStream Zip(IEnumerable<KeyValuePair<string, byte[]>> entries)
    {
        var ms = new MemoryStream();
        using (var zip = new ZipArchive(ms, ZipArchiveMode.Create, leaveOpen: true))
        {
            foreach (var (name, data) in entries)
            {
                using var s = zip.CreateEntry(name).Open();
                s.Write(data);
            }
        }
        ms.Position = 0;
        return ms;
    }

    [Fact]
    public void Extracts_checks_and_deletes()
    {
        string dir;
        using (var pkg = EmbeddedPackage.Extract(Zip(Files), Manifest(Files), _root))
        {
            dir = pkg.Directory;
            Assert.StartsWith(_root, dir);
            Assert.True(File.Exists(pkg.CliPath));
            Assert.Equal(Files["modules/img_raw.dll"], File.ReadAllBytes(Path.Combine(dir, "modules", "img_raw.dll")));
            Assert.Equal(dir, CliLocator.PackageDirectoryOf(pkg.CliPath));
            Assert.True(pkg.Verify());
        }
        Assert.False(Directory.Exists(dir));
    }

    [Fact]
    public void Leftovers_are_deleted_but_not_a_folder_in_use()
    {
        var leftover = Path.Combine(_root, EmbeddedPackage.FolderPrefix + "OLD");
        Directory.CreateDirectory(Path.Combine(leftover, "tools"));
        File.WriteAllText(Path.Combine(leftover, "tools", "omnicodec.exe"), "MZ");
        File.WriteAllText(Path.Combine(leftover, EmbeddedPackage.LockFile), ""); // lock file of a crashed run
        using var live = EmbeddedPackage.Extract(Zip(Files), Manifest(Files), _root);
        var unrelated = Path.Combine(_root, "keep-me");
        Directory.CreateDirectory(unrelated);

        Assert.Equal(1, EmbeddedPackage.DeleteLeftovers(_root));
        Assert.False(Directory.Exists(leftover));
        Assert.True(Directory.Exists(live.Directory));
        Assert.True(live.Verify());
        Assert.True(Directory.Exists(unrelated));
    }

    [Fact]
    public void Each_extraction_gets_its_own_folder()
    {
        using var a = EmbeddedPackage.Extract(Zip(Files), Manifest(Files), _root);
        using var b = EmbeddedPackage.Extract(Zip(Files), Manifest(Files), _root);
        Assert.NotEqual(a.Directory, b.Directory);
    }

    [Fact]
    public void Verify_detects_a_changed_or_added_file()
    {
        using var pkg = EmbeddedPackage.Extract(Zip(Files), Manifest(Files), _root);
        File.WriteAllText(Path.Combine(pkg.Directory, "modules", "evil.dll"), "x");
        Assert.False(pkg.Verify());
        File.Delete(Path.Combine(pkg.Directory, "modules", "evil.dll"));
        Assert.True(pkg.Verify());
        File.WriteAllText(pkg.CliPath, "MZ replaced");
        Assert.False(pkg.Verify());
    }

    [Theory]
    [InlineData("tools/../evil.exe")]
    [InlineData("../evil.exe")]
    [InlineData("/tools/omnicodec.exe")]
    [InlineData("C:/Windows/evil.dll")]
    [InlineData("other/readme.txt")]
    [InlineData("modules/a.dll:stream")]
    [InlineData("modules/./a.dll")]
    [InlineData("modules/a.dll.")]
    public void Refuses_bad_names(string name)
    {
        var files = new Dictionary<string, byte[]>(Files) { [name] = [1, 2, 3] };
        var manifest = new PackageManifest("0.3.0", files.ToDictionary(kv => kv.Key, kv => Sha(kv.Value)));
        Assert.Throws<InvalidDataException>(() => EmbeddedPackage.Extract(Zip(files), manifest, _root));
        Assert.Empty(Directory.GetDirectories(_root));
    }

    [Fact]
    public void Refuses_a_file_missing_from_the_manifest()
    {
        var files = new Dictionary<string, byte[]>(Files) { ["modules/extra.dll"] = [1] };
        var ex = Assert.Throws<InvalidDataException>(() => EmbeddedPackage.Extract(Zip(files), Manifest(Files), _root));
        Assert.Contains("extra.dll", ex.Message);
        Assert.Empty(Directory.GetDirectories(_root));
    }

    [Fact]
    public void Refuses_a_file_missing_from_the_zip()
    {
        var zipFiles = Files.Where(kv => kv.Key != "modules/img_raw.dll");
        var ex = Assert.Throws<InvalidDataException>(() => EmbeddedPackage.Extract(Zip(zipFiles), Manifest(Files), _root));
        Assert.Contains("img_raw.dll", ex.Message);
        Assert.Empty(Directory.GetDirectories(_root));
    }

    [Fact]
    public void Refuses_a_wrong_hash()
    {
        var manifest = Manifest(Files) with
        {
            Files = Manifest(Files).Files.ToDictionary(kv => kv.Key,
                kv => kv.Key == "tools/omnicodec.exe" ? new string('0', 64) : kv.Value)
        };
        Assert.Throws<InvalidDataException>(() => EmbeddedPackage.Extract(Zip(Files), manifest, _root));
        Assert.Empty(Directory.GetDirectories(_root));
    }

    [Fact]
    public void Manifest_round_trip_and_checks()
    {
        var json = JsonSerializer.Serialize(Manifest(Files));
        var parsed = EmbeddedPackage.ParseManifest(new MemoryStream(Encoding.UTF8.GetBytes(json)));
        Assert.Equal("0.3.0", parsed.Version);
        Assert.Equal(3, parsed.Files.Count);

        Assert.Throws<InvalidDataException>(() => EmbeddedPackage.ParseManifest(new MemoryStream(
            Encoding.UTF8.GetBytes("""{"version":"1.0","files":{"modules/a.dll":"00"}}"""))));
        Assert.Throws<InvalidDataException>(() => EmbeddedPackage.ParseManifest(new MemoryStream(Encoding.UTF8.GetBytes(
            """{"version":"1.0","files":{"modules/a.dll":"0000000000000000000000000000000000000000000000000000000000000000"}}"""))));
    }

    [Fact]
    public void No_package_in_a_development_build() =>
        Assert.Null(EmbeddedPackage.ReadManifest(typeof(EmbeddedPackage).Assembly));
}

public sealed class VersionTextTests
{
    [Theory]
    [InlineData("0.3.0", "0.3.0", 0)]
    [InlineData("0.3", "0.3.0.0", 0)]
    [InlineData("0.10.0", "0.9.9", 1)]
    [InlineData("0.3.0", "1.0.0", -1)]
    [InlineData("1.2.0-beta", "1.2.0", -1)]
    [InlineData("1.2.0-beta.2", "1.2.0-beta.10", -1)]
    [InlineData("1.2.0-alpha", "1.2.0-beta", -1)]
    [InlineData("0.3.0+abc", "0.3.0+def", 0)]
    [InlineData("0.3.0+999", "0.3.0", 0)]
    [InlineData("2", "1.9", 1)]
    public void Compares(string a, string b, int sign) => Assert.Equal(sign, Math.Sign(VersionText.Compare(a, b)!.Value));

    [Theory]
    [InlineData(null, "1.0")]
    [InlineData("abc", "1.0")]
    [InlineData("1.0", "")]
    public void Unreadable_is_null(string? a, string? b) => Assert.Null(VersionText.Compare(a, b));

    [Theory]
    [InlineData(null, true, "1.0", PackageVsRuntime.Unknown)]
    [InlineData("1.0", false, null, PackageVsRuntime.NotInstalled)]
    [InlineData("1.0", true, "1.0.0", PackageVsRuntime.Same)]
    [InlineData("1.1", true, "1.0", PackageVsRuntime.Newer)]
    [InlineData("1.0", true, "1.1", PackageVsRuntime.Older)]
    [InlineData("1.0", true, null, PackageVsRuntime.Unknown)]
    public void Classifies(string? pkg, bool installed, string? runtime, PackageVsRuntime expected) =>
        Assert.Equal(expected, VersionText.Classify(pkg, installed, runtime));
}
