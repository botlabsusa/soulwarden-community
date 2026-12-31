using System.Globalization;
using System.Net.Http;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace SoulwardenLauncher;

public sealed class EndgameRow
{
    public string Title { get; set; } = "";
    public string Detail { get; set; } = "";
    public string Id { get; set; } = "";
    public int Slot { get; set; }
    public int Container { get; set; } = 1;
    public override string ToString() => Title;
}

public sealed class MutExpeditionRow
{
    public string Mode { get; set; } = "";
    public string Title { get; set; } = "";
    public string Active { get; set; } = "";
    public Brush ActiveBrush { get; set; } = Brushes.Gray;
    public string Elemental { get; set; } = "";
    public string Promotion { get; set; } = "";
    public string Curse { get; set; } = "";
}

public sealed class ChoiceItem
{
    public string Id { get; set; } = "";
    public string Label { get; set; } = "";
    public override string ToString() => Label;
}

/// <summary>
/// Phase 5 &amp; 6 tab: Mounts (/admin/v1/mounts), Salvage &amp; Repair (/admin/v1/salvage-repair),
/// Shrine &amp; Travel Network (/admin/v1/travel-network), Mutated Expeditions (/admin/v1/mutators).
/// Every call goes through AdminApi (X-Soulwarden-Admin) and reports inline; nothing throws to the UI.
/// </summary>
public partial class MainWindow
{
    private bool _endgameBusy;
    private bool _endgameSync;
    private bool _endgameLoadedOnce;
    private string _endgameCharacter = "";
    private readonly List<ChoiceItem> _travelPlaces = new();
    private readonly HashSet<string> _travelDiscovered = new(StringComparer.Ordinal);
    private long _azothCap = 2500;
    private long _repairPartsCap = 2000;
    private readonly List<string> _mutModes = new();
    private readonly Dictionary<string, CheckBox> _mutActiveChecks = new();

    private static readonly Dictionary<string, string> ExpeditionNames = new(StringComparer.OrdinalIgnoreCase)
    {
        ["DungeonShatteredObelisk"] = "Shattered Obelisk",
        ["DungeonRestlessShores01"] = "Barnacles & Black Powder",
        ["DungeonEbonscale00"] = "Dynasty Shipyard",
        ["DungeonEdengrove00"] = "Garden of Genesis",
        ["DungeonReekwater00"] = "Lazarus Instrumentality",
        ["DungeonCutlassKeys00"] = "Tempest's Heart",
        ["DungeonGreatCleave01"] = "The Ennead",
        ["DungeonShatterMtn00"] = "Savage Divide",
        ["DungeonBrimstoneSands00"] = "Empyrean Forge",
        ["DungeonFirstLight01"] = "Starstone Barrows (mutable)",
        ["DungeonGreatCleave00"] = "Depths (mutable)",
    };

    private static string ExpeditionTitle(string mode) =>
        ExpeditionNames.TryGetValue(mode, out var n) ? n : mode;

