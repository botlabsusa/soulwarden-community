using System.IO;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace SoulwardenGuestLauncher;

public sealed record PatchFileInfo(
    string Name,
    string InstallPath,
    long SizeBytes,
    string Sha256,
    string Url);

public sealed record ClientManifest(
    string ServerVersion,
    int SchemaVersion,
    string RequiredClientBuild,
    string RequiredExePath,
    string RequiredExeSha256,
    bool RequireGuestAuth,
    IReadOnlyList<PatchFileInfo> PatchFiles)
{
    public PatchFileInfo? FindFile(string name)
    {
        foreach (var f in PatchFiles)
            if (string.Equals(f.Name, name, StringComparison.OrdinalIgnoreCase))
                return f;
        return null;
    }
}

public sealed record GuestSession(
    string SessionToken,
    string Username,
    string SteamId,
    string DisplayName,
    long ExpiresAt);

public sealed record AuthLoginResult(bool Ok, int StatusCode, GuestSession? Session, string Error);
public sealed record ManifestFetchResult(bool Ok, int StatusCode, ClientManifest? Manifest, string Error);
public sealed record DownloadResult(bool Ok, string Detail, string? VerifiedSha256);

/// <summary>Public-only HTTP/HTTPS client for guest sign-in, server manifest, and whitelisted Soulwarden file updates.</summary>
public static partial class GuestApiClient
{
    private static readonly HttpClient ApiHttp = CreateClient(TimeSpan.FromSeconds(8));
    private static readonly HttpClient DownloadHttp = CreateClient(TimeSpan.FromMinutes(3));

    private static HttpClient CreateClient(TimeSpan timeout)
    {
        var handler = new HttpClientHandler
        {
            UseProxy = false,
            AllowAutoRedirect = false,
        };
        return new HttpClient(handler) { Timeout = timeout };
    }

    /// <summary>
    /// Builds a clean base URI supporting both HTTP and HTTPS. If <paramref name="host"/> already begins with
    /// http:// or https://, that scheme is preserved (appending :<paramref name="httpPort"/> only when no port
    /// is present in the URI); otherwise defaults to http://{host}:{port}.
    /// </summary>
    public static string BuildBaseUrl(string host, string httpPort)
    {
        string h = (host ?? "").Trim().TrimEnd('/');
        string p = string.IsNullOrWhiteSpace(httpPort) ? "32200" : httpPort.Trim();
        if (h.StartsWith("https://", StringComparison.OrdinalIgnoreCase) ||
            h.StartsWith("http://", StringComparison.OrdinalIgnoreCase))
        {
            if (Uri.TryCreate(h, UriKind.Absolute, out var uri))
            {
                bool hasExplicitPort = !uri.IsDefaultPort || h.Contains($":{uri.Port}", StringComparison.Ordinal);
                if (hasExplicitPort)
                    return $"{uri.Scheme}://{uri.Authority}";
                return $"{uri.Scheme}://{LaunchEngine.FormatHost(uri.Host)}:{p}";
            }
            return h;
        }
        return $"http://{LaunchEngine.FormatHost(h)}:{p}";
    }

    public static async Task<ManifestFetchResult> FetchManifestAsync(string host, string httpPort, CancellationToken ct = default)
    {
        string url = $"{BuildBaseUrl(host, httpPort)}/v1/client/manifest.json";
        try
        {
            using var resp = await ApiHttp.GetAsync(url, ct);
            string body = await resp.Content.ReadAsStringAsync(ct);
            if (!resp.IsSuccessStatusCode)
                return new ManifestFetchResult(false, (int)resp.StatusCode, null, $"HTTP {(int)resp.StatusCode} from manifest");
            var manifest = ParseManifestJson(body);
            if (manifest == null)
                return new ManifestFetchResult(false, (int)resp.StatusCode, null, "Invalid manifest JSON");
            return new ManifestFetchResult(true, (int)resp.StatusCode, manifest, "");
        }
        catch (Exception ex)
        {
            return new ManifestFetchResult(false, 0, null, ShortErr(ex));
        }
    }

    public static ClientManifest? ParseManifestJson(string json)
    {
        if (string.IsNullOrWhiteSpace(json)) return null;
        try
        {
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return null;

            string serverVersion = GetString(root, "serverVersion") ?? "";
            int schemaVersion = root.TryGetProperty("schemaVersion", out var sv) && sv.TryGetInt32(out int svi) ? svi : 0;
            string reqBuild = GetString(root, "requiredClientBuild") ?? "22469132";
            string reqExePath = GetString(root, "requiredExePath") ?? "Bin64/NewWorld.exe";
            string reqExeSha = (GetString(root, "requiredExeSha256") ?? LaunchEngine.ExpectedExeHash).ToUpperInvariant();
            bool reqAuth = root.TryGetProperty("requireGuestAuth", out var ra) && ra.ValueKind == JsonValueKind.True;

            var files = new List<PatchFileInfo>();
            if (root.TryGetProperty("patchFiles", out var pf) && pf.ValueKind == JsonValueKind.Array)
            {
                foreach (var item in pf.EnumerateArray())
                {
                    if (item.ValueKind != JsonValueKind.Object) continue;
                    string name = GetString(item, "name") ?? "";
                    string installPath = GetString(item, "installPath") ?? name;
                    long size = item.TryGetProperty("sizeBytes", out var sb) && sb.TryGetInt64(out long sbl) ? sbl : 0;
                    string sha = (GetString(item, "sha256") ?? "").ToUpperInvariant();
                    string url = GetString(item, "url") ?? "";
                    if (!string.IsNullOrEmpty(name) && !string.IsNullOrEmpty(url))
                        files.Add(new PatchFileInfo(name, installPath, size, sha, url));
                }
            }
            return new ClientManifest(serverVersion, schemaVersion, reqBuild, reqExePath, reqExeSha, reqAuth, files);
        }
        catch
        {
            return null;
        }
    }

