using System.Windows;

namespace SoulwardenGuestLauncher;

public partial class App : Application
{
    protected override void OnStartup(StartupEventArgs e)
    {
        if (e.Args.Length >= 1 && e.Args[0] == "--selftest")
        {
            int code = SelfTest.Run(e.Args);
            Shutdown(code);
            return;
        }
        base.OnStartup(e);
        var w = new MainWindow();
        MainWindow = w;
        w.Show();
    }
}
