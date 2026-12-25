using System.Diagnostics;
using System.IO;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace SoulwardenGuestLauncher;

public sealed record SteamDepotScan(
    bool SteamFound,
    string? SteamRoot,
    string? ContentRoot,
    bool Depot1Found,
    int Depot1Files,
    string? Depot1Path,
    bool Depot2Found,
    int Depot2Files,
    string? Depot2Path)
{
    public bool BothReady => Depot1Found && Depot1Files > 0 && Depot2Found && Depot2Files > 0;
}

public sealed record DepotAssemblyResult(bool Ok, int FilesCopied, int FilesSkipped, string Detail);

/// <summary>
/// Auto-detects Steam's local depot cache for New World build 22469132 (app 1063730, depots 1063731 + 1063732)
/// and merges them into a clean Soulwarden client folder. Never asks for or handles Steam credentials.
/// </summary>
public static class SteamDepotAssistant
{
    public const string AppId = "1063730";
    public const string Depot1Id = "1063731";
    public const string Depot1Manifest = "5202358862838894766";
    public const string Depot2Id = "1063732";
    public const string Depot2Manifest = "5672526915328587099";

    public const string Depot1Command = "download_depot 1063730 1063731 5202358862838894766";
    public const string Depot2Command = "download_depot 1063730 1063732 5672526915328587099";

    public static void OpenSteamConsole()
    {
        Process.Start(new ProcessStartInfo
        {
            FileName = "steam://open/console",
            UseShellExecute = true,
        });
    }

    public static SteamDepotScan ScanSteamDepots(string? customContentDir = null)
    {
        if (!string.IsNullOrWhiteSpace(customContentDir))
        {
            string dir = customContentDir.Trim().Trim('"');
            if (Directory.Exists(dir))
            {
                string resolved = ResolveAppContentDir(dir);
                return InspectContentDir(steamFound: true, steamRoot: dir, contentRoot: resolved);
            }
        }

        var steamRoots = DiscoverSteamRoots();
        if (steamRoots.Count == 0)
            return new SteamDepotScan(false, null, null, false, 0, null, false, 0, null);

        string primarySteam = steamRoots[0];
        var contentCandidates = new List<string>();
        foreach (var root in steamRoots)
        {
            string c = Path.Combine(root, "steamapps", "content", $"app_{AppId}");
            if (!contentCandidates.Contains(c, StringComparer.OrdinalIgnoreCase))
                contentCandidates.Add(c);
            foreach (var lib in ReadLibraryFolders(root))
            {
                string lc = Path.Combine(lib, "steamapps", "content", $"app_{AppId}");
                if (!contentCandidates.Contains(lc, StringComparer.OrdinalIgnoreCase))
                    contentCandidates.Add(lc);
            }
        }

        SteamDepotScan? best = null;
        foreach (var cand in contentCandidates)
        {
            if (!Directory.Exists(cand)) continue;
            var scan = InspectContentDir(steamFound: true, steamRoot: primarySteam, contentRoot: cand);
            if (scan.BothReady) return scan;
            if (best == null || (scan.Depot1Files + scan.Depot2Files) > (best.Depot1Files + best.Depot2Files))
                best = scan;
        }

        string defaultContent = Path.Combine(primarySteam, "steamapps", "content", $"app_{AppId}");
        return best ?? new SteamDepotScan(true, primarySteam, defaultContent, false, 0, null, false, 0, null);
    }

    private static string ResolveAppContentDir(string dir)
    {
        if (Directory.Exists(Path.Combine(dir, $"depot_{Depot1Id}")) ||
            Directory.Exists(Path.Combine(dir, $"depot_{Depot2Id}")))
            return dir;
        string sub = Path.Combine(dir, $"app_{AppId}");
        if (Directory.Exists(sub)) return sub;
        string sub2 = Path.Combine(dir, "steamapps", "content", $"app_{AppId}");
        if (Directory.Exists(sub2)) return sub2;
        return dir;
    }

    private static SteamDepotScan InspectContentDir(bool steamFound, string? steamRoot, string contentRoot)
    {
        string d1 = Path.Combine(contentRoot, $"depot_{Depot1Id}");
        string d2 = Path.Combine(contentRoot, $"depot_{Depot2Id}");
        bool d1Exists = Directory.Exists(d1);
        bool d2Exists = Directory.Exists(d2);
        int d1Count = d1Exists ? SafeCountFiles(d1) : 0;
        int d2Count = d2Exists ? SafeCountFiles(d2) : 0;
        return new SteamDepotScan(
            steamFound,
            steamRoot,
            contentRoot,
            d1Exists && d1Count > 0,
            d1Count,
            d1Exists ? d1 : null,
            d2Exists && d2Count > 0,
            d2Count,
            d2Exists ? d2 : null);
    }

