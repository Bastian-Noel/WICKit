using System.Diagnostics;

namespace WICKit.Core.Tests;

public sealed class PhotoViewerLauncherTests
{
    private sealed class FakeHost : PhotoViewerLauncher.IHost
    {
        public string ProgramFiles { get; init; } = @"C:\Program Files";
        public string System32 { get; init; } = @"C:\Windows\System32";
        public string WindowsDirectory { get; init; } = @"C:\Windows";
        public string CurrentDirectory { get; init; } = @"C:\Users\Test";
        public HashSet<string> Files { get; } = new(StringComparer.OrdinalIgnoreCase);
        public List<ProcessStartInfo> Started { get; } = [];
        public List<string> Messages { get; } = [];
        public bool Answer { get; set; }
        public Exception? StartError { get; set; }

        public bool FileExists(string path) => Files.Contains(path);
        public void Start(ProcessStartInfo info)
        {
            if (StartError is not null && Started.Count == 0) { Started.Add(info); throw StartError; }
            Started.Add(info);
        }
        public bool AskYesNo(string message) { Messages.Add(message); return Answer; }
        public void ShowError(string message) => Messages.Add(message);
    }

    private const string Dll = @"C:\Program Files\Windows Photo Viewer\PhotoViewer.dll";

    [Theory]
    [InlineData(@"C:\Photos\a.icb", @"C:\Photos\a.icb")]
    [InlineData(@"  C:\Photos\a b\c d.tga ", @"C:\Photos\a b\c d.tga")]
    public void The_first_argument_is_the_file(string arg, string expected) =>
        Assert.Equal(expected, PhotoViewerLauncher.FileFromArguments([arg]));

    [Theory]
    [InlineData("--install")]
    [InlineData("--INSTALL")]
    [InlineData("-Embedding")]
    [InlineData("/select")]
    [InlineData("")]
    public void Options_and_empty_arguments_are_not_files(string arg) =>
        Assert.Null(PhotoViewerLauncher.FileFromArguments([arg]));

    [Fact]
    public void No_argument_means_the_normal_app() => Assert.Null(PhotoViewerLauncher.FileFromArguments([]));

    [Fact]
    public void The_command_is_rundll32_without_shell_and_keeps_a_path_with_spaces_whole()
    {
        var psi = PhotoViewerLauncher.BuildStartInfo(@"C:\Windows\System32\rundll32.exe", Dll, @"D:\Mes photos\été 2024\IMG 001.icb");
        Assert.False(psi.UseShellExecute);
        Assert.Equal(@"C:\Windows\System32\rundll32.exe", psi.FileName);
        Assert.Equal("\"C:\\Program Files\\Windows Photo Viewer\\PhotoViewer.dll\", ImageView_Fullscreen D:\\Mes photos\\été 2024\\IMG 001.icb",
            psi.Arguments);
    }

    [Fact]
    public void The_explorer_command_selects_the_file()
    {
        var psi = PhotoViewerLauncher.BuildExplorerStartInfo(@"C:\Windows\explorer.exe", @"D:\a b\c.tga");
        Assert.False(psi.UseShellExecute);
        Assert.Equal("/select,\"D:\\a b\\c.tga\"", psi.Arguments);
    }

    [Fact]
    public void Open_starts_the_viewer_and_shows_nothing()
    {
        var host = new FakeHost();
        host.Files.Add(Dll);
        host.Files.Add(@"D:\Mes photos\a.icb");
        Assert.Equal(0, PhotoViewerLauncher.Open(@"D:\Mes photos\a.icb", host));
        var started = Assert.Single(host.Started);
        Assert.Equal(@"C:\Windows\System32\rundll32.exe", started.FileName);
        Assert.EndsWith("ImageView_Fullscreen D:\\Mes photos\\a.icb", started.Arguments);
        Assert.Empty(host.Messages);
    }

