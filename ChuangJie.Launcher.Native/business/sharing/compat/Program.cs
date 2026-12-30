using System.Security.Cryptography;
using System.Text;
using Microsoft.AspNetCore.DataProtection;

const int MaximumInput = 64 * 1024;
if (args.Length != 2 || args[0] is not ("protect" or "unprotect")
    || !Path.IsPathFullyQualified(args[1]))
    return 2;

bool protecting = args[0] == "protect";
var keys = new DirectoryInfo(args[1]);
if (!protecting && !keys.Exists)
    return 1;

var buffer = new char[MaximumInput + 1];
try
{
    var utf8 = new UTF8Encoding(false, true);
    using var reader = new StreamReader(Console.OpenStandardInput(), utf8, false);
    int length = reader.ReadBlock(buffer, 0, buffer.Length);
    if (length is 0 or > MaximumInput)
        return 2;

    var provider = DataProtectionProvider.Create(keys, builder =>
    {
        builder.SetApplicationName("ChuangJie Launcher Shares").ProtectKeysWithDpapi();
        if (!protecting)
            builder.DisableAutomaticKeyGeneration();
    });
    var protector = provider.CreateProtector("LastDownloadPassword.v1");
    var input = new string(buffer, 0, length);
    var result = protecting ? protector.Protect(input) : protector.Unprotect(input);
    using var output = new StreamWriter(Console.OpenStandardOutput(), utf8);
    output.Write(result);
    return 0;
}
catch (Exception error) when (error is CryptographicException or IOException
    or UnauthorizedAccessException or InvalidOperationException or ArgumentException)
{
    return 1;
}
finally
{
    Array.Clear(buffer);
}
