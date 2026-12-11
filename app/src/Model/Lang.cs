using System.Globalization;

namespace Axdrop.Model;

/// <summary>The app speaks Turkish where Windows does, and English elsewhere. Both texts sit
/// side by side where they are used, so that neither can be forgotten.</summary>
public static class L
{
    public static bool Turkish { get; set; } = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "tr";

    public static string T(string english, string turkish) => Turkish ? turkish : english;
}
