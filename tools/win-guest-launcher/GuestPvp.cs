using System.Net.Http;
using System.Text;
using System.Text.Json;

namespace SoulwardenGuestLauncher;

/// <summary>Result of a guest PvP call (Phase 18C). <see cref="StatusCode"/> is 0 when the server could not be reached.</summary>
public sealed record PvpGuestResult(bool Ok, int StatusCode, string Body, string Message, string? RetryAfter = null)
{
    /// <summary>Short, friendly text for the PvP panel.</summary>
    public string FriendlyMessage()
    {
        if (Ok) return "";
        return StatusCode switch
        {
            0 => "Could not reach the Soulwarden server (" + Message + ").",
            401 => "Your sign-in has expired. Please sign in again.",
            403 => "The server refused this request.",
            409 => string.IsNullOrWhiteSpace(Message) ? "Log into the game world first." : Message,
            429 => "Too many PvP requests. Wait " + RetryAfterSeconds() + " seconds and try again.",
            _ => string.IsNullOrWhiteSpace(Message) ? $"PvP request failed (HTTP {StatusCode})." : Message,
        };
    }

    public int RetryAfterSeconds()
        => int.TryParse(RetryAfter, out int s) && s > 0 ? s : 10;
}

public static partial class GuestApiClient
{
    public static readonly string[] PvpModes = { "Arena3v3", "OutpostRush", "War", "CaptureTheFlag" };

    public static string PvpModeLabel(string mode) => mode switch
    {
        "Arena3v3" => "Arena 3v3",
        "OutpostRush" => "Outpost Rush",
        "War" => "War",
        "CaptureTheFlag" => "Capture the Flag",
        _ => mode,
    };

    /// <summary>POST /v1/pvp/join with body exactly {"mode":"..."} for the signed-in guest's in-world character.</summary>
    public static Task<PvpGuestResult> JoinPvpAsync(string host, string httpPort, string sessionToken, string mode, CancellationToken ct = default)
    {
        if (Array.IndexOf(PvpModes, mode) < 0)
            return Task.FromResult(new PvpGuestResult(false, 400, "", "Pick a PvP mode first."));
        string body = "{\"mode\":" + JsonSerializer.Serialize(mode) + "}";
        return SendPvpAsync(HttpMethod.Post, host, httpPort, sessionToken, "/v1/pvp/join", body, ct);
    }

    /// <summary>POST /v1/pvp/leave (empty body) for the signed-in guest's in-world character.</summary>
    public static Task<PvpGuestResult> LeavePvpAsync(string host, string httpPort, string sessionToken, CancellationToken ct = default)
        => SendPvpAsync(HttpMethod.Post, host, httpPort, sessionToken, "/v1/pvp/leave", "", ct);

    /// <summary>GET /v1/pvp/status for the signed-in guest's character (or "notInWorld" plus open queue counts).</summary>
    public static Task<PvpGuestResult> GetPvpStatusAsync(string host, string httpPort, string sessionToken, CancellationToken ct = default)
        => SendPvpAsync(HttpMethod.Get, host, httpPort, sessionToken, "/v1/pvp/status", null, ct);

    /// <summary>POST /v1/pvp/flag with body exactly {"enabled":true|false}.</summary>
    public static Task<PvpGuestResult> SetPvpFlagAsync(string host, string httpPort, string sessionToken, bool enabled, CancellationToken ct = default)
        => SendPvpAsync(HttpMethod.Post, host, httpPort, sessionToken, "/v1/pvp/flag", enabled ? "{\"enabled\":true}" : "{\"enabled\":false}", ct);

