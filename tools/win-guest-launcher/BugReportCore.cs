using System.IO;
using System.Net.Http;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace SoulwardenGuestLauncher;

/// <summary>Phase 19B: a captured game screenshot, encoded as JPEG.</summary>
public sealed record BugScreenshot(byte[] Jpeg, int Width, int Height, int Quality)
{
    public string Mime => "image/jpeg";
}

public sealed record BugSubmitResult(bool Ok, int StatusCode, string Id, string Message, int RetryAfterSeconds);

/// <summary>Pure helpers for bug reports: key names, JPEG size capping, request body, and reply handling.</summary>
public static class BugReportCore
{
    public const int MaxDescriptionChars = 4000;
    /// <summary>Client-side target, below the server's 3 MiB image cap.</summary>
    public const int TargetImageBytes = 5 * 1024 * 1024 / 2; // 2.5 MiB
    public const int MaxImageWidth = 2560;
    public const string LauncherVersion = "1.0.0";
    public const string LauncherKind = "windows-guest";
    public const string ClientBuild = "22469132";
    public const string DefaultKey = "F12";

    public static readonly string[] Categories = { "bug", "quest", "pvp", "crash", "other" };

    public static string CategoryLabel(string c) => c switch
    {
        "bug" => "Bug",
        "quest" => "Quest",
        "pvp" => "PvP",
        "crash" => "Crash",
        "other" => "Other",
        _ => c,
    };

    /// <summary>Keys the player can choose. F11 is the game's own window and is not offered.</summary>
    public static readonly string[] AllowedKeys =
    {
        "F12", "F10", "F9", "F8", "F7", "F6", "F5", "F4", "F3", "F2",
        "ScrollLock", "Pause", "Insert", "Home", "End", "PageUp", "PageDown",
    };

    /// <summary>Returns the canonical key name, or F12 when the setting is missing or not allowed.</summary>
    public static string NormalizeKey(string? name)
    {
        string n = (name ?? "").Trim();
        foreach (string k in AllowedKeys)
            if (string.Equals(k, n, StringComparison.OrdinalIgnoreCase)) return k;
        return DefaultKey;
    }

    public static uint VirtualKey(string name) => NormalizeKey(name) switch
    {
        "F2" => 0x71, "F3" => 0x72, "F4" => 0x73, "F5" => 0x74, "F6" => 0x75, "F7" => 0x76,
        "F8" => 0x77, "F9" => 0x78, "F10" => 0x79, "F12" => 0x7B,
        "Pause" => 0x13, "ScrollLock" => 0x91, "Insert" => 0x2D, "Home" => 0x24, "End" => 0x23,
        "PageUp" => 0x21, "PageDown" => 0x22,
        _ => 0x7B,
    };