    [Fact]
    public void A_relative_path_is_made_full_from_the_current_folder()
    {
        var host = new FakeHost();
        host.Files.Add(Dll);
        host.Files.Add(@"C:\Users\Test\sub\a.tga");
        Assert.Equal(0, PhotoViewerLauncher.Open(@"sub\a.tga", host));
        Assert.EndsWith("ImageView_Fullscreen C:\\Users\\Test\\sub\\a.tga", host.Started[0].Arguments);
    }

    [Fact]
    public void A_missing_viewer_asks_and_opens_the_folder_on_yes()
    {
        var host = new FakeHost { Answer = true };
        host.Files.Add(@"D:\p\a.tga");
        Assert.Equal(1, PhotoViewerLauncher.Open(@"D:\p\a.tga", host));
        Assert.Contains("Visionneuse de photos Windows", Assert.Single(host.Messages));
        var explorer = Assert.Single(host.Started);
        Assert.Equal(@"C:\Windows\explorer.exe", explorer.FileName);
        Assert.Equal("/select,\"D:\\p\\a.tga\"", explorer.Arguments);
    }

    [Fact]
    public void A_missing_viewer_and_no_answer_starts_nothing()
    {
        var host = new FakeHost { Answer = false };
        host.Files.Add(@"D:\p\a.tga");
        Assert.Equal(1, PhotoViewerLauncher.Open(@"D:\p\a.tga", host));
        Assert.Empty(host.Started);
    }

    [Fact]
    public void A_missing_file_says_so_without_starting_anything()
    {
        var host = new FakeHost();
        host.Files.Add(Dll);
        Assert.Equal(1, PhotoViewerLauncher.Open(@"D:\p\gone.tga", host));
        Assert.Contains("gone.tga", Assert.Single(host.Messages));
        Assert.Empty(host.Started);
    }

    [Fact]
    public void A_viewer_that_fails_to_start_offers_the_folder()
    {
        var host = new FakeHost { Answer = true, StartError = new System.ComponentModel.Win32Exception(5, "Accès refusé") };
        host.Files.Add(Dll);
        host.Files.Add(@"D:\p\a.tga");
        Assert.Equal(1, PhotoViewerLauncher.Open(@"D:\p\a.tga", host));
        Assert.Contains("Accès refusé", Assert.Single(host.Messages));
        Assert.Equal(2, host.Started.Count);
        Assert.Equal(@"C:\Windows\explorer.exe", host.Started[1].FileName);
    }

    [Fact]
    public void Open_with_commands_and_status()
    {
        Assert.Equal(["install", "--open-with", "--json"], CliCommands.OpenWithInstall.Args);
        Assert.Equal(["uninstall", "--open-with", "--json"], CliCommands.OpenWithRemove.Args);
        Assert.True(CliCommands.OpenWithInstall.RequiresElevation);
        var r = CliJson.ParseStatus("{\"schema\": 1, \"open_with\": {\"enabled\": true, \"available\": true, \"turned_off\": false, \"extensions\": [\".tga\", \".jxl\"], \"exe\": \"C:\\\\Program Files\\\\WICKit\\\\WICKit.exe\"}}");
        Assert.True(r.Value!.OpenWith.Enabled);
        Assert.True(r.Value.OpenWith.Available);
        Assert.Equal([".tga", ".jxl"], r.Value.OpenWith.Extensions);
        var old = CliJson.ParseStatus("{\"schema\": 1}");
        Assert.False(old.Value!.OpenWith.Enabled);
        Assert.False(old.Value.OpenWith.Available);
    }

    [Fact]
    public void The_welcome_summary_mentions_open_with_only_in_installer_mode_with_formats()
    {
        var withFormats = new WelcomePlan(InstallMode.Installer, true).Changes(@"C:\dl\WICKit.exe");
        Assert.Contains(withFormats, l => l.Contains("Ouvrir avec") && l.Contains("par défaut ne change pas"));
        Assert.DoesNotContain(new WelcomePlan(InstallMode.Portable, true).Changes(@"C:\dl\WICKit.exe"), l => l.Contains("Ouvrir avec"));
        Assert.DoesNotContain(new WelcomePlan(InstallMode.Installer, false).Changes(@"C:\dl\WICKit.exe"), l => l.Contains("Ouvrir avec"));
    }
}
