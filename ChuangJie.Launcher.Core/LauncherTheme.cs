namespace ChuangJie.Launcher.Core;

public static class LauncherTheme
{
    public const string Default = "Gold";

    public static bool TryParse(string? value, out string theme)
    {
        theme = value?.Trim().ToLowerInvariant() switch
        {
            "gold" or "dark" or "graphite" or "ink" => Default,
            "aurora" => "Aurora",
            "nebula" => "Nebula",
            "light" => "Light",
            _ => ""
        };
        return theme.Length > 0;
    }

    public static string UiName(string? value) =>
        (TryParse(value, out var theme) ? theme : Default).ToLowerInvariant();
}
