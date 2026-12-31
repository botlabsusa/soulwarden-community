using System.Collections.Concurrent;
using System.Diagnostics;
using System.IO;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text;

namespace SoulwardenGuestLauncher;

public enum LogLevel { Info, Ok, Warn, Error }

public sealed record ProbeResult(bool CaOk, int StatusCode, long LatencyMs, string Detail);

/// <summary>Guest launch logic: game/hook staging, CA preflight, and session env forwarding, with no administration path.</summary>
public static class LaunchEngine
{
    public const string ExpectedExeHash = "8654F01D324636D9F74F1C793B0CC4A417C3C5FA9847D9913C358CA29E0FDC8E";
    public const string LanHost = "127.0.0.1";
    public const string TailscaleHost = "203.0.113.10";

    private static readonly HttpClient Http = new(new HttpClientHandler { UseProxy = false, AllowAutoRedirect = false })
    {
        Timeout = TimeSpan.FromSeconds(5)
    };

    private static readonly ConcurrentDictionary<string, (long Len, long Ticks, string Hash)> ShaCache = new(StringComparer.OrdinalIgnoreCase);

    public static string LauncherDir
    {
        get
        {
            string? p = Environment.ProcessPath;
            string? dir = p != null ? Path.GetDirectoryName(p) : null;
            return string.IsNullOrEmpty(dir) ? AppContext.BaseDirectory : dir;
        }
    }

    /// <summary>Public reachability check: GET /v1/tls/ca.pem must return HTTP 200 and a PEM certificate.</summary>
    public static async Task<ProbeResult> ProbeAsync(string host, string httpPort, CancellationToken ct = default)
    {
        var sw = Stopwatch.StartNew();
        try
        {
            string url = $"{GuestApiClient.BuildBaseUrl(host, httpPort)}/v1/tls/ca.pem";
            using var r = await Http.GetAsync(url, ct);
            byte[] bytes = await r.Content.ReadAsByteArrayAsync(ct);
            sw.Stop();
            string text = Encoding.ASCII.GetString(bytes);
            bool ok = (int)r.StatusCode == 200 && text.Contains("BEGIN CERTIFICATE", StringComparison.Ordinal);
            string detail = ok ? "" : $"Unexpected response (HTTP {(int)r.StatusCode}) from /v1/tls/ca.pem";
            return new ProbeResult(ok, (int)r.StatusCode, sw.ElapsedMilliseconds, detail);
        }
        catch (Exception ex)
        {
            sw.Stop();
            return new ProbeResult(false, 0, sw.ElapsedMilliseconds, ShortError(ex));
        }
    }

    public static string FormatHost(string host)
    {
        host = host.Trim();
        if (host.Contains(':') && !host.StartsWith('[')) return "[" + host + "]";
        return host;
    }

    private static string ShortError(Exception ex)
    {
        if (ex is TaskCanceledException || ex is OperationCanceledException) return "timed out after 5 s";
        var inner = ex.InnerException ?? ex;
        return inner.Message;
    }

    public static bool HasGame(string dir) => File.Exists(Path.Combine(dir, "Bin64", "NewWorld.exe"));

    /// <summary>
    /// Finds the game folder: configured GameDir, the launcher folder, launcher\client, or (when the guest
    /// launcher sits in a subfolder such as GuestLauncher\) the parent folder or parent\client.
    /// </summary>
    public static string? ResolveGameDir(string launcherDir, string configured)
    {
        if (!string.IsNullOrWhiteSpace(configured))
        {
            string g = configured.Trim().Trim('"');
            if (!Path.IsPathRooted(g)) g = Path.Combine(launcherDir, g);
            try { g = Path.GetFullPath(g); } catch { return null; }
            if (HasGame(g)) return g;
            if (File.Exists(Path.Combine(g, "NewWorld.exe")) && string.Equals(Path.GetFileName(g), "Bin64", StringComparison.OrdinalIgnoreCase))
                return Path.GetDirectoryName(g);
            return g;
        }
        if (HasGame(launcherDir)) return launcherDir;
        if (HasGame(Path.Combine(launcherDir, "client"))) return Path.Combine(launcherDir, "client");
        string? parent = Path.GetDirectoryName(launcherDir.TrimEnd('\\'));
        if (!string.IsNullOrEmpty(parent))
        {
            if (HasGame(parent)) return parent;
            if (HasGame(Path.Combine(parent, "client"))) return Path.Combine(parent, "client");
        }
        return null;
    }