    // ---------- JSON helpers ----------
    private static string JStr(JsonElement e, string k, string d = "") =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(k, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() ?? d : d;
    private static double JNum(JsonElement e, string k, double d = 0) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(k, out var v) && v.ValueKind == JsonValueKind.Number ? v.GetDouble() : d;
    private static bool JBool(JsonElement e, string k, bool d = false) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(k, out var v) && (v.ValueKind == JsonValueKind.True || v.ValueKind == JsonValueKind.False) ? v.GetBoolean() : d;
    private static bool JArr(JsonElement e, string k, out JsonElement arr)
    {
        arr = default;
        return e.ValueKind == JsonValueKind.Object && e.TryGetProperty(k, out arr) && arr.ValueKind == JsonValueKind.Array;
    }
    private static string N0(double v) => Math.Round(v).ToString("#,0", CultureInfo.InvariantCulture);
    private static string N1(double v) => v.ToString("0.##", CultureInfo.InvariantCulture);

    private static string Enc(string s) => Uri.EscapeDataString(s);

    private static string JsonBody(Action<Utf8JsonWriter> write)
    {
        using var ms = new System.IO.MemoryStream();
        using (var w = new Utf8JsonWriter(ms))
        {
            w.WriteStartObject();
            write(w);
            w.WriteEndObject();
        }
        return System.Text.Encoding.UTF8.GetString(ms.ToArray());
    }

    private void EndgameLine(string card, string message, LogLevel level)
    {
        switch (card)
        {
            case "mount": SetLine(MountStatus, MountDot, message, level); break;
            case "salvage": SetLine(SalvageStatus, SalvageDot, message, level); break;
            case "travel": SetLine(TravelStatus, TravelDot, message, level); break;
            case "p9": SetLine(P9Status, P9Dot, message, level); break;
            default: SetLine(MutStatus, MutDot, message, level); break;
        }
    }

    private static LogLevel LevelOf(AdminJsonReply r) =>
        r.State == TuningResultKind.Offline ? LogLevel.Error : LogLevel.Warn;

    /// <summary>Checks host/token; writes a friendly inline status when admin access is unavailable.</summary>
    private bool EndgameTarget(string card, out string host, out string port, out string token)
    {
        if (TryAdminTarget(out host, out port, out token)) return true;
        EndgameLine(card, CurrentToken().Length == 0 ? "AdminToken not configured (Guest mode)" : "Invalid host or port", LogLevel.Warn);
        return false;
    }

    private bool NeedCharacter(string card)
    {
        if (!string.IsNullOrEmpty(_endgameCharacter)) return true;
        EndgameLine(card, "Select a character first.", LogLevel.Warn);
        return false;
    }

    // ---------- enable / load ----------
    private void SetEndgameEnabled(bool enabled)
    {
        if (PlayersSection == null) return;
        foreach (var c in EndgameControls()) c.IsEnabled = enabled;
        if (!enabled)
        {
            foreach (var card in new[] { "mount", "salvage", "travel", "mut" })
                EndgameLine(card, "AdminToken not configured (Guest mode)", LogLevel.Warn);
            SetPhase9Enabled(false);
            SetPhase11Enabled(false);
        }
    }

    private UIElement[] EndgameControls() => _endgameControlsCache ??= EndgameControlsCore().Concat(Phase9Controls()).Concat(Phase11Controls()).Concat(PvpAdminControls()).ToArray();
    private UIElement[]? _endgameControlsCache;
    private UIElement[] EndgameControlsCore() => new UIElement[]
    {
        EndgameCharacterCombo, EndgameRefreshButton,
        MountLoadButton, MountMoonshadowButton, MountBloodfeastButton, MountYaeHuaButton, MountSummonButton, MountSprintButton,
        MountDismountButton, MountFeedTier, MountFeedButton, MountSelectCombo, MountSelectButton,
        SalvageLoadButton, RepairAllButton, RepairSelectedButton, UseRepairKitCheck, RepairPartsBox, SetRepairPartsButton,
        SalvageSlotBox, SalvageQtyBox, SalvageSlotButton,
        AzothBox, SetAzothButton, DiscoverAllButton, TravelLoadButton, TravelDestinationCombo, TravelQuoteButton, FastTravelButton,
        DiscoverButton, UndiscoverButton, IgnoreOriginCheck,
        MutLoadButton, MutApplyButton, MutResetButton, MutScopeCombo, MutRotationCombo, MutElementalCombo, MutPromotionCombo, MutCurseCombo,
        MutActivePanel,
    };


    private async Task LoadEndgameAsync()
    {
        if (_endgameBusy) return;
        if (!EndgameTarget("mount", out string host, out string port, out string token))
        {
            foreach (var card in new[] { "salvage", "travel", "mut" })
                EndgameLine(card, CurrentToken().Length == 0 ? "AdminToken not configured (Guest mode)" : "Invalid host or port", LogLevel.Warn);
            return;
        }
        _endgameBusy = true;
        try
        {
            await LoadCharactersAsync(host, port, token);
            await LoadPlacesAsync(host, port, token);
        }
        finally { _endgameBusy = false; }
        await LoadMountsAsync();
        await LoadSalvageAsync();
        await LoadTravelAsync();
        await LoadMutatorsAsync();
        await LoadPhase9Async();
        await LoadPhase11Async();
        _endgameLoadedOnce = true;
    }

    private async void EndgameRefresh_Click(object sender, RoutedEventArgs e) => await LoadEndgameAsync();

    private async Task LoadCharactersAsync(string host, string port, string token)
    {
        var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/state", token, null);
        if (!r.Ok)
        {
            EndgameLine("mount", "Could not list characters: " + r.Message, LevelOf(r));
            return;
        }
        var items = new List<ChoiceItem>();
        string selected = JStr(r.Doc!.RootElement, "selected");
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
        string keep = _endgameCharacter;
        _endgameSync = true;
        try
        {
            EndgameCharacterCombo.ItemsSource = items;
            EndgameCharacterCombo.DisplayMemberPath = "Label";
            int idx = items.FindIndex(i => i.Id == keep);
            if (idx < 0) idx = items.FindIndex(i => i.Id == selected);
            if (idx < 0 && items.Count > 0) idx = 0;
            EndgameCharacterCombo.SelectedIndex = idx;
            _endgameCharacter = idx >= 0 ? items[idx].Id : "";
        }
        finally { _endgameSync = false; }
        if (items.Count == 0)
            foreach (var card in new[] { "mount", "salvage", "travel" })
                EndgameLine(card, "No characters on the admin account yet.", LogLevel.Warn);
    }

    private async void EndgameCharacter_Changed(object sender, SelectionChangedEventArgs e)
    {
        if (_endgameSync) return;
        _endgameCharacter = (EndgameCharacterCombo.SelectedItem as ChoiceItem)?.Id ?? "";
        if (!_endgameLoadedOnce || _endgameBusy) return;
        await LoadMountsAsync();
        await LoadSalvageAsync();
        await LoadTravelAsync();
        await LoadPhase9CharacterAsync();
        await LoadPhase11LoreAsync();
    }

    private async Task LoadPlacesAsync(string host, string port, string token)
    {
        if (_travelPlaces.Count > 0) return;
        var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/catalog/places", token, null);
        if (!r.Ok || !JArr(r.Doc!.RootElement, "places", out var places)) return;
        _travelPlaces.Clear();
        foreach (var p in places.EnumerateArray())
        {
            string id = JStr(p, "id");
            if (id.Length == 0) continue;
            string kind = JStr(p, "kind");
            string terr = JStr(p, "territory");
            _travelPlaces.Add(new ChoiceItem { Id = id, Label = $"{JStr(p, "name", id)} · {(kind == "inn" ? "Inn" : "Shrine")}" + (terr.Length > 0 ? " · " + terr : "") });
        }
        _travelPlaces.Sort((a, b) => string.Compare(a.Label, b.Label, StringComparison.OrdinalIgnoreCase));
        FillDestinationCombo();
    }

    private void FillDestinationCombo()
    {
        string keep = (TravelDestinationCombo.SelectedItem as ChoiceItem)?.Id ?? "";
        var items = _travelPlaces.Select(p => new ChoiceItem
        {
            Id = p.Id,
            Label = (_travelDiscovered.Contains(p.Id) ? "✓ " : "") + p.Label,
        }).ToList();
        TravelDestinationCombo.ItemsSource = items;
        TravelDestinationCombo.DisplayMemberPath = "Label";
        int idx = items.FindIndex(i => i.Id == keep);
        TravelDestinationCombo.SelectedIndex = idx >= 0 ? idx : (items.Count > 0 ? 0 : -1);
    }

    private string? SelectedDestination() => (TravelDestinationCombo.SelectedItem as ChoiceItem)?.Id;

    // ---------- Mounts ----------
    private async void MountLoad_Click(object sender, RoutedEventArgs e) => await LoadMountsAsync();

    private async Task LoadMountsAsync()
    {
        if (!EndgameTarget("mount", out string host, out string port, out string token) || !NeedCharacter("mount")) return;
        var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/mounts?characterId=" + Enc(_endgameCharacter), token, null);
        ShowMounts(r, "Loaded mount state from " + ServerLabel(host));
    }

    private void ShowMounts(AdminJsonReply r, string okText)
    {
        if (!r.Ok) { EndgameLine("mount", r.Message, LevelOf(r)); return; }
        var m = r.Doc!.RootElement;
        int rank = (int)JNum(m, "ridingRank");
        int cap = (int)JNum(m, "ridingCap", 250);
        MountRiding.Text = $"{rank} / {cap}";
        MountXp.Text = N0(JNum(m, "ridingPoints"));
        bool mounted = JBool(m, "mounted");
        string active = JStr(m, "activeMountId");
        MountState.Text = mounted ? (JBool(m, "sprinting") ? "Sprinting" : "Mounted") : "On foot";
        if (JBool(m, "inCombat")) MountState.Text += " · combat";
        MountState.ToolTip = active.Length > 0 ? "Active mount: " + active : "No active mount";
        MountFeeds.Text = $"{(int)JNum(m, "dailyFeeds")} / {(int)JNum(m, "dailyFeedCap", 3)}";
        var rows = new List<EndgameRow>();
        var choices = new List<ChoiceItem>();
        if (JArr(m, "unlockedMounts", out var list))
        {
            foreach (var u in list.EnumerateArray())
            {
                string id = JStr(u, "mountId");
                string name = JStr(u, "mountName", id);
                bool isActive = id.Length > 0 && id == active;
                rows.Add(new EndgameRow { Id = id, Title = name + (isActive ? "  · active" : ""), Detail = JStr(u, "mountType") });
                choices.Add(new ChoiceItem { Id = id, Label = name });
            }
        }
        MountList.ItemsSource = rows;
        MountEmpty.Visibility = rows.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        MountEmpty.Text = "No mounts unlocked yet.";
        string keepSel = (MountSelectCombo.SelectedItem as ChoiceItem)?.Id ?? "";
        MountSelectCombo.ItemsSource = choices;
        MountSelectCombo.DisplayMemberPath = "Label";
        int si = choices.FindIndex(c => c.Id == keepSel);
        if (si < 0) si = choices.FindIndex(c => c.Id == active);
        MountSelectCombo.SelectedIndex = si >= 0 ? si : (choices.Count > 0 ? 0 : -1);
        EndgameLine("mount", okText + $" · Riding {rank}/{cap} · {rows.Count} mount{(rows.Count == 1 ? "" : "s")} unlocked", LogLevel.Ok);
    }

    private async Task MountActionAsync(string body, string okText)
    {
        if (_endgameBusy) return;
        if (!EndgameTarget("mount", out string host, out string port, out string token) || !NeedCharacter("mount")) return;
        _endgameBusy = true;
        try
        {
            var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/mounts", token, body);
            ShowMounts(r, okText);
        }
        catch (Exception ex) { EndgameLine("mount", "Mount action failed: " + ex.Message, LogLevel.Error); }
        finally { _endgameBusy = false; }
    }

    private string MountBody(string action, string? mountId = null, int? tier = null) => JsonBody(w =>
    {
        w.WriteString("characterId", _endgameCharacter);
        w.WriteString("action", action);
        if (mountId != null) w.WriteString("mountId", mountId);
        if (tier != null) w.WriteNumber("tier", tier.Value);
    });

    private async void MountMoonshadow_Click(object sender, RoutedEventArgs e) => await MountActionAsync(MountBody("unlock", "Mount_Horse_Moonshadow"), "Moonshadow unlocked");
    private async void MountBloodfeast_Click(object sender, RoutedEventArgs e) => await MountActionAsync(MountBody("unlock", "Mount_DireWolf_Bloodfeast"), "Bloodfeast unlocked");
    private async void MountYaeHua_Click(object sender, RoutedEventArgs e) => await MountActionAsync(MountBody("unlock", "Mount_Lion_YaeHua"), "Yae Hua unlocked");
    private async void MountSummon_Click(object sender, RoutedEventArgs e) => await MountActionAsync(MountBody("summon"), "Mount summoned");
    private async void MountSprint_Click(object sender, RoutedEventArgs e) => await MountActionAsync(MountBody("sprint"), "Sprint toggled");
    private async void MountDismount_Click(object sender, RoutedEventArgs e) => await MountActionAsync(MountBody("dismount"), "Dismounted");

    private async void MountFeed_Click(object sender, RoutedEventArgs e)
    {
        int tier = Math.Clamp(MountFeedTier.SelectedIndex + 1, 1, 4);
        await MountActionAsync(MountBody("feed", null, tier), $"Fed T{tier} vittles");
    }

    private async void MountSelect_Click(object sender, RoutedEventArgs e)
    {
        if (MountSelectCombo.SelectedItem is not ChoiceItem c) { EndgameLine("mount", "No unlocked mount to select.", LogLevel.Warn); return; }
        await MountActionAsync(MountBody("select", c.Id), "Selected " + c.Label);
    }

    // ---------- Salvage & Repair ----------
    private async void SalvageLoad_Click(object sender, RoutedEventArgs e) => await LoadSalvageAsync();

    private async Task LoadSalvageAsync()
    {
        if (!EndgameTarget("salvage", out string host, out string port, out string token) || !NeedCharacter("salvage")) return;
        var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/salvage-repair?characterId=" + Enc(_endgameCharacter), token, null);
        ShowSalvage(r, "Loaded salvage & repair from " + ServerLabel(host));
    }

    private static string ContainerName(int c) => c == 2 ? "equipped" : "bag";

    private void ShowSalvage(AdminJsonReply r, string okText)
    {
        if (!r.Ok) { EndgameLine("salvage", r.Message, LevelOf(r)); return; }
        var s = r.Doc!.RootElement;
        _repairPartsCap = (long)JNum(s, "repairPartsCap", 2000);
        SalvageParts.Text = $"{N0(JNum(s, "repairParts"))} / {N0(_repairPartsCap)}";
        long coin = (long)JNum(s, "coin");
        SalvageCoin.Text = (coin / 100.0).ToString("#,0.00", CultureInfo.InvariantCulture);
        SalvageDeathLoss.Text = N1(JNum(s, "deathDurabilityLossPercent", 10)) + "%";
        var damaged = new List<EndgameRow>();
        if (JArr(s, "damagedGear", out var dg))
        {
            foreach (var d in dg.EnumerateArray())
            {
                int c = (int)JNum(d, "container", 1);
                int slot = (int)JNum(d, "slot");
                damaged.Add(new EndgameRow
                {
                    Container = c, Slot = slot, Id = JStr(d, "itemId"),
                    Title = $"{JStr(d, "itemId")} · {ContainerName(c)} slot {slot} · {N0(JNum(d, "durability"))}/{N0(JNum(d, "maxDurability"))}",
                });
            }
        }
        var salvage = new List<EndgameRow>();
        if (JArr(s, "salvageableGear", out var sg))
        {
            foreach (var g in sg.EnumerateArray())
            {
                int slot = (int)JNum(g, "slot");
                bool locked = JBool(g, "locked");
                salvage.Add(new EndgameRow
                {
                    Slot = slot, Id = JStr(g, "itemId"),
                    Title = $"Slot {slot} · {JStr(g, "itemId")} ×{(int)JNum(g, "quantity", 1)}" + (locked ? " · locked" : ""),
                });
            }
        }
        DamagedList.ItemsSource = damaged;
        SalvageList.ItemsSource = salvage;
        DamagedEmpty.Visibility = damaged.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        SalvageEmpty.Visibility = salvage.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        SalvageDamaged.Text = damaged.Count.ToString(CultureInfo.InvariantCulture);

        string extra = "";
        LogLevel level = LogLevel.Ok;
        if (s.TryGetProperty("result", out var res) && res.ValueKind == JsonValueKind.Object)
        {
            bool ok = JBool(res, "ok", true);
            string action = JStr(s, "action");
            if (!ok)
            {
                string err = JStr(res, "error");
                extra = $" · {action} refused" + (err.Length > 0 ? ": " + err : "");
                level = LogLevel.Warn;
            }
            else if (action == "salvage")
                extra = $" · salvaged {JStr(res, "itemId")} ×{(int)JNum(res, "salvaged")} (+{N0(JNum(res, "repairParts"))} repair parts)";
            else if (action is "repair" or "repairAll")
                extra = $" · repaired {(int)JNum(res, "repaired")} (coin {(JNum(res, "coinCost") / 100.0).ToString("0.00", CultureInfo.InvariantCulture)}, parts {N0(JNum(res, "repairPartsCost"))}, kits {(int)JNum(res, "kitsUsed")})";
            else if (action == "setRepairParts")
                extra = " · repair parts set";
        }
        EndgameLine("salvage", okText + extra, level);
    }

    private async Task SalvageActionAsync(string body, string okText)
    {
        if (_endgameBusy) return;
        if (!EndgameTarget("salvage", out string host, out string port, out string token) || !NeedCharacter("salvage")) return;
        _endgameBusy = true;
        try
        {
            var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/salvage-repair", token, body);
            ShowSalvage(r, okText);
        }
        catch (Exception ex) { EndgameLine("salvage", "Action failed: " + ex.Message, LogLevel.Error); }
        finally { _endgameBusy = false; }
    }

    private async void RepairAll_Click(object sender, RoutedEventArgs e) =>
        await SalvageActionAsync(JsonBody(w =>
        {
            w.WriteString("characterId", _endgameCharacter);
            w.WriteString("action", "repairAll");
            w.WriteBoolean("useRepairKit", UseRepairKitCheck.IsChecked == true);
        }), "Repair All done");

    private async void RepairSelected_Click(object sender, RoutedEventArgs e)
    {
        if (DamagedList.SelectedItem is not EndgameRow row) { EndgameLine("salvage", "Select a damaged item first.", LogLevel.Warn); return; }
        await SalvageActionAsync(JsonBody(w =>
        {
            w.WriteString("characterId", _endgameCharacter);
            w.WriteString("action", "repair");
            w.WriteNumber("container", row.Container);
            w.WriteNumber("slot", row.Slot);
            w.WriteBoolean("useRepairKit", UseRepairKitCheck.IsChecked == true);
        }), "Repair done");
    }

    private async void SetRepairParts_Click(object sender, RoutedEventArgs e)
    {
        if (!long.TryParse(RepairPartsBox.Text.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out long parts) || parts < 0 || parts > _repairPartsCap)
        {
            EndgameLine("salvage", $"Repair parts must be a whole number from 0 to {_repairPartsCap}.", LogLevel.Warn);
            return;
        }
        await SalvageActionAsync(JsonBody(w =>
        {
            w.WriteString("characterId", _endgameCharacter);
            w.WriteString("action", "setRepairParts");
            w.WriteNumber("repairParts", parts);
        }), "Repair parts updated");
    }

    private async void SalvageSlot_Click(object sender, RoutedEventArgs e)
    {
        if (!int.TryParse(SalvageSlotBox.Text.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out int slot) || slot < 0)
        {
            EndgameLine("salvage", "Bag slot must be a whole number 0 or higher.", LogLevel.Warn);
            return;
        }
        if (!int.TryParse(SalvageQtyBox.Text.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out int qty) || qty < 1)
        {
            EndgameLine("salvage", "Quantity must be a whole number 1 or higher.", LogLevel.Warn);
            return;
        }
        if (MessageBox.Show(this, $"Salvage {qty} item(s) from bag slot {slot}?\n\nThis destroys the item(s) in exchange for repair parts.", "Confirm Salvage", MessageBoxButton.YesNo, MessageBoxImage.Warning, MessageBoxResult.No) != MessageBoxResult.Yes) return;
        await SalvageActionAsync(JsonBody(w =>
        {
            w.WriteString("characterId", _endgameCharacter);
            w.WriteString("action", "salvage");
            w.WriteNumber("slot", slot);
            w.WriteNumber("quantity", qty);
        }), "Salvage done");
    }

    private void SalvageList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (SalvageList.SelectedItem is EndgameRow row) SalvageSlotBox.Text = row.Slot.ToString(CultureInfo.InvariantCulture);
    }

