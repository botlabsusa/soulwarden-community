using System.Globalization;
using System.Net.Http;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace SoulwardenLauncher;

/// <summary>One gear item (bag or equipped) shown in the Phase 9 gear list.</summary>
public sealed class P9GearRow
{
    public int Container { get; set; } = 1;
    public int Slot { get; set; }
    public string ItemId { get; set; } = "";
    public int GearScore { get; set; }
    public bool Locked { get; set; }
    public string Perks { get; set; } = "";
    public string Title { get; set; } = "";
    public override string ToString() => Title;
}

/// <summary>One cut gem or Runeglass stack in the bag.</summary>
public sealed class P9GemRow
{
    public int Slot { get; set; }
    public string ItemId { get; set; } = "";
    public int Quantity { get; set; }
    public string Socket { get; set; } = "";
    public bool Locked { get; set; }
    public string Title { get; set; } = "";
    public override string ToString() => Title;
}

/// <summary>One weapon mastery tree summary.</summary>
public sealed class P9MasteryRow
{
    public string Weapon { get; set; } = "";
    public int Level { get; set; } = 1;
    public int FreePoints { get; set; }
    public int SpentPoints { get; set; }
    public List<string> Nodes { get; set; } = new();
    public string Title { get; set; } = "";
    public override string ToString() => Title;
}

/// <summary>
/// Pure Phase 9 helpers (costs, step targets, daily rotation, JSON readers) shared by the UI and --selftest.
/// </summary>
public static class Phase9Rules
{
    public const int UmbralMinGearScore = 700;
    public const int UmbralMaxGearScore = 800;

    /// <summary>Mirrors Inventory::umbral_upgrade_cost (UmbralShardT1 per gear score point).</summary>
    public static long UmbralUpgradeCost(int fromGearScore, int toGearScore)
    {
        if (fromGearScore < UmbralMinGearScore || toGearScore <= fromGearScore || toGearScore > UmbralMaxGearScore) return 0;
        long total = 0;
        for (int gs = fromGearScore; gs < toGearScore; gs++)
        {
            if (gs < 725) total += 10L + (gs - 700) * 2L;
            else if (gs < 750) total += 60L + (gs - 725) * 4L;
            else if (gs < 775) total += 160L + (gs - 750) * 6L;
            else total += 320L + (gs - 775) * 10L;
        }
        return total;
    }

    /// <summary>Target gear score for a step: "one" (+1), "five" (+5), "max" (800) or "custom" (typed). Clamped to 800.</summary>
    public static int StepTarget(int currentGearScore, string step, int customTarget)
    {
        int t = step switch
        {
            "five" => currentGearScore + 5,
            "max" => UmbralMaxGearScore,
            "custom" => customTarget,
            _ => currentGearScore + 1,
        };
        return Math.Min(t, UmbralMaxGearScore);
    }

