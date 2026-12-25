using System.Globalization;
using System.Net.Http;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace SoulwardenLauncher;

public sealed class TerritoryChoice
{
    public int Id { get; set; }
    public string Name { get; set; } = "";
    public int ActiveBuffCount { get; set; }
    public int StationCount { get; set; }
    public int MinTier { get; set; }
    public int MaxTier { get; set; }
    public override string ToString() => Name;
}

internal sealed class BuffInfo
{
    public string Id = "";
    public string Name = "";
    public string Category = "";
    public string Description = "";
    public int GsBonus;
    public double PercentBonus;
}

internal sealed class ActiveBuffInfo
{
    public int TerritoryId;
    public string BuffId = "";
    public long RemainingSeconds;
}

/// <summary>Phase 4C: Town Projects, Territory Planning and 3-day Lifestyle Buffs (/admin/v1/territory).</summary>
public partial class MainWindow
{
    private const int DefaultTerritoryId = 12; // Monarch's Bluffs
    private bool _territoryBusy;
    private bool _territorySync;
    private bool _territoryLoaded;
    private int _territorySelected = DefaultTerritoryId;
    private int _buffCatalogCount = 12;
    private readonly List<BuffInfo> _buffCatalog = new();
    private readonly List<ActiveBuffInfo> _activeBuffs = new();
    private readonly List<TerritoryChoice> _territories = new();
    private readonly List<(JsonElement Mission, int TerritoryId, string Status)> _missions = new();

    private static string StrProp(JsonElement e, string name) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : "";

    private static long LongProp(JsonElement e, string name) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.Number ? v.GetInt64() : 0;

    private static string FormatRemaining(long seconds)
    {
        if (seconds <= 0) return "expired";
        if (seconds >= 3600) return ((seconds + 3599) / 3600).ToString(CultureInfo.InvariantCulture) + "h";
        return Math.Max(1, (seconds + 59) / 60).ToString(CultureInfo.InvariantCulture) + "m";
    }

    private static string BuffBonus(BuffInfo b)
    {
        if (b.GsBonus > 0) return "+" + b.GsBonus.ToString(CultureInfo.InvariantCulture) + " GS";
        if (b.PercentBonus > 0) return "+" + Math.Round(b.PercentBonus * 100).ToString(CultureInfo.InvariantCulture) + "%";
        return b.Category;
    }

    private bool TerritoryAll => _territorySelected == 0;

    private int ActiveBuffsIn(int territoryId) => _activeBuffs.Count(a => a.TerritoryId == territoryId);

    /// <summary>Loads /admin/v1/territory and refreshes the summary card and control panel. Never throws.</summary>
    private async Task LoadTerritoryAsync(string host, string port, string token, List<string> problems)
    {
        var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/territory", token, null);
        if (!r.Ok)
        {
            WorldTerritory.Text = "Unavailable";
            problems.Add("territory: " + r.Message);
            return;
        }
        try { ApplyTerritorySnapshot(r.Doc!.RootElement); }
        finally { r.Doc?.Dispose(); }
    }

