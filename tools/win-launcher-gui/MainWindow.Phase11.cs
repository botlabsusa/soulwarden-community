using System.Globalization;
using System.Net.Http;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;

namespace SoulwardenLauncher;

/// <summary>Quest support counts read from GET /admin/v1/catalog/quest-support.</summary>
public sealed class P11QuestSupport
{
    public long Rows { get; set; }
    public long Supported { get; set; }
    public long MsqTypeRows { get; set; }
    public long MsqTypeSupported { get; set; }
    public string ByKind { get; set; } = "";
    public string PrimaryProfile { get; set; } = "";
    public long PrimaryCompletable { get; set; }
}

/// <summary>The day cycle reported in worldTime.cycle (defaults are the client defaults of world/world_time.h).</summary>
public sealed class P11Cycle
{
    public double DawnTime { get; set; } = 21600;
    public double DuskTime { get; set; } = 68400;
    public double DawnDuration { get; set; } = 60;
    public double DuskDuration { get; set; } = 60;
    public double DayLength { get; set; } = 1800;
    public double NightLength { get; set; } = 900;
}

/// <summary>
/// Pure readers and the phase-to-clock mapping for the Phases 11–13 card, shared by the UI and --selftest.
/// </summary>
public static class Phase11Rules
{
    private const double DaySeconds = 86400;

    public static (long read, long total, long pages, List<string> unlocked) ReadLore(JsonElement e)
    {
        var ids = new List<string>();
        if (JArr(e, "unlocked", out var arr))
            foreach (var v in arr.EnumerateArray())
                if (v.ValueKind == JsonValueKind.String) ids.Add(v.GetString() ?? "");
        return ((long)JNum(e, "readCount", ids.Count), (long)JNum(e, "totalLoreAchievements"), (long)JNum(e, "totalLorePages"), ids);
    }

    public static P11QuestSupport ReadQuestSupport(JsonElement e)
    {
        var q = new P11QuestSupport();
        if (e.ValueKind == JsonValueKind.Object && e.TryGetProperty("counts", out var c) && c.ValueKind == JsonValueKind.Object)
        {
            q.Rows = (long)JNum(c, "rows");
            q.Supported = (long)JNum(c, "supported");
            q.PrimaryProfile = JStr(c, "primaryProfile");
            q.PrimaryCompletable = (long)JNum(c, "primaryCompletable");
            if (c.TryGetProperty("supportedByKind", out var k) && k.ValueKind == JsonValueKind.Object)
                q.ByKind = string.Join(" · ", k.EnumerateObject().Where(p => p.Value.ValueKind == JsonValueKind.Number)
                    .OrderBy(p => p.Name, StringComparer.Ordinal)
                    .Select(p => p.Name + " " + N0(p.Value.GetDouble())));
        }
        foreach (var list in new[] { "objectives", "missionTemplates" })
        {
            if (!JArr(e, list, out var arr)) continue;
            foreach (var o in arr.EnumerateArray())
            {
                if (!string.Equals(JStr(o, "type"), "MainStoryQuest", StringComparison.Ordinal)) continue;
                q.MsqTypeRows++;
                if (JBool(o, "supported")) q.MsqTypeSupported++;
            }
        }
        return q;
    }

    public static P11Cycle ReadCycle(JsonElement worldTime)
    {
        var cycle = new P11Cycle();
        if (worldTime.ValueKind != JsonValueKind.Object || !worldTime.TryGetProperty("cycle", out var c) || c.ValueKind != JsonValueKind.Object)
            return cycle;
        cycle.DawnTime = ParseClock(JStr(c, "dawn"), cycle.DawnTime);
        cycle.DuskTime = ParseClock(JStr(c, "dusk"), cycle.DuskTime);
        cycle.DawnDuration = JNum(c, "dawnDuration", cycle.DawnDuration);
        cycle.DuskDuration = JNum(c, "duskDuration", cycle.DuskDuration);
        cycle.DayLength = JNum(c, "dayLength", cycle.DayLength);
        cycle.NightLength = JNum(c, "nightLength", cycle.NightLength);
        return cycle;
    }

