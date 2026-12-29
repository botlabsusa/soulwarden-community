using System.Globalization;
using System.Net.Http;
using System.Text;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace SoulwardenLauncher;

public sealed class BackupRow
{
    public string File { get; set; } = "";
    public string Size { get; set; } = "";
    public string Modified { get; set; } = "";
    public string Schema { get; set; } = "";
}

public sealed record AdminJsonReply(TuningResultKind State, int Status, string Message, JsonDocument? Doc, string Body = "")
{
    public bool Ok => State == TuningResultKind.Ok && Doc != null;
}

/// <summary>Authenticated JSON client for /admin/v1/* routes other than the typed tuning client. Never logs the token.</summary>
public static class AdminApi
{
    private static readonly HttpClient Http = new(new HttpClientHandler
    {
        UseProxy = false,
        AllowAutoRedirect = false,
        ServerCertificateCustomValidationCallback = (_, _, _, _) => true,
    })
    { Timeout = TimeSpan.FromSeconds(12) };

    public static async Task<AdminJsonReply> SendAsync(HttpMethod method, string host, string port, string path, string? token, string? body, CancellationToken ct = default)
    {
        if (string.IsNullOrEmpty(token))
            return new AdminJsonReply(TuningResultKind.NoToken, 0, "AdminToken not configured (Guest mode)", null);

        AdminJsonReply? last = null;
        foreach (string scheme in new[] { "http", "https" })
        {
            try
            {
                using var req = new HttpRequestMessage(method, $"{scheme}://{LaunchEngine.FormatHost(host)}:{port}{path}");
                req.Headers.TryAddWithoutValidation("X-Soulwarden-Admin", token);
                if (body != null) req.Content = new StringContent(body, Encoding.UTF8, "application/json");
                using var resp = await Http.SendAsync(req, ct);
                string text = await resp.Content.ReadAsStringAsync(ct);
                int code = (int)resp.StatusCode;
                if (code == 401 || code == 403)
                    return new AdminJsonReply(TuningResultKind.Unauthorized, code, "AdminToken rejected by server", null);
                if (code != 200)
                    return new AdminJsonReply(TuningResultKind.Error, code, $"Server returned HTTP {code}" + Detail(text), null, text);
                try
                {
                    return new AdminJsonReply(TuningResultKind.Ok, code, "ok", JsonDocument.Parse(text));
                }
                catch (Exception ex)
                {
                    return new AdminJsonReply(TuningResultKind.Error, code, "Could not parse server response: " + ex.Message, null);
                }
            }
            catch (OperationCanceledException) when (ct.IsCancellationRequested)
            {
                throw;
            }
            catch (Exception ex)
            {
                var inner = ex.InnerException ?? ex;
                string why = ex is TaskCanceledException ? "timed out" : inner.Message;
                last = new AdminJsonReply(TuningResultKind.Offline, 0, "Server offline (" + why + ")", null);
            }
        }
        return last!;
    }

    private static string Detail(string text)
    {
        try
        {
            using var doc = JsonDocument.Parse(text);
            foreach (var k in new[] { "error", "message" })
                if (doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty(k, out var v) && v.ValueKind == JsonValueKind.String)
                    return ": " + v.GetString();
        }
        catch { }
        return "";
    }
}

public partial class MainWindow
{
    private bool _adminEnabled = true;
    private bool _backupsBusy;
    private bool _worldBusy;

    private void UpdateRoleBadge(bool admin)
    {
        if (admin)
        {
            RoleBadgeText.Text = "ADMIN LAUNCHER";
            RoleBadgeText.Foreground = Brush("#F1D38E");
            RoleBadge.Background = Brush("#2A2416");
            RoleBadge.BorderBrush = Brush("#8A6E33");
            RoleBadge.ToolTip = "Admin panels are available because an AdminToken is configured.";
        }
        else
        {
            RoleBadgeText.Text = "GUEST MODE";
            RoleBadgeText.Foreground = Brush("#C9D0DA");
            RoleBadge.Background = Brush("#1C2531");
            RoleBadge.BorderBrush = Brush("#2E3A4A");
            RoleBadge.ToolTip = "AdminToken not configured (Guest mode). Play still works; admin panels are read-only.";
        }
    }

