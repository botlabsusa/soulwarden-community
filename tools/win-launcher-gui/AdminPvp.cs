using System.Net.Http;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;

namespace SoulwardenLauncher;

// Phase 18C: PvP section in the Admin Launcher. Join / Leave / Status use the existing admin command path
// (POST /admin/v1/commands with join_pvp_mode, leave_pvp_mode, pvp_mode_status) for the character selected
// in the Phase 5 & 6 tab. "Solo practice" sends minPlayers=1 so a match can start with one player.
public partial class MainWindow
{
    private bool _pvpAdminBusy;

    private static readonly string[] PvpAdminModes = { "Arena3v3", "OutpostRush", "War", "CaptureTheFlag" };

    private string SelectedAdminPvpMode()
    {
        int i = PvpModeCombo.SelectedIndex;
        return i >= 0 && i < PvpAdminModes.Length ? PvpAdminModes[i] : "Arena3v3";
    }

    private static string AdminPvpModeLabel(string mode) => mode switch
    {
        "Arena3v3" => "Arena 3v3",
        "OutpostRush" => "Outpost Rush",
        "War" => "War",
        "CaptureTheFlag" => "Capture the Flag",
        _ => mode,
    };

    private bool PvpAdminTarget(out string host, out string port, out string token, out string character)
    {
        character = _endgameCharacter;
        if (!Phase11Target(PvpAdminStatus, PvpAdminDot, out host, out port, out token)) return false;
        if (string.IsNullOrEmpty(character))
        {
            SetLine(PvpAdminStatus, PvpAdminDot, "Select a character first (Character list at the top of this tab).", LogLevel.Warn);
            return false;
        }
        return true;
    }

    private async void PvpAdminJoin_Click(object sender, RoutedEventArgs e)
    {
        if (_pvpAdminBusy) return;
        if (!PvpAdminTarget(out string host, out string port, out string token, out string character)) return;
        string mode = SelectedAdminPvpMode();
        bool solo = PvpSoloCheck.IsChecked == true;
        _pvpAdminBusy = true;
        try
        {
            string body = JsonBody(w =>
            {
                w.WriteString("command", "join_pvp_mode");
                w.WriteString("character", character);
                w.WriteStartObject("args");
                w.WriteString("mode", mode);
                if (solo) w.WriteNumber("minPlayers", 1);
                w.WriteEndObject();
            });
            var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/commands", token, body);
            if (!r.Ok)
            {
                SetLine(PvpAdminStatus, PvpAdminDot, "Join " + AdminPvpModeLabel(mode) + " failed: " + r.Message, LevelOf(r));
                return;
            }
            var root = r.Doc!.RootElement;
            string msg = JsonText(root, "message");
            string text = msg == "launched"
                ? AdminPvpModeLabel(mode) + " match started"
                : "Queued for " + AdminPvpModeLabel(mode);
            if (solo) text += " (solo practice, minPlayers=1)";
            if (root.TryGetProperty("queueSize", out var qs) && qs.ValueKind == JsonValueKind.Number) text += " · queue size " + qs.GetRawText();
            if (msg == "launched" && root.TryGetProperty("team", out var tm) && tm.ValueKind == JsonValueKind.Number) text += " · team " + tm.GetRawText();
            string map = JsonText(root, "map");
            if (!string.IsNullOrEmpty(map)) text += " · map " + map;
            SetLine(PvpAdminStatus, PvpAdminDot, text + ".", LogLevel.Info);
        }
        catch (Exception ex) { SetLine(PvpAdminStatus, PvpAdminDot, "Join failed: " + ex.Message, LogLevel.Error); }
        finally { _pvpAdminBusy = false; }
    }

