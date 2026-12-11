namespace OmniCodec.Core.Tests;

public sealed class InstallModesTests
{
    [Fact]
    public void Runtime_install_portable_and_installer()
    {
        var p = InstallCommands.RuntimeInstall(@"C:\t\pkg", InstallMode.Portable, @"C:\dl\OmniCodec.exe");
        Assert.Equal(["runtime", "install", "--from", @"C:\t\pkg", "--json"], p.Args);
        Assert.True(p.RequiresElevation);
        var i = InstallCommands.RuntimeInstall(@"C:\t\pkg", InstallMode.Installer, @"C:\dl\OmniCodec.exe");
        Assert.Equal(["runtime", "install", "--from", @"C:\t\pkg", "--app", @"C:\dl\OmniCodec.exe", "--json"], i.Args);
        Assert.Throws<ArgumentException>(() => InstallCommands.RuntimeInstall("p", InstallMode.Installer, null));
    }

    [Theory]
    [InlineData("installer", InstallMode.Installer)]
    [InlineData("Portable", InstallMode.Portable)]
    [InlineData(null, null)]
    [InlineData("other", null)]
    public void Parses_mode(string? text, InstallMode? expected) => Assert.Equal(expected, InstallCommands.ParseMode(text));

    [Fact]
    public void Silent_detection() =>
        Assert.True(SilentRequest.IsRequested(["--INSTALL", "--silent"]) && !SilentRequest.IsRequested(["--silent"]));

    [Fact]
    public void Silent_installer_with_modules_and_ext()
    {
        var r = SilentRequest.Parse(["--install", "--silent", "--modules", "heif, web", "--ext", "+.jxl,-.flif"]);
        Assert.Equal(InstallMode.Installer, r.Mode);
        Assert.Equal(["heif", "web"], r.Modules);
        Assert.Equal(["+.jxl", "-.flif"], r.Extensions);
        var cmds = r.Commands(@"C:\t\pkg", @"C:\dl\OmniCodec.exe");
        Assert.Equal(2, cmds.Count);
        Assert.Contains("--app", cmds[0].Args);
        Assert.Equal(["install", "--modules", "heif,web", "--ext", "+.jxl,-.flif", "--json"], cmds[1].Args);
        Assert.All(cmds, c => Assert.True(c.RequiresElevation));
    }

    [Fact]
    public void Silent_portable_default_selection()
    {
        var r = SilentRequest.Parse(["--install", "--portable", "--silent"]);
        Assert.Equal(InstallMode.Portable, r.Mode);
        var cmds = r.Commands("pkg", "app.exe");
        Assert.DoesNotContain("--app", cmds[0].Args);
        Assert.Equal(["install", "--json"], cmds[1].Args);
    }

    [Theory]
    [InlineData("--install")]                                  // no --silent
    [InlineData("--silent")]                                   // no --install
    [InlineData("--install", "--silent", "--modules")]         // missing value
    [InlineData("--install", "--silent", "--modules", "--ext")]
    [InlineData("--install", "--silent", "--frob")]
    [InlineData("--install", "--silent", "--modules", "he if")]
    [InlineData("--install", "--silent", "--modules", "a;calc")]
    [InlineData("--install", "--silent", "--ext", "+.jx\"l")]
    public void Silent_refuses(params string[] args) =>
        Assert.Throws<ArgumentException>(() => SilentRequest.Parse(args));
}