    /// <summary>
    /// A clock time "HH:MM:SS" in the middle of the requested phase, from the cycle the server reported.
    /// Phases (world/world_time.h): dawn starts at dawnTime and lasts dawnDuration real seconds of the day part;
    /// dusk ends at duskTime and lasts duskDuration real seconds of the night part; night runs from duskTime to dawnTime.
    /// </summary>
    public static string? PhaseTarget(P11Cycle c, string phase)
    {
        double dayGame = c.DuskTime - c.DawnTime;
        if (dayGame <= 0 || c.DayLength <= 0 || c.NightLength <= 0) return null;
        double nightGame = DaySeconds - dayGame;
        double dawnEnd = c.DawnTime + c.DawnDuration / c.DayLength * dayGame;
        double duskStart = c.DuskTime - c.DuskDuration / c.NightLength * nightGame;
        double t = phase switch
        {
            "dawn" => (c.DawnTime + dawnEnd) / 2,
            "day" => (dawnEnd + duskStart) / 2,
            "dusk" => (duskStart + c.DuskTime) / 2,
            "night" => c.DuskTime + (nightGame + c.DawnTime) / 2,
            _ => -1,
        };
        if (t < 0) return null;
        t %= DaySeconds;
        return FormatClock(t);
    }

    public static double ParseClock(string text, double fallback)
    {
        var parts = (text ?? "").Split(':');
        if (parts.Length < 2 || parts.Length > 3) return fallback;
        if (!int.TryParse(parts[0], NumberStyles.None, CultureInfo.InvariantCulture, out int h)) return fallback;
        if (!int.TryParse(parts[1], NumberStyles.None, CultureInfo.InvariantCulture, out int m)) return fallback;
        int s = 0;
        if (parts.Length == 3 && !int.TryParse(parts[2], NumberStyles.None, CultureInfo.InvariantCulture, out s)) return fallback;
        if (h > 23 || m > 59 || s > 59) return fallback;
        return h * 3600 + m * 60 + s;
    }

    public static string FormatClock(double seconds)
    {
        long whole = (long)Math.Round(seconds) % (long)DaySeconds;
        return string.Format(CultureInfo.InvariantCulture, "{0:00}:{1:00}:{2:00}", whole / 3600, whole / 60 % 60, whole % 60);
    }

    public static string Title(string phase) =>
        string.IsNullOrEmpty(phase) ? "—" : char.ToUpperInvariant(phase[0]) + phase.Substring(1).ToLowerInvariant();

    private static string JStr(JsonElement e, string k) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(k, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : "";
    private static double JNum(JsonElement e, string k, double d = 0) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(k, out var v) && v.ValueKind == JsonValueKind.Number ? v.GetDouble() : d;
    private static bool JBool(JsonElement e, string k) =>
        e.ValueKind == JsonValueKind.Object && e.TryGetProperty(k, out var v) && v.ValueKind == JsonValueKind.True;
    private static bool JArr(JsonElement e, string k, out JsonElement arr)
    {
        arr = default;
        return e.ValueKind == JsonValueKind.Object && e.TryGetProperty(k, out arr) && arr.ValueKind == JsonValueKind.Array;
    }
    private static string N0(double v) => Math.Round(v).ToString("#,0", CultureInfo.InvariantCulture);
}

/// <summary>
/// Phases 11–13 card on the Phase 5 &amp; 6 tab: lore progress (GET /admin/v1/characters/{character}/lore), live quest
/// support (GET /admin/v1/catalog/quest-support) and the day/night world clock (worldTime of GET /admin/v1/state,
/// set with POST /admin/v1/commands {"command":"set_world_time","character":ID,"args":{"time":"HH:MM:SS"}}).
/// Uses the character selected in EndgameCharacterCombo.
/// </summary>
public partial class MainWindow
{
    private bool _p11Busy;
    private P11Cycle _p11Cycle = new();

    private UIElement[] Phase11Controls() => new UIElement[]
    {
        P11RefreshButton, P11LoreList, P11SetDawnButton, P11SetDayButton, P11SetDuskButton, P11SetNightButton, P11ClockRefreshButton,
    };