    private async void PvpAdminLeave_Click(object sender, RoutedEventArgs e)
    {
        if (_pvpAdminBusy) return;
        if (!PvpAdminTarget(out string host, out string port, out string token, out string character)) return;
        _pvpAdminBusy = true;
        try
        {
            string body = JsonBody(w =>
            {
                w.WriteString("command", "leave_pvp_mode");
                w.WriteString("character", character);
            });
            var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/commands", token, body);
            if (!r.Ok)
            {
                SetLine(PvpAdminStatus, PvpAdminDot, "Leave failed: " + r.Message, LevelOf(r));
                return;
            }
            var root = r.Doc!.RootElement;
            bool lq = root.TryGetProperty("leftQueue", out var a) && a.ValueKind == JsonValueKind.True;
            bool lm = root.TryGetProperty("leftMatch", out var b) && b.ValueKind == JsonValueKind.True;
            SetLine(PvpAdminStatus, PvpAdminDot,
                lq || lm ? $"Left: queue {(lq ? "yes" : "no")}, match {(lm ? "yes" : "no")}." : "The character was not queued or in a match.",
                LogLevel.Info);
        }
        catch (Exception ex) { SetLine(PvpAdminStatus, PvpAdminDot, "Leave failed: " + ex.Message, LogLevel.Error); }
        finally { _pvpAdminBusy = false; }
    }

    private async void PvpAdminStatus_Click(object sender, RoutedEventArgs e)
    {
        if (_pvpAdminBusy) return;
        if (!PvpAdminTarget(out string host, out string port, out string token, out string character)) return;
        _pvpAdminBusy = true;
        try
        {
            string body = JsonBody(w =>
            {
                w.WriteString("command", "pvp_mode_status");
                w.WriteString("character", character);
            });
            var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/commands", token, body);
            if (!r.Ok)
            {
                SetLine(PvpAdminStatus, PvpAdminDot, "Status failed: " + r.Message, LevelOf(r));
                return;
            }
            SetLine(PvpAdminStatus, PvpAdminDot, FormatAdminPvpStatus(r.Doc!.RootElement), LogLevel.Info);
        }
        catch (Exception ex) { SetLine(PvpAdminStatus, PvpAdminDot, "Status failed: " + ex.Message, LogLevel.Error); }
        finally { _pvpAdminBusy = false; }
    }

    private static string JsonText(JsonElement obj, string name)
        => obj.ValueKind == JsonValueKind.Object && obj.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : "";

    /// <summary>One line: the selected character's state, open queues per mode, and active matches.</summary>
    internal static string FormatAdminPvpStatus(JsonElement root)
    {
        bool queued = root.TryGetProperty("queued", out var q) && q.ValueKind == JsonValueKind.True;
        bool inMatch = root.TryGetProperty("inMatch", out var m) && m.ValueKind == JsonValueKind.True;
        string head = inMatch ? "Character is in a match" : queued ? "Character is queued" : "Character is not queued or in a match";
        if (inMatch && root.TryGetProperty("team", out var t) && t.ValueKind == JsonValueKind.Number) head += " (team " + t.GetRawText() + ")";
        var counts = new Dictionary<string, int>();
        foreach (string mode in PvpAdminModes) counts[mode] = 0;
        if (root.TryGetProperty("queues", out var queues) && queues.ValueKind == JsonValueKind.Array)
        {
            foreach (var entry in queues.EnumerateArray())
            {
                string mode = JsonText(entry, "mode");
                foreach (string known in PvpAdminModes)
                    if (string.Equals(mode, known, StringComparison.OrdinalIgnoreCase)) counts[known]++;
            }
        }
        var parts = new List<string>();
        foreach (string mode in PvpAdminModes) parts.Add(AdminPvpModeLabel(mode) + " " + counts[mode]);
        string text = head + " · queued: " + string.Join(", ", parts);
        if (root.TryGetProperty("matches", out var matches) && matches.ValueKind == JsonValueKind.Array)
        {
            int n = matches.GetArrayLength();
            text += " · active matches: " + n;
            foreach (var match in matches.EnumerateArray())
            {
                string mode = AdminPvpModeLabel(JsonText(match, "mode"));
                string score = "";
                if (match.TryGetProperty("scores", out var sc) && sc.ValueKind == JsonValueKind.Array && sc.GetArrayLength() == 2)
                    score = " " + sc[0].GetRawText() + "–" + sc[1].GetRawText();
                bool fin = match.TryGetProperty("finished", out var f) && f.ValueKind == JsonValueKind.True;
                text += " · " + mode + score + (fin ? " (finished)" : "");
            }
        }
        return text + ".";
    }
}

public partial class MainWindow
{
    private UIElement[] PvpAdminControls() => new UIElement[]
    {
        PvpModeCombo, PvpSoloCheck, PvpAdminJoinButton, PvpAdminLeaveButton, PvpAdminStatusButton,
    };
}
