using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;

namespace SoulwardenGuestLauncher;

// Phase 19B: bug report hotkey wiring in the guest launcher.
public partial class MainWindow
{
    private BugReportHotkey? _bugHotkey;
    private BugReportWindow? _bugForm;
    private bool _bugCapturing;

    private void InitBugReport()
    {
        Closed += (_, _) => { _bugForm?.Close(); _bugHotkey?.Dispose(); _bugHotkey = null; };
        Loaded += (_, _) =>
        {
            try
            {
                var hwnd = new WindowInteropHelper(this).Handle;
                _bugHotkey = new BugReportHotkey(hwnd, _cfg.BugReportKey, OnBugReportKey);
                _bugHotkey.StateChanged += UpdateBugReportStatus;
                SelectBugReportKey(_bugHotkey.KeyName);
                UpdateBugReportStatus();
            }
            catch (Exception ex)
            {
                BugReportStatusText.Text = "Bug report hotkey unavailable: " + ex.Message;
            }
        };
    }

    private void SelectBugReportKey(string key)
    {
        foreach (var item in BugReportKeyCombo.Items)
            if (item is ComboBoxItem ci && string.Equals(ci.Content as string, key, StringComparison.OrdinalIgnoreCase))
            {
                BugReportKeyCombo.SelectedItem = ci;
                return;
            }
        BugReportKeyCombo.SelectedIndex = 0;
    }

    private void UpdateBugReportStatus()
    {
        if (BugReportStatusText == null) return;
        BugReportStatusText.Text = _bugHotkey?.DescribeState() ?? "Bug report hotkey not started.";
    }

    private void BugReportKeyCombo_Changed(object sender, SelectionChangedEventArgs e)
    {
        if (_loading || _bugHotkey == null) return;
        if (BugReportKeyCombo.SelectedItem is ComboBoxItem ci && ci.Content is string key)
        {
            _cfg.BugReportKey = BugReportCore.NormalizeKey(key);
            _bugHotkey.SetKey(_cfg.BugReportKey);
            UpdateBugReportStatus();
            SaveSettings();
        }
    }

    private void OnBugReportKey()
    {
        if (_bugCapturing) return;
        var (running, hwnd, _) = BugReportCapture.FindGame();
        if (!running) return; // pressing the key when the game isn't running does nothing
        if (_bugForm != null)
        {
            _bugForm.Activate();
            return;
        }
        _bugCapturing = true;
        try
        {
            var shotSource = hwnd != IntPtr.Zero ? BugReportCapture.CaptureGame(hwnd) : null;
            BugScreenshot? shot = null;
            if (shotSource == null)
                AppendLog("Bug report: could not capture the game window. Opening a text-only report.", LogLevel.Warn);
            else
                shot = BugReportCore.FitJpeg(shotSource);
            var form = new BugReportWindow(shot, BugReportTarget, () => _session, BugReportSignInAsync, hwnd, _cfg.LastUsername);
            form.Closed += (_, _) => { if (ReferenceEquals(_bugForm, form)) _bugForm = null; };
            _bugForm = form;
            form.Show();
            form.Activate();
        }
        catch (Exception ex)
        {
            AppendLog("Bug report failed: " + ex.Message, LogLevel.Warn);
        }
        finally
        {
            _bugCapturing = false;
        }
    }

    private (string host, string port) BugReportTarget()
        => (string.IsNullOrWhiteSpace(HostBox.Text) ? LaunchEngine.TailscaleHost : HostBox.Text.Trim(),
            string.IsNullOrWhiteSpace(HttpPortBox.Text) ? "32200" : HttpPortBox.Text.Trim());

    /// <summary>Uses the existing guest sign-in (POST /v1/auth/login) and adopts the session in the main window.</summary>
    private async Task<GuestSession?> BugReportSignInAsync(string username, string password)
    {
        var (host, port) = BugReportTarget();
        var res = await GuestApiClient.LoginAsync(host, port, username, password);
        if (!res.Ok || res.Session == null)
        {
            AppendLog("Bug report sign-in failed: " + res.Error, LogLevel.Warn);
            return null;
        }
        _session = res.Session;
        _cfg.LastUsername = _session.Username;
        _cfg.SteamId = _session.SteamId;
        _cfg.SteamName = _session.DisplayName;
        SaveSettings();
        UpdateAuthUi();
        AppendLog($"Signed in as {_session.DisplayName} (@{_session.Username}) from the bug report form.", LogLevel.Ok);
        return _session;
    }
}
