using System.Collections.ObjectModel;
using System.Globalization;
using System.Net.Http;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;

namespace SoulwardenLauncher;

public partial class MainWindow
{
    private bool _dashBusy;
    private bool _econBusy;
    private bool _presetsLoaded;
    private int _lastActiveSessions = -1;
    private readonly List<(string Id, string Label)> _exchangeCatalog = new();
    private readonly List<string> _marketOrdersAll = new();

    private void InitRedesign()
    {
Title = "Soulwarden Community Edition — Admin Launcher";
        BrandSubtitleText.Text = "Community Edition · Admin Console";
        LanRadio.Content = "Localhost";
        LanRadio.Tag = "127.0.0.1 · local server";
        TsRadio.Content = "Remote";
        TsRadio.Tag = "server.example.invalid · remote";
        CustomRadio.Content = "Custom";
        CustomRadio.Tag = "Any host or IP";
        TuningApplyButton.ToolTip = "Save this tuning to the server now (no game restart needed)";
    }

    private void ApplyFirstRunPublicCheck()
    {
        if (string.IsNullOrWhiteSpace(_cfg.BackendHost) || string.IsNullOrWhiteSpace(_cfg.AdminToken))
        {
            FirstRunBanner.Visibility = Visibility.Visible;
            NavSettings.IsChecked = true;
            SetStatus("First-run setup: enter your Soulwarden server address and admin token in Settings.", LogLevel.Warn);
        }
        else
        {
            FirstRunBanner.Visibility = Visibility.Collapsed;
        }
    }

    /// <summary>
    /// --selftest-ui: select every left-nav section on a constructed (never shown) window and
    /// lay it out, so a missing resource or broken section fails the test.
    /// </summary>
    internal List<string> ExerciseSectionsForSelfTest()
    {
        var problems = new List<string>();
        var sections = new (System.Windows.Controls.RadioButton Nav, FrameworkElement Panel, string Name)[]
        {
            (NavDashboard, DashboardSection, "Dashboard"),
            (NavPlayers, PlayersSection, "Players"),
            (NavWorld, WorldSection, "World & Events"),
            (NavEconomy, EconomySection, "Economy"),
            (NavPvp, PvpSection, "PvP"),
            (NavContent, ContentSection, "Content & Quests"),
            (NavServer, ServerSection, "Server & Backups"),
            (NavSettings, SettingsSection, "Settings"),
        };
        foreach (var s in sections)
        {
            DashboardSection.Visibility = ReferenceEquals(s.Panel, DashboardSection) ? Visibility.Visible : Visibility.Collapsed;
            PlayersSection.Visibility = ReferenceEquals(s.Panel, PlayersSection) ? Visibility.Visible : Visibility.Collapsed;
            WorldSection.Visibility = ReferenceEquals(s.Panel, WorldSection) ? Visibility.Visible : Visibility.Collapsed;
            EconomySection.Visibility = ReferenceEquals(s.Panel, EconomySection) ? Visibility.Visible : Visibility.Collapsed;
            PvpSection.Visibility = ReferenceEquals(s.Panel, PvpSection) ? Visibility.Visible : Visibility.Collapsed;
            ContentSection.Visibility = ReferenceEquals(s.Panel, ContentSection) ? Visibility.Visible : Visibility.Collapsed;
            ServerSection.Visibility = ReferenceEquals(s.Panel, ServerSection) ? Visibility.Visible : Visibility.Collapsed;
            SettingsSection.Visibility = ReferenceEquals(s.Panel, SettingsSection) ? Visibility.Visible : Visibility.Collapsed;
            s.Nav.IsChecked = true;
            Measure(new Size(1600, 1000));
            Arrange(new Rect(0, 0, 1600, 1000));
            UpdateLayout();
            if (s.Panel.Visibility != Visibility.Visible) problems.Add(s.Name + " did not become visible");
            if (s.Nav.IsChecked != true) problems.Add(s.Name + " nav item not checked");
        }
        if (AdminTokenBox == null) problems.Add("AdminTokenBox missing");
        if (WindowState != WindowState.Maximized) problems.Add("window is not maximized");
        return problems;
    }

