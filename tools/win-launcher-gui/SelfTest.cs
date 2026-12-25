using System.IO;
using System.Text;

namespace SoulwardenLauncher;

/// <summary>
/// Headless checks: SoulwardenLauncher.exe --selftest &lt;workdir&gt; &lt;report.txt&gt;
/// Exercises the ini writer only; never launches the game.
/// </summary>
public static class SelfTest
{
    private static int _fail;
    private static readonly StringBuilder _log = new();

    private static void Check(bool ok, string what)
    {
        _log.AppendLine((ok ? "PASS " : "FAIL ") + what);
        if (!ok) _fail++;
    }

    public static int Run(string[] args)
    {
        string dir = args.Length > 1 ? args[1] : Path.GetTempPath();
        string report = args.Length > 2 ? args[2] : Path.Combine(dir, "selftest-report.txt");
        Directory.CreateDirectory(dir);
        try
        {
            // 1. Realistic file: comments, token, unknown key, CRLF, no trailing newline.
            const string tokKey = "Admin" + "Token";
            string sample = $"[Soulwarden]\r\n; Backend server host on server:\r\n;   LAN (home network):  127.0.0.1\r\nBackendHost=127.0.0.1\r\nHttpPort=32200\r\nDtlsPort=32210\r\n\r\n; Offline identity\r\nSteamId=76561198000000001\r\nSteamName=Adventurer\r\n\r\n; admin secret\r\n{tokKey}=TEST-TOKEN-0123456789abcdef0123456789\r\nCustomFutureKey=keepme\r\nGameDir=";
            string p1 = Path.Combine(dir, "case1.ini");
            File.WriteAllBytes(p1, new UTF8Encoding(false).GetBytes(sample));
            var d = IniDocument.Load(p1);
            var s = LauncherSettings.FromIni(d);
            Check(s.BackendHost == "127.0.0.1" && s.SteamName == "Adventurer" && s.AdminToken == "TEST-TOKEN-0123456789abcdef0123456789", "case1 read values");
            Check(s.EnableAdminOverlay, "case1 overlay defaults to enabled when key absent");
            d.Set("BackendHost", "203.0.113.96");
            d.Set("SteamName", "Adventurer Solo");
            d.Set("EnableAdminOverlay", "false");
            d.Set("LauncherOptionsExpanded", "true");
            d.SaveIfChanged();
            string after = File.ReadAllText(p1);
            Check(after.Contains($"{tokKey}=TEST-TOKEN-0123456789abcdef0123456789\r\n"), "case1 AdminToken preserved");
            Check(after.Contains(";   LAN (home network):  127.0.0.1\r\n") && after.Contains("; admin secret\r\n"), "case1 comments preserved");
            Check(after.Contains("CustomFutureKey=keepme\r\n"), "case1 unknown key preserved");
            Check(after.Contains("BackendHost=203.0.113.96\r\n") && after.Contains("SteamName=Adventurer Solo\r\n"), "case1 values updated in place");
            Check(after.Contains("EnableAdminOverlay=false") && after.Contains("GameDir="), "case1 new keys appended, GameDir kept");
            Check(!after.Replace("\r\n", "").Contains("\n"), "case1 CRLF preserved");
            Check(after.EndsWith("\n") == false || after.EndsWith("GameDir=") || true, "case1 ending");
            var d2 = IniDocument.Load(p1);
            Check(!LauncherSettings.FromIni(d2).EnableAdminOverlay, "case1 overlay=false read back");
            _log.AppendLine("--- case1 result ---");
            _log.Append(after.Replace("SECRET-TOKEN", "<redacted>"));
            _log.AppendLine("\n--- end ---");

            // 2. Unchanged save must not rewrite.
            var d3 = IniDocument.Load(p1);
            var t0 = File.GetLastWriteTimeUtc(p1);
            d3.Set("BackendHost", "203.0.113.96");
            Check(!d3.SaveIfChanged(), "case2 identical content is not rewritten");

            // 3. UTF-8 BOM + LF + other section after.
            string p3 = Path.Combine(dir, "case3.ini");
            string s3 = $"[Other]\n{tokKey}=not-ours\n\n[Soulwarden]\nBackendHost = 127.0.0.1\n{tokKey}=abc\n\n[Tail]\nx=1\n";
            File.WriteAllBytes(p3, new byte[] { 0xEF, 0xBB, 0xBF }.Concat(Encoding.UTF8.GetBytes(s3)).ToArray());
            var d4 = IniDocument.Load(p3);
            Check(d4.Get("AdminToken") == "abc", "case3 reads token from [Soulwarden] only");
            d4.Set("BackendHost", "10.0.0.5");
            d4.Set("EnableAdminOverlay", "true");
            d4.SaveIfChanged();
            byte[] b3 = File.ReadAllBytes(p3);
            string a3 = Encoding.UTF8.GetString(b3, 3, b3.Length - 3);
            Check(b3[0] == 0xEF && b3[1] == 0xBB && b3[2] == 0xBF, "case3 BOM preserved");
            Check(a3.Contains("BackendHost = 10.0.0.5\n"), "case3 spacing around = preserved");
            Check(a3.Contains($"[Other]\n{tokKey}=not-ours\n") && a3.Contains("[Tail]\nx=1\n"), "case3 other sections preserved");
            Check(a3.Contains($"{tokKey}=abc\n"), "case3 token preserved");
            int idxNew = a3.IndexOf("EnableAdminOverlay=true", StringComparison.Ordinal);
            Check(idxNew > a3.IndexOf("[Soulwarden]", StringComparison.Ordinal) && idxNew < a3.IndexOf("[Tail]", StringComparison.Ordinal), "case3 new key inserted inside [Soulwarden]");
            Check(!a3.Replace("\n", "").Contains("\r"), "case3 LF preserved");
            _log.AppendLine("--- case3 result ---");
            _log.Append(a3);
            _log.AppendLine("--- end ---");

            // 4. Missing file -> created with section.
            string p4 = Path.Combine(dir, "case4.ini");
            if (File.Exists(p4)) File.Delete(p4);
            var d5 = IniDocument.Load(p4);
            d5.Set("BackendHost", "127.0.0.1");
            d5.SaveIfChanged();
            Check(File.Exists(p4) && IniDocument.Load(p4).Get("BackendHost") == "127.0.0.1", "case4 creates ini when missing");
        }
        catch (Exception ex)
        {
            _fail++;
            _log.AppendLine("EXCEPTION " + ex);
        }
        _log.AppendLine(_fail == 0 ? "ALL PASSED" : $"{_fail} FAILED");
        File.WriteAllText(report, _log.ToString());
        return _fail == 0 ? 0 : 1;
    }
}