    /// <summary>WeaponMastery rank table resetCost, indexed by internal rank (screen level - 1).</summary>
    public static readonly int[] MasteryResetCost = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 6, 6, 13, 13, 19, 25, 31, 38, 44, 50 };

    /// <summary>Azoth cost of a weapon mastery respec at the given screen level (1..20); 0 when free respec is on. -1 = unknown.</summary>
    public static int RespecAzothCost(int screenLevel, bool freeRespec)
    {
        if (freeRespec) return 0;
        int rank = screenLevel - 1;
        if (rank < 0 || rank >= MasteryResetCost.Length) return -1;
        return MasteryResetCost[rank];
    }

    public static readonly string[] DailyTrialPool =
    {
        "QuestAdiana", "QuestApophis", "QuestCaerDun", "QuestDracula", "QuestEmpressZhou",
        "QuestGawain", "QuestHeartforge", "QuestIsabella", "QuestLiang", "QuestMammoth",
        "QuestMedea", "QuestMedusa", "QuestMorgaine", "QuestMotherwell", "QuestNihilo",
        "QuestSeraphim", "QuestVarlaam", "QuestWolf", "QuestYonas",
    };

    public static long UtcDay(DateTime utc) => (long)Math.Floor((utc.ToUniversalTime() - DateTime.UnixEpoch).TotalSeconds / 86400.0);

    /// <summary>Mirrors Encounters::active_daily_soul_trials (splitmix64 partial Fisher-Yates, first 3 of 19).</summary>
    public static string[] ActiveDailySoulTrials(long utcDay)
    {
        var pool = DailyTrialPool;
        var idx = new int[pool.Length];
        for (int i = 0; i < idx.Length; i++) idx[i] = i;
        ulong state = unchecked((ulong)utcDay) ^ 0x9E3779B97F4A7C15UL;
        for (int i = 0; i < 3; i++)
        {
            unchecked
            {
                state += 0x9E3779B97F4A7C15UL;
                ulong z = state;
                z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9UL;
                z = (z ^ (z >> 27)) * 0x94D049BB133111EBUL;
                z ^= z >> 31;
                int pick = i + (int)(z % (ulong)(idx.Length - i));
                (idx[i], idx[pick]) = (idx[pick], idx[i]);
            }
        }
        return new[] { pool[idx[0]], pool[idx[1]], pool[idx[2]] };
    }

    public static string TrialName(string mode) => mode.StartsWith("Quest", StringComparison.Ordinal) ? mode.Substring(5) : mode;

    private static readonly Dictionary<string, string> WeaponNames = new(StringComparer.OrdinalIgnoreCase)
    {
        ["HatchetAbilityTable"] = "Hatchet", ["SwordAbilityTable"] = "Sword & Shield", ["WarHammerAbilityTable"] = "War Hammer",
        ["BowAbilityTable"] = "Bow", ["MusketAbilityTable"] = "Musket", ["BlunderbussAbilityTable"] = "Blunderbuss",
        ["LifeMagicAbilityTable"] = "Life Staff", ["FireMagicAbilityTable"] = "Fire Staff", ["GreatAxeAbilityTable"] = "Great Axe",
        ["SpearAbilityTable"] = "Spear", ["RapierAbilityTable"] = "Rapier", ["IceMagicAbilityTable"] = "Ice Gauntlet",
        ["VoidGauntletAbilityTable"] = "Void Gauntlet", ["DaggerAbilityTable"] = "Dagger", ["GreatSwordAbilityTable"] = "Greatsword",
        ["FlailAbilityTable"] = "Flail & Shield",
    };

    public static string WeaponName(string table) => WeaponNames.TryGetValue(table, out var n) ? n : table;

    public static bool IsWeaponTable(string id) => id.EndsWith("AbilityTable", StringComparison.OrdinalIgnoreCase);

    // ---------- JSON readers (tolerant of missing fields) ----------
    public static List<P9GearRow> ReadUpgradable(JsonElement endgame)
    {
        var rows = new List<P9GearRow>();
        if (endgame.ValueKind != JsonValueKind.Object || !endgame.TryGetProperty("upgradableGear", out var arr) || arr.ValueKind != JsonValueKind.Array) return rows;
        foreach (var g in arr.EnumerateArray())
        {
            rows.Add(new P9GearRow
            {
                Container = Int(g, "container", 1),
                Slot = Int(g, "slot", 0),
                ItemId = Str(g, "itemId"),
                GearScore = Int(g, "gearScore", 0),
            });
        }
        return rows;
    }

    public static List<P9GemRow> ReadGems(JsonElement endgame)
    {
        var rows = new List<P9GemRow>();
        if (endgame.ValueKind != JsonValueKind.Object || !endgame.TryGetProperty("gemsInBag", out var arr) || arr.ValueKind != JsonValueKind.Array) return rows;
        foreach (var g in arr.EnumerateArray())
        {
            var row = new P9GemRow
            {
                Slot = Int(g, "slot", 0),
                ItemId = Str(g, "itemId"),
                Quantity = Int(g, "quantity", 1),
                Socket = Str(g, "socket"),
                Locked = Bool(g, "locked"),
            };
            row.Title = $"Slot {row.Slot} · {row.ItemId} ×{row.Quantity} · {row.Socket}" + (row.Locked ? " · locked" : "");
            rows.Add(row);
        }
        return rows;
    }

    /// <summary>Gear with a gear score from /admin/v1/state items (bag) and equipment (paperdoll).</summary>
    public static List<P9GearRow> ReadGearFromState(JsonElement state)
    {
        var rows = new List<P9GearRow>();
        if (state.ValueKind != JsonValueKind.Object || !state.TryGetProperty("items", out var items) || items.ValueKind != JsonValueKind.Object) return rows;
        AddGear(rows, items, "equipment", 2, "equipped");
        AddGear(rows, items, "items", 1, "bag");
        return rows;
    }

    private static void AddGear(List<P9GearRow> rows, JsonElement items, string key, int container, string where)
    {
        if (!items.TryGetProperty(key, out var arr) || arr.ValueKind != JsonValueKind.Array) return;
        foreach (var it in arr.EnumerateArray())
        {
            int gs = Int(it, "gearScore", 0);
            if (gs <= 0) continue;
            var perks = new List<string>();
            if (it.TryGetProperty("perks", out var pk) && pk.ValueKind == JsonValueKind.Array)
                foreach (var p in pk.EnumerateArray())
                    if (p.ValueKind == JsonValueKind.String && !string.IsNullOrEmpty(p.GetString())) perks.Add(p.GetString()!);
            var row = new P9GearRow
            {
                Container = container,
                Slot = Int(it, "slot", 0),
                ItemId = Str(it, "item"),
                GearScore = gs,
                Locked = Bool(it, "locked"),
                Perks = string.Join(", ", perks),
            };
            string tag = gs >= UmbralMinGearScore && gs < UmbralMaxGearScore ? " · umbral" : gs >= UmbralMaxGearScore ? " · max" : "";
            row.Title = $"{row.ItemId} · GS {gs} · {where} {row.Slot}{tag}" + (row.Locked ? " · locked" : "");
            rows.Add(row);
        }
    }

    public static List<P9MasteryRow> ReadMasteries(JsonElement state)
    {
        var rows = new List<P9MasteryRow>();
        if (state.ValueKind != JsonValueKind.Object || !state.TryGetProperty("progress", out var prog) || prog.ValueKind != JsonValueKind.Object) return rows;
        if (!prog.TryGetProperty("weapons", out var arr) || arr.ValueKind != JsonValueKind.Array) return rows;
        foreach (var w in arr.EnumerateArray())
        {
            string id = Str(w, "id");
            if (id.Length == 0 || !IsWeaponTable(id)) continue;
            var row = new P9MasteryRow
            {
                Weapon = id,
                Level = Int(w, "level", 1),
                FreePoints = Int(w, "freePoints", 0),
                SpentPoints = Int(w, "spentPoints", 0),
            };
            if (w.TryGetProperty("nodes", out var nodes) && nodes.ValueKind == JsonValueKind.Array)
                foreach (var n in nodes.EnumerateArray())
                    if (n.ValueKind == JsonValueKind.String) row.Nodes.Add(n.GetString() ?? "");
            row.Title = $"{WeaponName(id)} · Lv {row.Level} · {row.SpentPoints} spent / {row.FreePoints} free";
            rows.Add(row);
        }
        return rows;
    }

    /// <summary>Counts loaded encounter recipes whose slice looks like a Soul Trial, seasonal trial or raid.</summary>
    public static (int total, int taken, int trials) CountEncounterRecipes(JsonElement catalog)
    {
        int total = 0, taken = 0, trials = 0;
        if (catalog.ValueKind != JsonValueKind.Object || !catalog.TryGetProperty("recipes", out var arr) || arr.ValueKind != JsonValueKind.Array)
            return (0, 0, 0);
        foreach (var r in arr.EnumerateArray())
        {
            total++;
            if (Bool(r, "taken")) taken++;
            string s = (Str(r, "slice") + " " + Str(r, "root")).ToLowerInvariant();
            if (s.Contains("trial") || s.Contains("raid") || s.Contains("quest")) trials++;
        }
        return (total, taken, trials);
    }

    internal static string Str(JsonElement e, string k) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(k, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : "";
    internal static int Int(JsonElement e, string k, int d) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(k, out var v) && v.ValueKind == JsonValueKind.Number && v.TryGetInt32(out int n) ? n : d;
    internal static bool Bool(JsonElement e, string k) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(k, out var v) && v.ValueKind == JsonValueKind.True;
}