    private void NavSection_Checked(object sender, RoutedEventArgs e)
    {
        if (!IsLoaded) return;
        bool dash = NavDashboard.IsChecked == true;
        bool players = NavPlayers.IsChecked == true;
        bool world = NavWorld.IsChecked == true;
        bool econ = NavEconomy.IsChecked == true;
        bool pvp = NavPvp.IsChecked == true;
        bool content = NavContent.IsChecked == true;
        bool server = NavServer.IsChecked == true;
        bool settings = NavSettings.IsChecked == true;

        DashboardSection.Visibility = dash ? Visibility.Visible : Visibility.Collapsed;
        PlayersSection.Visibility = players ? Visibility.Visible : Visibility.Collapsed;
        WorldSection.Visibility = world ? Visibility.Visible : Visibility.Collapsed;
        EconomySection.Visibility = econ ? Visibility.Visible : Visibility.Collapsed;
        PvpSection.Visibility = pvp ? Visibility.Visible : Visibility.Collapsed;
        ContentSection.Visibility = content ? Visibility.Visible : Visibility.Collapsed;
        ServerSection.Visibility = server ? Visibility.Visible : Visibility.Collapsed;
        SettingsSection.Visibility = settings ? Visibility.Visible : Visibility.Collapsed;

        // Shared character selector bar is useful on character-oriented sections.
        CharacterBar.Visibility = (players || econ || pvp || content) ? Visibility.Visible : Visibility.Collapsed;

        // Update section header title/subtitle
        if (dash) { SectionTitle.Text = "Dashboard"; SectionSubtitle.Text = "Live server status, active sessions, and quick admin actions"; _ = LoadDashboardStateAsync(); }
        else if (players) { SectionTitle.Text = "Players"; SectionSubtitle.Text = "Characters, guest accounts, grants, mounts, salvage & endgame gear"; _ = LoadGuestsAsync(); _ = LoadEndgameAsync(); }
        else if (world) { SectionTitle.Text = "World & Events"; SectionSubtitle.Text = "Live world summary, day/night clock, territory buffs, mutators & trials"; _ = LoadWorldAsync(); _ = LoadEndgameAsync(); }
        else if (econ) { SectionTitle.Text = "Economy"; SectionSubtitle.Text = "Trading Post orders, auto-buyback, settlement storage & Solo Exchange"; _ = LoadEconomyAsync(); _ = LoadWorldAsync(); }
        else if (pvp) { SectionTitle.Text = "PvP"; SectionSubtitle.Text = "Opt-in PvP flag and instanced match queues (Arena, OPR, War, CTF)"; _ = LoadEndgameAsync(); }
        else if (content) { SectionTitle.Text = "Content & Quests"; SectionSubtitle.Text = "Solo tuning, cosmetics, shrines, lore, quests & character presets"; _ = LoadTuningAsync(); _ = LoadEndgameAsync(); _ = LoadPresetsAsync(); }
        else if (server) { SectionTitle.Text = "Server & Backups"; SectionSubtitle.Text = "Online snapshots, bug report triage, integrity & safe maintenance"; _ = LoadBackupsAsync(); _ = LoadBugReportsAsync(); _ = LoadDashboardStateAsync(); }
        else if (settings) { SectionTitle.Text = "Settings"; SectionSubtitle.Text = "Server connection, admin authentication & client launch paths"; }

        MainContentScroll.ScrollToTop();
    }

    private void GoToSettings_Click(object sender, RoutedEventArgs e)
    {
        NavSettings.IsChecked = true;
    }

    // ---------- Dashboard: Live State & Safe Maintenance ----------
    private async void DashRefresh_Click(object sender, RoutedEventArgs e)
    {
        await ProbeAsync();
        await LoadDashboardStateAsync();
    }