    public static bool? ReadPvpFlag(string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.ValueKind != JsonValueKind.Object || !doc.RootElement.TryGetProperty("flag", out var flag) || flag.ValueKind != JsonValueKind.Object)
                return null;
            if (flag.TryGetProperty("pvpFlag", out var on) && (on.ValueKind == JsonValueKind.True || on.ValueKind == JsonValueKind.False))
                return on.GetBoolean();
            return null;
        }
        catch { return null; }
    }

    public static string FormatPvpFlag(string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.ValueKind != JsonValueKind.Object || !doc.RootElement.TryGetProperty("flag", out var flag) || flag.ValueKind != JsonValueKind.Object)
                return "";
            bool pending = flag.TryGetProperty("pending", out var p) && p.ValueKind == JsonValueKind.True;
            bool on = flag.TryGetProperty("pvpFlag", out var f) && f.ValueKind == JsonValueKind.True;
            if (pending) return on ? "PvP flag: on, turning off." : "PvP flag: off, turning on.";
            return on ? "PvP flag: on." : "PvP flag: off.";
        }
        catch { return ""; }
    }

    private static async Task<PvpGuestResult> SendPvpAsync(HttpMethod method, string host, string httpPort, string sessionToken,
                                                          string path, string? body, CancellationToken ct)
    {
        if (string.IsNullOrWhiteSpace(sessionToken))
            return new PvpGuestResult(false, 401, "", "Sign in first.");
        string url = $"{BuildBaseUrl(host, httpPort)}{path}";
        try
        {
            using var req = new HttpRequestMessage(method, url);
            req.Headers.Add("X-Soulwarden-Session", sessionToken);
            if (body != null)
                req.Content = new StringContent(body, Encoding.UTF8, "application/json");
            using var resp = await ApiHttp.SendAsync(req, ct);
            string text = await resp.Content.ReadAsStringAsync(ct);
            int code = (int)resp.StatusCode;
            string? retry = resp.Headers.RetryAfter?.Delta is TimeSpan delta ? ((int)Math.Ceiling(delta.TotalSeconds)).ToString() : resp.Headers.RetryAfter?.ToString();
            if (resp.Headers.TryGetValues("Retry-After", out var values))
                retry = values.FirstOrDefault() ?? retry;
            if (resp.IsSuccessStatusCode)
                return new PvpGuestResult(true, code, text, "", retry);
            string msg = ReadPvpMessage(text);
            return new PvpGuestResult(false, code, text, msg, retry);
        }
        catch (Exception ex)
        {
            return new PvpGuestResult(false, 0, "", ShortErr(ex));
        }
    }

    private static string ReadPvpMessage(string body)
    {
        try
        {
            using var doc = JsonDocument.Parse(body);
            return GetString(doc.RootElement, "message") ?? GetString(doc.RootElement, "error") ?? "";
        }
        catch { return ""; }
    }

    /// <summary>Turns a /v1/pvp/status (or join/leave) reply into one status line.</summary>
    public static string FormatPvpStatus(string json, string? prefix = null)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return "Unexpected PvP status reply.";
            string state = GetString(root, "state") ?? "";
            string mode = PvpModeLabel(GetString(root, "mode") ?? "");
            string head;
            switch (state)
            {
                case "notInWorld":
                    head = "Not in the game world. Log into the game world to join a match.";
                    break;
                case "queued":
                    head = $"Queued for {mode} ({GetLong(root, "queuedSeconds")} s).";
                    break;
                case "inMatch":
                case "finished":
                    head = (state == "finished" ? "Match finished: " : "In match: ") + mode;
                    if (GetLong(root, "team") is long team && team > 0) head += $" · team {team}";
                    if (root.TryGetProperty("scores", out var sc) && sc.ValueKind == JsonValueKind.Array && sc.GetArrayLength() == 2)
                        head += $" · score {Num(sc[0])}–{Num(sc[1])}";
                    if (state != "finished" && GetLong(root, "timeLeftSeconds") is long left && left > 0)
                        head += $" · {left / 60}:{left % 60:00} left";
                    break;
                default:
                    head = "Not queued and not in a match.";
                    break;
            }
            string queues = "";
            if (root.TryGetProperty("queues", out var q) && q.ValueKind == JsonValueKind.Object)
            {
                var parts = new List<string>();
                foreach (string m in PvpModes)
                    parts.Add($"{PvpModeLabel(m)} {GetLong(q, m)}");
                queues = "  ·  Queued players: " + string.Join(", ", parts);
            }
            string flagText = FormatPvpFlag(json);
            return (string.IsNullOrEmpty(prefix) ? "" : prefix + " ") + head + queues + (flagText.Length == 0 ? "" : "  ·  " + flagText);
        }
        catch
        {
            return "Unexpected PvP status reply.";
        }
    }

    private static long GetLong(JsonElement obj, string prop)
    {
        if (obj.ValueKind == JsonValueKind.Object && obj.TryGetProperty(prop, out var el))
        {
            if (el.ValueKind == JsonValueKind.Number && el.TryGetInt64(out long v)) return v;
        }
        return 0;
    }

    private static string Num(JsonElement el)
        => el.ValueKind == JsonValueKind.Number ? el.GetRawText() : "0";
}