/// <summary>
/// Phase 9 card on the Phase 5 &amp; 6 tab: Umbral upgrades (GS 700 → 800), gem &amp; Runeglass socketing and Azoth weapon
/// mastery respec through GET/POST /admin/v1/endgame, plus gear perks and mastery trees from /admin/v1/state and a
/// server status summary. Uses the character selected in EndgameCharacterCombo.
/// </summary>
public partial class MainWindow
{
    private bool _p9Busy;
    private bool _p9Sync;
    private bool _p9FreeRespec;
    private long _p9Shards;
    private long _p9Azoth;
    private readonly List<P9GearRow> _p9Gear = new();
    private readonly List<P9GemRow> _p9GemRows = new();
    private readonly List<P9MasteryRow> _p9Masteries = new();

    private UIElement[] Phase9Controls() => new UIElement[]
    {
        P9GearList, P9GemList, P9MasteryList, P9StepOne, P9StepFive, P9StepMax, P9StepCustom, P9TargetGsBox,
        P9UpgradeButton, P9SocketButton, P9WeaponCombo, P9RespecButton,
    };

    private void SetPhase9Enabled(bool enabled)
    {
        if (P9GearList == null) return;
        foreach (var c in Phase9Controls()) c.IsEnabled = enabled;
        if (!enabled)
        {
            SetLine(P9Status, P9Dot, "AdminToken not configured (Guest mode)", LogLevel.Warn);
            SetLine(P9ServerStatus, P9ServerDot, "AdminToken not configured (Guest mode)", LogLevel.Warn);
        }
    }