    private void SetAdminEnabled(bool enabled)
    {
        _adminEnabled = enabled;
        GuestBanner.Visibility = enabled ? Visibility.Collapsed : Visibility.Visible;
        GuestBannerText.Text = "AdminToken not configured (Guest mode). Admin panels are read-only; Play Soulwarden still works.";
        foreach (var s in TuningSliders) s.IsEnabled = enabled;
        PresetVanilla.IsEnabled = enabled;
        PresetBalanced.IsEnabled = enabled;
        PresetRelaxed.IsEnabled = enabled;
        PresetCustom.IsEnabled = enabled;
        FactionCheck.IsEnabled = enabled;
        RespecCheck.IsEnabled = enabled;
        CosmeticsCheck.IsEnabled = enabled;
        BuybackCheck.IsEnabled = enabled;
        FtuePrologueCheck.IsEnabled = enabled;
        BeachBaselineCheck.IsEnabled = enabled;
        RestedXpCheck.IsEnabled = enabled;
        SetPhase56Enabled(enabled);
        SetEndgameEnabled(enabled);
        foreach (var c in BugReportControls()) c.IsEnabled = enabled;
        if (!enabled) BugReportsLine("AdminToken not configured (Guest mode)", LogLevel.Warn);
        TuningReloadButton.IsEnabled = enabled;
        TuningApplyButton.IsEnabled = enabled;
        BackupLabelBox.IsEnabled = enabled;
        BackupCreateButton.IsEnabled = enabled;
        BackupRefreshButton.IsEnabled = enabled;
        WorldRefreshButton.IsEnabled = enabled;
        BuybackButton.IsEnabled = enabled;
        if (!enabled) ClearTerritoryForGuest();
        if (!enabled) ClearGuestsForGuestMode();
        else SetTerritoryControlsEnabled(!_territoryBusy);
        if (enabled) SetGuestControlsEnabled(true);
        if (!enabled)
        {
            BackupStatus.Text = "AdminToken not configured (Guest mode)";
            WorldStatus.Text = "AdminToken not configured (Guest mode)";
            BackupList.ItemsSource = null;
            BackupEmpty.Visibility = Visibility.Visible;
            BackupEmpty.Text = "AdminToken not configured (Guest mode)";
        }
    }

    private void AdminTab_Checked(object sender, RoutedEventArgs e)
    {
        if (!IsLoaded) return;
        bool tuning = TabTuning.IsChecked == true;
        bool backups = TabBackups.IsChecked == true;
        bool world = TabWorld.IsChecked == true;
        bool guests = TabGuests.IsChecked == true;
        bool endgame = TabEndgame.IsChecked == true;
        bool bugs = TabBugReports.IsChecked == true;
        TuningPanel.Visibility = tuning ? Visibility.Visible : Visibility.Collapsed;
        BackupsPanel.Visibility = backups ? Visibility.Visible : Visibility.Collapsed;
        WorldPanel.Visibility = world ? Visibility.Visible : Visibility.Collapsed;
        GuestsPanel.Visibility = guests ? Visibility.Visible : Visibility.Collapsed;
        EndgamePanel.Visibility = endgame ? Visibility.Visible : Visibility.Collapsed;
        BugReportsPanel.Visibility = bugs ? Visibility.Visible : Visibility.Collapsed;
        if (backups) _ = LoadBackupsAsync();
        if (world) _ = LoadWorldAsync();
        if (guests) _ = LoadGuestsAsync();
        if (endgame) _ = LoadEndgameAsync();
        if (bugs) _ = LoadBugReportsAsync();
    }

    private void TuningExpander_RefreshAdmin()
    {
        string token = CurrentToken();
        UpdateRoleBadge(token.Length > 0);
        if (token.Length == 0) SetAdminEnabled(false);
    }

    private bool TryAdminTarget(out string host, out string port, out string token)
    {
        host = HostBox.Text.Trim();
        port = HttpPortBox.Text.Trim();
        token = CurrentToken();
        UpdateRoleBadge(token.Length > 0);
        if (!ValidHost(host) || !ValidPort(port, out _)) return false;
        if (token.Length == 0)
        {
            SetAdminEnabled(false);
            return false;
        }
        return true;
    }

    private static string FormatSize(long bytes)
    {
        if (bytes >= 1024L * 1024L) return (bytes / (1024.0 * 1024.0)).ToString("0.00", CultureInfo.InvariantCulture) + " MB";
        if (bytes >= 1024L) return (bytes / 1024.0).ToString("0.0", CultureInfo.InvariantCulture) + " KB";
        return bytes.ToString(CultureInfo.InvariantCulture) + " B";
    }

    private static string FormatEpoch(long epoch)
    {
        if (epoch <= 0) return "—";
        return DateTimeOffset.FromUnixTimeSeconds(epoch).ToLocalTime().ToString("MMM d, yyyy h:mm tt", CultureInfo.CurrentCulture);
    }

