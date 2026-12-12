using System.Runtime.CompilerServices;
using WICKit.Core;

namespace WICKit.Core.Tests;

/// <summary>The existing tests check French sentences: the texts are read in French unless a test says otherwise.</summary>
internal static class TestSetup
{
    [ModuleInitializer]
    internal static void UseFrench() => Loc.Use("fr");
}
