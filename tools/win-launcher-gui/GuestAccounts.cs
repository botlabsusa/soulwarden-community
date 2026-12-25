using System.Globalization;
using System.Net.Http;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace SoulwardenLauncher;

/// <summary>One row in the Guest Accounts list.</summary>
public sealed class GuestRow
{
    public long AccountId { get; set; }
    public string Username { get; set; } = "";
    public string DisplayName { get; set; } = "";
    public string SteamId { get; set; } = "";
    public bool Enabled { get; set; }
    public string Status => Enabled ? "Enabled" : "Disabled";
    public Brush StatusBrush { get; set; } = Brushes.Gray;
    public string LastLogin { get; set; } = "Never";
}

/// <summary>Guest Accounts tab: friend accounts and the Require Guest Login toggle (/admin/v1/guests).</summary>
public partial class MainWindow
{
    private bool _guestsBusy;
    private bool _guestsSync;
    private bool _requireGuestAuth;
    private readonly List<GuestRow> _guestRows = new();

    private static readonly Brush GuestEnabledBrush = Frozen("#4CC38A");
    private static readonly Brush GuestDisabledBrush = Frozen("#E0A93B");

    private static Brush Frozen(string hex)
    {
        var b = (Brush)new BrushConverter().ConvertFromString(hex)!;
        b.Freeze();
        return b;
    }

    private static string FormatNs(long ns)
    {
        if (ns <= 0) return "Never";
        try
        {
            return DateTimeOffset.FromUnixTimeMilliseconds(ns / 1_000_000L).ToLocalTime()
                .ToString("MMM d, yyyy h:mm tt", CultureInfo.CurrentCulture);
        }
        catch { return "—"; }
    }

    private static bool ValidGuestUsername(string u)
    {
        if (u.Length < 2 || u.Length > 32) return false;
        foreach (char c in u)
            if (!(char.IsAsciiLetterOrDigit(c) || c == '.' || c == '_' || c == '-')) return false;
        return true;
    }

    private GuestRow? SelectedGuest => GuestList.SelectedItem as GuestRow;

    private void SetGuestControlsEnabled(bool enabled)
    {
        bool on = enabled && _adminEnabled && !_guestsBusy;
        GuestRequireCheck.IsEnabled = on;
        GuestRefreshButton.IsEnabled = _adminEnabled && !_guestsBusy;
        GuestUsernameBox.IsEnabled = on;
        GuestDisplayNameBox.IsEnabled = on;
        GuestPasswordBox.IsEnabled = on;
        GuestCreateButton.IsEnabled = on;
        GuestList.IsEnabled = _adminEnabled;
        UpdateGuestSelectionControls();
    }

    private void UpdateGuestSelectionControls()
    {
        var sel = SelectedGuest;
        bool on = sel != null && _adminEnabled && !_guestsBusy;
        GuestToggleButton.IsEnabled = on;
        GuestResetPasswordBox.IsEnabled = on;
        GuestResetButton.IsEnabled = on;
        GuestDeleteButton.IsEnabled = on;
        GuestToggleButton.Content = sel != null && !sel.Enabled ? "Enable" : "Disable";
        GuestSelectedText.Text = sel == null
            ? (_guestRows.Count == 0 ? "No guest account selected." : "Select a guest account above to manage it.")
            : "Selected: " + sel.Username + " (" + sel.Status + ")";
    }

    private void ClearGuestsForGuestMode()
    {
        _guestsSync = true;
        try { GuestRequireCheck.IsChecked = false; }
        finally { _guestsSync = false; }
        _requireGuestAuth = false;
        _guestRows.Clear();
        GuestList.ItemsSource = null;
        GuestEmpty.Visibility = Visibility.Visible;
        GuestEmpty.Text = "AdminToken not configured (Guest mode)";
        GuestCountText.Text = "";
        GuestPasswordBox.Clear();
        GuestResetPasswordBox.Clear();
        SetLine(GuestStatus, GuestDot, "AdminToken not configured (Guest mode)", LogLevel.Warn);
        SetGuestControlsEnabled(false);
    }

    private async void GuestRefresh_Click(object sender, RoutedEventArgs e) => await LoadGuestsAsync();

