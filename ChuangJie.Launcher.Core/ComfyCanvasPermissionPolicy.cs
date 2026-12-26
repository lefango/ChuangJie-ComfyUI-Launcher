namespace ChuangJie.Launcher.Core;

public static class ComfyCanvasPermissionPolicy
{
    public static bool AllowsLoopbackNetwork(string source,Uri? comfyAddress,bool trustedLauncherSource)
    {
        if(comfyAddress is null||!IsLoopbackHost(comfyAddress.Host))return false;
        if(trustedLauncherSource)return true;
        return Uri.TryCreate(source,UriKind.Absolute,out var requester)
            &&requester.Scheme==Uri.UriSchemeHttp
            &&requester.Host.Equals(comfyAddress.Host,StringComparison.OrdinalIgnoreCase)
            &&requester.Port==comfyAddress.Port;
    }

    private static bool IsLoopbackHost(string host)
        =>host.Equals("localhost",StringComparison.OrdinalIgnoreCase)
            ||System.Net.IPAddress.TryParse(host,out var address)&&System.Net.IPAddress.IsLoopback(address);
}