    /// <summary>Builds the POST /v1/bugreports body with exactly the keys the server accepts.</summary>
    public static string BuildBody(string category, string description, byte[]? jpeg)
    {
        string cat = Array.IndexOf(Categories, category) >= 0 ? category : "other";
        string desc = (description ?? "").Trim();
        if (desc.Length > MaxDescriptionChars) desc = desc[..MaxDescriptionChars];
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
            w.WriteString("launcherVersion", LauncherVersion);
            w.WriteString("launcherKind", LauncherKind);
            w.WriteString("clientBuild", ClientBuild);
            w.WriteEndObject();
            w.WriteEndObject();
        }
        return Encoding.UTF8.GetString(ms.ToArray());
    }

    /// <summary>True when text contains something that looks like a local file path.</summary>
    public static bool LooksLikePath(string text)
    {
        if (string.IsNullOrEmpty(text)) return false;
        if (text.Contains("\\\\", StringComparison.Ordinal) || text.Contains("../", StringComparison.Ordinal) ||
            text.Contains("..\\", StringComparison.Ordinal) || text.Contains("file://", StringComparison.OrdinalIgnoreCase))
            return true;
        for (int i = 0; i + 2 < text.Length; i++)
        {
            bool boundary = i == 0 || !char.IsLetterOrDigit(text[i - 1]);
            if (boundary && char.IsLetter(text[i]) && text[i + 1] == ':' && (text[i + 2] == '\\' || text[i + 2] == '/'))
                return true;
        }
        return false;
    }

    public static byte[] EncodeJpeg(BitmapSource source, int quality)
    {
        var enc = new JpegBitmapEncoder { QualityLevel = Math.Clamp(quality, 1, 100) };
        enc.Frames.Add(BitmapFrame.Create(source));
        using var ms = new MemoryStream();
        enc.Save(ms);
        return ms.ToArray();
    }

    public static BitmapSource ScaleToWidth(BitmapSource source, int width)
    {
        if (source.PixelWidth <= width) return source;
        double s = (double)width / source.PixelWidth;
        var scaled = new TransformedBitmap(source, new ScaleTransform(s, s));
        scaled.Freeze();
        return scaled;
    }

    /// <summary>
    /// Encodes a capture as JPEG: at most 2560 px wide, quality 85 first, then lower quality (down to 50),
    /// then narrower widths, until it is at most <paramref name="targetBytes"/>.
    /// </summary>
    public static BugScreenshot FitJpeg(BitmapSource source, int targetBytes = TargetImageBytes)
    {
        BitmapSource img = ScaleToWidth(source, MaxImageWidth);
        byte[] best = Array.Empty<byte>();
        int bestQ = 85;
        BitmapSource bestImg = img;
        for (int round = 0; round < 8; round++)
        {
            foreach (int q in new[] { 85, 75, 65, 55, 50 })
            {
                byte[] data = EncodeJpeg(img, q);
                best = data; bestQ = q; bestImg = img;
                if (data.Length <= targetBytes)
                    return new BugScreenshot(data, img.PixelWidth, img.PixelHeight, q);
            }
            int nextWidth = Math.Max(640, (int)(img.PixelWidth * 0.8));
            if (nextWidth >= img.PixelWidth) break;
            img = ScaleToWidth(img, nextWidth);
        }
        return new BugScreenshot(best, bestImg.PixelWidth, bestImg.PixelHeight, bestQ);
    }

    /// <summary>Friendly result text for a submit reply.</summary>
    public static BugSubmitResult InterpretReply(int code, string body, string? retryAfter)
    {
        string id = "";
        string serverMsg = "";
        try
        {
            using var doc = JsonDocument.Parse(string.IsNullOrWhiteSpace(body) ? "{}" : body);
            if (doc.RootElement.ValueKind == JsonValueKind.Object)
            {
                if (doc.RootElement.TryGetProperty("id", out var i) && i.ValueKind == JsonValueKind.String) id = i.GetString() ?? "";
                if (doc.RootElement.TryGetProperty("message", out var m) && m.ValueKind == JsonValueKind.String) serverMsg = m.GetString() ?? "";
            }
        }
        catch { }
        int retry = int.TryParse(retryAfter, out int r) && r > 0 ? r : 0;
        if (code == 201 || code == 200)
            return new BugSubmitResult(true, code, id, string.IsNullOrEmpty(id) ? "Report sent." : "Report sent. Report id: " + id, 0);
        string msg = code switch
        {
            0 => "Could not reach the Soulwarden server.",
            400 => string.IsNullOrEmpty(serverMsg) ? "The server did not accept this report." : "The server did not accept this report: " + serverMsg,
            401 => "Your sign-in has expired. Please sign in again.",
            403 => "The server refused this report.",
            413 => "The screenshot is too large to send.",
            429 => "Too many bug reports (at most 3 in 10 minutes). " + (retry > 0 ? "Try again in " + FormatWait(retry) + "." : "Please wait a few minutes and try again."),
            507 => "Bug report storage on the server is full. Ask the server admin to delete old reports.",
            _ => $"Sending the report failed (HTTP {code}).",
        };
        return new BugSubmitResult(false, code, "", msg, retry);
    }

    public static string FormatWait(int seconds)
    {
        if (seconds < 60) return seconds + (seconds == 1 ? " second" : " seconds");
        int m = (seconds + 59) / 60;
        return m + (m == 1 ? " minute" : " minutes");
    }
}

