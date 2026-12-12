using System.Reflection;

namespace WICKit.Core.Tests;

/// <summary>A copy of the fake wickit.exe in its own folder (scenario, state and log are per folder).</summary>
public sealed class FakeCli : IDisposable
{
    public FakeCli(string scenario = "ok", string? folderName = null)
    {
        var source = typeof(FakeCli).Assembly.GetCustomAttributes<AssemblyMetadataAttribute>()
            .Single(a => a.Key == "FakeCliDir").Value!;
        Root = Path.Combine(Path.GetTempPath(), "wickit-ui-tests", Guid.NewGuid().ToString("N")[..10]);
        Dir = Path.Combine(Root, folderName ?? "pkg", "tools");
        Directory.CreateDirectory(Dir);
        foreach (var f in Directory.GetFiles(source)) File.Copy(f, Path.Combine(Dir, Path.GetFileName(f)));
        Exe = Path.Combine(Dir, "wickit.exe");
        Assert.True(File.Exists(Exe), $"fake CLI not built in {source}");
        LogPath = Path.Combine(Root, "calls.log");
        File.WriteAllText(Path.Combine(Dir, "fake-scenario.txt"), scenario);
    }

    public string Root { get; }
    public string Dir { get; }
    public string Exe { get; }
    public string LogPath { get; }

    public IReadOnlyList<string> Calls => File.Exists(LogPath) ? File.ReadAllLines(LogPath) : [];

    public ProcessLauncher Launcher() => new(
        useRunas: false,
        environment: new Dictionary<string, string> { ["WICKIT_FAKE_LOG"] = LogPath, ["WICKIT_FAKE_SCENARIO"] = "", ["WICKIT_FAKE_ELEVATED"] = "0" },
        elevatedEnvironment: new Dictionary<string, string> { ["WICKIT_FAKE_ELEVATED"] = "1" })
    { TempRoot = Path.Combine(Root, "tmp"), IsElevated = false };

    public CliRunner Runner() => new(() => Exe, Launcher());

    public void Dispose()
    {
        try { Directory.Delete(Root, recursive: true); } catch (IOException) { } catch (UnauthorizedAccessException) { }
    }
}

public class RunnerTests
{
    private static readonly CliCommand InstallWeb = new(["install", "--modules", "web", "--json"], true, "web");
    private static readonly CliCommand UninstallLegacy = new(["uninstall", "--modules", "legacy", "--json"], true, "legacy");

    [Fact]
    public async Task Status_and_doctor_are_read_without_elevation()
    {
        using var fake = new FakeCli();
        var runner = fake.Runner();
        var status = await runner.GetStatusAsync();
        Assert.Equal(CliOutcome.Success, status.Outcome);
        Assert.Contains(status.Report!.Modules, m => m.Id == "web");
        Assert.Equal("Microsoft WebP Decoder", status.Report.Modules.Single(m => m.Id == "web").Formats[0].Extensions[0].WindowsDecoder);
        var doctor = await runner.GetDoctorAsync();
        Assert.Equal(CliOutcome.Success, doctor.Outcome);
        Assert.Contains(doctor.Report!.Issues, i => i.Code == "plugin_missing" && i.Message.Contains("HEVC"));
        Assert.All(fake.Calls, c => Assert.StartsWith("U ", c));
    }

    [Fact]
    public async Task Write_commands_retry_elevated_in_one_batch_after_elevation_required()
    {
        using var fake = new FakeCli();
        var progress = new List<ProgressLine>();
        var results = await fake.Runner().RunWriteAsync([InstallWeb, UninstallLegacy], new SyncProgress(progress.Add));
        Assert.Equal(2, results.Count);
        Assert.All(results, r => Assert.Equal(CliOutcome.Success, r.Outcome));
        Assert.All(results, r => Assert.True(r.Elevated));
        Assert.Contains(".jxl", results[0].Report!.Changed);
        Assert.Equal(
            ["U install --modules web --json --progress", "E install --modules web --json --progress",
             "E uninstall --modules legacy --json --progress"],
            fake.Calls);
        Assert.NotEmpty(progress);   // read back from the stderr file of the batch (or the trial)

        var status = await fake.Runner().GetStatusAsync();
        Assert.True(status.Report!.Modules.Single(m => m.Id == "web").Installed);
    }

