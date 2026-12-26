using ChuangJie.Launcher.Core;

namespace ChuangJie.Launcher.App;

public sealed partial class MainWindow
{
    private EnvironmentProfile PrepareLauncherProfile(EnvironmentProfile profile)
    {
        var launch = profile.Launch with
        {
            OutputDirectory = LauncherPaths.OutputImagesRoot(InstallationRoot),
            ExtraArguments = RemoveOutputDirectoryArguments(profile.Launch.ExtraArguments),
        };
        return profile with { Launch = launch };
    }

    private static List<string> RemoveOutputDirectoryArguments(IReadOnlyList<string> arguments)
    {
        var result = new List<string>(arguments.Count);
        for (var index = 0; index < arguments.Count; index++)
        {
            var argument = arguments[index];
            if (argument.Equals("--output-directory", StringComparison.Ordinal))
            {
                if (index + 1 < arguments.Count) index++;
                continue;
            }
            if (argument.StartsWith("--output-directory=", StringComparison.Ordinal)) continue;
            result.Add(argument);
        }
        return result;
    }
}