    private void DamagedList_SelectionChanged(object sender, SelectionChangedEventArgs e) { }

    // ---------- Travel network ----------
    private async void TravelLoad_Click(object sender, RoutedEventArgs e) => await LoadTravelAsync();

    private async Task LoadTravelAsync()
    {
        if (!EndgameTarget("travel", out string host, out string port, out string token) || !NeedCharacter("travel")) return;
        if (_travelPlaces.Count == 0) await LoadPlacesAsync(host, port, token);
        var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/travel-network?characterId=" + Enc(_endgameCharacter), token, null);
        ShowTravel(r, "Loaded travel network from " + ServerLabel(host));
    }

    private void ShowTravel(AdminJsonReply r, string okText)
    {
        JsonElement t = default;
        bool haveBody = false;
        if (r.Ok) { t = r.Doc!.RootElement; haveBody = true; }
        else if (r.Status == 409 && r.Body.Length > 0)
        {
            try { t = JsonDocument.Parse(r.Body).RootElement.Clone(); haveBody = t.ValueKind == JsonValueKind.Object && t.TryGetProperty("azoth", out _); }
            catch { haveBody = false; }
        }
        if (!haveBody) { EndgameLine("travel", r.Message, LevelOf(r)); return; }

        _azothCap = (long)JNum(t, "azothCap", 2500);
        TravelAzoth.Text = $"{N0(JNum(t, "azoth"))} / {N0(_azothCap)}";
        bool inWorld = JBool(t, "inWorld");
        TravelInWorld.Text = inWorld ? "In world" : "Offline";
        _travelDiscovered.Clear();
        if (JArr(t, "discoveredPlaces", out var dp))
            foreach (var p in dp.EnumerateArray()) _travelDiscovered.Add(JStr(p, "placeId"));
        int total = (int)JNum(t, "totalPlaces", _travelPlaces.Count);
        TravelDiscovered.Text = $"{_travelDiscovered.Count} / {total}";
        FillDestinationCombo();

        string extra = "";
        LogLevel level = r.Ok ? LogLevel.Ok : LogLevel.Warn;
        if (t.TryGetProperty("discoveredNow", out var dn) && dn.ValueKind == JsonValueKind.Number)
            extra = $" · discovered {dn.GetInt32()} new place{(dn.GetInt32() == 1 ? "" : "s")}";
        if (t.TryGetProperty("quote", out var q) && q.ValueKind == JsonValueKind.Object)
        {
            bool preview = JBool(t, "preview", true);
            bool traveled = JBool(t, "traveled");
            bool qok = JBool(q, "ok");
            string dest = JStr(q, "destinationName", JStr(q, "destination"));
            string qerr = JStr(q, "error");
            var parts = new List<string>();
            if (dest.Length > 0) parts.Add(dest);
            parts.Add($"cost {N0(JNum(q, "cost"))} Azoth" + (JBool(q, "free") ? " (free)" : ""));
            parts.Add($"base {N1(JNum(q, "baseCost"))} + distance {N1(JNum(q, "distanceCost"))} ({N0(JNum(q, "distance"))} m) + load {N1(JNum(q, "loadCost"))} (load {N1(JNum(q, "load"))})");
            parts.Add($"× {N1(JNum(q, "multiplier", 1))}");
            parts.Add(JBool(q, "destinationDiscovered") ? "destination discovered" : "destination not discovered");
            if (!qok && qerr.Length > 0) parts.Add("not possible: " + qerr);
            TravelQuoteText.Text = (preview ? "Quote · " : traveled ? "Traveled · " : "Fast travel refused · ") + string.Join(" · ", parts);
            if (!preview && traveled) extra = $" · traveled, spent {N0(JNum(t, "azothSpent"))} Azoth";
            if (!qok) level = LogLevel.Warn;
        }
        EndgameLine("travel", (r.Ok ? okText : "Fast travel refused") + extra, level);
    }