#if !SOULWARDEN_ADMIN
/// <summary>Sends bug reports to POST /v1/bugreports with the guest session.</summary>
public static class BugReportClient
{
    private static readonly HttpClient Http = new(new HttpClientHandler { UseProxy = false, AllowAutoRedirect = false })
    {
        Timeout = TimeSpan.FromSeconds(60),
    };

    public static async Task<BugSubmitResult> SubmitAsync(string host, string httpPort, string sessionToken, string body, CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(sessionToken))
            return new BugSubmitResult(false, 401, "", "Sign in with your guest account first.", 0);
        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Post, $"{GuestApiClient.BuildBaseUrl(host, httpPort)}/v1/bugreports");
            req.Headers.Add("X-Soulwarden-Session", sessionToken);
            req.Content = new StringContent(body, Encoding.UTF8, "application/json");
            using var resp = await Http.SendAsync(req, ct);
            string text = await resp.Content.ReadAsStringAsync(ct);
            string? retry = resp.Headers.TryGetValues("Retry-After", out var vals) ? vals.FirstOrDefault() : null;
            return BugReportCore.InterpretReply((int)resp.StatusCode, text, retry);
        }
        catch (Exception ex)
        {
            var r = BugReportCore.InterpretReply(0, "", null);
            return r with { Message = r.Message + " (" + (ex is TaskCanceledException ? "timed out" : (ex.InnerException ?? ex).Message) + ")" };
        }
    }
}

#endif

