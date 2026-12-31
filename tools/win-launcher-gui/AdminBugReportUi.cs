using System.Net.Http;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;

namespace SoulwardenLauncher;

// Phase 19D: bug report hotkey and "Report a bug" button in the Admin Launcher.
public partial class MainWindow
{
    private BugReportHotkey? _bugHotkey;
    private AdminBugReportWindow? _bugForm;
    private bool _bugCapturing;
    private string _bugReportKey = "F12";
    private bool _bugKeyLoading;

    private void InitBugReport()
    {
        Closed += (_, _) => { _bugForm?.Close(); _bugHotkey?.Dispose(); _bugHotkey = null; };
        Loaded += (_, _) =>
        {
            try
            {
                _bugReportKey = AdminBugReportClient.LoadKey();
                _bugKeyLoading = true;
                SelectBugReportKey(_bugReportKey);
                _bugKeyLoading = false;
                var hwnd = new WindowInteropHelper(this).Handle;
                _bugHotkey = new BugReportHotkey(hwnd, _bugReportKey, OnBugReportKey);
                _bugHotkey.StateChanged += UpdateBugReportStatus;
                UpdateBugReportStatus();
            }
            catch (Exception ex)
            {
                _bugKeyLoading = false;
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
        if (_bugKeyLoading || !IsLoaded) return;
        if (BugReportKeyCombo.SelectedItem is ComboBoxItem ci && ci.Content is string key)
        {
            _bugReportKey = BugReportCore.NormalizeKey(key);
            _bugHotkey?.SetKey(_bugReportKey);
            UpdateBugReportStatus();
            try
            {
                AdminBugReportClient.SaveKey(_bugReportKey);
            }
            catch (Exception ex) { SetStatus("Could not save the bug report key: " + ex.Message, LogLevel.Warn); }
        }
    }

    private void OnBugReportKey()
    {
        if (_bugCapturing) return;
        var (running, hwnd, _) = BugReportCapture.FindGame();
        if (!running) return; // pressing the key when the game isn't running does nothing
        OpenAdminBugReport(hwnd);
    }

    private void ReportBugButton_Click(object sender, RoutedEventArgs e)
    {
        var (_, hwnd, _) = BugReportCapture.FindGame();
        OpenAdminBugReport(hwnd);
    }

    private void OpenAdminBugReport(IntPtr hwnd)
    {
        if (_bugForm != null)
        {
            _bugForm.Activate();
            return;
        }
        if (CurrentToken().Length == 0)
        {
            BugReportStatusText.Text = "Bug report: AdminToken is not configured in soulwarden.ini.";
            return;
        }
        _bugCapturing = true;
        try
        {
            var shotSource = AdminBugReportClient.Capture(hwnd);
            BugScreenshot? shot = null;
            if (shotSource == null)
            {
                SetStatus("Bug report: could not capture a screenshot. Opening a text-only report.", LogLevel.Warn);
                BugReportStatusText.Text = "Could not capture a screenshot. The report can be sent as text only.";
            }
            else
                shot = BugReportCore.FitJpeg(shotSource);
            var form = new AdminBugReportWindow(shot, AdminBugReportTarget, LoadBugReportCharactersAsync,
                                                () => _endgameCharacter, OnAdminBugReportFiled, hwnd);
            form.Closed += (_, _) => { if (ReferenceEquals(_bugForm, form)) _bugForm = null; };
            _bugForm = form;
            form.Show();
            form.Activate();
        }
        catch (Exception ex)
        {
            SetStatus("Bug report failed: " + ex.Message, LogLevel.Warn);
        }
        finally
        {
            _bugCapturing = false;
        }
    }

    private (string host, string port, string token) AdminBugReportTarget()
        => (HostBox.Text.Trim(), string.IsNullOrWhiteSpace(HttpPortBox.Text) ? "32200" : HttpPortBox.Text.Trim(), CurrentToken());

    private async Task<List<ChoiceItem>> LoadBugReportCharactersAsync()
    {
        var items = new List<ChoiceItem>();
        var (host, port, token) = AdminBugReportTarget();
        var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/state", token, null);
        if (!r.Ok || r.Doc == null) return items;
        if (JArr(r.Doc.RootElement, "characters", out var chars))
        {
            foreach (var c in chars.EnumerateArray())
            {
                string id = JStr(c, "id");
                if (id.Length == 0) continue;
                string name = JStr(c, "name", id);
                int level = (int)JNum(c, "level", 1);
                bool inWorld = JBool(c, "inWorld");
                items.Add(new ChoiceItem { Id = id, Label = $"{name} · Lv {level}" + (inWorld ? " · in world" : "") });
            }
        }
        return items;
    }

    private async void OnAdminBugReportFiled(string id)
    {
        SetStatus("Bug report filed" + (id.Length > 0 ? " (id " + id + ")" : "") + ".", LogLevel.Ok);
        try
        {
            for (int i = 0; i < 50 && _bugAdminBusy; i++) await Task.Delay(100);
            await LoadBugReportsAsync();
        }
        catch { }
    }
}
