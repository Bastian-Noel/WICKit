using System.Text.Json;

namespace OmniCodec.Core.Tests;

public class FetchContractTests
{
    [Fact]
    public void Status_parses_update_flags_and_other_installs()
    {
        const string json = """
        { "schema": 1, "version": "0.4.0",
          "runtime": { "installed": true, "path": "C:\\Program Files\\OmniCodec", "version": "0.3.0",
                       "update_available": true, "running_from_runtime": false },
          "other_installs": [
            { "kind": "previous", "install_dir": "D:\\Old", "install_json": true, "runtime_version": "0.2.0",
              "modules": ["heif"], "extensions": [".heic"], "dlls": ["D:\\Old\\img_heif.dll"], "dlls_present": true },
            { "kind": "orphan", "install_dir": "D:\\Gone", "install_json": false, "runtime_version": null,
              "modules": ["web"], "extensions": [".webp"], "dlls": [], "dlls_present": false } ],
          "modules": [] }
        """;
        var s = CliJson.ParseStatus(json).Value!;
        Assert.True(s.Runtime.UpdateAvailable);
        Assert.False(s.Runtime.RunningFromRuntime);
        Assert.Equal(2, s.OtherInstalls.Count);
        var prev = s.OtherInstalls[0];
        Assert.True(prev.IsPrevious);
        Assert.Equal(@"D:\Old", prev.InstallDir);
        Assert.True(prev.InstallJson);
        Assert.Equal("0.2.0", prev.RuntimeVersion);
        Assert.Equal([".heic"], prev.Extensions);
        Assert.True(s.OtherInstalls[1].IsOrphan);
        Assert.False(s.OtherInstalls[1].DllsPresent);
    }

    [Fact]
    public void Older_status_without_the_new_fields_still_parses()
    {
        var s = CliJson.ParseStatus("""{ "schema": 1, "runtime": { "installed": false }, "modules": [] }""").Value!;
        Assert.False(s.Runtime.UpdateAvailable);
        Assert.Empty(s.OtherInstalls);
    }

    [Fact]
    public void Install_json_given_as_a_path_string_is_tolerated()
    {
        var s = CliJson.ParseStatus("""
            { "schema": 1, "modules": [], "other_installs": [ { "kind": "previous", "install_json": "D:\\Old\\install.json", "dlls_present": null } ] }
            """).Value!;
        Assert.True(s.OtherInstalls[0].InstallJson);
        Assert.False(s.OtherInstalls[0].DllsPresent);
    }

    [Fact]
    public void Fetch_list_and_result_parse()
    {
        var list = CliJson.ParseFetchList("""
            { "schema": 1, "ok": true, "sdks": [ { "id": "ghostscript", "name": "Ghostscript", "page": "https://x",
              "patterns": ["gs*w64.exe"], "publisher": "Artifex", "action": "run_installer", "modules": ["vector"],
              "installed": false, "detail": null } ] }
            """).Value!;
        var sdk = Assert.Single(list.Sdks);
        Assert.Equal("ghostscript", sdk.Id);
        Assert.Equal(["vector"], sdk.Modules);
        Assert.False(sdk.Installed);

        var r = CliJson.ParseFetchResult("""
            { "schema": 1, "ok": true, "sdk": "ghostscript", "file": "C:\\dl\\gs.exe", "found_existing": false, "size": 123456789012,
              "sha256": "abcd", "signature": { "valid": true, "status": "0x00000000", "signer": "Artifex", "expected_publisher": "Artifex", "publisher_ok": true },
              "next": { "action": "run_installer", "path": "C:\\dl\\gs.exe" } }
            """).Value!;
        Assert.True(r.CanRunInstaller);
        Assert.Equal(123456789012, r.Size);
        Assert.Equal("0x00000000", r.Signature!.Status);
        Assert.Equal("Artifex", r.Signature.Signer);
    }

    [Fact]
    public void Numeric_signature_status_and_missing_next_do_not_allow_running()
    {
        var r = CliJson.ParseFetchResult("""
            { "schema": 1, "ok": false, "error": "signature_invalid", "signature": { "valid": false, "status": 2148204800 }, "next": null }
            """).Value!;
        Assert.False(r.CanRunInstaller);
        Assert.Equal("2148204800", r.Signature!.Status);
        // ok = true but no next (already installed): nothing to run either
        Assert.False(CliJson.ParseFetchResult("""{ "schema": 1, "ok": true, "already_installed": true, "next": null }""").Value!.CanRunInstaller);
    }

    [Fact]
    public void Fetch_list_without_id_is_rejected()
    {
        Assert.False(CliJson.ParseFetchList("""{ "schema": 1, "ok": true, "sdks": [ { "name": "x" } ] }""").Success);
    }
}