    private async Task LoadPhase9Async()
    {
        await LoadPhase9CharacterAsync();
        await LoadPhase9ServerAsync();
    }

    private async Task LoadPhase9CharacterAsync()
    {
        if (!EndgameTarget("p9", out string host, out string port, out string token)) return;
        if (string.IsNullOrEmpty(_endgameCharacter))
        {
            SetLine(P9Status, P9Dot, "Select a character first.", LogLevel.Warn);
            return;
        }
        var eg = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/endgame?characterId=" + Enc(_endgameCharacter), token, null);
        if (!eg.Ok) { SetLine(P9Status, P9Dot, eg.Message, LevelOf(eg)); return; }
        var st = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/state?character=" + Enc(_endgameCharacter), token, null);
        ShowPhase9(eg, st, "Loaded endgame gear from " + ServerLabel(host));
    }

    private void ShowPhase9(AdminJsonReply eg, AdminJsonReply? st, string okText)
    {
        if (!eg.Ok) { SetLine(P9Status, P9Dot, eg.Message, LevelOf(eg)); return; }
        var e = eg.Doc!.RootElement;
        _p9Shards = (long)JNum(e, "umbralShards");
        _p9Azoth = (long)JNum(e, "azoth");
        _p9FreeRespec = JBool(e, "freeFastTravelAndRespec");
        int minGs = (int)JNum(e, "umbralMinGearScore", 700);
        int maxGs = (int)JNum(e, "umbralMaxGearScore", 800);
        P9Shards.Text = N0(_p9Shards);
        P9Azoth.Text = N0(_p9Azoth);
        P9RespecMode.Text = _p9FreeRespec ? "Free" : "Azoth";

        var upgradable = Phase9Rules.ReadUpgradable(e);
        P9Upgradable.Text = upgradable.Count.ToString(CultureInfo.InvariantCulture);
        var gems = Phase9Rules.ReadGems(e);
        P9Gems.Text = gems.Count.ToString(CultureInfo.InvariantCulture);

        // Gear list: state gives every gear item with perks; fall back to the endgame upgradable list.
        string? keepGear = (P9GearList.SelectedItem as P9GearRow) is { } kg ? kg.Container + ":" + kg.Slot : null;
        _p9Gear.Clear();
        string note = "";
        if (st is { Ok: true })
        {
            _p9Gear.AddRange(Phase9Rules.ReadGearFromState(st.Doc!.RootElement));
        }
        if (_p9Gear.Count == 0)
        {
            foreach (var u in upgradable)
            {
                u.Title = $"{u.ItemId} · GS {u.GearScore} · {ContainerName(u.Container)} {u.Slot} · umbral";
                _p9Gear.Add(u);
            }
            if (st is { Ok: false }) note = " · gear list limited to GS " + minGs + "+ (state: " + st.Message + ")";
        }
        else
        {
            // Mark items the server lists as umbral-upgradable (and keep any it lists that state did not show).
            foreach (var u in upgradable)
            {
                if (!_p9Gear.Any(g => g.Container == u.Container && g.Slot == u.Slot))
                {
                    u.Title = $"{u.ItemId} · GS {u.GearScore} · {ContainerName(u.Container)} {u.Slot} · umbral";
                    _p9Gear.Add(u);
                }
            }
        }

        _p9GemRows.Clear();
        _p9GemRows.AddRange(gems);
        int? keepGem = (P9GemList.SelectedItem as P9GemRow)?.Slot;

        _p9Masteries.Clear();
        if (st is { Ok: true }) _p9Masteries.AddRange(Phase9Rules.ReadMasteries(st.Doc!.RootElement));
        string? keepWeapon = (P9MasteryList.SelectedItem as P9MasteryRow)?.Weapon ?? (P9WeaponCombo.SelectedItem as ChoiceItem)?.Id;

        _p9Sync = true;
        try
        {
            P9GearList.ItemsSource = null;
            P9GearList.ItemsSource = _p9Gear;
            P9GearEmpty.Visibility = _p9Gear.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
            if (keepGear != null) P9GearList.SelectedItem = _p9Gear.FirstOrDefault(g => g.Container + ":" + g.Slot == keepGear);

            P9GemList.ItemsSource = null;
            P9GemList.ItemsSource = _p9GemRows;
            P9GemEmpty.Visibility = _p9GemRows.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
            if (keepGem != null) P9GemList.SelectedItem = _p9GemRows.FirstOrDefault(g => g.Slot == keepGem);

            P9MasteryList.ItemsSource = null;
            P9MasteryList.ItemsSource = _p9Masteries;
            P9MasteryEmpty.Visibility = _p9Masteries.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
            if (keepWeapon != null) P9MasteryList.SelectedItem = _p9Masteries.FirstOrDefault(m => m.Weapon == keepWeapon);

            var choices = _p9Masteries.Select(m => new ChoiceItem { Id = m.Weapon, Label = $"{WeaponLabel(m.Weapon)} · Lv {m.Level}" }).ToList();
            P9WeaponCombo.ItemsSource = choices;
            P9WeaponCombo.DisplayMemberPath = "Label";
            int wi = keepWeapon != null ? choices.FindIndex(c => c.Id == keepWeapon) : -1;
            if (wi < 0 && P9MasteryList.SelectedItem is P9MasteryRow sel) wi = choices.FindIndex(c => c.Id == sel.Weapon);
            P9WeaponCombo.SelectedIndex = wi >= 0 ? wi : (choices.Count > 0 ? 0 : -1);
        }
        finally { _p9Sync = false; }

        UpdateP9UpgradeCost();
        UpdateP9SocketPick();
        UpdateP9RespecCost();
        UpdateP9MasteryDetail();

        string extra = "";
        LogLevel level = LogLevel.Ok;
        if (e.TryGetProperty("result", out var res) && res.ValueKind == JsonValueKind.Object)
        {
            bool ok = JBool(res, "ok", true);
            string action = JStr(e, "action");
            if (!ok)
            {
                string err = JStr(res, "error");
                extra = $" · {action} refused" + (err.Length > 0 ? ": " + err : "");
                level = LogLevel.Warn;
            }
            else if (action == "upgradeUmbral")
                extra = $" · {JStr(res, "itemId")} GS {(int)JNum(res, "gearScoreBefore")} → {(int)JNum(res, "gearScoreAfter")} ({N0(JNum(res, "shardsSpent"))} shards spent, {N0(JNum(res, "shardsRemaining"))} left)";
            else if (action == "socketGem")
            {
                string replaced = JStr(res, "replacedPerkId");
                extra = $" · socketed {JStr(res, "gemItemId")} into {JStr(res, "targetItemId")}: perk {JStr(res, "gemPerkId")} (slot {(int)JNum(res, "perkSlot")})"
                        + (replaced.Length > 0 ? ", replaced " + replaced : "") + (JBool(res, "isRuneglass") ? " · Runeglass" : "");
            }
            else if (action == "respecMastery")
                extra = $" · mastery reset (rank {(int)JNum(res, "rank")}, {N0(JNum(res, "freePoints"))} free points)";
        }
        SetLine(P9Status, P9Dot, okText + extra + note + $" · Umbral range GS {minGs}–{maxGs}", level);
    }

