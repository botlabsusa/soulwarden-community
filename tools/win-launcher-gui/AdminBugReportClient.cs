using System.IO;
using System.Net.Http;
using System.Text;
using System.Text.Json;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace SoulwardenLauncher;

/// <summary>Phase 19D: admin bug report body, reply handling, settings and transport.</summary>
public static class AdminBugReportClient
{
    private static readonly HttpClient Http = new(new HttpClientHandler
    {
        UseProxy = false,
        AllowAutoRedirect = false,
        ServerCertificateCustomValidationCallback = (_, _, _, _) => true,
    })
    { Timeout = TimeSpan.FromSeconds(60) };

    public static string SettingsPath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Soulwarden", "admin-launcher-bugreport-key.txt");

    public static string LoadKey(string? path = null)
    {
        try { return BugReportCore.NormalizeKey(File.ReadAllText(path ?? SettingsPath)); }
        catch { return BugReportCore.DefaultKey; }
    }

    public static void SaveKey(string key, string? path = null)
    {
        string p = path ?? SettingsPath;
        string? dir = Path.GetDirectoryName(p);
        if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
        File.WriteAllText(p, BugReportCore.NormalizeKey(key) + "\n");
    }

    public static string BuildBody(string category, string description, byte[]? jpeg, string characterId)
    {
        string cat = Array.IndexOf(BugReportCore.Categories, category) >= 0 ? category : "other";
        string desc = (description ?? "").Trim();
        if (desc.Length > BugReportCore.MaxDescriptionChars) desc = desc[..BugReportCore.MaxDescriptionChars];
        using var ms = new MemoryStream();
        using (var w = new Utf8JsonWriter(ms))
        {
            w.WriteStartObject();
            w.WriteString("category", cat);
            w.WriteString("description", desc);
            if (jpeg != null && jpeg.Length > 0)
            {
                w.WriteStartObject("screenshot");
                w.WriteString("mime", "image/jpeg");
                w.WriteBase64String("data", jpeg);
                w.WriteEndObject();
            }
            w.WriteStartObject("client");
            w.WriteString("launcherVersion", BugReportCore.LauncherVersion);
            w.WriteString("launcherKind", "admin");
            w.WriteString("clientBuild", BugReportCore.ClientBuild);
            w.WriteEndObject();
            w.WriteString("character", (characterId ?? "").Trim());
            w.WriteEndObject();
        }
        return Encoding.UTF8.GetString(ms.ToArray());
    }

    public static HttpRequestMessage BuildRequest(string scheme, string host, string port, string token, string body)
    {
        var req = new HttpRequestMessage(HttpMethod.Post, $"{scheme}://{LaunchEngine.FormatHost(host)}:{port}/admin/v1/bugreports");
        req.Headers.TryAddWithoutValidation("X-Soulwarden-Admin", token);
        req.Content = new StringContent(body, Encoding.UTF8, "application/json");
        return req;
    }

    public static BugSubmitResult Interpret(int code, string body, string? retryAfter)
    {
        if (code == 201 || code == 200) return BugReportCore.InterpretReply(code, body, retryAfter);
        var common = BugReportCore.InterpretReply(code, body, retryAfter);
        string? message = code switch
        {
            400 => string.IsNullOrWhiteSpace(ServerMessage(body))
                ? "The server did not accept this report. Check the category, description and character."
                : "The server did not accept this report: " + ServerMessage(body),
            401 => "The server rejected the AdminToken. Check AdminToken in soulwarden.ini.",
            403 => "The server refused this report.",
            404 => "The selected character was not found on the admin account, or the server needs updating. Choose another character.",
            413 => "The screenshot or report is too large to send.",
            429 => string.IsNullOrWhiteSpace(retryAfter)
                ? common.Message
                : $"Too many bug reports. Try again later (Retry-After: {retryAfter.Trim()}" +
                  (common.RetryAfterSeconds > 0 ? " seconds)." : ")."),
            503 => "The server is busy and could not record the character's location. Try again in a moment.",
            507 => "Bug report storage on the server is full. Delete old reports on the Bug Reports tab.",
            _ => null,
        };
        return message == null ? common : common with { Message = message };
    }

    private static string ServerMessage(string body)
    {
        try
        {
            using var d = JsonDocument.Parse(string.IsNullOrWhiteSpace(body) ? "{}" : body);
            if (d.RootElement.ValueKind == JsonValueKind.Object && d.RootElement.TryGetProperty("message", out var m) &&
                m.ValueKind == JsonValueKind.String)
                return m.GetString() ?? "";
        }
        catch { }
        return "";
    }