    public static async Task<string> Sha256Async(string path)
    {
        await using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20, useAsync: true);
        byte[] hash = await SHA256.HashDataAsync(fs);
        return Convert.ToHexString(hash);
    }

    /// <summary>Cached SHA-256 keyed by full path, file length, and UTC last-write ticks.</summary>
    public static async Task<string> CachedSha256Async(string path)
    {
        string full = Path.GetFullPath(path);
        var fi = new FileInfo(full);
        if (!fi.Exists) return "";
        long len = fi.Length;
        long ticks = fi.LastWriteTimeUtc.Ticks;
        if (ShaCache.TryGetValue(full, out var entry) && entry.Len == len && entry.Ticks == ticks)
            return entry.Hash;
        string hash = await Sha256Async(full);
        ShaCache[full] = (len, ticks, hash);
        return hash;
    }

    public static bool IsGameRunning()
    {
        try { return Process.GetProcessesByName("NewWorld").Length > 0; }
        catch { return false; }
    }

    /// <summary>Where the game hook looks for soulwarden.ini: beside steam_api64.dll (Bin64), then the game root.</summary>
    public static string HookIniPath(string gameDir)
    {
        string binIni = Path.Combine(gameDir, "Bin64", "soulwarden.ini");
        if (File.Exists(binIni)) return binIni;
        string rootIni = Path.Combine(gameDir, "soulwarden.ini");
        if (File.Exists(rootIni)) return rootIni;
        return binIni;
    }

    /// <summary>
    /// Saves the guest settings beside the launcher and writes a clean guest soulwarden.ini where the hook reads it.
    /// Administration keys are stripped from every ini written. A unique per-guest SteamId is generated once and
    /// persisted so the same guest keeps the same account on every launch.
    /// </summary>
    public static string? SaveGuestConfig(GuestSettings cfg, Action<string, LogLevel>? log = null)
    {
        string launcherDir = LauncherDir;
        string ownIni = Path.Combine(launcherDir, "soulwarden.ini");
        EnsureGuestSteamId(cfg, launcherDir);
        GuestConfig.WriteGuestIni(ownIni, cfg, includeLauncherKeys: true);

        string? gameDir = ResolveGameDir(launcherDir, cfg.GameDir);
        if (gameDir == null || !HasGame(gameDir)) return null;
        string hookIni = HookIniPath(gameDir);
        if (!SamePath(hookIni, ownIni))
        {
            GuestConfig.WriteGuestIni(hookIni, cfg, includeLauncherKeys: false);
            log?.Invoke("Wrote guest soulwarden.ini for the game: " + hookIni, LogLevel.Info);
        }
        foreach (var other in new[] { Path.Combine(gameDir, "Bin64", "soulwarden.ini"), Path.Combine(gameDir, "soulwarden.ini") })
        {
            if (SamePath(other, hookIni) || SamePath(other, ownIni) || !File.Exists(other)) continue;
            var d = IniDocument.Load(other);
            if (d.StripPrivileged() > 0) d.SaveIfChanged();
        }
        return hookIni;
    }

    public static void EnsureGuestSteamId(GuestSettings cfg, string launcherDir)
    {
        if (GuestConfig.IsValidUniqueGuestSteamId(cfg.SteamId))
        {
            cfg.SteamId = cfg.SteamId.Trim();
            return;
        }
        string? own = null, hook = null;
        try { own = IniDocument.Load(Path.Combine(launcherDir, "soulwarden.ini")).Get("SteamId"); } catch { }
        if (!GuestConfig.IsValidUniqueGuestSteamId(own))
        {
            try
            {
                string? gameDir = ResolveGameDir(launcherDir, cfg.GameDir);
                if (gameDir != null)
                {
                    string hookIni = HookIniPath(gameDir);
                    if (File.Exists(hookIni)) hook = IniDocument.Load(hookIni).Get("SteamId");
                }
            }
            catch { }
        }
        cfg.SteamId = GuestConfig.ResolveGuestSteamId(cfg.SteamId, own, hook);
    }

    /// <summary>Sets the guest environment for NewWorld.exe. Never carries an administration secret.</summary>
    public static void ApplyGuestEnvironment(ProcessStartInfo psi, GuestSettings cfg, string? sessionToken = null)
    {
        string rawHost = cfg.BackendHost.Trim();
        if (Uri.TryCreate(rawHost, UriKind.Absolute, out var uri) &&
            (uri.Scheme == "http" || uri.Scheme == "https"))
        {
            rawHost = uri.Host;
        }
        psi.Environment["SOULWARDEN_BACKEND_HOST"] = rawHost;
        psi.Environment["SOULWARDEN_HTTP_PORT"] = cfg.HttpPort.Trim();
        psi.Environment["SOULWARDEN_DTLS_PORT"] = cfg.DtlsPort.Trim();
        psi.Environment["SOULWARDEN_STEAM_NAME"] = GuestConfig.CleanPlayerName(cfg.SteamName);
        if (!GuestConfig.IsValidUniqueGuestSteamId(cfg.SteamId))
            cfg.SteamId = GuestConfig.GenerateUniqueGuestSteamId();
        psi.Environment["SOULWARDEN_STEAM_ID"] = cfg.SteamId.Trim();
        if (!string.IsNullOrWhiteSpace(sessionToken))
            psi.Environment["SOULWARDEN_SESSION_TOKEN"] = sessionToken.Trim();
        else
            psi.Environment.Remove("SOULWARDEN_SESSION_TOKEN");
        psi.Environment["SOULWARDEN_TOOL_WINDOW"] = "0";
        psi.Environment.Remove(GuestConfig.PrivilegedEnvName());
    }

    /// <summary>Runs every pre-launch step. Returns the started process, or null if launch was refused.</summary>
    public static async Task<Process?> LaunchAsync(
        GuestSettings cfg,
        string? sessionToken,
        bool requireGuestAuth,
        Action<string, LogLevel> log)
    {
        if (requireGuestAuth && string.IsNullOrWhiteSpace(sessionToken))
        {
            log("This server requires Guest Sign In. Sign in with your guest username and password before clicking Play.", LogLevel.Error);
            return null;
        }

        string launcherDir = LauncherDir;
        string? gameDir = ResolveGameDir(launcherDir, cfg.GameDir);
        if (gameDir == null)
        {
            log("Could not find Bin64\\NewWorld.exe. Use First-Time Setup or Browse under Game Folder & Logs.", LogLevel.Error);
            return null;
        }
        string bin64 = Path.Combine(gameDir, "Bin64");
        string gameExe = Path.Combine(bin64, "NewWorld.exe");
        if (!File.Exists(gameExe))
        {
            log("NewWorld.exe not found at: " + gameExe, LogLevel.Error);
            return null;
        }

        if (IsGameRunning())
        {
            log("New World is already running. Close it before launching again.", LogLevel.Warn);
            return null;
        }

        log("Verifying Bin64\\NewWorld.exe (build 22469132)...", LogLevel.Info);
        string exeHash = await CachedSha256Async(gameExe);
        if (!string.Equals(exeHash, ExpectedExeHash, StringComparison.OrdinalIgnoreCase))
            log($"WARNING: NewWorld.exe SHA-256 does not match build 22469132. Found {exeHash}", LogLevel.Warn);
        else
            log("NewWorld.exe matches build 22469132.", LogLevel.Ok);

        string targetHook = Path.Combine(bin64, "steam_api64.dll");
        string backupHook = Path.Combine(bin64, "steam_api64.dll.orig");
        string? stagedHook = null;
        foreach (var cand in new[] { Path.Combine(launcherDir, "steam_api64.dll"), Path.Combine(Path.GetDirectoryName(launcherDir.TrimEnd('\\')) ?? launcherDir, "steam_api64.dll") })
        {
            if (File.Exists(cand) && !SamePath(cand, targetHook)) { stagedHook = cand; break; }
        }
        if (stagedHook != null)
        {
            string stagedHash = await CachedSha256Async(stagedHook);
            bool needCopy = true;
            if (File.Exists(targetHook))
            {
                string currentHash = await CachedSha256Async(targetHook);
                if (currentHash == stagedHash) needCopy = false;
                else if (!File.Exists(backupHook))
                {
                    log("Backing up original Bin64\\steam_api64.dll -> steam_api64.dll.orig...", LogLevel.Info);
                    File.Copy(targetHook, backupHook, overwrite: false);
                }
            }
            if (needCopy)
            {
                log("Staging Soulwarden steam_api64.dll hook into Bin64...", LogLevel.Info);
                File.Copy(stagedHook, targetHook, overwrite: true);
            }
            else log("Hook steam_api64.dll already staged in Bin64.", LogLevel.Ok);
        }
        else if (!File.Exists(targetHook))
        {
            log($"steam_api64.dll hook not found beside the launcher or in {bin64}. Click Verify & Sync to download it.", LogLevel.Error);
            return null;
        }

        try { SaveGuestConfig(cfg, log); }
        catch (Exception ex)
        {
            log("Could not write soulwarden.ini: " + ex.Message, LogLevel.Error);
            return null;
        }

        string caUrl = $"{GuestApiClient.BuildBaseUrl(cfg.BackendHost, cfg.HttpPort)}/v1/tls/ca.pem";
        log("Checking Soulwarden server at " + caUrl + " ...", LogLevel.Info);
        var probe = await ProbeAsync(cfg.BackendHost, cfg.HttpPort);
        if (!probe.CaOk)
        {
            log($"Could not reach the Soulwarden server at {caUrl} ({probe.Detail}). Check Tailscale and try Verify & Sync.", LogLevel.Error);
            return null;
        }
        log($"Server reachable and TLS certificate verified ({probe.LatencyMs} ms).", LogLevel.Ok);

        var psi = new ProcessStartInfo
        {
            FileName = gameExe,
            WorkingDirectory = gameDir,
            UseShellExecute = false,
        };
        ApplyGuestEnvironment(psi, cfg, sessionToken);

        log($"Launching NewWorld.exe as {GuestConfig.CleanPlayerName(cfg.SteamName)} -> {cfg.BackendHost}:{cfg.HttpPort} / UDP {cfg.DtlsPort}", LogLevel.Ok);
        return Process.Start(psi);
    }

    public static bool SamePath(string a, string b)
    {
        try
        {
            return string.Equals(Path.GetFullPath(a).TrimEnd('\\'), Path.GetFullPath(b).TrimEnd('\\'), StringComparison.OrdinalIgnoreCase);
        }
        catch { return false; }
    }
}
