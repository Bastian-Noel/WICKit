using OmniCodec.Core;
using Windows.Management.Deployment;

namespace OmniCodec.App;

/// <summary>Packages of the current user through <see cref="PackageManager"/>. Removal is per user and needs no
/// elevation; nothing here runs unless the person confirmed it in the État page.</summary>
public sealed class PackageManagerSource : IPackageSource
{
    public Task<IReadOnlyList<InstalledPackage>> ListAsync(CancellationToken ct = default) => Task.Run(() =>
    {
        try
        {
            var manager = new PackageManager();
            // An empty user security id means the current user.
            return (IReadOnlyList<InstalledPackage>)manager.FindPackagesForUser("")
                .Select(p => new InstalledPackage(p.Id.Name, p.Id.FullName,
                    $"{p.Id.Version.Major}.{p.Id.Version.Minor}.{p.Id.Version.Build}.{p.Id.Version.Revision}"))
                .ToList();
        }
        catch (Exception e) when (e is System.Runtime.InteropServices.COMException or UnauthorizedAccessException or InvalidOperationException)
        {
            return [];
        }
    }, ct);

    public async Task<string?> RemoveAsync(string fullName, CancellationToken ct = default)
    {
        try
        {
            var result = await new PackageManager().RemovePackageAsync(fullName, RemovalOptions.None).AsTask(ct);
            return result.ExtendedErrorCode is null ? null
                : string.IsNullOrWhiteSpace(result.ErrorText) ? result.ExtendedErrorCode.Message : result.ErrorText.Trim();
        }
        catch (Exception e) when (e is System.Runtime.InteropServices.COMException or UnauthorizedAccessException or InvalidOperationException)
        {
            return e.Message;
        }
    }
}