    private async Task TravelActionAsync(string body, string okText)
    {
        if (_endgameBusy) return;
        if (!EndgameTarget("travel", out string host, out string port, out string token) || !NeedCharacter("travel")) return;
        _endgameBusy = true;
        try
        {
            var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/travel-network", token, body);
            ShowTravel(r, okText);
        }
        catch (Exception ex) { EndgameLine("travel", "Action failed: " + ex.Message, LogLevel.Error); }
        finally { _endgameBusy = false; }
    }

    private async void SetAzoth_Click(object sender, RoutedEventArgs e)
    {
        if (!long.TryParse(AzothBox.Text.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out long amount) || amount < 0 || amount > _azothCap)
        {
            EndgameLine("travel", $"Azoth must be a whole number from 0 to {_azothCap}.", LogLevel.Warn);
            return;
        }
        await TravelActionAsync(JsonBody(w =>
        {
            w.WriteString("characterId", _endgameCharacter);
            w.WriteString("action", "setAzoth");
            w.WriteNumber("amount", amount);
        }), "Azoth updated");
    }

    private async void DiscoverAll_Click(object sender, RoutedEventArgs e) =>
        await TravelActionAsync(JsonBody(w =>
        {
            w.WriteString("characterId", _endgameCharacter);
            w.WriteString("action", "discoverAll");
        }), "All shrines & inns discovered");

