using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;

namespace SoulwardenGuestLauncher;

// Phase 18C: "PvP Match" panel. Join / leave / status use the friend-safe guest endpoints
// (/v1/pvp/join, /v1/pvp/leave, /v1/pvp/status) with this launcher's guest session.
// Status is polled every 5 s only while the panel is on screen and the guest is signed in.
public partial class MainWindow
{
    private readonly DispatcherTimer _pvpPoll = new() { Interval = TimeSpan.FromSeconds(5) };
    private bool _pvpBusy;
    private bool _pvpPollInFlight;
    private ScrollViewer? _pvpScroller;

    private void InitPvpPanel()
    {
        _pvpPoll.Tick += async (_, _) => await PollPvpStatusAsync();
        PvpPanel.IsVisibleChanged += (_, _) => UpdatePvpPolling();
        IsVisibleChanged += (_, _) => UpdatePvpPolling();
        StateChanged += (_, _) => UpdatePvpPolling();
        Activated += (_, _) => UpdatePvpPolling();
        Closed += (_, _) => _pvpPoll.Stop();
        Loaded += (_, _) =>
        {
            _pvpScroller = FindScrollViewer(PvpPanel);
            if (_pvpScroller != null) _pvpScroller.ScrollChanged += (_, _) => UpdatePvpPolling();
            UpdatePvpPolling();
        };
        UpdatePvpPanelForSession();
    }

    private static ScrollViewer? FindScrollViewer(DependencyObject start)
    {
        DependencyObject? d = start;
        while (d != null)
        {
            if (d is ScrollViewer sv) return sv;
            d = System.Windows.Media.VisualTreeHelper.GetParent(d);
        }
        return null;
    }

    /// <summary>Called from UpdateAuthUi whenever the guest signs in, out, or the session expires.</summary>
    private void UpdatePvpPanelForSession()
    {
        if (PvpPanel == null) return;
        bool signedIn = _session != null;
        PvpJoinButton.IsEnabled = signedIn && !_pvpBusy;
        PvpLeaveButton.IsEnabled = signedIn && !_pvpBusy;
        if (PvpFlagCheck != null) PvpFlagCheck.IsEnabled = signedIn && !_pvpBusy;
        if (!signedIn)
            PvpStatusText.Text = "Sign in with your guest account to use PvP matches.";
        else if (PvpStatusText.Text.StartsWith("Sign in", StringComparison.Ordinal))
            PvpStatusText.Text = "Checking PvP status…";
        UpdatePvpPolling();
    }

    private bool PvpPanelOnScreen()
    {
        if (!IsVisible || WindowState == WindowState.Minimized || PvpPanel == null || !PvpPanel.IsVisible) return false;
        if (_pvpScroller == null || !_pvpScroller.IsVisible || _pvpScroller.ViewportHeight <= 0) return true;
        try
        {
            var bounds = PvpPanel.TransformToAncestor(_pvpScroller)
                .TransformBounds(new Rect(0, 0, PvpPanel.ActualWidth, PvpPanel.ActualHeight));
            return bounds.Bottom > 0 && bounds.Top < _pvpScroller.ViewportHeight;
        }
        catch
        {
            return true;
        }
    }

    private void UpdatePvpPolling()
    {
        if (PvpPanel == null) return;
        bool want = _session != null && PvpPanelOnScreen();
        if (want && !_pvpPoll.IsEnabled)
        {
            _pvpPoll.Start();
            _ = PollPvpStatusAsync();
        }
        else if (!want && _pvpPoll.IsEnabled)
        {
            _pvpPoll.Stop();
        }
    }

    private (string host, string port) PvpTarget()
        => (string.IsNullOrWhiteSpace(HostBox.Text) ? LaunchEngine.TailscaleHost : HostBox.Text.Trim(),
            string.IsNullOrWhiteSpace(HttpPortBox.Text) ? "32200" : HttpPortBox.Text.Trim());

    private string SelectedPvpMode()
    {
        if (PvpOprRadio.IsChecked == true) return "OutpostRush";
        if (PvpWarRadio.IsChecked == true) return "War";
        if (PvpCtfRadio.IsChecked == true) return "CaptureTheFlag";
        return "Arena3v3";
    }

    private async Task PollPvpStatusAsync()
    {
        if (_session == null || _pvpBusy || _pvpPollInFlight || !PvpPanelOnScreen()) return;
        _pvpPollInFlight = true;
        try
        {
            var (host, port) = PvpTarget();
            string token = _session.SessionToken;
            var res = await GuestApiClient.GetPvpStatusAsync(host, port, token);
            if (_session == null || _session.SessionToken != token || _pvpBusy) return;
            if (res.Ok)
            {
                PvpStatusText.Text = GuestApiClient.FormatPvpStatus(res.Body);
                ApplyPvpFlag(res.Body);
            }
            else if (res.StatusCode != 429) // a rate-limit reply keeps the last status on screen
                PvpStatusText.Text = res.FriendlyMessage();
        }
        finally
        {
            _pvpPollInFlight = false;
        }
    }

    private bool _pvpFlagSync;

    private void ApplyPvpFlag(string body)
    {
        if (PvpFlagCheck == null) return;
        bool? on = GuestApiClient.ReadPvpFlag(body);
        if (on == null) return;
        _pvpFlagSync = true;
        PvpFlagCheck.IsChecked = on;
        _pvpFlagSync = false;
    }