    /// <summary>Loads GET /admin/v1/guests. Never throws.</summary>
    private async Task LoadGuestsAsync(string? keepStatus = null, LogLevel keepLevel = LogLevel.Ok)
    {
        if (_guestsBusy) return;
        if (!TryAdminTarget(out string host, out string port, out string token))
        {
            if (CurrentToken().Length == 0) ClearGuestsForGuestMode();
            else SetLine(GuestStatus, GuestDot, "Enter a valid server host and HTTP port.", LogLevel.Warn);
            return;
        }
        SetAdminEnabled(true);
        _guestsBusy = true;
        SetGuestControlsEnabled(false);
        try
        {
            SetLine(GuestStatus, GuestDot, "Loading guest accounts from " + ServerLabel(host) + "…", LogLevel.Info);
            var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/guests", token, null);
            if (!r.Ok)
            {
                SetLine(GuestStatus, GuestDot, r.Message, r.State == TuningResultKind.Unauthorized ? LogLevel.Warn : LogLevel.Error);
                return;
            }
            try { ApplyGuestSnapshot(r.Doc!.RootElement); }
            finally { r.Doc?.Dispose(); }
            if (keepStatus != null) SetLine(GuestStatus, GuestDot, keepStatus, keepLevel);
            else SetLine(GuestStatus, GuestDot,
                $"Synced with {ServerLabel(host)} · {_guestRows.Count} guest account{(_guestRows.Count == 1 ? "" : "s")} · Require Guest Login {(_requireGuestAuth ? "on" : "off")}",
                LogLevel.Ok);
        }
        catch (Exception ex)
        {
            SetLine(GuestStatus, GuestDot, "Could not load guest accounts: " + ex.Message, LogLevel.Error);
        }
        finally
        {
            _guestsBusy = false;
            SetGuestControlsEnabled(true);
        }
    }

    private void ApplyGuestSnapshot(JsonElement root)
    {
        long keepId = SelectedGuest?.AccountId ?? -1;
        _requireGuestAuth = root.ValueKind == JsonValueKind.Object && root.TryGetProperty("requireGuestAuth", out var rq) && rq.ValueKind == JsonValueKind.True;
        _guestsSync = true;
        try { GuestRequireCheck.IsChecked = _requireGuestAuth; }
        finally { _guestsSync = false; }

        _guestRows.Clear();
        if (root.ValueKind == JsonValueKind.Object && root.TryGetProperty("guests", out var arr) && arr.ValueKind == JsonValueKind.Array)
        {
            foreach (var g in arr.EnumerateArray())
            {
                if (g.ValueKind != JsonValueKind.Object) continue;
                bool enabled = !(g.TryGetProperty("enabled", out var en) && en.ValueKind == JsonValueKind.False);
                long last = LongProp(g, "lastLoginNs");
                _guestRows.Add(new GuestRow
                {
                    AccountId = LongProp(g, "accountId"),
                    Username = StrProp(g, "username"),
                    DisplayName = StrProp(g, "displayName"),
                    SteamId = StrProp(g, "steamId"),
                    Enabled = enabled,
                    StatusBrush = enabled ? GuestEnabledBrush : GuestDisabledBrush,
                    LastLogin = FormatNs(last),
                });
            }
        }
        GuestList.ItemsSource = null;
        GuestList.ItemsSource = _guestRows;
        var again = _guestRows.FirstOrDefault(x => x.AccountId == keepId);
        if (again != null) GuestList.SelectedItem = again;
        GuestEmpty.Visibility = _guestRows.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        GuestEmpty.Text = "No guest accounts yet. Create one above.";
        GuestCountText.Text = _guestRows.Count + (_guestRows.Count == 1 ? " account" : " accounts");
        UpdateGuestSelectionControls();
    }

    private void GuestList_SelectionChanged(object sender, SelectionChangedEventArgs e) => UpdateGuestSelectionControls();

    /// <summary>Sends one POST /admin/v1/guests action, then reloads the list. Returns true on success.</summary>
    private async Task<bool> RunGuestActionAsync(Dictionary<string, object> body, string describe)
    {
        if (_guestsBusy) return false;
        if (!TryAdminTarget(out string host, out string port, out string token))
        {
            if (CurrentToken().Length == 0) ClearGuestsForGuestMode();
            return false;
        }
        _guestsBusy = true;
        SetGuestControlsEnabled(false);
        bool ok = false;
        string status;
        LogLevel level;
        try
        {
            SetLine(GuestStatus, GuestDot, describe + " on " + ServerLabel(host) + "…", LogLevel.Info);
            string json = JsonSerializer.Serialize(body);
            var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/guests", token, json);
            ok = r.Ok;
            if (ok)
            {
                status = describe + " · done";
                level = LogLevel.Ok;
            }
            else
            {
                status = describe + " failed · " + r.Message;
                level = r.State == TuningResultKind.Unauthorized ? LogLevel.Warn : LogLevel.Error;
            }
            r.Doc?.Dispose();
        }
        catch (Exception ex)
        {
            status = describe + " failed · " + ex.Message;
            level = LogLevel.Error;
        }
        finally
        {
            _guestsBusy = false;
            SetGuestControlsEnabled(true);
        }
        await LoadGuestsAsync(status, level);
        return ok;
    }