    public static async Task<BugSubmitResult> SubmitAsync(string host, string port, string token, string body)
    {
        if (string.IsNullOrWhiteSpace(token))
            return new BugSubmitResult(false, 401, "", "AdminToken is not configured in soulwarden.ini.", 0);
        Exception? last = null;
        foreach (string scheme in new[] { "http", "https" })
        {
            try
            {
                using var req = BuildRequest(scheme, host, port, token, body);
                using var resp = await Http.SendAsync(req);
                string text = await resp.Content.ReadAsStringAsync();
                string? retry = resp.Headers.TryGetValues("Retry-After", out var vals) ? vals.FirstOrDefault() : null;
                return Interpret((int)resp.StatusCode, text, retry);
            }
            catch (TaskCanceledException ex) { last = ex; break; }
            catch (Exception ex)
            {
                last = ex;
                // Only retry over HTTPS when the HTTP connection was never established, so a report is not filed twice.
                if (ex is not HttpRequestException http ||
                    (http.HttpRequestError != HttpRequestError.ConnectionError &&
                     http.HttpRequestError != HttpRequestError.SecureConnectionError))
                    break;
            }
        }
        var r = Interpret(0, "", null);
        return last == null ? r : r with { Message = r.Message + (last is TaskCanceledException ? " (timed out)" : "") };
    }

    /// <summary>Captures the game, or the primary monitor when the game has no window.</summary>
    public static BitmapSource? Capture(IntPtr hwnd)
    {
        if (hwnd != IntPtr.Zero)
        {
            var game = BugReportCapture.CaptureGame(hwnd);
            if (game != null) return game;
        }
        int w = AdminScreenMetrics.GetSystemMetrics(0);
        int h = AdminScreenMetrics.GetSystemMetrics(1);
        return w > 0 && h > 0 ? BugReportCapture.CaptureRect(0, 0, w, h) : null;
    }

    public static BitmapSource TestImage(int width, int height, bool noisy)
    {
        var pixels = new byte[width * height * 4];
        var rnd = new Random(19);
        if (noisy) rnd.NextBytes(pixels);
        else
        {
            for (int i = 0; i < pixels.Length; i += 4) { pixels[i] = 120; pixels[i + 1] = 80; pixels[i + 2] = 40; }
        }
        for (int i = 3; i < pixels.Length; i += 4) pixels[i] = 255;
        var bmp = BitmapSource.Create(width, height, 96, 96, PixelFormats.Bgra32, null, pixels, width * 4);
        bmp.Freeze();
        return bmp;
    }