    private static string WeaponLabel(string table) => Phase9Rules.WeaponName(table);

    private string P9Step()
    {
        if (P9StepFive.IsChecked == true) return "five";
        if (P9StepMax.IsChecked == true) return "max";
        if (P9StepCustom.IsChecked == true) return "custom";
        return "one";
    }

    private bool TryP9Target(P9GearRow gear, out int target, out string why)
    {
        why = "";
        int custom = 0;
        if (P9Step() == "custom" && !int.TryParse(P9TargetGsBox.Text.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out custom))
        {
            target = 0;
            why = "Enter a target gear score (701 to 800).";
            return false;
        }
        target = Phase9Rules.StepTarget(gear.GearScore, P9Step(), custom);
        if (gear.GearScore < Phase9Rules.UmbralMinGearScore || gear.GearScore >= Phase9Rules.UmbralMaxGearScore)
        {
            why = gear.GearScore >= Phase9Rules.UmbralMaxGearScore ? "Already GS 800." : $"GS {gear.GearScore} is below 700.";
            return false;
        }
        if (target <= gear.GearScore || target > Phase9Rules.UmbralMaxGearScore || target < 701)
        {
            why = $"Target GS must be above {gear.GearScore} and at most 800.";
            return false;
        }
        return true;
    }

    private void UpdateP9UpgradeCost()
    {
        if (P9UpgradeCost == null) return;
        if (P9GearList.SelectedItem is not P9GearRow gear) { P9UpgradeCost.Text = "Cost: select a gear item"; return; }
        if (!TryP9Target(gear, out int target, out string why)) { P9UpgradeCost.Text = "Cost: — (" + why + ")"; return; }
        long cost = Phase9Rules.UmbralUpgradeCost(gear.GearScore, target);
        P9UpgradeCost.Text = $"GS {gear.GearScore} → {target} · {N0(cost)} shards" + (cost > _p9Shards ? " (not enough)" : "");
    }