    private async Task LoadDashboardStateAsync()
    {
        if (_dashBusy) return;
        if (!TryAdminTarget(out string host, out string port, out string token))
        {
            DashSessionsText.Text = "—";
            DashCharsText.Text = "—";
            DashClockText.Text = "—";
            SetLine(DashStatusText, DashStatusDot, "AdminToken not configured (Guest mode).", LogLevel.Warn);
            return;
        }
        _dashBusy = true;
        try
        {
            SetLine(DashStatusText, DashStatusDot, "Querying /admin/v1/state…", LogLevel.Info);
            var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/state", token, null);
            if (!r.Ok || r.Doc == null)
            {
                SetLine(DashStatusText, DashStatusDot, r.Message, r.State == TuningResultKind.Offline ? LogLevel.Error : LogLevel.Warn);
                return;
            }
            var root = r.Doc.RootElement;
            int sessions = 0;
            if (root.TryGetProperty("activeSessions", out var sProp) && sProp.ValueKind == JsonValueKind.Number)
                sessions = sProp.GetInt32();
            else if (root.TryGetProperty("sessions", out var sArr) && sArr.ValueKind == JsonValueKind.Array)
                sessions = sArr.GetArrayLength();
            else if (root.TryGetProperty("onlineSessions", out var oProp) && oProp.ValueKind == JsonValueKind.Number)
                sessions = oProp.GetInt32();
            _lastActiveSessions = sessions;

            var charRows = new List<string>();
            if (root.TryGetProperty("characters", out var chars) && chars.ValueKind == JsonValueKind.Array)
            {
                foreach (var c in chars.EnumerateArray())
                {
                    string name = c.TryGetProperty("name", out var n) && n.ValueKind == JsonValueKind.String ? n.GetString() ?? "?" : "?";
                    string id = c.TryGetProperty("characterId", out var cid) && cid.ValueKind == JsonValueKind.String ? cid.GetString() ?? "" : "";
                    int lvl = c.TryGetProperty("level", out var lv) && lv.ValueKind == JsonValueKind.Number ? lv.GetInt32() : 0;
                    bool online = c.TryGetProperty("online", out var on) && on.ValueKind == JsonValueKind.True;
                    if (online && sessions == 0) sessions++;
                    charRows.Add($"{name}  (Lv {lvl}{(online ? " · ONLINE" : "")})  [{id}]");
                }
            }
            _lastActiveSessions = sessions;

            DashSessionsText.Text = sessions.ToString(CultureInfo.InvariantCulture);
            ServerSessionsText.Text = sessions == 0 ? "0 active sessions (safe for offline maintenance)" : $"{sessions} active session(s) — DO NOT restart without confirming";
            DashCharsText.Text = charRows.Count.ToString(CultureInfo.InvariantCulture);
            DashCharactersList.ItemsSource = charRows;
            DashCharactersEmpty.Visibility = charRows.Count == 0 ? Visibility.Visible : Visibility.Collapsed;

            string phase = "—";
            if (root.TryGetProperty("worldClock", out var wc) && wc.ValueKind == JsonValueKind.Object)
            {
                if (wc.TryGetProperty("phase", out var ph) && ph.ValueKind == JsonValueKind.String) phase = ph.GetString() ?? "—";
            }
            DashClockText.Text = phase;
            SetLine(DashStatusText, DashStatusDot, $"Connected to {ServerLabel(host)} · {sessions} active session(s), {charRows.Count} character(s).", LogLevel.Ok);
        }
        finally
        {
            _dashBusy = false;
        }
    }

    private async void SafeMaintenanceCheck_Click(object sender, RoutedEventArgs e)
    {
        await LoadDashboardStateAsync();
        int count = _lastActiveSessions < 0 ? 0 : _lastActiveSessions;
        string msg = count > 0
            ? $"WARNING: There are currently {count} active player session(s) connected to the server.\n\nNever restart or restore the database while players are in game. Wait until active sessions reach 0, or confirm you have notified connected players."
            : "0 active sessions are currently connected.\n\nThe server is safe for a snapshot, restart, or offline maintenance.";
        MessageBox.Show(this, msg, "Server Maintenance Safety Check", MessageBoxButton.OK,
            count > 0 ? MessageBoxImage.Warning : MessageBoxImage.Information);
    }

    // ---------- Players: Quick Admin Commands, Grants & Flags ----------
    private async void PlayerGrantGold_Click(object sender, RoutedEventArgs e)
    {
        if (!TryAdminTarget(out string host, out string port, out string token)) return;
        if (string.IsNullOrEmpty(_endgameCharacter)) { SetLine(PlayerCmdStatus, PlayerCmdDot, "Select a character first.", LogLevel.Warn); return; }
        if (!long.TryParse(PlayerGoldBox.Text.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out long amount) || amount <= 0)
        {
            SetLine(PlayerCmdStatus, PlayerCmdDot, "Enter a positive coin amount.", LogLevel.Warn);
            return;
        }
        await RunPlayerCommandAsync(host, port, token, "grant_gold", new Dictionary<string, object> { ["characterId"] = _endgameCharacter, ["amount"] = amount }, $"Grant {amount:N0} coin");
    }