    private void ApplyTerritorySnapshot(JsonElement root)
    {
        int settlements = IntProp(root, "settlementCount") ?? 0;
        int catalog = IntProp(root, "buffCatalogCount") ?? 0;
        int active = IntProp(root, "activeBuffCount") ?? 0;
        int activeMissions = IntProp(root, "activeMissionCount") ?? 0;
        int doneMissions = IntProp(root, "completedMissionCount") ?? 0;
        if (catalog > 0) _buffCatalogCount = catalog;

        _territories.Clear();
        if (root.TryGetProperty("settlements", out var st) && st.ValueKind == JsonValueKind.Array)
        {
            foreach (var s in st.EnumerateArray())
            {
                var t = new TerritoryChoice
                {
                    Id = IntProp(s, "id") ?? 0,
                    Name = StrProp(s, "name"),
                    ActiveBuffCount = IntProp(s, "activeBuffCount") ?? 0,
                };
                if (s.TryGetProperty("stations", out var stations) && stations.ValueKind == JsonValueKind.Array)
                {
                    t.StationCount = stations.GetArrayLength();
                    var tiers = stations.EnumerateArray().Select(x => IntProp(x, "tier") ?? 0).Where(x => x > 0).ToList();
                    if (tiers.Count > 0) { t.MinTier = tiers.Min(); t.MaxTier = tiers.Max(); }
                }
                _territories.Add(t);
            }
        }
        if (settlements == 0) settlements = _territories.Count;

        _buffCatalog.Clear();
        if (root.TryGetProperty("buffCatalog", out var bc) && bc.ValueKind == JsonValueKind.Array)
        {
            foreach (var b in bc.EnumerateArray())
            {
                double pct = b.TryGetProperty("percentBonus", out var p) && p.ValueKind == JsonValueKind.Number ? p.GetDouble() : 0;
                _buffCatalog.Add(new BuffInfo
                {
                    Id = StrProp(b, "id"),
                    Name = StrProp(b, "name"),
                    Category = StrProp(b, "category"),
                    Description = StrProp(b, "description"),
                    GsBonus = IntProp(b, "craftingGsBonus") ?? 0,
                    PercentBonus = pct,
                });
            }
        }

        _activeBuffs.Clear();
        if (root.TryGetProperty("activeBuffs", out var ab) && ab.ValueKind == JsonValueKind.Array)
        {
            foreach (var a in ab.EnumerateArray())
            {
                _activeBuffs.Add(new ActiveBuffInfo
                {
                    TerritoryId = IntProp(a, "territoryId") ?? 0,
                    BuffId = StrProp(a, "buffId"),
                    RemainingSeconds = LongProp(a, "remainingSeconds"),
                });
            }
        }

        _missions.Clear();
        if (root.TryGetProperty("missions", out var ms) && ms.ValueKind == JsonValueKind.Array)
        {
            foreach (var m in ms.EnumerateArray())
                _missions.Add((m.Clone(), IntProp(m, "territoryId") ?? 0, StrProp(m, "status")));
        }

        _territoryLoaded = true;
        WorldTerritory.Text = $"{settlements} settlements · {active}/{_buffCatalogCount} active buffs";
        WorldTerritory.ToolTip = WorldTerritory.Text;
        WorldTerritorySub.Text = $"{activeMissions} active / {doneMissions} done missions · 3-day lifestyle buffs";
        PopulateTerritoryCombo();
        RenderTerritoryPanel();
    }

    private void PopulateTerritoryCombo()
    {
        _territorySync = true;
        try
        {
            var items = new List<TerritoryChoice>(_territories.OrderBy(t => t.Name, StringComparer.CurrentCultureIgnoreCase));
            items.Add(new TerritoryChoice { Id = 0, Name = "All Settlements" });
            TerritorySettlementCombo.ItemsSource = items;
            var pick = items.FirstOrDefault(t => t.Id == _territorySelected)
                       ?? items.FirstOrDefault(t => t.Id == DefaultTerritoryId)
                       ?? items.FirstOrDefault();
            TerritorySettlementCombo.SelectedItem = pick;
            if (pick != null) _territorySelected = pick.Id;
        }
        finally { _territorySync = false; }
    }