    private async void GuestRequire_Click(object sender, RoutedEventArgs e)
    {
        if (_guestsSync) return;
        bool want = GuestRequireCheck.IsChecked == true;
        if (!_adminEnabled || _guestsBusy)
        {
            _guestsSync = true;
            try { GuestRequireCheck.IsChecked = _requireGuestAuth; }
            finally { _guestsSync = false; }
            return;
        }
        await RunGuestActionAsync(
            new Dictionary<string, object> { ["action"] = "set_require_guest_auth", ["requireGuestAuth"] = want },
            want ? "Require Guest Login turned on" : "Require Guest Login turned off");
        // Always reflect the server's persisted value.
        _guestsSync = true;
        try { GuestRequireCheck.IsChecked = _requireGuestAuth; }
        finally { _guestsSync = false; }
    }

    private async void GuestCreate_Click(object sender, RoutedEventArgs e)
    {
        string user = GuestUsernameBox.Text.Trim();
        string display = GuestDisplayNameBox.Text.Trim();
        string password = GuestPasswordBox.Password;
        if (!ValidGuestUsername(user))
        {
            SetLine(GuestStatus, GuestDot, "Username must be 2-32 characters using letters, digits, '.', '_' or '-'.", LogLevel.Warn);
            return;
        }
        if (password.Length < 6)
        {
            SetLine(GuestStatus, GuestDot, "Password must be at least 6 characters.", LogLevel.Warn);
            return;
        }
        var body = new Dictionary<string, object> { ["action"] = "create", ["username"] = user, ["password"] = password };
        if (display.Length > 0) body["displayName"] = display;
        bool ok = await RunGuestActionAsync(body, "Create guest account '" + user + "'");
        GuestPasswordBox.Clear();
        if (ok)
        {
            GuestUsernameBox.Clear();
            GuestDisplayNameBox.Clear();
            var created = _guestRows.FirstOrDefault(x => string.Equals(x.Username, user, StringComparison.OrdinalIgnoreCase));
            if (created != null) GuestList.SelectedItem = created;
        }
    }

    private async void GuestToggle_Click(object sender, RoutedEventArgs e)
    {
        var sel = SelectedGuest;
        if (sel == null) return;
        bool enable = !sel.Enabled;
        await RunGuestActionAsync(
            new Dictionary<string, object> { ["action"] = "set_enabled", ["accountId"] = sel.AccountId, ["enabled"] = enable },
            (enable ? "Enable" : "Disable") + " guest account '" + sel.Username + "'");
    }

    private async void GuestReset_Click(object sender, RoutedEventArgs e)
    {
        var sel = SelectedGuest;
        if (sel == null)
        {
            SetLine(GuestStatus, GuestDot, "Select a guest account first.", LogLevel.Warn);
            return;
        }
        string password = GuestResetPasswordBox.Password;
        if (password.Length < 6)
        {
            SetLine(GuestStatus, GuestDot, "New password must be at least 6 characters.", LogLevel.Warn);
            return;
        }
        await RunGuestActionAsync(
            new Dictionary<string, object> { ["action"] = "reset_password", ["accountId"] = sel.AccountId, ["password"] = password },
            "Reset password for guest account '" + sel.Username + "'");
        GuestResetPasswordBox.Clear();
    }

    private async void GuestDelete_Click(object sender, RoutedEventArgs e)
    {
        var sel = SelectedGuest;
        if (sel == null) return;
        var answer = MessageBox.Show(this,
            "Delete guest account '" + sel.Username + "'?\n\nThis removes the account and signs out its active sessions.",
            "Delete Guest Account", MessageBoxButton.YesNo, MessageBoxImage.Warning, MessageBoxResult.No);
        if (answer != MessageBoxResult.Yes) return;
        await RunGuestActionAsync(
            new Dictionary<string, object> { ["action"] = "delete", ["accountId"] = sel.AccountId },
            "Delete guest account '" + sel.Username + "'");
    }
}