    private async void PlayerItemSearch_Click(object sender, RoutedEventArgs e)
    {
        if (!TryAdminTarget(out string host, out string port, out string token)) return;
        string q = PlayerItemSearchBox.Text.Trim();
        SetLine(PlayerCmdStatus, PlayerCmdDot, "Searching item catalog…", LogLevel.Info);
        var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/catalog/items?q=" + Uri.EscapeDataString(q) + "&limit=40", token, null);
        if (!r.Ok || r.Doc == null) { SetLine(PlayerCmdStatus, PlayerCmdDot, r.Message, LogLevel.Warn); return; }
        var items = new List<ChoiceItem>();
        if (r.Doc.RootElement.TryGetProperty("items", out var arr) && arr.ValueKind == JsonValueKind.Array)
        {
            foreach (var it in arr.EnumerateArray())
            {
                string id = it.TryGetProperty("id", out var p1) && p1.ValueKind == JsonValueKind.String ? p1.GetString() ?? "" :
                            it.TryGetProperty("itemId", out var p2) && p2.ValueKind == JsonValueKind.String ? p2.GetString() ?? "" : "";
                string name = it.TryGetProperty("name", out var p3) && p3.ValueKind == JsonValueKind.String ? p3.GetString() ?? id : id;
                if (!string.IsNullOrEmpty(id)) items.Add(new ChoiceItem { Id = id, Label = $"{name} ({id})" });
            }
        }
        PlayerItemCombo.ItemsSource = items;
        if (items.Count > 0) PlayerItemCombo.SelectedIndex = 0;
        SetLine(PlayerCmdStatus, PlayerCmdDot, $"Found {items.Count} item(s).", items.Count > 0 ? LogLevel.Ok : LogLevel.Info);
    }

    private async void PlayerGrantItem_Click(object sender, RoutedEventArgs e)
    {
        if (!TryAdminTarget(out string host, out string port, out string token)) return;
        if (string.IsNullOrEmpty(_endgameCharacter)) { SetLine(PlayerCmdStatus, PlayerCmdDot, "Select a character first.", LogLevel.Warn); return; }
        string itemId = PlayerItemCombo.SelectedItem is ChoiceItem ci ? ci.Id : PlayerItemSearchBox.Text.Trim();
        if (string.IsNullOrEmpty(itemId)) { SetLine(PlayerCmdStatus, PlayerCmdDot, "Search and pick an item ID first.", LogLevel.Warn); return; }
        if (!int.TryParse(PlayerItemQtyBox.Text.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out int qty) || qty < 1) qty = 1;
        await RunPlayerCommandAsync(host, port, token, "give_item", new Dictionary<string, object> { ["characterId"] = _endgameCharacter, ["itemId"] = itemId, ["quantity"] = qty }, $"Grant {qty}x {itemId}");
    }

    private async void PlayerSetPvpOn_Click(object sender, RoutedEventArgs e) => await SetPlayerPvpFlagAsync(true);
    private async void PlayerSetPvpOff_Click(object sender, RoutedEventArgs e) => await SetPlayerPvpFlagAsync(false);

    private async Task SetPlayerPvpFlagAsync(bool flagged)
    {
        if (!TryAdminTarget(out string host, out string port, out string token)) return;
        if (string.IsNullOrEmpty(_endgameCharacter)) { SetLine(PlayerCmdStatus, PlayerCmdDot, "Select a character first.", LogLevel.Warn); return; }
        await RunPlayerCommandAsync(host, port, token, "set_pvp_flag", new Dictionary<string, object> { ["characterId"] = _endgameCharacter, ["flagged"] = flagged }, $"Set PvP flag {(flagged ? "ON" : "OFF")}");
    }

    private async void PlayerRunCmd_Click(object sender, RoutedEventArgs e)
    {
        if (!TryAdminTarget(out string host, out string port, out string token)) return;
        string cmd = PlayerRawCmdBox.Text.Trim();
        if (string.IsNullOrEmpty(cmd)) { SetLine(PlayerCmdStatus, PlayerCmdDot, "Enter a command name.", LogLevel.Warn); return; }
        if (MessageBox.Show(this, $"Run admin command '{cmd}' for character '{_endgameCharacter}'?", "Confirm Admin Command",
            MessageBoxButton.YesNo, MessageBoxImage.Question, MessageBoxResult.No) != MessageBoxResult.Yes) return;
        var payload = new Dictionary<string, object> { ["command"] = cmd };
        if (!string.IsNullOrEmpty(_endgameCharacter)) payload["characterId"] = _endgameCharacter;
        string args = PlayerRawArgsBox.Text.Trim();
        if (!string.IsNullOrEmpty(args))
        {
            try
            {
                using var doc = JsonDocument.Parse(args);
                if (doc.RootElement.ValueKind == JsonValueKind.Object)
                {
                    foreach (var p in doc.RootElement.EnumerateObject())
                        payload[p.Name] = p.Value.Clone();
                }
            }
            catch (Exception ex)
            {
                SetLine(PlayerCmdStatus, PlayerCmdDot, "Invalid JSON args: " + ex.Message, LogLevel.Warn);
                return;
            }
        }
        await RunPlayerCommandAsync(host, port, token, cmd, payload, $"Command '{cmd}'");
    }