    public static async Task<AuthLoginResult> LoginAsync(string host, string httpPort, string username, string password, CancellationToken ct = default)
    {
        string u = (username ?? "").Trim();
        if (string.IsNullOrEmpty(u) || string.IsNullOrEmpty(password))
            return new AuthLoginResult(false, 400, null, "Enter both username and password.");

        string url = $"{BuildBaseUrl(host, httpPort)}/v1/auth/login";
        try
        {
            string payload = JsonSerializer.Serialize(new { username = u, password });
            using var content = new StringContent(payload, Encoding.UTF8, "application/json");
            using var resp = await ApiHttp.PostAsync(url, content, ct);
            string body = await resp.Content.ReadAsStringAsync(ct);
            int code = (int)resp.StatusCode;

            if (!resp.IsSuccessStatusCode)
            {
                string msg = TryReadError(body) ?? (code switch
                {
                    401 => "Invalid username or password.",
                    403 => "This guest account is disabled.",
                    _ => $"Sign-in failed (HTTP {code}).",
                });
                return new AuthLoginResult(false, code, null, msg);
            }

            using var doc = JsonDocument.Parse(body);
            var root = doc.RootElement;
            string token = GetString(root, "sessionToken") ?? "";
            string steamId = GetString(root, "steamId") ?? "";
            string displayName = GetString(root, "displayName") ?? u;
            string respUser = GetString(root, "username") ?? u;
            long expiresAt = root.TryGetProperty("expiresAt", out var ex) && ex.TryGetInt64(out long exl) ? exl : 0;

            if (string.IsNullOrWhiteSpace(token) || string.IsNullOrWhiteSpace(steamId))
                return new AuthLoginResult(false, code, null, "Server returned an incomplete login response.");

            return new AuthLoginResult(true, code, new GuestSession(token, respUser, steamId, displayName, expiresAt), "");
        }
        catch (Exception ex)
        {
            return new AuthLoginResult(false, 0, null, ShortErr(ex));
        }
    }

