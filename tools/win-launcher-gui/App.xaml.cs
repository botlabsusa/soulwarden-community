using System.Windows;

namespace SoulwardenLauncher;

public partial class App : Application
{
    protected override void OnStartup(StartupEventArgs e)
    {
        if (e.Args.Length >= 1 && e.Args[0] == "--admin-bugreport-submit")
        {
            int code = AdminBugReportClient.SubmitCli(e.Args);
            Shutdown(code);
            return;
        }
        if (e.Args.Length >= 1 && (e.Args[0] == "--selftest" || e.Args[0] == "--selftest-ui"))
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