public class FetchRunnerTests
{
    private static void WriteState(FakeCli fake, object state) =>
        File.WriteAllText(Path.Combine(fake.Dir, "fake-state.json"), JsonSerializer.Serialize(state));

    [Fact]
    public async Task Fetch_list_reads_the_catalog_without_elevation()
    {
        using var fake = new FakeCli();
        var r = await fake.Runner().GetFetchListAsync();
        Assert.True(r.Success);
        Assert.Equal(["ghostscript", "inkscape"], r.Report!.Sdks.Select(s => s.Id));
        Assert.True(r.Report.Sdks[1].Installed);
        Assert.Equal(["U fetch --list --json"], fake.Calls);
    }

    [Fact]
    public async Task Fetch_downloads_verifies_and_reports_progress()
    {
        using var fake = new FakeCli();
        var steps = new List<(double, string)>();
        var downloads = Path.Combine(fake.Root, "dl");
        var r = await fake.Runner().FetchAsync("ghostscript", null, CancellationToken.None,
            new Collector(steps));
        Assert.True(r.Success, r.Message);
        Assert.True(r.Report!.CanRunInstaller);
        Assert.True(r.Report.Signature!.PublisherOk);
        Assert.Equal(64, r.Report.Sha256!.Length);
        Assert.Contains(steps, s => s.Item2 == "Fichier vérifié" && s.Item1 == 1.0);
        Assert.Equal("U fetch ghostscript --json --progress", Assert.Single(fake.Calls));
        _ = downloads;
    }

    [Fact]
    public async Task Fetch_with_a_chosen_file_passes_it_to_the_cli()
    {
        using var fake = new FakeCli();
        var file = Path.Combine(fake.Root, "gs setup.exe");
        File.WriteAllText(file, "x");
        var r = await fake.Runner().FetchAsync("ghostscript", file);
        Assert.True(r.Success);
        Assert.Equal(file, r.Report!.Next!.Path);
        Assert.True(r.Report.FoundExisting);
        Assert.Equal($"U fetch ghostscript --file {file} --json", Assert.Single(fake.Calls));

        var missing = await fake.Runner().FetchAsync("ghostscript", Path.Combine(fake.Root, "nope.exe"));
        Assert.Equal("file_not_found", missing.ErrorCode);
    }

    [Theory]
    [InlineData("sig_invalid", "signature_invalid")]
    [InlineData("publisher_mismatch", "publisher_mismatch")]
    [InlineData("timeout", "timeout")]
    public async Task Fetch_failures_carry_the_french_message_and_no_next(string scenario, string code)
    {
        using var fake = new FakeCli(scenario);
        var r = await fake.Runner().FetchAsync("ghostscript");
        Assert.Equal(CliOutcome.Failed, r.Outcome);
        Assert.Equal(code, r.ErrorCode);
        Assert.Null(r.Report);
        Assert.False(string.IsNullOrWhiteSpace(r.Message));
    }

    [Fact]
    public async Task Fetch_of_an_installed_or_unknown_sdk()
    {
        using var fake = new FakeCli();
        var installed = await fake.Runner().FetchAsync("inkscape");
        Assert.True(installed.Success);
        Assert.True(installed.Report!.AlreadyInstalled);
        Assert.False(installed.Report.CanRunInstaller);
        var unknown = await fake.Runner().FetchAsync("nope");
        Assert.Equal("unknown_sdk", unknown.ErrorCode);
        var bad = await fake.Runner().FetchAsync("--list");
        Assert.Equal(CliOutcome.BadArguments, bad.Outcome);
    }

    [Fact]
    public async Task Cancelling_a_fetch_kills_the_process_and_returns_cancelled()
    {
        using var fake = new FakeCli("fetchwait");
        using var cts = new CancellationTokenSource();
        var steps = new List<(double, string)>();
        var task = fake.Runner().FetchAsync("ghostscript", null, cts.Token, new Collector(steps));
        var deadline = DateTime.UtcNow.AddSeconds(20);
        while (steps.Count == 0 && DateTime.UtcNow < deadline) await Task.Delay(50);
        Assert.NotEmpty(steps);
        var sw = System.Diagnostics.Stopwatch.StartNew();
        cts.Cancel();
        var r = await task;
        Assert.Equal(CliOutcome.Cancelled, r.Outcome);
        Assert.True(sw.Elapsed < TimeSpan.FromSeconds(15), "the 60 s wait of the fake CLI must have been interrupted");
        Assert.Equal("Opération annulée.", r.Message);
    }