    private void SetPhase11Enabled(bool enabled)
    {
        if (P11RefreshButton == null) return;
        foreach (var c in Phase11Controls()) c.IsEnabled = enabled;
        if (!enabled)
            foreach (var (t, d) in new[] { (P11LoreStatus, P11LoreDot), (P11QuestStatus, P11QuestDot), (P11ClockStatus, P11ClockDot) })
                SetLine(t, d, "AdminToken not configured (Guest mode)", LogLevel.Warn);
    }

    private bool Phase11Target(TextBlock status, System.Windows.Shapes.Ellipse dot, out string host, out string port, out string token)
    {
        if (TryAdminTarget(out host, out port, out token)) return true;
        SetLine(status, dot, CurrentToken().Length == 0 ? "AdminToken not configured (Guest mode)" : "Invalid host or port", LogLevel.Warn);
        return false;
    }

    private async Task LoadPhase11Async()
    {
        await LoadPhase11LoreAsync();
        await LoadPhase11QuestsAsync();
        await LoadPhase11ClockAsync();
    }

    private async void P11Refresh_Click(object sender, RoutedEventArgs e) => await LoadPhase11Async();
    private async void P11ClockRefresh_Click(object sender, RoutedEventArgs e) => await LoadPhase11ClockAsync();

    // ---------- lore ----------
    private async Task LoadPhase11LoreAsync()
    {
        if (!Phase11Target(P11LoreStatus, P11LoreDot, out string host, out string port, out string token)) return;
        if (string.IsNullOrEmpty(_endgameCharacter))
        {
            P11LoreList.ItemsSource = null;
            P11LoreEmpty.Visibility = Visibility.Visible;
            SetLine(P11LoreStatus, P11LoreDot, "Select a character first.", LogLevel.Warn);
            return;
        }
        var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/characters/" + Enc(_endgameCharacter) + "/lore", token, null);
        if (!r.Ok) { SetLine(P11LoreStatus, P11LoreDot, r.Message, LevelOf(r)); return; }
        var (read, total, pages, unlocked) = Phase11Rules.ReadLore(r.Doc!.RootElement);
        P11LoreRead.Text = N0(read) + " / " + N0(total);
        P11LorePages.Text = N0(pages);
        P11LoreList.ItemsSource = unlocked;
        P11LoreEmpty.Text = "No lore pages read yet.";
        P11LoreEmpty.Visibility = unlocked.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        SetLine(P11LoreStatus, P11LoreDot, unlocked.Count == 0
            ? "No lore pages read yet · from " + ServerLabel(host)
            : N0(unlocked.Count) + " lore achievement" + (unlocked.Count == 1 ? "" : "s") + " unlocked · from " + ServerLabel(host), LogLevel.Info);
    }

    // ---------- quest support ----------
    private async Task LoadPhase11QuestsAsync()
    {
        if (!Phase11Target(P11QuestStatus, P11QuestDot, out string host, out string port, out string token)) return;
        SetLine(P11QuestStatus, P11QuestDot, "Reading the quest support manifest…", LogLevel.Info);
        var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/catalog/quest-support", token, null);
        if (!r.Ok) { SetLine(P11QuestStatus, P11QuestDot, r.Message, LevelOf(r)); return; }
        var q = Phase11Rules.ReadQuestSupport(r.Doc!.RootElement);
        P11QuestOverall.Text = N0(q.Supported) + " / " + N0(q.Rows);
        P11QuestMsq.Text = N0(q.MsqTypeSupported) + " / " + N0(q.MsqTypeRows);
        P11QuestDetail.Text = "Supported by kind: " + (q.ByKind.Length > 0 ? q.ByKind : "—");
        P11QuestPrimary.Text = "Main Story Quest type = objectives typed MainStoryQuest in the manifest (the tracked 255-quest MSQ chain is a subset)."
            + (q.PrimaryProfile.Length > 0 ? "  Primary profile " + q.PrimaryProfile + ": " + N0(q.PrimaryCompletable) + " completable." : "");
        SetLine(P11QuestStatus, P11QuestDot, "Live manifest from " + ServerLabel(host) + " · " + DateTime.Now.ToString("HH:mm:ss", CultureInfo.InvariantCulture), LogLevel.Info);
    }