    /// <summary>
    /// Headless live check: SoulwardenLauncher.exe --admin-bugreport-submit host port character report.txt [--screen]
    /// The admin token is read from the SOULWARDEN_ADMIN_TOKEN environment variable.
    /// </summary>
    public static int SubmitCli(string[] args)
    {
        if (args.Length < 5) return 2;
        string output = args[4];
        try
        {
            bool screen = args.Length > 5 && args[5] == "--screen";
            BitmapSource? image = screen ? Capture(BugReportCapture.FindGame().hwnd) : TestImage(64, 48, false);
            if (image == null) throw new InvalidOperationException("capture failed");
            var shot = BugReportCore.FitJpeg(image);
            string body = BuildBody("bug", "Phase 19D Admin Launcher end-to-end test", shot.Jpeg, args[3]);
            string token = Environment.GetEnvironmentVariable("SOULWARDEN_ADMIN_TOKEN") ?? "";
            var res = Task.Run(() => SubmitAsync(args[1], args[2], token, body)).GetAwaiter().GetResult();
            File.WriteAllText(output, JsonSerializer.Serialize(new
            {
                status = res.StatusCode, ok = res.Ok, id = res.Id, message = res.Message,
                screenshotBytes = shot.Jpeg.Length, screenshotSha256 = Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(shot.Jpeg)).ToLowerInvariant(),
                capture = screen ? "screen" : "generated",
            }));
            return res.Ok ? 0 : 1;
        }
        catch (Exception ex)
        {
            File.WriteAllText(output, JsonSerializer.Serialize(new { status = 0, ok = false, message = ex.GetType().Name + ": " + ex.Message }));
            return 1;
        }
    }

    public static void SelfTests(Action<bool, string> check, string dir)
    {
        string body = BuildBody("quest", "  The door is stuck.  ", new byte[] { 0xFF, 0xD8, 0xFF, 0xD9 }, "char-123");
        using (var d = JsonDocument.Parse(body))
        {
            var r = d.RootElement;
            var keys = r.EnumerateObject().Select(p => p.Name).OrderBy(x => x).ToArray();
            check(keys.SequenceEqual(new[] { "category", "character", "client", "description", "screenshot" }), "p19d admin body keys");
            check(r.GetProperty("character").GetString() == "char-123", "p19d admin body has selected character");
            check(r.GetProperty("category").GetString() == "quest" && r.GetProperty("description").GetString() == "The door is stuck.",
                  "p19d admin body category and description");
            check(r.GetProperty("client").GetProperty("launcherKind").GetString() == "admin", "p19d admin launcherKind");
            check(r.GetProperty("screenshot").GetProperty("mime").GetString() == "image/jpeg" &&
                  Convert.FromBase64String(r.GetProperty("screenshot").GetProperty("data").GetString() ?? "").Length == 4,
                  "p19d admin body screenshot");
        }
        using (var d = JsonDocument.Parse(BuildBody("unknown", new string('x', 4500), new byte[] { 1 }, "c")))
            check(d.RootElement.GetProperty("category").GetString() == "other" &&
                  d.RootElement.GetProperty("description").GetString()!.Length == 4000, "p19d admin body category fallback and text cap");

        const string token = "selftest-admin-token-0123456789abcdef";
        using (var req = BuildRequest("http", "127.0.0.1", "32200", token, body))
        {
            check(req.Method == HttpMethod.Post && req.RequestUri!.AbsolutePath == "/admin/v1/bugreports", "p19d admin request route");
            check(req.Headers.TryGetValues("X-Soulwarden-Admin", out var v) && v.Single() == token, "p19d admin request token header");
        }
        using (var d = JsonDocument.Parse(BuildBody("bug", "Door stuck", null, "char-123")))
            check(!d.RootElement.TryGetProperty("screenshot", out _), "p20a text-only admin body omits screenshot");
        check(!BugReportCore.LooksLikePath(body) && !body.Contains(token) && !body.Contains(dir, StringComparison.OrdinalIgnoreCase),
              "p19d admin body has no paths or token");

        var noisy = TestImage(2800, 1400, true);
        var full = BugReportCore.FitJpeg(noisy, 32 * 1024 * 1024);
        var mid = BugReportCore.FitJpeg(noisy, Math.Max(1, full.Jpeg.Length - 1));
        var small = BugReportCore.FitJpeg(noisy, 300_000);
        check(full.Width == 2560 && full.Quality == 85, $"p19d JPEG scaled to 2560 px at quality 85 ({full.Width}, q{full.Quality})");
        check(mid.Quality < 85 && mid.Quality >= 50, $"p19d JPEG quality steps down (q{mid.Quality})");
        check(small.Jpeg.Length <= 300_000 && small.Width <= 2560 && small.Jpeg[0] == 0xFF && small.Jpeg[1] == 0xD8,
              $"p19d JPEG reduced under target ({small.Width} px, q{small.Quality}, {small.Jpeg.Length} bytes)");

        var ok = Interpret(201, "{\"ok\":true,\"id\":\"20261229-010203-abc123\"}", null);
        check(ok.Ok && ok.Message.Contains("20261229-010203-abc123"), "p19d 201 shows report id");
        check(Interpret(400, "{\"message\":\"bad text\"}", null).Message.Contains("bad text"), "p19d 400 shows server message");
        check(Interpret(401, "", null).Message.Contains("AdminToken"), "p19d 401 admin token");
        check(Interpret(404, "", null).Message.Contains("character"), "p19d 404 character");
        check(Interpret(413, "", null).Message.Contains("too large"), "p19d 413 too large");
        var limited = Interpret(429, "", "30");
        check(limited.Message.Contains("30 seconds") && Interpret(429, "", "125").Message.Contains("125 seconds") && limited.RetryAfterSeconds == 30, "p19d 429 shows Retry-After");
        check(Interpret(503, "", null).Message.Contains("busy"), "p19d 503 server busy");
        check(Interpret(507, "", null).Message.Contains("storage"), "p19d 507 storage full");

        string settings = Path.Combine(dir, "p19d-bugreport-key.txt");
        SaveKey("f9", settings);
        check(LoadKey(settings) == "F9", "p19d hotkey setting persisted separately");
        File.Delete(settings);
        check(LoadKey(settings) == "F12", "p19d default hotkey F12");

        try
        {
            var w = new MainWindow();
            string[] names = { "ReportBugButton", "BugReportKeyCombo", "BugReportStatusText" };
            var missing = names.Where(n => w.FindName(n) == null).ToArray();
            check(missing.Length == 0, "p19d Bug Reports tab controls present " + string.Join(",", missing));
            w.Close();
        }
        catch (Exception ex) { check(false, "p19d window controls: " + ex.Message); }
    }
}

internal static class AdminScreenMetrics
{
    [System.Runtime.InteropServices.DllImport("user32.dll")]
    public static extern int GetSystemMetrics(int index);
}