    [Fact]
    public async Task Fetch_without_the_cli_reports_it_missing()
    {
        var runner = new CliRunner(() => null, new ProcessLauncher());
        Assert.Equal(CliOutcome.CliMissing, (await runner.FetchAsync("ghostscript")).Outcome);
        Assert.Equal(CliOutcome.CliMissing, (await runner.GetFetchListAsync()).Outcome);
    }

    [Fact]
    public async Task Uninstall_orphans_is_elevated_like_other_writes_and_clears_them()
    {
        using var fake = new FakeCli();
        WriteState(fake, new { Orphans = true });
        var before = await fake.Runner().GetStatusAsync();
        Assert.Contains(before.Report!.OtherInstalls, o => o.IsOrphan);

        var results = await fake.Runner().UninstallOrphansAsync();
        Assert.True(Assert.Single(results).Success, results[0].Message);
        Assert.True(results[0].Elevated);
        Assert.Equal(["U uninstall --orphans --json", "E uninstall --orphans --json"], fake.Calls.Where(c => c.Contains("orphans")));

        var after = await fake.Runner().GetStatusAsync();
        Assert.Empty(after.Report!.OtherInstalls);
    }

    [Fact]
    public async Task Previous_install_removal_and_runtime_update_use_the_documented_arguments()
    {
        using var fake = new FakeCli("noelevation");
        WriteState(fake, new { Runtime = true, UpdateAvailable = true, Previous = new[] { @"D:\Old" } });
        var status = (await fake.Runner().GetStatusAsync()).Report!;
        Assert.True(status.Runtime.UpdateAvailable);
        var prev = Assert.Single(status.OtherInstalls);

        var update = await fake.Runner().RunWriteAsync([CliCommands.UpdateRuntime(fake.Root), CliCommands.RemovePreviousInstall(prev.InstallDir!)]);
        Assert.All(update, r => Assert.True(r.Success, r.Message));
        Assert.Equal([$"U runtime install --from {fake.Root} --json", @"U uninstall --all --install-dir D:\Old --json"],
            fake.Calls.Where(c => c.Contains("runtime") || c.Contains("install-dir")));
        Assert.Empty((await fake.Runner().GetStatusAsync()).Report!.OtherInstalls);
    }

    private sealed class Collector(List<(double, string)> list) : IProgress<(double Progress, string Step)>
    {
        public void Report((double Progress, string Step) value) { lock (list) list.Add(value); }
    }
}

public class InstallerLauncherTests
{
    private static FetchResult Verified(string path, string? sha = null, long? size = null)
    {
        var bytes = File.ReadAllBytes(path);
        return new FetchResult
        {
            Ok = true, File = path, Size = size ?? bytes.Length,
            Sha256 = sha ?? Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(bytes)).ToLowerInvariant(),
            Next = new NextAction { Action = "run_installer", Path = path },
        };
    }

    private static string TempFile(string content = "installer")
    {
        var p = Path.Combine(Path.GetTempPath(), "omni-ui-tests-" + Guid.NewGuid().ToString("N")[..8] + ".exe");
        File.WriteAllText(p, content);
        return p;
    }

    [Fact]
    public async Task Launches_the_verified_file_with_the_open_verb()
    {
        var path = TempFile();
        try
        {
            System.Diagnostics.ProcessStartInfo? seen = null;
            var o = await InstallerLauncher.LaunchAsync(Verified(path), psi => { seen = psi; return null; });
            Assert.True(o.Started, o.Message);
            Assert.Equal(path, seen!.FileName);
            Assert.Equal("open", seen.Verb);
            Assert.True(seen.UseShellExecute);
        }
        finally { File.Delete(path); }
    }

    [Fact]
    public async Task Refuses_unverified_changed_or_missing_files()
    {
        var path = TempFile();
        try
        {
            bool started = false;
            Func<System.Diagnostics.ProcessStartInfo, System.Diagnostics.Process?> spy = _ => { started = true; return null; };

            Assert.False((await InstallerLauncher.LaunchAsync(new FetchResult { Ok = false, Next = null }, spy)).Started);
            Assert.False((await InstallerLauncher.LaunchAsync(new FetchResult { Ok = false,
                Next = new NextAction { Action = "run_installer", Path = path } }, spy)).Started);

            var v = Verified(path);
            File.WriteAllText(path, "installeR");   // same length: only the hash differs
            Assert.False((await InstallerLauncher.LaunchAsync(v, spy)).Started);
            Assert.False((await InstallerLauncher.LaunchAsync(Verified(path, size: 3), spy)).Started);

            File.Delete(path);
            Assert.False((await InstallerLauncher.LaunchAsync(v, spy)).Started);
            Assert.False(started);
        }
        finally { File.Delete(path); }
    }
}