    // ---------- world clock ----------
    private async Task LoadPhase11ClockAsync()
    {
        if (!Phase11Target(P11ClockStatus, P11ClockDot, out string host, out string port, out string token)) return;
        string path = "/admin/v1/state" + (string.IsNullOrEmpty(_endgameCharacter) ? "" : "?character=" + Enc(_endgameCharacter));
        var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, path, token, null);
        if (!r.Ok) { SetLine(P11ClockStatus, P11ClockDot, r.Message, LevelOf(r)); return; }
        if (!ShowPhase11Clock(r.Doc!.RootElement))
        {
            SetLine(P11ClockStatus, P11ClockDot, "The server state has no worldTime (needs a character on the admin account).", LogLevel.Warn);
            return;
        }
        SetLine(P11ClockStatus, P11ClockDot, "World clock from " + ServerLabel(host) + " · " + DateTime.Now.ToString("HH:mm:ss", CultureInfo.InvariantCulture), LogLevel.Info);
    }

    private bool ShowPhase11Clock(JsonElement state)
    {
        if (state.ValueKind != JsonValueKind.Object || !state.TryGetProperty("worldTime", out var wt) || wt.ValueKind != JsonValueKind.Object)
            return false;
        _p11Cycle = Phase11Rules.ReadCycle(wt);
        P11ClockPhase.Text = Phase11Rules.Title(JStr(wt, "phase"));
        P11ClockTime.Text = JStr(wt, "time", "—");
        string next = JStr(wt, "nextPhase");
        double toNext = JNum(wt, "secondsToNextPhase", -1);
        P11ClockNext.Text = next.Length == 0 ? "—" : Phase11Rules.Title(next) + (toNext >= 0 ? " in " + N0(toNext) + " s" : "");
        P11ClockCycle.Text = "Dawn " + Phase11Rules.FormatClock(_p11Cycle.DawnTime).Substring(0, 5) + " · Dusk " + Phase11Rules.FormatClock(_p11Cycle.DuskTime).Substring(0, 5)
            + " · " + N0(_p11Cycle.DayLength + _p11Cycle.NightLength) + " s";
        return true;
    }

    private async void P11SetPhase_Click(object sender, RoutedEventArgs e)
    {
        if (_p11Busy) return;
        string phase = (sender as FrameworkElement)?.Tag as string ?? "";
        if (!Phase11Target(P11ClockStatus, P11ClockDot, out string host, out string port, out string token)) return;
        if (string.IsNullOrEmpty(_endgameCharacter)) { SetLine(P11ClockStatus, P11ClockDot, "Select a character first (the command names who gives it).", LogLevel.Warn); return; }
        _p11Busy = true;
        try
        {
            // Refresh the cycle first so the target time lands inside the phase even if the cycle was changed.
            var st = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/state?character=" + Enc(_endgameCharacter), token, null);
            if (st.Ok) ShowPhase11Clock(st.Doc!.RootElement);
            string? target = Phase11Rules.PhaseTarget(_p11Cycle, phase);
            if (target == null) { SetLine(P11ClockStatus, P11ClockDot, "Unknown phase or cycle.", LogLevel.Warn); return; }
            string character = _endgameCharacter;
            string body = JsonBody(w =>
            {
                w.WriteString("command", "set_world_time");
                w.WriteString("character", character);
                w.WriteStartObject("args");
                w.WriteString("time", target);
                w.WriteEndObject();
            });
            var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/commands", token, body);
            if (!r.Ok) { SetLine(P11ClockStatus, P11ClockDot, "Set " + Phase11Rules.Title(phase) + " failed: " + r.Message, LevelOf(r)); return; }
            var root = r.Doc!.RootElement;
            bool shown = root.ValueKind == JsonValueKind.Object && root.TryGetProperty("worldTime", out _) && ShowPhase11Clock(root);
            if (!shown) await LoadPhase11ClockAsync();
            SetLine(P11ClockStatus, P11ClockDot, "Set " + Phase11Rules.Title(phase) + " (" + target + ") for the whole world · now "
                + P11ClockTime.Text + " " + P11ClockPhase.Text, LogLevel.Info);
        }
        catch (Exception ex) { SetLine(P11ClockStatus, P11ClockDot, "Set phase failed: " + ex.Message, LogLevel.Error); }
        finally { _p11Busy = false; }
    }
}