    private static int SafeCountFiles(string dir)
    {
        try
        {
            int count = 0;
            foreach (var _ in Directory.EnumerateFiles(dir, "*", SearchOption.AllDirectories))
                count++;
            return count;
        }
        catch { return 0; }
    }

    private static List<string> DiscoverSteamRoots()
    {
        var roots = new List<string>();
        void AddIfExists(string? path)
        {
            if (string.IsNullOrWhiteSpace(path)) return;
            string p = path.Trim().Replace('/', '\\').TrimEnd('\\');
            if (Directory.Exists(p) && !roots.Contains(p, StringComparer.OrdinalIgnoreCase))
                roots.Add(p);
        }

        try
        {
            using var k = Registry.CurrentUser.OpenSubKey(@"SoftwareValveSteam");
            AddIfExists(k?.GetValue("SteamPath") as string);
            AddIfExists(k?.GetValue("SteamExe") is string exe ? Path.GetDirectoryName(exe) : null);
        }
        catch { }

        try
        {
            using var k = Registry.LocalMachine.OpenSubKey(@"SOFTWAREWOW6432NodeValveSteam");
            AddIfExists(k?.GetValue("InstallPath") as string);
        }
        catch { }

        try
        {
            using var k = Registry.LocalMachine.OpenSubKey(@"SOFTWAREValveSteam");
            AddIfExists(k?.GetValue("InstallPath") as string);
        }
        catch { }

        AddIfExists(@"C:Program Files (x86)Steam");
        AddIfExists(@"C:Program FilesSteam");
        return roots;
    }

    private static List<string> ReadLibraryFolders(string steamRoot)
    {
        var libs = new List<string>();
        string vdf = Path.Combine(steamRoot, "steamapps", "libraryfolders.vdf");
        if (!File.Exists(vdf)) return libs;
        try
        {
            string text = File.ReadAllText(vdf);
            foreach (Match m in Regex.Matches(text, "\"path\"\\s+\"([^\"]+)\"", RegexOptions.IgnoreCase))
            {
                string raw = m.Groups[1].Value.Replace("\\\\", "\\");
                if (Directory.Exists(raw) && !libs.Contains(raw, StringComparer.OrdinalIgnoreCase))
                    libs.Add(raw);
            }
        }
        catch { }
        return libs;
    }

    /// <summary>
    /// Merges depot_1063731 and depot_1063732 cleanly into <paramref name="targetGameDir"/>.
    /// Skips identical files (matching length and last-write timestamp) so re-running is fast.
    /// </summary>
    public static async Task<DepotAssemblyResult> AssembleDepotsAsync(
        string depot1Dir,
        string depot2Dir,
        string targetGameDir,
        IProgress<(int done, int total, string currentFile)>? progress = null,
        CancellationToken ct = default)
    {
        if (!Directory.Exists(depot1Dir) || !Directory.Exists(depot2Dir))
            return new DepotAssemblyResult(false, 0, 0, "Both depot_1063731 and depot_1063732 must exist before assembling.");

        return await Task.Run(() =>
        {
            Directory.CreateDirectory(targetGameDir);
            var files = new List<(string src, string rel)>();
            foreach (var depot in new[] { depot1Dir, depot2Dir })
            {
                foreach (var f in Directory.EnumerateFiles(depot, "*", SearchOption.AllDirectories))
                {
                    ct.ThrowIfCancellationRequested();
                    string rel = Path.GetRelativePath(depot, f);
                    files.Add((f, rel));
                }
            }

            if (files.Count == 0)
                return new DepotAssemblyResult(false, 0, 0, "No files found inside depot folders.");

            int copied = 0, skipped = 0, done = 0;
            int total = files.Count;
            foreach (var (src, rel) in files)
            {
                ct.ThrowIfCancellationRequested();
                string dst = Path.Combine(targetGameDir, rel);
                string? dstDir = Path.GetDirectoryName(dst);
                if (!string.IsNullOrEmpty(dstDir)) Directory.CreateDirectory(dstDir);

                var srcInfo = new FileInfo(src);
                bool needCopy = true;
                if (File.Exists(dst))
                {
                    var dstInfo = new FileInfo(dst);
                    if (dstInfo.Length == srcInfo.Length &&
                        Math.Abs((dstInfo.LastWriteTimeUtc - srcInfo.LastWriteTimeUtc).TotalSeconds) < 2)
                    {
                        needCopy = false;
                    }
                }

                if (needCopy)
                {
                    File.Copy(src, dst, overwrite: true);
                    copied++;
                }
                else
                {
                    skipped++;
                }

                done++;
                if (done == total || done % 25 == 0 || srcInfo.Length > (10 << 20))
                    progress?.Report((done, total, rel));
            }

            return new DepotAssemblyResult(true, copied, skipped, $"Assembled {copied} files ({skipped} already up to date).");
        }, ct);
    }
}