    private async Task TravelPlaceActionAsync(string action, bool preview)
    {
        string? dest = SelectedDestination();
        if (dest == null) { EndgameLine("travel", "Pick a destination first.", LogLevel.Warn); return; }
        await TravelActionAsync(JsonBody(w =>
        {
            w.WriteString("characterId", _endgameCharacter);
            w.WriteString("action", action);
            if (action == "fastTravel")
            {
                w.WriteString("destination", dest);
                w.WriteBoolean("preview", preview);
                w.WriteBoolean("ignoreOrigin", IgnoreOriginCheck.IsChecked == true);
            }
            else w.WriteString("placeId", dest);
        }), action == "fastTravel" ? (preview ? "Quote ready" : "Fast travel done") : (action == "discover" ? "Destination discovered" : "Destination undiscovered"));
    }

    private async void TravelQuote_Click(object sender, RoutedEventArgs e) => await TravelPlaceActionAsync("fastTravel", true);
    private async void FastTravel_Click(object sender, RoutedEventArgs e) => await TravelPlaceActionAsync("fastTravel", false);
    private async void Discover_Click(object sender, RoutedEventArgs e) => await TravelPlaceActionAsync("discover", false);
    private async void Undiscover_Click(object sender, RoutedEventArgs e) => await TravelPlaceActionAsync("undiscover", false);