    private void RenderTerritoryPanel()
    {
        _territorySync = true;
        try
        {
            TerritoryBuffGrid.Children.Clear();
            if (!_territoryLoaded || _buffCatalog.Count == 0)
            {
                TerritoryBuffEmpty.Visibility = Visibility.Visible;
                TerritoryBuffEmpty.Text = _adminEnabled ? "Lifestyle Buffs not loaded." : "AdminToken not configured (Guest mode)";
                TerritoryMissionLine.Text = "";
                TerritorySettlementNote.Text = "";
                return;
            }
            TerritoryBuffEmpty.Visibility = Visibility.Collapsed;
            int n = _territories.Count;
            foreach (var b in _buffCatalog)
            {
                bool isActive;
                string state;
                if (TerritoryAll)
                {
                    int hits = _territories.Count(t => _activeBuffs.Any(a => a.TerritoryId == t.Id && a.BuffId == b.Id));
                    isActive = n > 0 && hits == n;
                    state = hits == 0 ? "off" : hits == n ? FormatRemaining(MinRemaining(b.Id, null)) + " · all" : $"{hits}/{n} settlements";
                }
                else
                {
                    var hit = _activeBuffs.FirstOrDefault(a => a.TerritoryId == _territorySelected && a.BuffId == b.Id);
                    isActive = hit != null;
                    state = hit != null ? FormatRemaining(hit.RemainingSeconds) + " left" : "off";
                }
                var content = new StackPanel { Orientation = Orientation.Horizontal };
                content.Children.Add(new TextBlock { Text = b.Name, Foreground = Brush(isActive ? "#F1D38E" : "#E6E1D6"), FontSize = 13, VerticalAlignment = VerticalAlignment.Center });
                content.Children.Add(new TextBlock { Text = BuffBonus(b), Foreground = Brush("#8D98A8"), FontSize = 12, Margin = new Thickness(8, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center });
                content.Children.Add(new TextBlock { Text = "· " + state, Foreground = Brush(isActive ? "#4CC38A" : "#5F6B7A"), FontSize = 12, Margin = new Thickness(6, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center });
                var cb = new CheckBox
                {
                    Content = content,
                    IsChecked = isActive,
                    IsEnabled = _adminEnabled && !_territoryBusy,
                    Tag = b.Id,
                    Margin = new Thickness(2, 4, 8, 4),
                    ToolTip = string.IsNullOrEmpty(b.Description) ? b.Name : b.Description + " · 3 days",
                };
                System.Windows.Automation.AutomationProperties.SetName(cb, b.Name);
                cb.Checked += TerritoryBuff_Toggled;
                cb.Unchecked += TerritoryBuff_Toggled;
                TerritoryBuffGrid.Children.Add(cb);
            }

            var sel = _territories.FirstOrDefault(t => t.Id == _territorySelected);
            if (TerritoryAll)
            {
                TerritorySettlementNote.Text = $"{_activeBuffs.Count} active buff{(_activeBuffs.Count == 1 ? "" : "s")} across {n} settlements";
            }
            else if (sel != null)
            {
                string tiers = sel.MinTier == 0 ? "" : sel.MinTier == sel.MaxTier ? $" · tier {sel.MinTier}" : $" · tiers {sel.MinTier}–{sel.MaxTier}";
                int c = ActiveBuffsIn(sel.Id);
                TerritorySettlementNote.Text = $"{c}/{_buffCatalogCount} active here · {sel.StationCount} stations{tiers}";
            }
            else TerritorySettlementNote.Text = "";

            var mine = _missions.Where(m => TerritoryAll || m.TerritoryId == _territorySelected).ToList();
            int avail = mine.Count(m => m.Status == "available");
            int prog = mine.Count(m => m.Status is "active" or "in_progress" or "started");
            int done = mine.Count(m => m.Status is "completed" or "complete" or "claimed");
            string where = TerritoryAll ? "all settlements" : sel?.Name ?? "settlement";
            TerritoryMissionLine.Text = mine.Count == 0
                ? $"Town Project Board · {where}: no missions yet · use Refresh Town Board"
                : $"Town Project Board · {where}: {mine.Count} mission{(mine.Count == 1 ? "" : "s")} · {avail} available · {prog} in progress · {done} done";
            TerritoryMissionLine.ToolTip = TerritoryMissionLine.Text;
        }
        finally { _territorySync = false; }
        SetTerritoryControlsEnabled(_adminEnabled && !_territoryBusy);
    }

    private long MinRemaining(string buffId, int? territoryId)
    {
        var hits = _activeBuffs.Where(a => a.BuffId == buffId && (territoryId == null || a.TerritoryId == territoryId)).Select(a => a.RemainingSeconds).ToList();
        return hits.Count == 0 ? 0 : hits.Min();
    }

    private void SetTerritoryControlsEnabled(bool enabled)
    {
        TerritorySettlementCombo.IsEnabled = enabled;
        TerritoryGsBuffsButton.IsEnabled = enabled;
        TerritoryRenewButton.IsEnabled = enabled;
        TerritoryRefreshBoardButton.IsEnabled = enabled;
        foreach (var child in TerritoryBuffGrid.Children)
            if (child is CheckBox cb) cb.IsEnabled = enabled;
    }

    private void ClearTerritoryForGuest()
    {
        _territoryLoaded = false;
        _territorySync = true;
        try
        {
            TerritorySettlementCombo.ItemsSource = new List<TerritoryChoice> { new() { Id = DefaultTerritoryId, Name = "Monarch's Bluffs" } };
            TerritorySettlementCombo.SelectedIndex = 0;
            _territorySelected = DefaultTerritoryId;
            TerritoryBuffGrid.Children.Clear();
        }
        finally { _territorySync = false; }
        TerritoryBuffEmpty.Visibility = Visibility.Visible;
        TerritoryBuffEmpty.Text = "AdminToken not configured (Guest mode)";
        TerritoryMissionLine.Text = "";
        TerritorySettlementNote.Text = "";
        WorldTerritory.Text = "—";
        SetTerritoryControlsEnabled(false);
    }

    private void TerritorySettlement_Changed(object sender, SelectionChangedEventArgs e)
    {
        if (_territorySync) return;
        if (TerritorySettlementCombo.SelectedItem is TerritoryChoice t)
        {
            _territorySelected = t.Id;
            RenderTerritoryPanel();
        }
    }

    private async void TerritoryBuff_Toggled(object sender, RoutedEventArgs e)
    {
        if (_territorySync || sender is not CheckBox cb || cb.Tag is not string buffId) return;
        bool turnOn = cb.IsChecked == true;
        string name = _buffCatalog.FirstOrDefault(b => b.Id == buffId)?.Name ?? buffId;
        var body = new Dictionary<string, object> { ["action"] = turnOn ? "activate_buff" : "deactivate_buff", ["buffId"] = buffId };
        if (TerritoryAll) body["allSettlements"] = true; else body["territoryId"] = _territorySelected;
        string where = TerritoryScopeLabel();
        await RunTerritoryActionAsync(body, (affected) => $"{(turnOn ? "Activated" : "Deactivated")} {name} · {where} · 3-day Lifestyle Buff");
    }

    private async void TerritoryGsBuffs_Click(object sender, RoutedEventArgs e)
    {
        var body = new Dictionary<string, object> { ["action"] = "renew_all_buffs", ["preset"] = "crafting_gs" };
        if (TerritoryAll) body["allSettlements"] = true; else body["territoryId"] = _territorySelected;
        string where = TerritoryScopeLabel();
        await RunTerritoryActionAsync(body, affected => $"All +5 GS crafting buffs active for 3 days · {where} · {affected} buff{(affected == 1 ? "" : "s")}");
    }

    private async void TerritoryRenew_Click(object sender, RoutedEventArgs e)
    {
        var body = new Dictionary<string, object> { ["action"] = "renew_all_buffs" };
        if (TerritoryAll) body["allSettlements"] = true; else body["territoryId"] = _territorySelected;
        string where = TerritoryScopeLabel();
        await RunTerritoryActionAsync(body, affected => $"Renewed active Lifestyle Buffs for 3 days · {where} · {affected} buff{(affected == 1 ? "" : "s")}");
    }

    private async void TerritoryRefreshBoard_Click(object sender, RoutedEventArgs e)
    {
        var body = new Dictionary<string, object> { ["action"] = "refresh_board" };
        if (TerritoryAll)
        {
            // The board refresh is per settlement; refresh each one.
            await RunTerritoryActionAsync(body, _ => "", refreshAll: true);
            return;
        }
        body["territoryId"] = _territorySelected;
        string where = TerritoryScopeLabel();
        await RunTerritoryActionAsync(body, affected => $"Town Project Board refreshed · {where} · {affected} mission{(affected == 1 ? "" : "s")}");
    }

    private string TerritoryScopeLabel()
    {
        if (TerritoryAll) return "All Settlements";
        return _territories.FirstOrDefault(t => t.Id == _territorySelected)?.Name ?? ("territory " + _territorySelected.ToString(CultureInfo.InvariantCulture));
    }

    private async Task RunTerritoryActionAsync(Dictionary<string, object> body, Func<int, string> describe, bool refreshAll = false)
    {
        if (_territoryBusy) { RenderTerritoryPanel(); return; }
        if (!TryAdminTarget(out string host, out string port, out string token))
        {
            if (CurrentToken().Length == 0) SetLine(WorldStatus, WorldDot, "AdminToken not configured (Guest mode)", LogLevel.Warn);
            RenderTerritoryPanel();
            return;
        }
        _territoryBusy = true;
        SetTerritoryControlsEnabled(false);
        string result;
        LogLevel level;
        try
        {
            SetLine(WorldStatus, WorldDot, "Updating territory on " + ServerLabel(host) + "…", LogLevel.Info);
            if (refreshAll)
            {
                int total = 0, ok = 0;
                string? err = null;
                foreach (var t in _territories.ToList())
                {
                    var one = new Dictionary<string, object>(body) { ["territoryId"] = t.Id };
                    var rr = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/territory", token, JsonSerializer.Serialize(one));
                    if (rr.Ok) { ok++; total += IntProp(rr.Doc!.RootElement, "affectedCount") ?? 0; }
                    else err ??= rr.Message;
                    rr.Doc?.Dispose();
                }
                if (err == null) { result = $"Town Project Board refreshed · All Settlements · {ok} settlements · {total} missions"; level = LogLevel.Ok; }
                else { result = $"Town Project Board refresh incomplete ({ok}/{_territories.Count}) · " + err; level = LogLevel.Warn; }
            }
            else
            {
                var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/territory", token, JsonSerializer.Serialize(body));
                if (r.Ok)
                {
                    int affected = IntProp(r.Doc!.RootElement, "affectedCount") ?? 0;
                    result = describe(affected);
                    level = LogLevel.Ok;
                }
                else
                {
                    result = r.Message;
                    level = r.State == TuningResultKind.Offline ? LogLevel.Error : LogLevel.Warn;
                }
                r.Doc?.Dispose();
            }
        }
        catch (Exception ex)
        {
            result = "Territory update failed: " + ex.Message;
            level = LogLevel.Error;
        }
        finally
        {
            _territoryBusy = false;
        }
        await LoadWorldAsync();
        SetLine(WorldStatus, WorldDot, result, level);
        SetTerritoryControlsEnabled(_adminEnabled);
    }
}