    private void SetLine(TextBlock text, System.Windows.Shapes.Ellipse dot, string message, LogLevel level)
    {
        text.Text = message;
        text.ToolTip = message;
        string c = level switch
        {
            LogLevel.Ok => "#4CC38A",
            LogLevel.Warn => "#E0A93B",
            LogLevel.Error => "#D9534F",
            _ => "#7E8998",
        };
        dot.Fill = Brush(c);
    }

    private async void BackupRefresh_Click(object sender, RoutedEventArgs e) => await LoadBackupsAsync();

    private async Task LoadBackupsAsync()
    {
        if (_backupsBusy) return;
        if (!TryAdminTarget(out string host, out string port, out string token))
        {
            if (CurrentToken().Length == 0) SetLine(BackupStatus, BackupDot, "AdminToken not configured (Guest mode)", LogLevel.Warn);
            else SetLine(BackupStatus, BackupDot, "Invalid host or port", LogLevel.Warn);
            return;
        }
        _backupsBusy = true;
        BackupRefreshButton.IsEnabled = false;
        try
        {
            SetLine(BackupStatus, BackupDot, "Loading snapshots from " + ServerLabel(host) + "…", LogLevel.Info);
            var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/backups", token, null);
            if (!r.Ok)
            {
                SetLine(BackupStatus, BackupDot, r.Message, r.State == TuningResultKind.Offline ? LogLevel.Error : LogLevel.Warn);
                return;
            }
            var root = r.Doc!.RootElement;
            var rows = new List<BackupRow>();
            if (root.TryGetProperty("backups", out var arr) && arr.ValueKind == JsonValueKind.Array)
            {
                foreach (var b in arr.EnumerateArray())
                {
                    string file = b.TryGetProperty("file", out var f) && f.ValueKind == JsonValueKind.String ? f.GetString() ?? "" : "";
                    long size = b.TryGetProperty("sizeBytes", out var sz) && sz.ValueKind == JsonValueKind.Number ? sz.GetInt64() : 0;
                    long mod = b.TryGetProperty("modifiedEpochSec", out var m) && m.ValueKind == JsonValueKind.Number ? m.GetInt64() : 0;
                    int schema = b.TryGetProperty("schemaVersion", out var sc) && sc.ValueKind == JsonValueKind.Number ? sc.GetInt32() : 0;
                    rows.Add(new BackupRow
                    {
                        File = file,
                        Size = FormatSize(size),
                        Modified = FormatEpoch(mod),
                        Schema = schema > 0 ? "v" + schema.ToString(CultureInfo.InvariantCulture) : "—",
                    });
                }
            }
            BackupList.ItemsSource = rows;
            BackupEmpty.Visibility = rows.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
            BackupEmpty.Text = "No snapshots yet.";
            int liveSchema = root.TryGetProperty("schemaVersion", out var lv) && lv.ValueKind == JsonValueKind.Number ? lv.GetInt32() : 0;
            string schemaNote = liveSchema > 0 ? $" · live schema v{liveSchema}" : "";
            SetLine(BackupStatus, BackupDot, $"{rows.Count} snapshot{(rows.Count == 1 ? "" : "s")} on {ServerLabel(host)}{schemaNote}", LogLevel.Ok);
        }
        catch (Exception ex)
        {
            SetLine(BackupStatus, BackupDot, "Could not list snapshots: " + ex.Message, LogLevel.Error);
        }
        finally
        {
            _backupsBusy = false;
            BackupRefreshButton.IsEnabled = _adminEnabled;
        }
    }