    // ---------- Mutators ----------
    private async void MutLoad_Click(object sender, RoutedEventArgs e) => await LoadMutatorsAsync();

    private async Task LoadMutatorsAsync()
    {
        if (!EndgameTarget("mut", out string host, out string port, out string token)) return;
        var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/mutators", token, null);
        ShowMutators(r, "Loaded mutation rotation from " + ServerLabel(host));
    }

    private static void FillAffixCombo(ComboBox combo, JsonElement affixes, string key)
    {
        string keep = (combo.SelectedItem as ChoiceItem)?.Id ?? "";
        var items = new List<ChoiceItem> { new() { Id = "", Label = "No change" }, new() { Id = "__clear", Label = "Rotation default" } };
        if (JArr(affixes, key, out var arr))
            foreach (var a in arr.EnumerateArray())
                if (a.ValueKind == JsonValueKind.String) items.Add(new ChoiceItem { Id = a.GetString() ?? "", Label = a.GetString() ?? "" });
        combo.ItemsSource = items;
        combo.DisplayMemberPath = "Label";
        int idx = items.FindIndex(i => i.Id == keep);
        combo.SelectedIndex = idx >= 0 ? idx : 0;
    }

    private void ShowMutators(AdminJsonReply r, string okText)
    {
        if (!r.Ok) { EndgameLine("mut", r.Message, LevelOf(r)); return; }
        var m = r.Doc!.RootElement;
        string rotation = JStr(m, "rotation", "weekly");
        MutRotation.Text = rotation.Length > 0 ? char.ToUpperInvariant(rotation[0]) + rotation[1..] : "—";
        MutPeriod.Text = "#" + N0(JNum(m, "period"));
        var rows = new List<MutExpeditionRow>();
        int activeCount = 0;
        _mutModes.Clear();
        if (JArr(m, "expeditions", out var exps))
        {
            foreach (var x in exps.EnumerateArray())
            {
                string mode = JStr(x, "mode");
                bool active = JBool(x, "active");
                if (active) activeCount++;
                _mutModes.Add(mode);
                rows.Add(new MutExpeditionRow
                {
                    Mode = mode,
                    Title = ExpeditionTitle(mode),
                    Active = active ? "Yes" : "No",
                    ActiveBrush = Brush(active ? "#4CC38A" : "#6F7B8B"),
                    Elemental = JStr(x, "elemental", "—"),
                    Promotion = JStr(x, "promotion", "—"),
                    Curse = JStr(x, "curse", "—"),
                });
            }
        }
        MutExpeditionList.ItemsSource = rows;
        MutActive.Text = $"{activeCount} / {rows.Count}";
        int runs = JArr(m, "runs", out var rr) ? rr.GetArrayLength() : 0;
        MutRuns.Text = runs.ToString(CultureInfo.InvariantCulture);

        if (JArr(m, "tiers", out var tiers))
        {
            var parts = new List<string>();
            foreach (var t in tiers.EnumerateArray())
                parts.Add($"M{(int)JNum(t, "tier")}: HP {N1(JNum(t, "hpMultiplier", 1))}x · damage {N1(JNum(t, "damageMultiplier", 1))}x · rewards +{N0(JNum(t, "rewardBonus") * 100)}%");
            MutTierText.Text = "Tier scaling: " + string.Join("   |   ", parts);
        }

        if (m.TryGetProperty("affixes", out var aff) && aff.ValueKind == JsonValueKind.Object)
        {
            FillAffixCombo(MutElementalCombo, aff, "elemental");
            FillAffixCombo(MutPromotionCombo, aff, "promotion");
            FillAffixCombo(MutCurseCombo, aff, "curse");
        }

        string keepScope = (MutScopeCombo.SelectedItem as ChoiceItem)?.Id ?? "";
        var scopes = new List<ChoiceItem> { new() { Id = "", Label = "All expeditions (global override)" } };
        foreach (var mode in _mutModes) scopes.Add(new ChoiceItem { Id = mode, Label = ExpeditionTitle(mode) });
        MutScopeCombo.ItemsSource = scopes;
        MutScopeCombo.DisplayMemberPath = "Label";
        int sci = scopes.FindIndex(s => s.Id == keepScope);
        MutScopeCombo.SelectedIndex = sci >= 0 ? sci : 0;

        // Active expedition checkboxes (rebuilt, keeping the server state).
        MutActivePanel.Children.Clear();
        _mutActiveChecks.Clear();
        foreach (var row in rows)
        {
            var cb = new CheckBox
            {
                IsChecked = row.Active == "Yes",
                Margin = new Thickness(0, 0, 18, 8),
                VerticalAlignment = VerticalAlignment.Center,
                ToolTip = row.Mode,
                Content = new TextBlock { Text = row.Title, FontSize = 12 },
                IsEnabled = _adminEnabled,
            };
            _mutActiveChecks[row.Mode] = cb;
            MutActivePanel.Children.Add(cb);
        }
        EndgameLine("mut", okText + $" · {rotation} · {activeCount}/{rows.Count} active", LogLevel.Ok);
    }