    private async Task RunPlayerCommandAsync(string host, string port, string token, string cmd, Dictionary<string, object> args, string label)
    {
        args["command"] = cmd;
        string json = JsonSerializer.Serialize(args);
        SetLine(PlayerCmdStatus, PlayerCmdDot, label + "…", LogLevel.Info);
        var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/commands", token, json);
        if (!r.Ok)
        {
            SetLine(PlayerCmdStatus, PlayerCmdDot, $"{label} failed: {r.Message}", LogLevel.Warn);
            return;
        }
        string msg = r.Doc != null && r.Doc.RootElement.TryGetProperty("message", out var m) && m.ValueKind == JsonValueKind.String
            ? m.GetString() ?? "OK" : "OK";
        SetLine(PlayerCmdStatus, PlayerCmdDot, $"{label}: {msg}", LogLevel.Ok);
    }

    // ---------- Economy: Market Orders, Storage & Solo Exchange ----------
    private async void EconRefresh_Click(object sender, RoutedEventArgs e) => await LoadEconomyAsync();

    private async Task LoadEconomyAsync()
    {
        if (_econBusy) return;
        if (!TryAdminTarget(out string host, out string port, out string token))
        {
            SetLine(EconStatusText, EconStatusDot, "AdminToken not configured (Guest mode).", LogLevel.Warn);
            return;
        }
        _econBusy = true;
        try
        {
            SetLine(EconStatusText, EconStatusDot, "Loading Trading Post & Solo Exchange…", LogLevel.Info);
            var tMarket = AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/market?limit=500", token, null);
            var tExch = AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/exchange/catalog", token, null);
            await Task.WhenAll(tMarket, tExch);

            _marketOrdersAll.Clear();
            if (tMarket.Result.Ok && tMarket.Result.Doc != null)
            {
                var root = tMarket.Result.Doc.RootElement;
                if ((root.TryGetProperty("orders", out var arr) || root.TryGetProperty("listings", out arr)) && arr.ValueKind == JsonValueKind.Array)
                {
                    foreach (var o in arr.EnumerateArray())
                    {
                        string item = o.TryGetProperty("itemId", out var p1) && p1.ValueKind == JsonValueKind.String ? p1.GetString() ?? "?" : "?";
                        int qty = o.TryGetProperty("quantity", out var p2) && p2.ValueKind == JsonValueKind.Number ? p2.GetInt32() : 1;
                        long price = o.TryGetProperty("unitPrice", out var p3) && p3.ValueKind == JsonValueKind.Number ? p3.GetInt64() : 0;
                        string seller = o.TryGetProperty("sellerName", out var p4) && p4.ValueKind == JsonValueKind.String ? p4.GetString() ?? "" : "";
                        _marketOrdersAll.Add($"{item}  ×{qty}  ·  {price:N0} coin{(string.IsNullOrEmpty(seller) ? "" : "  ·  " + seller)}");
                    }
                }
            }
            ApplyMarketFilter();

            _exchangeCatalog.Clear();
            if (tExch.Result.Ok && tExch.Result.Doc != null)
            {
                var root = tExch.Result.Doc.RootElement;
                JsonElement listEl = default;
                if (root.TryGetProperty("items", out var a1) && a1.ValueKind == JsonValueKind.Array) listEl = a1;
                else if (root.TryGetProperty("catalog", out var a2) && a2.ValueKind == JsonValueKind.Array) listEl = a2;
                if (listEl.ValueKind == JsonValueKind.Array)
                {
                    foreach (var it in listEl.EnumerateArray())
                    {
                        string id = it.TryGetProperty("id", out var p1) && p1.ValueKind == JsonValueKind.String ? p1.GetString() ?? "" :
                                    it.TryGetProperty("itemId", out var p2) && p2.ValueKind == JsonValueKind.String ? p2.GetString() ?? "" : "";
                        string name = it.TryGetProperty("name", out var p3) && p3.ValueKind == JsonValueKind.String ? p3.GetString() ?? id : id;
                        long cost = it.TryGetProperty("price", out var p4) && p4.ValueKind == JsonValueKind.Number ? p4.GetInt64() :
                                    it.TryGetProperty("cost", out var p5) && p5.ValueKind == JsonValueKind.Number ? p5.GetInt64() : 0;
                        if (!string.IsNullOrEmpty(id))
                            _exchangeCatalog.Add((id, $"{name} ({id})  ·  {cost:N0} coin"));
                    }
                }
            }
            ApplyExchangeFilter();
            SetLine(EconStatusText, EconStatusDot, $"Loaded {_marketOrdersAll.Count} market listing(s) and {_exchangeCatalog.Count} Solo Exchange item(s).", LogLevel.Ok);
        }
        finally
        {
            _econBusy = false;
        }
    }