    private async void BackupCreate_Click(object sender, RoutedEventArgs e)
    {
        if (_backupsBusy) return;
        if (!TryAdminTarget(out string host, out string port, out string token))
        {
            if (CurrentToken().Length == 0) SetLine(BackupStatus, BackupDot, "AdminToken not configured (Guest mode)", LogLevel.Warn);
            else SetLine(BackupStatus, BackupDot, "Invalid host or port", LogLevel.Warn);
            return;
        }
        string label = BackupLabelBox.Text.Trim();
        if (label.Length == 0) label = "manual";
        var clean = new StringBuilder();
        foreach (char c in label)
        {
            if (char.IsLetterOrDigit(c) || c is '-' or '_') clean.Append(c);
        }
        label = clean.Length == 0 ? "manual" : clean.ToString();
        if (label.Length > 40) label = label[..40];
        _backupsBusy = true;
        BackupCreateButton.IsEnabled = false;
        BackupBusyBar.Visibility = Visibility.Visible;
        try
        {
            SetLine(BackupStatus, BackupDot, "Creating snapshot on " + ServerLabel(host) + "…", LogLevel.Info);
            string body = JsonSerializer.Serialize(new { action = "create", label });
            var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/backups", token, body);
            if (!r.Ok)
            {
                SetLine(BackupStatus, BackupDot, r.Message, LogLevel.Error);
                return;
            }
            var root = r.Doc!.RootElement;
            string file = root.TryGetProperty("file", out var f) && f.ValueKind == JsonValueKind.String ? f.GetString() ?? "" : "snapshot";
            long size = root.TryGetProperty("sizeBytes", out var sz) && sz.ValueKind == JsonValueKind.Number ? sz.GetInt64() : 0;
            SetLine(BackupStatus, BackupDot, $"Created {file} ({FormatSize(size)})", LogLevel.Ok);
            SetStatus($"Snapshot created on {ServerLabel(host)}: {file}", LogLevel.Ok);
        }
        catch (Exception ex)
        {
            SetLine(BackupStatus, BackupDot, "Could not create snapshot: " + ex.Message, LogLevel.Error);
        }
        finally
        {
            _backupsBusy = false;
            BackupCreateButton.IsEnabled = _adminEnabled;
            BackupBusyBar.Visibility = Visibility.Collapsed;
        }
        await LoadBackupsAsyncKeepStatus();
    }

    private async Task LoadBackupsAsyncKeepStatus()
    {
        string keep = BackupStatus.Text;
        var keepBrush = BackupDot.Fill;
        await LoadBackupsAsync();
        if (keep.StartsWith("Created ", StringComparison.Ordinal))
        {
            BackupStatus.Text = keep;
            BackupDot.Fill = keepBrush;
        }
    }

    private async void WorldRefresh_Click(object sender, RoutedEventArgs e) => await LoadWorldAsync();

    private static int? IntProp(JsonElement e, string name)
    {
        if (e.ValueKind == JsonValueKind.Object && e.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.Number)
            return v.GetInt32();
        return null;
    }