    private async Task PostMutatorsAsync(string body, string okText)
    {
        if (_endgameBusy) return;
        if (!EndgameTarget("mut", out string host, out string port, out string token)) return;
        _endgameBusy = true;
        try
        {
            var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/mutators", token, body);
            ShowMutators(r, okText);
        }
        catch (Exception ex) { EndgameLine("mut", "Action failed: " + ex.Message, LogLevel.Error); }
        finally { _endgameBusy = false; }
    }

    private async void MutApply_Click(object sender, RoutedEventArgs e)
    {
        string rotation = ((MutRotationCombo.SelectedItem as ComboBoxItem)?.Tag as string) ?? "";
        string scope = (MutScopeCombo.SelectedItem as ChoiceItem)?.Id ?? "";
        string? elemental = (MutElementalCombo.SelectedItem as ChoiceItem)?.Id;
        string? promotion = (MutPromotionCombo.SelectedItem as ChoiceItem)?.Id;
        string? curse = (MutCurseCombo.SelectedItem as ChoiceItem)?.Id;
        var active = _mutActiveChecks.Where(kv => kv.Value.IsChecked == true).Select(kv => kv.Key).ToList();
        bool allActive = _mutActiveChecks.Count > 0 && active.Count == _mutActiveChecks.Count;
        string body = JsonBody(w =>
        {
            if (rotation.Length > 0) w.WriteString("rotation", rotation);
            if (scope.Length > 0) w.WriteString("mode", scope);
            if (!string.IsNullOrEmpty(elemental)) w.WriteString("elemental", elemental == "__clear" ? "" : elemental);
            if (!string.IsNullOrEmpty(promotion)) w.WriteString("promotion", promotion == "__clear" ? "" : promotion);
            if (!string.IsNullOrEmpty(curse)) w.WriteString("curse", curse == "__clear" ? "" : curse);
            if (_mutActiveChecks.Count > 0)
            {
                w.WriteStartArray("activeExpeditions");
                // Empty list = default (all mutable expeditions active).
                if (!allActive) foreach (var mode in active) w.WriteStringValue(mode);
                w.WriteEndArray();
            }
        });
        await PostMutatorsAsync(body, "Rotation applied");
        MutRotationCombo.SelectedIndex = 0;
    }

    private async void MutReset_Click(object sender, RoutedEventArgs e)
    {
        if (MessageBox.Show(this, "Reset the Mutated Expeditions rotation back to server defaults?", "Confirm Mutator Reset", MessageBoxButton.YesNo, MessageBoxImage.Warning, MessageBoxResult.No) != MessageBoxResult.Yes) return;
        await PostMutatorsAsync("{\"reset\":true}", "Defaults restored");
        MutRotationCombo.SelectedIndex = 0;
    }
}

