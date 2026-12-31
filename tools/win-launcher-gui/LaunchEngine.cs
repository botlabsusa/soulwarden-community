using System.Diagnostics;
using System.IO;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text;

namespace SoulwardenLauncher;

public enum LogLevel { Info, Ok, Warn, Error }

public sealed record ProbeResult(bool HealthOk, bool CaOk, string Detail)
{
    public bool AllOk => HealthOk && CaOk;
}

/// <summary>Launch logic with parity to Play-Soulwarden.ps1.</summary>
public static class LaunchEngine
{
    public const string ExpectedExeHash = "8654F01D324636D9F74F1C793B0CC4A417C3C5FA9847D9913C358CA29E0FDC8E";
#if SOULWARDEN_PUBLIC
    public const string LanHost = "127.0.0.1";
    public const string TailscaleHost = "server.example.invalid";
#else
    public const string LanHost = "127.0.0.1";
    public const string TailscaleHost = "server.example.invalid";
#endif

    private static readonly HttpClient Http = new(new HttpClientHandler { UseProxy = false, AllowAutoRedirect = false })
    {
        Timeout = TimeSpan.FromSeconds(5)
    };

    public static string LauncherDir
    {
        get
        {
            string? p = Environment.ProcessPath;
            string? dir = p != null ? Path.GetDirectoryName(p) : null;
            return string.IsNullOrEmpty(dir) ? AppContext.BaseDirectory : dir;
        }
    }

    public static async Task<ProbeResult> ProbeAsync(string host, string httpPort, CancellationToken ct = default)
    {
        bool health = false, ca = false;
        string detail;
        try
        {
            using var r1 = await Http.GetAsync($"http://{FormatHost(host)}:{httpPort}/healthz", ct);
            string body = await r1.Content.ReadAsStringAsync(ct);
            health = (int)r1.StatusCode == 200 && body.Contains("\"ok\"", StringComparison.OrdinalIgnoreCase);
            if (!health) detail = $"/healthz HTTP {(int)r1.StatusCode}";
            else detail = "";
        }
        catch (Exception ex)
        {
            return new ProbeResult(false, false, ShortError(ex));
        }
        try
        {
            using var r2 = await Http.GetAsync($"http://{FormatHost(host)}:{httpPort}/v1/tls/ca.pem", ct);
            byte[] bytes = await r2.Content.ReadAsByteArrayAsync(ct);
            string text = Encoding.ASCII.GetString(bytes);
            ca = (int)r2.StatusCode == 200 && text.Contains("BEGIN CERTIFICATE", StringComparison.Ordinal);
            if (!ca) detail = $"Unexpected response (HTTP {(int)r2.StatusCode}) from /v1/tls/ca.pem";
        }
        catch (Exception ex)
        {
            detail = ShortError(ex);
        }
        return new ProbeResult(health, ca, detail);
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

    public static string? ResolveGameDir(string launcherDir, string configured)
    {
        if (!string.IsNullOrWhiteSpace(configured))
        {
            string g = configured.Trim().Trim('"');
            if (!Path.IsPathRooted(g)) g = Path.Combine(launcherDir, g);
            return Path.GetFullPath(g);
        }
        if (File.Exists(Path.Combine(launcherDir, "Bin64", "NewWorld.exe"))) return launcherDir;
        if (File.Exists(Path.Combine(launcherDir, "client", "Bin64", "NewWorld.exe"))) return Path.Combine(launcherDir, "client");
        return null;
    }

    public static async Task<string> Sha256Async(string path)
    {
        await using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20, useAsync: true);
        byte[] hash = await SHA256.HashDataAsync(fs);
        return Convert.ToHexString(hash);
    }

    public static bool IsGameRunning()
    {
        try { return Process.GetProcessesByName("NewWorld").Length > 0; }
        catch { return false; }
    }

