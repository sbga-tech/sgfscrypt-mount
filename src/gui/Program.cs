using Avalonia;

namespace SgFscrypt.Gui;

internal static class Program
{
    [STAThread]
    public static int Main(string[] args) => AppBuilder.Configure<App>()
        .UsePlatformDetect()
        .With(new Win32PlatformOptions { RenderingMode = [Win32RenderingMode.Software] })
        .StartWithClassicDesktopLifetime(args);
}