/// <summary>Screen capture of the game window or its monitor, using GDI through WPF-free Win32 calls.</summary>
public static class BugReportCapture
{
    [StructLayout(LayoutKind.Sequential)] private struct RECT { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] private struct POINT { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)] private struct MONITORINFO { public int cbSize; public RECT rcMonitor; public RECT rcWork; public uint dwFlags; }

    [DllImport("user32.dll")] private static extern IntPtr MonitorFromWindow(IntPtr hwnd, uint flags);
    [DllImport("user32.dll")] private static extern bool GetMonitorInfo(IntPtr hMonitor, ref MONITORINFO info);
    [DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] private static extern bool GetClientRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] private static extern bool ClientToScreen(IntPtr hwnd, ref POINT p);
    [DllImport("user32.dll")] private static extern bool IsIconic(IntPtr hwnd);
    [DllImport("user32.dll")] private static extern IntPtr GetDC(IntPtr hwnd);
    [DllImport("user32.dll")] private static extern int ReleaseDC(IntPtr hwnd, IntPtr hdc);
    [DllImport("gdi32.dll")] private static extern IntPtr CreateCompatibleDC(IntPtr hdc);
    [DllImport("gdi32.dll")] private static extern IntPtr CreateCompatibleBitmap(IntPtr hdc, int w, int h);
    [DllImport("gdi32.dll")] private static extern IntPtr SelectObject(IntPtr hdc, IntPtr obj);
    [DllImport("gdi32.dll")] private static extern bool BitBlt(IntPtr dst, int x, int y, int w, int h, IntPtr src, int sx, int sy, uint rop);
    [DllImport("gdi32.dll")] private static extern bool DeleteObject(IntPtr obj);
    [DllImport("gdi32.dll")] private static extern bool DeleteDC(IntPtr hdc);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] private static extern bool ShowWindow(IntPtr hwnd, int cmd);

    private const uint SRCCOPY = 0x00CC0020;
    private const uint CAPTUREBLT = 0x40000000;

    /// <summary>Finds a running NewWorld.exe process with a main window, if any.</summary>
    public static (bool running, IntPtr hwnd, int pid) FindGame()
    {
        bool running = false;
        foreach (var p in System.Diagnostics.Process.GetProcessesByName("NewWorld"))
        {
            try
            {
                running = true;
                IntPtr h = p.MainWindowHandle;
                if (h != IntPtr.Zero) return (true, h, p.Id);
            }
            catch { }
            finally { p.Dispose(); }
        }
        return (running, IntPtr.Zero, 0);
    }

    public static bool IsGameForeground(int gamePid)
    {
        if (gamePid == 0) return false;
        IntPtr fg = GetForegroundWindow();
        if (fg == IntPtr.Zero) return false;
        GetWindowThreadProcessId(fg, out uint pid);
        return pid == (uint)gamePid;
    }

    public static void FocusGame(IntPtr hwnd)
    {
        if (hwnd == IntPtr.Zero) return;
        try
        {
            if (IsIconic(hwnd)) ShowWindow(hwnd, 9);
            SetForegroundWindow(hwnd);
        }
        catch { }
    }

    /// <summary>
    /// Captures the game's client area when the game is windowed, or the whole monitor that holds the game
    /// when it covers that monitor (fullscreen or borderless). Physical pixels (the launcher is PerMonitorV2 DPI aware).
    /// </summary>
    public static BitmapSource? CaptureGame(IntPtr hwnd)
    {
        if (hwnd == IntPtr.Zero || IsIconic(hwnd)) return null;
        var mi = new MONITORINFO { cbSize = Marshal.SizeOf<MONITORINFO>() };
        IntPtr mon = MonitorFromWindow(hwnd, 2);
        if (mon == IntPtr.Zero || !GetMonitorInfo(mon, ref mi)) return null;
        if (!GetWindowRect(hwnd, out RECT wr)) return null;

        int x = mi.rcMonitor.Left, y = mi.rcMonitor.Top;
        int w = mi.rcMonitor.Right - mi.rcMonitor.Left, h = mi.rcMonitor.Bottom - mi.rcMonitor.Top;
        bool coversMonitor = wr.Left <= mi.rcMonitor.Left && wr.Top <= mi.rcMonitor.Top &&
                             wr.Right >= mi.rcMonitor.Right && wr.Bottom >= mi.rcMonitor.Bottom;
        if (!coversMonitor && GetClientRect(hwnd, out RECT cr))
        {
            var origin = new POINT { X = 0, Y = 0 };
            ClientToScreen(hwnd, ref origin);
            int cw = cr.Right - cr.Left, ch = cr.Bottom - cr.Top;
            if (cw > 0 && ch > 0)
            {
                // Clip the client area to the virtual screen bounds of this monitor's area is not required; keep the client rect.
                x = origin.X; y = origin.Y; w = cw; h = ch;
            }
        }
        if (w <= 0 || h <= 0) return null;
        return CaptureRect(x, y, w, h);
    }

    public static BitmapSource? CaptureRect(int x, int y, int w, int h)
    {
        IntPtr screen = GetDC(IntPtr.Zero);
        if (screen == IntPtr.Zero) return null;
        IntPtr mem = IntPtr.Zero, bmp = IntPtr.Zero, old = IntPtr.Zero;
        try
        {
            mem = CreateCompatibleDC(screen);
            bmp = CreateCompatibleBitmap(screen, w, h);
            if (mem == IntPtr.Zero || bmp == IntPtr.Zero) return null;
            old = SelectObject(mem, bmp);
            if (!BitBlt(mem, 0, 0, w, h, screen, x, y, SRCCOPY | CAPTUREBLT)) return null;
            SelectObject(mem, old);
            old = IntPtr.Zero;
            var src = System.Windows.Interop.Imaging.CreateBitmapSourceFromHBitmap(bmp, IntPtr.Zero, System.Windows.Int32Rect.Empty, BitmapSizeOptions.FromEmptyOptions());
            src.Freeze();
            return src;
        }
        finally
        {
            if (old != IntPtr.Zero && mem != IntPtr.Zero) SelectObject(mem, old);
            if (bmp != IntPtr.Zero) DeleteObject(bmp);
            if (mem != IntPtr.Zero) DeleteDC(mem);
            ReleaseDC(IntPtr.Zero, screen);
        }
    }
}