    private async void PvpFlagCheck_Click(object sender, RoutedEventArgs e)
    {
        if (_pvpFlagSync || PvpFlagCheck == null) return;
        bool want = PvpFlagCheck.IsChecked == true;
        if (_session == null)
        {
            PvpStatusText.Text = "Sign in with your guest account to use PvP matches.";
            ApplyPvpFlag("{\"flag\":{\"pvpFlag\":" + (want ? "false" : "true") + "}}");
            return;
        }
        if (_pvpBusy)
        {
            _pvpFlagSync = true;
            PvpFlagCheck.IsChecked = !want;
            _pvpFlagSync = false;
            return;
        }
        _pvpBusy = true;
        PvpJoinButton.IsEnabled = false;
        PvpLeaveButton.IsEnabled = false;
        PvpFlagCheck.IsEnabled = false;
        PvpStatusText.Text = want ? "Turning the PvP flag on…" : "Turning the PvP flag off…";
        try
        {
            var (host, port) = PvpTarget();
            var res = await GuestApiClient.SetPvpFlagAsync(host, port, _session.SessionToken, want);
            if (!res.Ok)
            {
                PvpStatusText.Text = res.FriendlyMessage();
                _pvpFlagSync = true;
                PvpFlagCheck.IsChecked = !want;
                _pvpFlagSync = false;
                AppendLog("PvP flag: " + PvpStatusText.Text, LogLevel.Warn);
                return;
            }
            ApplyPvpFlag(res.Body);
            PvpStatusText.Text = GuestApiClient.FormatPvpStatus(res.Body);
            AppendLog("PvP flag: " + (GuestApiClient.FormatPvpFlag(res.Body)), LogLevel.Ok);
        }
        catch (Exception ex)
        {
            PvpStatusText.Text = "PvP request failed: " + ex.Message;
            _pvpFlagSync = true;
            PvpFlagCheck.IsChecked = !want;
            _pvpFlagSync = false;
        }
        finally
        {
            _pvpBusy = false;
            bool signedIn = _session != null;
            PvpJoinButton.IsEnabled = signedIn;
            PvpLeaveButton.IsEnabled = signedIn;
            PvpFlagCheck.IsEnabled = signedIn;
        }
    }

    private async void PvpJoinButton_Click(object sender, RoutedEventArgs e)
    {
        if (_session == null)
        {
            PvpStatusText.Text = "Sign in with your guest account to use PvP matches.";
            return;
        }
        string mode = SelectedPvpMode();
        await RunPvpActionAsync(mode, (host, port, token) => GuestApiClient.JoinPvpAsync(host, port, token, mode));
    }

    private async void PvpLeaveButton_Click(object sender, RoutedEventArgs e)
    {
        if (_session == null)
        {
            PvpStatusText.Text = "Sign in with your guest account to use PvP matches.";
            return;
        }
        await RunPvpActionAsync(null, (host, port, token) => GuestApiClient.LeavePvpAsync(host, port, token));
    }

    private async Task RunPvpActionAsync(string? joinMode, Func<string, string, string, Task<PvpGuestResult>> call)
    {
        if (_pvpBusy || _session == null) return;
        _pvpBusy = true;
        PvpJoinButton.IsEnabled = false;
        PvpLeaveButton.IsEnabled = false;
        PvpStatusText.Text = joinMode != null ? $"Joining {GuestApiClient.PvpModeLabel(joinMode)}…" : "Leaving…";
        try
        {
            var (host, port) = PvpTarget();
            var res = await call(host, port, _session.SessionToken);
            if (!res.Ok)
            {
                PvpStatusText.Text = res.FriendlyMessage();
                AppendLog("PvP: " + PvpStatusText.Text, LogLevel.Warn);
                return;
            }
            string prefix = "";
            if (joinMode != null)
            {
                prefix = ReadJsonString(res.Body, "message") == "launched"
                    ? $"{GuestApiClient.PvpModeLabel(joinMode)} match started."
                    : $"Joined the {GuestApiClient.PvpModeLabel(joinMode)} queue.";
            }
            else
            {
                bool leftQueue = ReadJsonBool(res.Body, "leftQueue");
                bool leftMatch = ReadJsonBool(res.Body, "leftMatch");
                prefix = leftQueue || leftMatch ? "Left the PvP queue or match." : "You were not queued or in a match.";
            }
            PvpStatusText.Text = GuestApiClient.FormatPvpStatus(res.Body, prefix);
            ApplyPvpFlag(res.Body);
            AppendLog("PvP: " + prefix, LogLevel.Ok);
        }
        catch (Exception ex)
        {
            PvpStatusText.Text = "PvP request failed: " + ex.Message;
        }
        finally
        {
            _pvpBusy = false;
            bool signedIn = _session != null;
            PvpJoinButton.IsEnabled = signedIn;
            PvpLeaveButton.IsEnabled = signedIn;
            if (PvpFlagCheck != null) PvpFlagCheck.IsEnabled = signedIn;
        }
    }

    private static string? ReadJsonString(string json, string prop)
    {
        try
        {
            using var doc = System.Text.Json.JsonDocument.Parse(json);
            return doc.RootElement.TryGetProperty(prop, out var el) && el.ValueKind == System.Text.Json.JsonValueKind.String ? el.GetString() : null;
        }
        catch { return null; }
    }

    private static bool ReadJsonBool(string json, string prop)
    {
        try
        {
            using var doc = System.Text.Json.JsonDocument.Parse(json);
            return doc.RootElement.TryGetProperty(prop, out var el) && el.ValueKind == System.Text.Json.JsonValueKind.True;
        }
        catch { return false; }
    }
}

