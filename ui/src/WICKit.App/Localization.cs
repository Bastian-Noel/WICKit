using System.Diagnostics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Markup;
using WICKit.Core;

namespace WICKit.App;

/// <summary><c>{local:Loc Key=Settings_Language}</c>: the text of a resource key (WICKit.Core\Resources\Strings*.resx) in the
/// language chosen at start-up. Read when the XAML is loaded, so the language is set before any window exists.</summary>
[MarkupExtensionReturnType(ReturnType = typeof(string))]
public sealed class LocExtension : MarkupExtension
{
    public string Key { get; set; } = "";

    protected override object ProvideValue() => Loc.Get(Key);
}

/// <summary>Language of the app: chosen at start-up (setting, else Windows), changed by restarting the app.</summary>
public static class AppLanguage
{
    private const string RestartVariable = "WICKIT_RESTART_AFTER_PID";

    /// <summary>First thing the app does: the language of the texts, and (after a restart asked by the Settings page) waiting
    /// for the previous process to be gone, so that the two never share the extracted package folder.</summary>
    public static void Startup()
    {
        Loc.Initialize(AppSettings.Load().Language);
        try { Windows.Globalization.ApplicationLanguages.PrimaryLanguageOverride = Loc.Code; }
        catch (Exception e) when (e is InvalidOperationException or System.Runtime.InteropServices.COMException) { }
        if (int.TryParse(Environment.GetEnvironmentVariable(RestartVariable), out var pid))
        {
            Environment.SetEnvironmentVariable(RestartVariable, null);
            try { Process.GetProcessById(pid).WaitForExit(15000); }
            catch (ArgumentException) { }   // already gone
        }
    }

    /// <summary>Starts the app again (the new process waits for this one to end) and closes this one.
    /// False when an operation is running: closing now would cut it.</summary>
    public static bool Restart()
    {
        if (AppState.Current.IsBusy || Environment.ProcessPath is not { } exe) return false;
        var start = new ProcessStartInfo(exe) { UseShellExecute = false };
        start.Environment[RestartVariable] = Environment.ProcessId.ToString();
        Process.Start(start)?.Dispose();
        Application.Current.Exit();
        return true;
    }
}