    [Fact]
    public async Task Commands_that_do_not_need_elevation_run_directly()
    {
        using var fake = new FakeCli("noelevation");
        var results = await fake.Runner().RunWriteAsync([InstallWeb]);
        Assert.True(Assert.Single(results).Success);
        Assert.False(results[0].Elevated);
        Assert.Equal(["U install --modules web --json"], fake.Calls);
    }

    [Fact]
    public async Task Failure_reports_the_cli_message_and_stops_the_batch()
    {
        using var fake = new FakeCli("fail");
        var results = await fake.Runner().RunWriteAsync([InstallWeb, UninstallLegacy]);
        var r = Assert.Single(results);
        Assert.Equal(CliOutcome.Failed, r.Outcome);
        Assert.Equal("registration_failed", r.ErrorCode);
        Assert.Equal("Échec simulé de l'enregistrement.", r.Message);
        var (ok, title, _) = Messages.Summarize(results);
        Assert.False(ok);
        Assert.Equal("Échec", title);
    }

    [Theory]
    [InlineData("malformed", CliOutcome.MalformedOutput)]
    [InlineData("empty", CliOutcome.Crashed)]
    [InlineData("crash", CliOutcome.Crashed)]
    [InlineData("badargs", CliOutcome.BadArguments)]
    public async Task Broken_outputs_are_reported_not_thrown(string scenario, CliOutcome expected)
    {
        using var fake = new FakeCli(scenario);
        var status = await fake.Runner().GetStatusAsync();
        Assert.Equal(expected, status.Outcome);
        Assert.Null(status.Report);
        Assert.False(string.IsNullOrWhiteSpace(status.Message));
        var write = await fake.Runner().RunWriteAsync([InstallWeb]);
        Assert.Equal(expected, Assert.Single(write).Outcome);
        if (scenario == "crash") Assert.Contains("simulated crash", status.Message);
    }

    [Fact]
    public async Task Elevated_batch_with_broken_output_is_reported()
    {
        using var fake = new FakeCli("ok");
        // The trial (non elevated) asks for elevation; the elevated run then prints broken JSON.
        var launcher = new ProcessLauncher(false,
            new Dictionary<string, string> { ["WICKIT_FAKE_LOG"] = fake.LogPath, ["WICKIT_FAKE_ELEVATED"] = "0" },
            new Dictionary<string, string> { ["WICKIT_FAKE_ELEVATED"] = "1", ["WICKIT_FAKE_SCENARIO"] = "malformed" })
        { TempRoot = Path.Combine(fake.Root, "tmp"), IsElevated = false };
        var results = await new CliRunner(() => fake.Exe, launcher).RunWriteAsync([InstallWeb, UninstallLegacy]);
        var r = Assert.Single(results);   // stops at the first broken result
        Assert.Equal(CliOutcome.MalformedOutput, r.Outcome);
        Assert.True(r.Elevated);
        Assert.Equal(0, r.ExitCode);
    }

    [Fact]
    public async Task Missing_cli_is_reported()
    {
        var runner = new CliRunner(() => null, new ProcessLauncher(false) { IsElevated = false });
        var status = await runner.GetStatusAsync();
        Assert.Equal(CliOutcome.CliMissing, status.Outcome);
        Assert.Equal(Messages.CliMissing, status.Message);
        var write = await new CliRunner(() => @"C:\nowhere\wickit.exe", new ProcessLauncher(false) { IsElevated = false }).RunWriteAsync([InstallWeb]);
        Assert.Equal(CliOutcome.CliMissing, Assert.Single(write).Outcome);
    }

    [Fact]
    public async Task Refused_uac_prompt_is_reported()
    {
        var exe = typeof(RunnerTests).Assembly.Location;   // any existing file
        var runner = new CliRunner(() => exe, new RefusingLauncher());
        var results = await runner.RunWriteAsync([InstallWeb]);
        var r = Assert.Single(results);
        Assert.Equal(CliOutcome.ElevationRefused, r.Outcome);
        Assert.Equal("Autorisation administrateur refusée : aucune modification n'a été faite.", r.Message);
        Assert.Equal("Opération annulée", Messages.Summarize(results).Title);
    }