    private async Task LoadWorldAsync()
    {
        if (_worldBusy) return;
        if (!TryAdminTarget(out string host, out string port, out string token))
        {
            if (CurrentToken().Length == 0) SetLine(WorldStatus, WorldDot, "AdminToken not configured (Guest mode)", LogLevel.Warn);
            else SetLine(WorldStatus, WorldDot, "Invalid host or port", LogLevel.Warn);
            return;
        }
        _worldBusy = true;
        WorldRefreshButton.IsEnabled = false;
        try
        {
            SetLine(WorldStatus, WorldDot, "Loading world summary from " + ServerLabel(host) + "…", LogLevel.Info);
            var housing = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/housing", token, null);
            var storage = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/storage", token, null);
            var market = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/market?limit=500", token, null);
            var fishing = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/fishing", token, null);
            var territory = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/territory", token, null);

            var problems = new List<string>();
            if (housing.Ok)
            {
                var h = housing.Doc!.RootElement;
                int plots = IntProp(h, "plotCount") ?? 0;
                int houses = IntProp(h, "houseCount") ?? 0;
                WorldHousing.Text = $"{plots} settlement plots";
                WorldHousingSub.Text = $"68 trophies in build 22469132 · {houses} owned house{(houses == 1 ? "" : "s")}";
            }
            else { WorldHousing.Text = "Unavailable"; problems.Add("housing: " + housing.Message); }

            if (storage.Ok)
            {
                var s = storage.Doc!.RootElement;
                int? count = IntProp(s, "settlementCount");
                if (count == null && s.TryGetProperty("settlements", out var arr) && arr.ValueKind == JsonValueKind.Array) count = arr.GetArrayLength();
                if (count == null && s.TryGetProperty("sheds", out var sheds) && sheds.ValueKind == JsonValueKind.Array) count = sheds.GetArrayLength();
                WorldStorage.Text = $"{count ?? 0} settlements";
            }
            else { WorldStorage.Text = "Unavailable"; problems.Add("storage: " + storage.Message); }

            if (market.Ok)
            {
                var m = market.Doc!.RootElement;
                int count = IntProp(m, "count") ?? 0;
                int synthetic = 0, open = 0;
                if (m.TryGetProperty("orders", out var orders) && orders.ValueKind == JsonValueKind.Array)
                {
                    count = orders.GetArrayLength();
                    foreach (var o in orders.EnumerateArray())
                    {
                        if (o.TryGetProperty("isSynthetic", out var syn) && syn.ValueKind == JsonValueKind.True) synthetic++;
                        if (o.TryGetProperty("status", out var st) && st.ValueKind == JsonValueKind.String && st.GetString() == "open") open++;
                    }
                }
                bool buyback = m.TryGetProperty("soloMarketAutoBuyback", out var bb) && bb.ValueKind == JsonValueKind.True;
                WorldMarket.Text = $"{count} active orders · {synthetic} synthetic";
                WorldMarket.ToolTip = $"{open} open · auto-buyback {(buyback ? "on" : "off")}";
            }
            else { WorldMarket.Text = "Unavailable"; problems.Add("market: " + market.Message); }

            if (fishing.Ok)
            {
                var f = fishing.Doc!.RootElement;
                int catchables = 0, hotspots = 0, baits = 0, poles = 0;
                if (f.TryGetProperty("counts", out var c) && c.ValueKind == JsonValueKind.Object)
                {
                    catchables = IntProp(c, "catchables") ?? 0;
                    hotspots = IntProp(c, "hotspots") ?? 0;
                    baits = IntProp(c, "baits") ?? 0;
                    poles = IntProp(c, "poles") ?? 0;
                }
                WorldFishing.Text = $"{catchables} catchables · {hotspots} hotspots";
                WorldFishingSub.Text = $"{baits} baits · {poles} poles";
            }
            else { WorldFishing.Text = "Unavailable"; problems.Add("fishing: " + fishing.Message); }

            housing.Doc?.Dispose();
            storage.Doc?.Dispose();
            market.Doc?.Dispose();
            fishing.Doc?.Dispose();

            if (territory.Ok)
            {
                try { ApplyTerritorySnapshot(territory.Doc!.RootElement); }
                catch (Exception ex) { WorldTerritory.Text = "Unavailable"; problems.Add("territory: " + ex.Message); }
            }
            else { WorldTerritory.Text = "Unavailable"; problems.Add("territory: " + territory.Message); }
            territory.Doc?.Dispose();

            if (problems.Count == 0)
                SetLine(WorldStatus, WorldDot, $"Synced with {ServerLabel(host)} · world summary", LogLevel.Ok);
            else
                SetLine(WorldStatus, WorldDot, "Some world data could not be loaded · " + string.Join(" · ", problems), LogLevel.Warn);
        }
        catch (Exception ex)
        {
            SetLine(WorldStatus, WorldDot, "Could not load world summary: " + ex.Message, LogLevel.Error);
        }
        finally
        {
            _worldBusy = false;
            WorldRefreshButton.IsEnabled = _adminEnabled;
        }
    }

    private async void Buyback_Click(object sender, RoutedEventArgs e)
    {
        if (!TryAdminTarget(out string host, out string port, out string token))
        {
            if (CurrentToken().Length == 0) SetLine(WorldStatus, WorldDot, "AdminToken not configured (Guest mode)", LogLevel.Warn);
            return;
        }
        BuybackButton.IsEnabled = false;
        try
        {
            SetLine(WorldStatus, WorldDot, "Running market auto-buyback on " + ServerLabel(host) + "…", LogLevel.Info);
            var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/market", token, "{\"action\":\"auto_buyback\"}");
            if (!r.Ok)
            {
                SetLine(WorldStatus, WorldDot, r.Message, LogLevel.Error);
                return;
            }
            var root = r.Doc!.RootElement;
            int fulfilled = IntProp(root, "fulfilledOrders") ?? 0;
            long payout = 0;
            if (root.TryGetProperty("totalPayoutCents", out var p) && p.ValueKind == JsonValueKind.Number) payout = p.GetInt64();
            r.Doc.Dispose();
            string coin = (payout / 100.0).ToString("0.00", CultureInfo.InvariantCulture);
            SetLine(WorldStatus, WorldDot, $"Auto-buyback tick · {fulfilled} order{(fulfilled == 1 ? "" : "s")} fulfilled · {coin} coin paid", LogLevel.Ok);
        }
        catch (Exception ex)
        {
            SetLine(WorldStatus, WorldDot, "Auto-buyback failed: " + ex.Message, LogLevel.Error);
        }
        finally
        {
            BuybackButton.IsEnabled = _adminEnabled;
        }
        string keep = WorldStatus.Text;
        var keepBrush = WorldDot.Fill;
        await LoadWorldAsync();
        if (keep.StartsWith("Auto-buyback tick", StringComparison.Ordinal))
        {
            WorldStatus.Text = keep;
            WorldDot.Fill = keepBrush;
        }
    }
}
