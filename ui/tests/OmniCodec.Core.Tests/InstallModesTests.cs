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

public sealed class WelcomePlanTests
{
    private const string Pkg = @"C:\pkg", App = @"C:\Users\x\Downloads\OmniCodec.exe";

    [Fact]
    public void Portable_and_skip_changes_nothing_and_asks_nothing()
    {
        var plan = new WelcomePlan(InstallMode.Portable, false);
        Assert.False(plan.NeedsElevation);
        Assert.Empty(plan.Commands(Pkg, App));
        Assert.Contains("Rien ne change", plan.Changes(App)[0]);
    }

    [Fact]
    public void Installer_without_formats_copies_only()
    {
        var plan = new WelcomePlan(InstallMode.Installer, false);
        var cmd = Assert.Single(plan.Commands(Pkg, App));
        Assert.Equal(["runtime", "install", "--from", Pkg, "--app", App, "--json"], cmd.Args);
        Assert.Contains(plan.Changes(App), l => l.Contains("menu Démarrer"));
        Assert.Contains(plan.Changes(App), l => l.Contains("Aucun format"));
    }

    [Fact]
    public void Portable_with_formats_is_one_batch_and_says_Program_Files_and_Apps_entry()
    {
        var plan = new WelcomePlan(InstallMode.Portable, true);
        var cmds = plan.Commands(Pkg, App);
        Assert.Equal(2, cmds.Count);
        Assert.DoesNotContain("--app", cmds[0].Args);
        Assert.Equal(["install", "--json"], cmds[1].Args);
        Assert.All(cmds, c => Assert.True(c.RequiresElevation));
        var text = string.Join("\n", plan.Changes(App));
        Assert.Contains(@"C:\Program Files\OmniCodec", text);
        Assert.Contains("Paramètres › Applications", text);
        Assert.Contains("tout désinstaller", text);
    }

    [Fact]
    public void Installer_with_formats_matches_the_silent_mode()
    {
        var plan = new WelcomePlan(InstallMode.Installer, true);
        var silent = new SilentRequest(InstallMode.Installer, [], []).Commands(Pkg, App);
        Assert.Equal(silent.Select(c => c.Args), plan.Commands(Pkg, App).Select(c => c.Args));
    }

    [Theory]
    [InlineData("installer", "0.1.0", "0.3.0", true)]
    [InlineData("installer", "0.3.0", "0.3.0+other", false)]
    [InlineData("installer", "0.4.0", "0.3.0", false)]
    [InlineData("installer", "0.3.0-beta", "0.3.0", true)]
    [InlineData("portable", "0.1.0", "0.3.0", false)]
    [InlineData("installer", "0.1.0", null, false)]
    public void Update_replaces_the_app_only_with_a_newer_exe_in_Installer_mode(string mode, string installed, string? exe, bool replaces)
    {
        var cmd = InstallCommands.Update(Pkg, mode, installed, exe, App);
        Assert.Equal(replaces, cmd.Args.Contains("--app"));
        Assert.Equal(["runtime", "install"], cmd.Args.Take(2));
    }
}

public sealed class VersionSourceTests
{
    [Fact]
    public void CMake_vcpkg_and_registration_header_agree_with_the_app_version()
    {
        var dir = new DirectoryInfo(AppContext.BaseDirectory);
        while (dir is not null && !File.Exists(Path.Combine(dir.FullName, "CMakeLists.txt"))) dir = dir.Parent;
        Assert.NotNull(dir);
        var cmake = File.ReadAllText(Path.Combine(dir!.FullName, "CMakeLists.txt"));
        var version = System.Text.RegularExpressions.Regex.Match(cmake, @"project\(OmniCodec\s+VERSION\s+(\d+\.\d+\.\d+)").Groups[1].Value;
        Assert.NotEmpty(version);
        Assert.Contains($"\"version\": \"{version}\"", File.ReadAllText(Path.Combine(dir.FullName, "vcpkg.json")));
        Assert.Contains($"L\"{version}.0\"", File.ReadAllText(Path.Combine(dir.FullName, "core", "include", "omni", "core", "registration.h")));
        var app = typeof(OmniCodec.Core.VersionText).Assembly.GetCustomAttributes(typeof(System.Reflection.AssemblyInformationalVersionAttribute), false)
            .OfType<System.Reflection.AssemblyInformationalVersionAttribute>().Single().InformationalVersion.Split('+')[0];
        Assert.Equal(version, app);
    }
}