    [Fact]
    public async Task Paths_cmd_would_expand_are_refused_for_elevated_runs()
    {
        using var fake = new FakeCli("ok", folderName: "pkg%PATH%");
        var results = await fake.Runner().RunWriteAsync([InstallWeb]);
        var r = Assert.Single(results);
        Assert.Equal(CliOutcome.LaunchFailed, r.Outcome);
        Assert.Contains("%", r.Message);
    }

    [Fact]
    public async Task Paths_with_spaces_and_accents_work_elevated()
    {
        using var fake = new FakeCli("ok", folderName: "Paquet d'été (x64) & co");
        var results = await fake.Runner().RunWriteAsync([InstallWeb]);
        Assert.True(Assert.Single(results).Success, results[0].Message);
        Assert.True(results[0].Elevated);
    }

    [Fact]
    public async Task Runtime_install_passes_the_package_folder()
    {
        using var fake = new FakeCli();
        var pkg = CliLocator.PackageDirectoryOf(fake.Exe);
        var results = await fake.Runner().RunWriteAsync(
            [new CliCommand(["runtime", "install", "--from", pkg, "--json"], true, "runtime")]);
        Assert.True(Assert.Single(results).Success, results[0].Message);
        Assert.Equal(Path.GetDirectoryName(fake.Dir), pkg);
        Assert.True((await fake.Runner().GetStatusAsync()).Report!.Runtime.Installed);
    }

    [Fact]
    public void Batch_command_line_chains_on_success_and_quotes_paths()
    {
        var line = ProcessLauncher.BuildBatchCommandLine(@"C:\a b\wickit.exe",
            [["uninstall", "--modules", "web", "--json"], ["install", "--modules", "heif", "--ext", "+.avif,-.heic", "--json"]],
            [(@"C:\t\o0", @"C:\t\e0", @"C:\t\c0"), (@"C:\t\o1", @"C:\t\e1", @"C:\t\c1")]);
        Assert.Equal(
            "/d /v:on /s /c \"(\"C:\\a b\\wickit.exe\" uninstall --modules web --json 1>\"C:\\t\\o0\" 2>\"C:\\t\\e0\") & >\"C:\\t\\c0\" echo !errorlevel!"
            + " & if !errorlevel! equ 0 ((\"C:\\a b\\wickit.exe\" install --modules heif --ext +.avif,-.heic --json 1>\"C:\\t\\o1\" 2>\"C:\\t\\e1\") & >\"C:\\t\\c1\" echo !errorlevel!)\"",
            line);
    }

    private sealed class SyncProgress(Action<ProgressLine> action) : IProgress<ProgressLine>
    {
        private readonly object _lock = new();
        public void Report(ProgressLine value) { lock (_lock) action(value); }
    }

    private sealed class RefusingLauncher : IProcessLauncher
    {
        public bool IsElevated => false;
        public Task<RawRun> RunAsync(string exe, IReadOnlyList<string> args, IProgress<ProgressLine>? progress, CancellationToken ct) =>
            Task.FromResult(new RawRun(1, """{"schema":1,"ok":false,"error":"elevation_required","changed":[]}""", ""));
        public Task<IReadOnlyList<RawRun>> RunElevatedAsync(string exe, IReadOnlyList<IReadOnlyList<string>> batch,
            IProgress<ProgressLine>? progress, CancellationToken ct) => throw new ElevationRefusedException();
    }
}

