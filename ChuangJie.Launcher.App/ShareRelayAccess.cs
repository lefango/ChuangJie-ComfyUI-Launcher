using System.Net;
using System.Security.Cryptography;
using System.Text;
using Microsoft.AspNetCore.Http;

namespace ChuangJie.Launcher.App;

internal sealed record ShareRoutes(Uri? Primary, Uri[] Relays);

internal sealed class ShareRelayAccess(Func<ShareRoutes> getRoutes)
{
    private const string GrantHeader = "X-Share-Relay-Grant";
    private readonly byte[] key = RandomNumberGenerator.GetBytes(32);

    public void Offer(HttpContext context,string tag)
    {
        if (!HttpMethods.IsHead(context.Request.Method)) return;
        var routes = getRoutes();
        if (routes.Primary == null || routes.Relays.Length == 0 ||
            !context.Request.Host.Host.Equals(routes.Primary.Host,StringComparison.OrdinalIgnoreCase)) return;
        var expiry = DateTimeOffset.UtcNow.AddMinutes(15).ToUnixTimeSeconds().ToString(System.Globalization.CultureInfo.InvariantCulture);
        context.Response.Headers["X-Share-Relays"] = string.Join(',',routes.Relays.Select(relay => relay.Host));
        context.Response.Headers[GrantHeader] = expiry+"."+Convert.ToHexString(Sign(context,tag,expiry,routes.Primary.GetLeftPart(UriPartial.Authority)));
    }

    public async Task Handle(HttpContext context,RequestDelegate next)
    {
        var routes = getRoutes();
        var host = context.Request.Host.Host;
        if (!routes.Relays.Any(relay => host.Equals(relay.Host,StringComparison.OrdinalIgnoreCase)))
        {
            if (host.Equals(routes.Primary?.Host,StringComparison.OrdinalIgnoreCase) ||
                host.Equals("localhost",StringComparison.OrdinalIgnoreCase) ||
                (IPAddress.TryParse(host,out var address) && IPAddress.IsLoopback(address)))
                await next(context);
            else context.Response.StatusCode = StatusCodes.Status403Forbidden;
            return;
        }

        var origin = routes.Primary?.GetLeftPart(UriPartial.Authority);
        var segments = context.Request.Path.Value?.Split('/');
        if (origin == null || context.Request.Headers.Origin != origin ||
            !(segments is ["","s",_,"download"] or ["","s",_,"archive-file",_]))
        {
            context.Response.StatusCode = StatusCodes.Status403Forbidden;
            return;
        }

        var headers = context.Response.Headers;
        headers.AccessControlAllowOrigin = origin;
        headers.Vary = "Origin";
        headers.AccessControlExposeHeaders = "ETag, Content-Range";
        headers["Cross-Origin-Resource-Policy"] = "cross-origin";
        if (HttpMethods.IsOptions(context.Request.Method) && context.Request.Headers.AccessControlRequestMethod == HttpMethods.Get)
        {
            headers.AccessControlAllowMethods = HttpMethods.Get;
            headers.AccessControlAllowHeaders = $"Range, If-Match, {GrantHeader}";
            headers.AccessControlMaxAge = "60";
            context.Response.StatusCode = StatusCodes.Status204NoContent;
            return;
        }

        var range = context.Request.GetTypedHeaders().Range;
        if (!HttpMethods.IsGet(context.Request.Method) || context.Request.Headers.ContainsKey("If-Range") ||
            range?.Unit.Value != "bytes" ||
            range.Ranges.Count != 1 || range.Ranges.Single() is not { From: long start, To: long end } ||
            end < start || end-start >= 8*1024*1024 || !Verify(context,origin))
        {
            context.Response.StatusCode = StatusCodes.Status401Unauthorized;
            return;
        }
        context.Items[this] = true;
        await next(context);
    }

    public bool IsAuthorized(HttpContext context) => context.Items.ContainsKey(this);

    private bool Verify(HttpContext context,string origin)
    {
        var grant = context.Request.Headers[GrantHeader].ToString();
        var separator = grant.IndexOf('.');
        if (separator is < 1 or > 12 || grant.Length != separator+65) return false;
        var expiry = grant[..separator];
        if (!long.TryParse(expiry,out var seconds) || seconds <= DateTimeOffset.UtcNow.ToUnixTimeSeconds()) return false;
        var tag = context.Request.Headers.IfMatch.ToString();
        return tag.Length is > 2 and <= 128 && CryptographicOperations.FixedTimeEquals(
            Encoding.ASCII.GetBytes(grant[(separator+1)..]),Encoding.ASCII.GetBytes(Convert.ToHexString(Sign(context,tag,expiry,origin))));
    }

    private byte[] Sign(HttpContext context,string tag,string expiry,string origin) =>
        HMACSHA256.HashData(key,Encoding.UTF8.GetBytes($"{context.Request.Path}{context.Request.QueryString}\n{tag}\n{expiry}\n{origin}"));
}