    public static async Task<bool> CheckMeAsync(string host, string httpPort, string sessionToken, CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(sessionToken)) return false;
        string url = $"{BuildBaseUrl(host, httpPort)}/v1/auth/me";
        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Get, url);
            req.Headers.Add("X-Soulwarden-Session", sessionToken);
            using var resp = await ApiHttp.SendAsync(req, ct);
            if (!resp.IsSuccessStatusCode) return false;
            string body = await resp.Content.ReadAsStringAsync(ct);
            using var doc = JsonDocument.Parse(body);
            return doc.RootElement.TryGetProperty("authenticated", out var a) && a.ValueKind == JsonValueKind.True;
        }
        catch
        {
            return false;
        }
    }

    public static async Task LogoutAsync(string host, string httpPort, string sessionToken, CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(sessionToken)) return;
        string url = $"{BuildBaseUrl(host, httpPort)}/v1/auth/logout";
        try
        {
            using var req = new HttpRequestMessage(HttpMethod.Post, url);
            req.Headers.Add("X-Soulwarden-Session", sessionToken);
            using var _ = await ApiHttp.SendAsync(req, ct);
        }
        catch { }
    }

    /// <summary>
    /// Downloads a whitelisted Soulwarden file to a temporary path, verifies its SHA-256 strictly against
    /// <paramref name="file"/>.Sha256 (and optional X-Soulwarden-Sha256 header), and moves it into place.
    /// </summary>
    public static async Task<DownloadResult> DownloadVerifiedAsync(
        string host,
        string httpPort,
        PatchFileInfo file,
        string targetPath,
        bool backupOriginalOnce,
        IProgress<double>? progress = null,
        CancellationToken ct = default)
    {
        if (string.IsNullOrWhiteSpace(file.Sha256))
            return new DownloadResult(false, "Manifest entry is missing expected SHA-256.", null);

        string url = file.Url.StartsWith("http://", StringComparison.OrdinalIgnoreCase) ||
                     file.Url.StartsWith("https://", StringComparison.OrdinalIgnoreCase)
            ? file.Url
            : $"{BuildBaseUrl(host, httpPort)}{(file.Url.StartsWith('/') ? file.Url : "/" + file.Url)}";

        string? dir = Path.GetDirectoryName(targetPath);
        if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
        string tmpPath = targetPath + ".tmp";

        try
        {
            using var resp = await DownloadHttp.GetAsync(url, HttpCompletionOption.ResponseHeadersRead, ct);
            if (!resp.IsSuccessStatusCode)
                return new DownloadResult(false, $"Download failed (HTTP {(int)resp.StatusCode}).", null);

            string? headerSha = null;
            if (resp.Headers.TryGetValues("X-Soulwarden-Sha256", out var vals))
                headerSha = vals.FirstOrDefault()?.Trim().ToUpperInvariant();

            long total = resp.Content.Headers.ContentLength ?? file.SizeBytes;
            await using (var netStream = await resp.Content.ReadAsStreamAsync(ct))
            await using (var fs = new FileStream(tmpPath, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 16, useAsync: true))
            {
                byte[] buf = new byte[1 << 16];
                long readTotal = 0;
                int n;
                while ((n = await netStream.ReadAsync(buf, ct)) > 0)
                {
                    await fs.WriteAsync(buf.AsMemory(0, n), ct);
                    readTotal += n;
                    if (total > 0) progress?.Report(Math.Clamp((double)readTotal / total, 0.0, 1.0));
                }
            }

            string actualSha = await VerifyFileSha256Async(tmpPath, file.Sha256, ct);
            if (string.IsNullOrEmpty(actualSha))
            {
                TryDelete(tmpPath);
                return new DownloadResult(false, $"SHA-256 verification failed for {file.Name}. Download discarded.", null);
            }
            if (!string.IsNullOrEmpty(headerSha) && !string.Equals(headerSha, actualSha, StringComparison.OrdinalIgnoreCase))
            {
                TryDelete(tmpPath);
                return new DownloadResult(false, $"Server header SHA-256 mismatch for {file.Name}. Download discarded.", null);
            }

            if (backupOriginalOnce && File.Exists(targetPath))
            {
                string backupPath = targetPath + ".orig";
                if (!File.Exists(backupPath))
                    File.Copy(targetPath, backupPath, overwrite: false);
            }

            File.Move(tmpPath, targetPath, overwrite: true);
            progress?.Report(1.0);
            return new DownloadResult(true, $"Verified & updated {file.Name} (SHA-256 {actualSha[..12]}…).", actualSha);
        }
        catch (Exception ex)
        {
            TryDelete(tmpPath);
            return new DownloadResult(false, ShortErr(ex), null);
        }
    }

    /// <summary>Returns the uppercase SHA-256 if the file matches <paramref name="expectedSha256"/>, otherwise empty string.</summary>
    public static async Task<string> VerifyFileSha256Async(string path, string expectedSha256, CancellationToken ct = default)
    {
        if (!File.Exists(path) || string.IsNullOrWhiteSpace(expectedSha256)) return "";
        await using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20, useAsync: true);
        byte[] hash = await SHA256.HashDataAsync(fs, ct).ConfigureAwait(false);
        string actual = Convert.ToHexString(hash);
        return string.Equals(actual, expectedSha256.Trim(), StringComparison.OrdinalIgnoreCase) ? actual : "";
    }

    /// <summary>Writes a tiny self-swap script that replaces the running exe with <paramref name="stagedNewExe"/> and relaunches.</summary>
    public static string ScheduleLauncherSelfSwap(string currentExePath, string stagedNewExe)
    {
        int pid = Environment.ProcessId;
        string batPath = Path.Combine(Path.GetTempPath(), $"sw-guest-update-{pid}.cmd");
        string[] lines =
        {
            "@echo off",
            "setlocal",
            ":wait",
            $"tasklist /FI \"PID eq {pid}\" 2>nul | find \"{pid}\" >nul",
            "if not errorlevel 1 (",
            "  timeout /t 1 /nobreak >nul",
            "  goto wait",
            ")",
            $"move /Y \"{stagedNewExe}\" \"{currentExePath}\" >nul",
            $"start \"\" \"{currentExePath}\"",
            "del \"%~f0\" >nul 2>&1"
        };
        File.WriteAllText(batPath, string.Join("\r\n", lines) + "\r\n", Encoding.ASCII);
        return batPath;
    }

    private static void TryDelete(string path)
    {
        try { if (File.Exists(path)) File.Delete(path); } catch { }
    }

    private static string? GetString(JsonElement obj, string prop)
        => obj.TryGetProperty(prop, out var el) && el.ValueKind == JsonValueKind.String ? el.GetString() : null;

    private static string? TryReadError(string body)
    {
        try
        {
            using var doc = JsonDocument.Parse(body);
            return GetString(doc.RootElement, "error") ?? GetString(doc.RootElement, "message");
        }
        catch { return null; }
    }

    private static string ShortErr(Exception ex)
    {
        if (ex is TaskCanceledException || ex is OperationCanceledException) return "timed out";
        return (ex.InnerException ?? ex).Message;
    }
}