public class LocatorAndMiscTests
{
    [Fact]
    public void Locator_prefers_configured_path_then_app_folder_then_package_then_runtime()
    {
        var root = Path.Combine(Path.GetTempPath(), "wickit-ui-loc-" + Guid.NewGuid().ToString("N")[..8]);
        var app = Path.Combine(root, "package", "app");
        var tools = Path.Combine(root, "package", "tools");
        var pf = Path.Combine(root, "pf");
        Directory.CreateDirectory(app); Directory.CreateDirectory(tools); Directory.CreateDirectory(Path.Combine(pf, "WICKit"));
        try
        {
            Assert.Null(CliLocator.Locate(null, app, pf));
            // The runtime root holds the installed app (WICKit.exe), never the CLI: not a candidate.
            File.WriteAllText(Path.Combine(pf, "WICKit", "wickit.exe"), "");
            Assert.Null(CliLocator.Locate(null, app, pf));
            Directory.CreateDirectory(Path.Combine(pf, "WICKit", "tools"));
            File.WriteAllText(Path.Combine(pf, "WICKit", "tools", "wickit.exe"), "");
            Assert.Equal(Path.Combine(pf, "WICKit", "tools", "wickit.exe"), CliLocator.Locate(null, app, pf));
            File.WriteAllText(Path.Combine(tools, "wickit.exe"), "");
            Assert.Equal(Path.Combine(tools, "wickit.exe"), CliLocator.Locate(null, app, pf));
            File.WriteAllText(Path.Combine(app, "wickit.exe"), "");
            Assert.Equal(Path.Combine(app, "wickit.exe"), CliLocator.Locate(null, app, pf));
            Assert.Null(CliLocator.Locate(Path.Combine(root, "missing.exe"), app, pf));
            // The app is WICKit.exe: "<app>\wickit.exe" may be the app itself, never started as the CLI.
            var self = Path.Combine(app, "WICKit.exe");
            Assert.Equal(Path.Combine(tools, "wickit.exe"), CliLocator.Locate(null, app, pf, self));
            Assert.Null(CliLocator.Locate(self, app, pf, self));
            Assert.Equal(Path.Combine(tools, "wickit.exe"), CliLocator.Locate(Path.Combine(tools, "wickit.exe"), app, pf));

            Assert.Equal(Path.Combine(root, "package"), CliLocator.PackageDirectoryOf(Path.Combine(tools, "wickit.exe")));
            Assert.Equal(app, CliLocator.PackageDirectoryOf(Path.Combine(app, "wickit.exe")));
            Assert.True(CliLocator.IsInRuntimeFolder(Path.Combine(pf, "WICKit", "wickit.exe"), Path.Combine(pf, "WICKit")));
            Assert.False(CliLocator.IsInRuntimeFolder(Path.Combine(tools, "wickit.exe"), Path.Combine(pf, "WICKit")));
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    [Fact]
    public void Notices_table_of_the_repository_is_parsed()
    {
        var repo = typeof(LocatorAndMiscTests).Assembly.GetCustomAttributes<AssemblyMetadataAttribute>()
            .Single(a => a.Key == "RepoRoot").Value!;
        var (entries, paragraphs) = ThirdPartyNotices.Parse(File.ReadAllText(Path.Combine(repo, ThirdPartyNotices.FileName)));
        Assert.True(entries.Count > 10);
        Assert.Contains(entries, e => e.Component.StartsWith("libwebp") && e.Licence == "BSD-3-Clause");
        Assert.DoesNotContain(entries, e => e.Component == "Composant" || e.Component.StartsWith("---"));
        Assert.All(entries, e => Assert.DoesNotContain("`", e.Usage));
        Assert.NotEmpty(paragraphs);
    }

    [Fact]
    public void Settings_round_trip_and_survive_a_corrupt_file()
    {
        var path = Path.Combine(Path.GetTempPath(), "wickit-ui-settings-" + Guid.NewGuid().ToString("N")[..8] + ".json");
        try
        {
            new AppSettings { CliPath = @"C:\x\wickit.exe", Theme = ThemeChoice.Dark }.Save(path);
            var s = AppSettings.Load(path);
            Assert.Equal(@"C:\x\wickit.exe", s.CliPath);
            Assert.Equal(ThemeChoice.Dark, s.Theme);
            File.WriteAllText(path, "{ broken");
            Assert.Equal(ThemeChoice.System, AppSettings.Load(path).Theme);
        }
        finally
        {
            File.Delete(path);
        }
    }

    [Fact]
    public void Summary_lists_changed_extensions()
    {
        var cmd = new CliCommand(["install"], true, "x");
        var ok = new CliResult<CommandReport>
        {
            Command = cmd, Outcome = CliOutcome.Success,
            Report = new CommandReport { Schema = 1, Ok = true, Changed = [".webp", ".jxl"] },
        };
        var (success, title, text) = Messages.Summarize([ok]);
        Assert.True(success);
        Assert.Equal("Modifications appliquées", title);
        Assert.Equal("2 extensions modifiées : .webp, .jxl.", text);
    }

    [Fact]
    public void Doctor_issues_get_an_explanation()
    {
        Assert.Contains("plugin", Messages.ExplainIssue(new DoctorIssue { Code = "plugin_missing", Severity = "warning" }));
        Assert.False(string.IsNullOrWhiteSpace(Messages.ExplainIssue(new DoctorIssue { Code = "zzz", Severity = "error" })));
    }
}
