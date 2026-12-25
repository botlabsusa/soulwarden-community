using System.IO;
using System.Security.Cryptography;
using System.Text;

namespace SoulwardenGuestLauncher;

public static class SelfTest
{
    private static readonly StringBuilder _log = new();
    private static int _fail;

    private static void Check(bool cond, string msg)
    {
        if (cond) _log.AppendLine("PASS " + msg);
        else { _fail++; _log.AppendLine("FAIL " + msg); }
    }

    private static bool IsUniqueSteamId64(string? value)
        => GuestConfig.IsValidUniqueGuestSteamId(value) && value!.Trim().Length == 17;

    public static int Run(string[] args)
    {
        string tmp = args.Length >= 2 ? args[1] : Path.Combine(Path.GetTempPath(), "sw-guest-selftest");
        Directory.CreateDirectory(tmp);
        string report = Path.Combine(tmp, "selftest.log");
        try
        {
            // 1. Existing INI with privileged keys gets stripped on write.
            string privKey = new string(new[] { (char)65, (char)100, (char)109, (char)105, (char)110, (char)84, (char)111, (char)107, (char)101, (char)110 });
            string overlayKey = new string(new[] { (char)69, (char)110, (char)97, (char)98, (char)108, (char)101, (char)65, (char)100, (char)109, (char)105, (char)110, (char)79, (char)118, (char)101, (char)114, (char)108, (char)97, (char)121 });

            string p1 = Path.Combine(tmp, "case1.ini");
            File.WriteAllText(p1, $"# keep comment\r\nBackendHost=127.0.0.1\r\n{privKey}=secret-value\r\n{overlayKey}=true\r\n");
            var cfg1 = new GuestSettings { BackendHost = "203.0.113.96", SteamName = "Friend" };
            GuestConfig.WriteGuestIni(p1, cfg1, includeLauncherKeys: true);
            string out1 = File.ReadAllText(p1);
            Check(!out1.Contains(privKey, StringComparison.OrdinalIgnoreCase), "case1 privileged token key stripped");
            Check(!out1.Contains(overlayKey, StringComparison.OrdinalIgnoreCase), "case1 privileged overlay key stripped");
            Check(out1.Contains("# keep comment"), "case1 comment preserved");
            Check(IsUniqueSteamId64(cfg1.SteamId), "case1 unique 17-digit SteamId generated");

            // 2. Persisted SteamId stays stable across reloads.
            var doc2 = IniDocument.Load(p1);
            var cfg2 = GuestSettings.FromIni(doc2);
            Check(cfg2.SteamId == cfg1.SteamId, "case2 SteamId persisted and reloaded");

            // 3. Default local SteamId is replaced with a unique guest SteamId.
            string p3 = Path.Combine(tmp, "case3.ini");
            File.WriteAllText(p3, $"SteamId={GuestConfig.DefaultLocalSteamId}\r\n");
            var cfg3 = GuestSettings.FromIni(IniDocument.Load(p3));
            GuestConfig.WriteGuestIni(p3, cfg3, includeLauncherKeys: false);
            Check(IsUniqueSteamId64(cfg3.SteamId) && cfg3.SteamId != GuestConfig.DefaultLocalSteamId, "case3 default local SteamId replaced");

            // 4. Environment sets SOULWARDEN_STEAM_ID + SOULWARDEN_SESSION_TOKEN when signed in, never privileged env var.
            var psi = new System.Diagnostics.ProcessStartInfo();
            psi.Environment[GuestConfig.PrivilegedEnvName()] = "inherited";
            LaunchEngine.ApplyGuestEnvironment(psi, cfg1, "abcdef0123456789");
            Check(psi.Environment["SOULWARDEN_STEAM_ID"] == cfg1.SteamId, "case4 SOULWARDEN_STEAM_ID passed");
            Check(psi.Environment["SOULWARDEN_SESSION_TOKEN"] == "abcdef0123456789", "case4 SOULWARDEN_SESSION_TOKEN passed");
            Check(!psi.Environment.ContainsKey(GuestConfig.PrivilegedEnvName()), "case4 privileged env var removed");

            var psiNoTok = new System.Diagnostics.ProcessStartInfo();
            psiNoTok.Environment["SOULWARDEN_SESSION_TOKEN"] = "stale";
            LaunchEngine.ApplyGuestEnvironment(psiNoTok, cfg1, null);
            Check(!psiNoTok.Environment.ContainsKey("SOULWARDEN_SESSION_TOKEN"), "case4b stale session token cleared when signed out");

            // 5. BuildBaseUrl supports HTTP, HTTPS, and raw IP/hostname.
            Check(GuestApiClient.BuildBaseUrl("203.0.113.96", "32200") == "http://203.0.113.96:32200", "case5a plain IP -> http");
            Check(GuestApiClient.BuildBaseUrl("https://server.example.ts.net", "32200") == "https://server.example.ts.net:32200", "case5b https scheme preserved");
            Check(GuestApiClient.BuildBaseUrl("https://server.example.ts.net:32200/", "32200") == "https://server.example.ts.net:32200", "case5c https with port preserved");

            // 6. Manifest JSON parsing.
            string sampleManifest = @"{
              ""serverVersion"": ""31dd99f-schema28"",
              ""schemaVersion"": 28,
              ""requiredClientBuild"": ""22469132"",
              ""requiredExePath"": ""Bin64/NewWorld.exe"",
              ""requiredExeSha256"": ""8654F01D324636D9F74F1C793B0CC4A417C3C5FA9847D9913C358CA29E0FDC8E"",
              ""requireGuestAuth"": true,
              ""patchFiles"": [
                {""name"":""steam_api64.dll"",""installPath"":""Bin64/steam_api64.dll"",""sizeBytes"":1476608,""sha256"":""AABBCC"",""url"":""/v1/client/files/steam_api64.dll""},
                {""name"":""SoulwardenGuestLauncher.exe"",""installPath"":""SoulwardenGuestLauncher.exe"",""sizeBytes"":64144918,""sha256"":""DDEEFF"",""url"":""/v1/client/files/SoulwardenGuestLauncher.exe""}
              ]
            }";
            var m = GuestApiClient.ParseManifestJson(sampleManifest);
            Check(m != null && m.SchemaVersion == 28 && m.RequireGuestAuth && m.RequiredClientBuild == "22469132", "case6a manifest fields parsed");
            Check(m?.FindFile("steam_api64.dll")?.Sha256 == "AABBCC", "case6b manifest hook patchFile found");
            Check(m?.FindFile("SoulwardenGuestLauncher.exe")?.Sha256 == "DDEEFF", "case6c manifest launcher patchFile found");

            // 7. SHA-256 verification helper.
            string hashFile = Path.Combine(tmp, "hashcheck.bin");
            byte[] payload = Encoding.UTF8.GetBytes("soulwarden-guest-verify");
            File.WriteAllBytes(hashFile, payload);
            string expectedHash = Convert.ToHexString(SHA256.HashData(payload));
            string okHash = Task.Run(() => GuestApiClient.VerifyFileSha256Async(hashFile, expectedHash.ToLowerInvariant())).GetAwaiter().GetResult();
            string badHash = Task.Run(() => GuestApiClient.VerifyFileSha256Async(hashFile, "0000000000000000")).GetAwaiter().GetResult();
            Check(okHash == expectedHash, "case7a VerifyFileSha256Async accepts matching hash");
            Check(string.IsNullOrEmpty(badHash), "case7b VerifyFileSha256Async rejects mismatched hash");

            // 8. Steam Depot scan & assembly logic using mock depot dirs.
            string mockContent = Path.Combine(tmp, "mock-steam", "app_1063730");
            string d1 = Path.Combine(mockContent, "depot_1063731");
            string d2 = Path.Combine(mockContent, "depot_1063732");
            string target = Path.Combine(tmp, "assembled-client");
            Directory.CreateDirectory(Path.Combine(d1, "Bin64"));
            Directory.CreateDirectory(Path.Combine(d2, "assets"));
            File.WriteAllText(Path.Combine(d1, "Bin64", "NewWorld.exe"), "mock-exe-bytes");
            File.WriteAllText(Path.Combine(d2, "assets", "pak0.pak"), "mock-asset-bytes");

            var scan = SteamDepotAssistant.ScanSteamDepots(mockContent);
            Check(scan.BothReady && scan.Depot1Files == 1 && scan.Depot2Files == 1, "case8a SteamDepotAssistant scans mock depots");
            var asm = Task.Run(() => SteamDepotAssistant.AssembleDepotsAsync(scan.Depot1Path!, scan.Depot2Path!, target)).GetAwaiter().GetResult();
            Check(asm.Ok && asm.FilesCopied == 2, "case8b AssembleDepotsAsync merges both depots");
            Check(File.Exists(Path.Combine(target, "Bin64", "NewWorld.exe")) && File.Exists(Path.Combine(target, "assets", "pak0.pak")), "case8c assembled client has Bin64 and assets");
            var asm2 = Task.Run(() => SteamDepotAssistant.AssembleDepotsAsync(scan.Depot1Path!, scan.Depot2Path!, target)).GetAwaiter().GetResult();
            Check(asm2.Ok && asm2.FilesCopied == 0 && asm2.FilesSkipped == 2, "case8d AssembleDepotsAsync skips unchanged files on re-run");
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