    private void UpdateP9SocketPick()
    {
        if (P9SocketPick == null) return;
        var gear = P9GearList.SelectedItem as P9GearRow;
        var gem = P9GemList.SelectedItem as P9GemRow;
        if (gear == null && gem == null) { P9SocketPick.Text = "Pick a gear item and a gem above."; return; }
        string g = gear == null ? "no gear picked" : $"{gear.ItemId} ({ContainerName(gear.Container)} {gear.Slot})" + (gear.Perks.Length > 0 ? " · perks: " + gear.Perks : "");
        string m = gem == null ? "no gem picked" : $"{gem.ItemId} (bag {gem.Slot})" + (gem.Locked ? " · locked" : "");
        P9SocketPick.Text = g + "  ←  " + m;
    }

    private void UpdateP9RespecCost()
    {
        if (P9RespecCost == null) return;
        if (P9WeaponCombo.SelectedItem is not ChoiceItem w) { P9RespecCost.Text = "Azoth cost: —"; return; }
        var m = _p9Masteries.FirstOrDefault(x => x.Weapon == w.Id);
        int level = m?.Level ?? 1;
        int cost = Phase9Rules.RespecAzothCost(level, _p9FreeRespec);
        P9RespecCost.Text = cost < 0 ? "Azoth cost: unknown for this rank"
            : cost == 0 ? (_p9FreeRespec ? "Azoth cost: 0 (free respec on)" : "Azoth cost: 0")
            : $"Azoth cost: {cost}" + (cost > _p9Azoth ? " (not enough)" : "");
    }