    private void MarketFilterBox_TextChanged(object sender, TextChangedEventArgs e) => ApplyMarketFilter();
    private void ExchangeFilterBox_TextChanged(object sender, TextChangedEventArgs e) => ApplyExchangeFilter();

    private void ApplyMarketFilter()
    {
        string q = MarketFilterBox?.Text?.Trim() ?? "";
        var shown = string.IsNullOrEmpty(q)
            ? _marketOrdersAll.Take(100).ToList()
            : _marketOrdersAll.Where(s => s.Contains(q, StringComparison.OrdinalIgnoreCase)).Take(100).ToList();
        MarketOrdersList.ItemsSource = shown;
        MarketOrdersEmpty.Visibility = shown.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    private void ApplyExchangeFilter()
    {
        string q = ExchangeFilterBox?.Text?.Trim() ?? "";
        var shown = (string.IsNullOrEmpty(q)
            ? _exchangeCatalog.Take(100)
            : _exchangeCatalog.Where(x => x.Label.Contains(q, StringComparison.OrdinalIgnoreCase)).Take(100))
            .Select(x => new ChoiceItem { Id = x.Id, Label = x.Label }).ToList();
        ExchangeCatalogList.ItemsSource = shown;
    }

    private async void ExchangeBuy_Click(object sender, RoutedEventArgs e)
    {
        if (!TryAdminTarget(out string host, out string port, out string token)) return;
        if (string.IsNullOrEmpty(_endgameCharacter)) { SetLine(EconStatusText, EconStatusDot, "Select a character first.", LogLevel.Warn); return; }
        if (ExchangeCatalogList.SelectedItem is not ChoiceItem ci) { SetLine(EconStatusText, EconStatusDot, "Select a Solo Exchange item first.", LogLevel.Warn); return; }
        if (MessageBox.Show(this, $"Buy '{ci.Label}' from Solo Exchange for character '{_endgameCharacter}'?", "Confirm Solo Exchange Purchase",
            MessageBoxButton.YesNo, MessageBoxImage.Question, MessageBoxResult.No) != MessageBoxResult.Yes) return;
        string body = JsonSerializer.Serialize(new { characterId = _endgameCharacter, itemId = ci.Id, quantity = 1 });
        var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/exchange/buy", token, body);
        SetLine(EconStatusText, EconStatusDot, r.Ok ? $"Purchased {ci.Id}." : "Exchange buy failed: " + r.Message, r.Ok ? LogLevel.Ok : LogLevel.Warn);
    }

    // ---------- Content & Quests: Character Presets ----------
    private async Task LoadPresetsAsync()
    {
        if (_presetsLoaded) return;
        if (!TryAdminTarget(out string host, out string port, out string token)) return;
        var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/catalog/presets", token, null);
        if (!r.Ok || r.Doc == null) return;
        var items = new List<ChoiceItem>();
        if (r.Doc.RootElement.TryGetProperty("presets", out var arr) && arr.ValueKind == JsonValueKind.Array)
        {
            foreach (var p in arr.EnumerateArray())
            {
                string id = p.TryGetProperty("id", out var p1) && p1.ValueKind == JsonValueKind.String ? p1.GetString() ?? "" :
                            p.TryGetProperty("name", out var p2) && p2.ValueKind == JsonValueKind.String ? p2.GetString() ?? "" : "";
                string desc = p.TryGetProperty("description", out var p3) && p3.ValueKind == JsonValueKind.String ? p3.GetString() ?? "" : "";
                if (!string.IsNullOrEmpty(id)) items.Add(new ChoiceItem { Id = id, Label = string.IsNullOrEmpty(desc) ? id : $"{id} — {desc}" });
            }
        }
        ContentPresetCombo.ItemsSource = items;
        if (items.Count > 0) ContentPresetCombo.SelectedIndex = 0;
        _presetsLoaded = true;
    }

    private async void ApplyCharacterPreset_Click(object sender, RoutedEventArgs e)
    {
        if (!TryAdminTarget(out string host, out string port, out string token)) return;
        if (string.IsNullOrEmpty(_endgameCharacter)) { SetLine(ContentPresetStatus, ContentPresetDot, "Select a character first.", LogLevel.Warn); return; }
        if (ContentPresetCombo.SelectedItem is not ChoiceItem ci) { SetLine(ContentPresetStatus, ContentPresetDot, "Select a preset first.", LogLevel.Warn); return; }
        if (MessageBox.Show(this, $"Apply preset '{ci.Id}' to character '{_endgameCharacter}'?\n\nThis modifies the character's gear/level according to the preset.",
            "Confirm Character Preset", MessageBoxButton.YesNo, MessageBoxImage.Warning, MessageBoxResult.No) != MessageBoxResult.Yes) return;
        string body = JsonSerializer.Serialize(new { command = "apply_preset", characterId = _endgameCharacter, preset = ci.Id });
        var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/commands", token, body);
        SetLine(ContentPresetStatus, ContentPresetDot, r.Ok ? $"Applied preset '{ci.Id}'." : "Apply preset failed: " + r.Message, r.Ok ? LogLevel.Ok : LogLevel.Warn);
    }

    // ---------- Settings: Admin Token Editor ----------
    private void PopulateTokenEditor()
    {
        AdminTokenBox.Password = _cfg.AdminToken;
        AdminTokenPlainBox.Text = _cfg.AdminToken;
        GameDirDisplayBox.Text = LaunchEngine.ResolveGameDir(LaunchEngine.LauncherDir, _cfg.GameDir) ?? "(not found — place launcher beside Bin64\\NewWorld.exe)";
    }

    private void ToggleTokenVisibility_Click(object sender, RoutedEventArgs e)
    {
        bool show = ShowTokenCheck.IsChecked == true;
        if (show)
        {
            AdminTokenPlainBox.Text = AdminTokenBox.Password;
            AdminTokenBox.Visibility = Visibility.Collapsed;
            AdminTokenPlainBox.Visibility = Visibility.Visible;
        }
        else
        {
            AdminTokenBox.Password = AdminTokenPlainBox.Text;
            AdminTokenPlainBox.Visibility = Visibility.Collapsed;
            AdminTokenBox.Visibility = Visibility.Visible;
        }
    }

    private async void SaveAndTestToken_Click(object sender, RoutedEventArgs e)
    {
        string newToken = ShowTokenCheck.IsChecked == true ? AdminTokenPlainBox.Text.Trim() : AdminTokenBox.Password.Trim();
        _cfg.AdminToken = newToken;
        try
        {
            var doc = IniDocument.Load(_iniPath);
            doc.Set("BackendHost", HostBox.Text.Trim());
            doc.Set("HttpPort", HttpPortBox.Text.Trim());
            doc.Set("DtlsPort", DtlsPortBox.Text.Trim());
            doc.Set("AdminToken", newToken);
            doc.SaveIfChanged();
        }
        catch (Exception ex)
        {
            SetLine(SettingsTokenStatus, SettingsTokenDot, "Could not save soulwarden.ini: " + ex.Message, LogLevel.Error);
            return;
        }
        UpdateFooter();
        TuningExpander_RefreshAdmin();
        FirstRunBanner.Visibility = Visibility.Collapsed;
        await ProbeAsync();
        await LoadDashboardStateAsync();
        _ = LoadTuningAsync();
        SetLine(SettingsTokenStatus, SettingsTokenDot, string.IsNullOrEmpty(newToken) ? "Saved (Guest mode — no admin token)." : "Saved to soulwarden.ini and tested connection.", LogLevel.Ok);
    }
}