    /// <summary>Runs every pre-launch step. Returns the started process, or null if launch was refused.</summary>
    public static async Task<Process?> LaunchAsync(LauncherSettings cfg, Action<string, LogLevel> log)
    {
        string launcherDir = LauncherDir;
        string? gameDir = ResolveGameDir(launcherDir, cfg.GameDir);
        if (gameDir == null)
        {
            log("Could not find Bin64\\NewWorld.exe. Set GameDir in soulwarden.ini or place the launcher in the build 22469132 folder.", LogLevel.Error);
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
        string exeHash = await Sha256Async(gameExe);
        if (!string.Equals(exeHash, ExpectedExeHash, StringComparison.OrdinalIgnoreCase))
            log($"WARNING: NewWorld.exe SHA-256 does not match build 22469132. Found {exeHash}", LogLevel.Warn);
        else
            log("NewWorld.exe matches build 22469132.", LogLevel.Ok);

        // Stage the steam_api64.dll hook (backing up the original once), exactly like Play-Soulwarden.ps1.
        string stagedHook = Path.Combine(launcherDir, "steam_api64.dll");
        string targetHook = Path.Combine(bin64, "steam_api64.dll");
        string backupHook = Path.Combine(bin64, "steam_api64.dll.orig");
        if (File.Exists(stagedHook) && !SamePath(stagedHook, targetHook))
        {
            string stagedHash = await Sha256Async(stagedHook);
            bool needCopy = true;
            if (File.Exists(targetHook))
            {
                string currentHash = await Sha256Async(targetHook);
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
            log($"steam_api64.dll hook not found beside the launcher or in {bin64}.", LogLevel.Error);
            return null;
        }

        // Keep Bin64\soulwarden.ini in sync so the DLL can read it directly.
        string rootIni = Path.Combine(launcherDir, "soulwarden.ini");
        string binIni = Path.Combine(bin64, "soulwarden.ini");
        if (File.Exists(rootIni) && !SamePath(rootIni, binIni))
        {
            if (!File.Exists(binIni) || await Sha256Async(rootIni) != await Sha256Async(binIni))
            {
                File.Copy(rootIni, binIni, overwrite: true);
                log("Synced soulwarden.ini to Bin64.", LogLevel.Info);
            }
        }

        string caUrl = $"http://{FormatHost(cfg.BackendHost)}:{cfg.HttpPort}/v1/tls/ca.pem";
        log("Checking Soulwarden backend at " + caUrl + " ...", LogLevel.Info);
        var probe = await ProbeAsync(cfg.BackendHost, cfg.HttpPort);
        if (!probe.CaOk)
        {
            log($"ERROR: Could not reach Soulwarden backend at {caUrl} ({probe.Detail}). Check that soulwarden-backend is running on the configured server.", LogLevel.Error);
            return null;
        }
        log("Backend reachable and TLS CA verified.", LogLevel.Ok);

        var psi = new ProcessStartInfo
        {
            FileName = gameExe,
            WorkingDirectory = gameDir,
            UseShellExecute = false,
        };
        psi.Environment["SOULWARDEN_BACKEND_HOST"] = cfg.BackendHost;
        psi.Environment["SOULWARDEN_HTTP_PORT"] = cfg.HttpPort;
        psi.Environment["SOULWARDEN_DTLS_PORT"] = cfg.DtlsPort;
        if (!string.IsNullOrWhiteSpace(cfg.SteamId)) psi.Environment["SOULWARDEN_STEAM_ID"] = cfg.SteamId;
        if (!string.IsNullOrWhiteSpace(cfg.SteamName)) psi.Environment["SOULWARDEN_STEAM_NAME"] = cfg.SteamName;

        // F8 admin overlay: the hook installs the tool window unless SOULWARDEN_TOOL_WINDOW=0.
        // The admin token comes from SOULWARDEN_ADMIN_TOKEN, falling back to AdminToken in soulwarden.ini.
        if (cfg.EnableAdminOverlay)
        {
            psi.Environment["SOULWARDEN_TOOL_WINDOW"] = "1";
            if (!string.IsNullOrWhiteSpace(cfg.AdminToken)) psi.Environment["SOULWARDEN_ADMIN_TOKEN"] = cfg.AdminToken;
        }
        else
        {
            psi.Environment["SOULWARDEN_TOOL_WINDOW"] = "0";
            psi.Environment.Remove("SOULWARDEN_ADMIN_TOKEN");
        }

        log($"Launching NewWorld.exe (offline, no Steam, no EAC) -> {cfg.BackendHost}:{cfg.HttpPort} / UDP {cfg.DtlsPort}" +
            (cfg.EnableAdminOverlay ? " · F8 admin overlay on" : " · F8 admin overlay off"), LogLevel.Ok);
        return Process.Start(psi);
    }

    public static bool SamePath(string a, string b) =>
        string.Equals(Path.GetFullPath(a).TrimEnd('\\'), Path.GetFullPath(b).TrimEnd('\\'), StringComparison.OrdinalIgnoreCase);
}