    private void UpdateP9MasteryDetail()
    {
        if (P9MasteryDetail == null) return;
        P9MasteryRow? m = P9MasteryList.SelectedItem as P9MasteryRow;
        if (m == null && P9WeaponCombo.SelectedItem is ChoiceItem w) m = _p9Masteries.FirstOrDefault(x => x.Weapon == w.Id);
        if (m == null) { P9MasteryDetail.Text = "Select a weapon to see its allocated nodes."; return; }
        P9MasteryDetail.Text = $"{WeaponLabel(m.Weapon)} ({m.Weapon}) · mastery Lv {m.Level} · {m.SpentPoints} spent, {m.FreePoints} unspent · nodes: "
                               + (m.Nodes.Count == 0 ? "none allocated" : string.Join(", ", m.Nodes));
    }

    private void P9GearList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_p9Sync) return;
        UpdateP9UpgradeCost();
        UpdateP9SocketPick();
    }

    private void P9GemList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_p9Sync) return;
        UpdateP9SocketPick();
    }

    private void P9MasteryList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_p9Sync) return;
        if (P9MasteryList.SelectedItem is P9MasteryRow m && P9WeaponCombo.ItemsSource is List<ChoiceItem> choices)
        {
            int i = choices.FindIndex(c => c.Id == m.Weapon);
            if (i >= 0) P9WeaponCombo.SelectedIndex = i;
        }
        UpdateP9MasteryDetail();
        UpdateP9RespecCost();
    }

    private void P9WeaponCombo_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_p9Sync) return;
        UpdateP9RespecCost();
        UpdateP9MasteryDetail();
    }

    private void P9Step_Checked(object sender, RoutedEventArgs e) => UpdateP9UpgradeCost();
    private void P9TargetGs_Changed(object sender, TextChangedEventArgs e) => UpdateP9UpgradeCost();

    private async Task P9ActionAsync(string body)
    {
        if (_p9Busy || _endgameBusy) return;
        if (!EndgameTarget("p9", out string host, out string port, out string token)) return;
        if (string.IsNullOrEmpty(_endgameCharacter)) { SetLine(P9Status, P9Dot, "Select a character first.", LogLevel.Warn); return; }
        _p9Busy = true;
        try
        {
            var eg = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/endgame", token, body);
            if (!eg.Ok) { SetLine(P9Status, P9Dot, eg.Message, LevelOf(eg)); return; }
            var st = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/state?character=" + Enc(_endgameCharacter), token, null);
            ShowPhase9(eg, st, "Updated from " + ServerLabel(host));
        }
        catch (Exception ex) { SetLine(P9Status, P9Dot, "Action failed: " + ex.Message, LogLevel.Error); }
        finally { _p9Busy = false; }
    }

    private async void P9Upgrade_Click(object sender, RoutedEventArgs e)
    {
        if (P9GearList.SelectedItem is not P9GearRow gear) { SetLine(P9Status, P9Dot, "Select a gear item first.", LogLevel.Warn); return; }
        if (!TryP9Target(gear, out int target, out string why)) { SetLine(P9Status, P9Dot, why, LogLevel.Warn); return; }
        await P9ActionAsync(JsonBody(w =>
        {
            w.WriteString("characterId", _endgameCharacter);
            w.WriteString("action", "upgradeUmbral");
            w.WriteNumber("container", gear.Container);
            w.WriteNumber("slot", gear.Slot);
            w.WriteNumber("targetGearScore", target);
        }));
    }

    private async void P9Socket_Click(object sender, RoutedEventArgs e)
    {
        if (P9GearList.SelectedItem is not P9GearRow gear) { SetLine(P9Status, P9Dot, "Select the gear item to socket.", LogLevel.Warn); return; }
        if (P9GemList.SelectedItem is not P9GemRow gem) { SetLine(P9Status, P9Dot, "Select a gem or Runeglass from the bag.", LogLevel.Warn); return; }
        await P9ActionAsync(JsonBody(w =>
        {
            w.WriteString("characterId", _endgameCharacter);
            w.WriteString("action", "socketGem");
            w.WriteNumber("container", gear.Container);
            w.WriteNumber("slot", gear.Slot);
            w.WriteNumber("gemBagSlot", gem.Slot);
        }));
    }

    private async void P9Respec_Click(object sender, RoutedEventArgs e)
    {
        if (P9WeaponCombo.SelectedItem is not ChoiceItem weapon) { SetLine(P9Status, P9Dot, "Select a weapon mastery first.", LogLevel.Warn); return; }
        if (MessageBox.Show(this, $"Respec weapon mastery '{weapon.Label}'?\n\nThis resets allocated mastery points for this weapon.", "Confirm Mastery Respec", MessageBoxButton.YesNo, MessageBoxImage.Warning, MessageBoxResult.No) != MessageBoxResult.Yes) return;
        await P9ActionAsync(JsonBody(w =>
        {
            w.WriteString("characterId", _endgameCharacter);
            w.WriteString("action", "respecMastery");
            w.WriteString("weapon", weapon.Id);
        }));
    }

    // ---------- Phase 9 server status ----------
    private async Task LoadPhase9ServerAsync()
    {
        if (!TryAdminTarget(out string host, out string port, out string token))
        {
            SetLine(P9ServerStatus, P9ServerDot, CurrentToken().Length == 0 ? "AdminToken not configured (Guest mode)" : "Invalid host or port", LogLevel.Warn);
            ShowDailyTrials();
            return;
        }
        ShowDailyTrials();
        var fish = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/fishing", token, null);
        if (fish.Ok) P9Schema.Text = "v" + N0(JNum(fish.Doc!.RootElement, "schemaVersion"));
        else P9Schema.Text = "—";
        var enc = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/catalog/encounters", token, null);
        if (enc.Ok)
        {
            var (total, taken, trials) = Phase9Rules.CountEncounterRecipes(enc.Doc!.RootElement);
            P9Recipes.Text = $"{taken} / {total} taken";
            P9Trials.Text = trials.ToString(CultureInfo.InvariantCulture);
        }
        else
        {
            P9Recipes.Text = "—";
            P9Trials.Text = "—";
        }
        if (fish.Ok && enc.Ok) SetLine(P9ServerStatus, P9ServerDot, "Loaded server status from " + ServerLabel(host), LogLevel.Ok);
        else SetLine(P9ServerStatus, P9ServerDot, !fish.Ok ? fish.Message : enc.Message, LevelOf(!fish.Ok ? fish : enc));
    }

    private void ShowDailyTrials()
    {
        var now = DateTime.UtcNow;
        long day = Phase9Rules.UtcDay(now);
        string today = string.Join(" · ", Phase9Rules.ActiveDailySoulTrials(day).Select(Phase9Rules.TrialName));
        string tomorrow = string.Join(" · ", Phase9Rules.ActiveDailySoulTrials(day + 1).Select(Phase9Rules.TrialName));
        P9DailyTrials.Text = $"Daily Soul Trials · UTC {now:yyyy-MM-dd}: {today}";
        P9DailyNext.Text = $"Tomorrow (UTC): {tomorrow} · rotation computed from the server's Phase 9B rule (3 of 19 per UTC day)";
    }
}
