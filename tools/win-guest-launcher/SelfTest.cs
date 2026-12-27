using System.IO;
using System.Threading;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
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
            string privKey = GuestConfig.PrivilegedKeyForTest(0);
            string overlayKey = GuestConfig.PrivilegedKeyForTest(1);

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
            Check(GuestApiClient.BuildBaseUrl("https://server.example.net", "32200") == "https://server.example.net:32200", "case5b https scheme preserved");
            Check(GuestApiClient.BuildBaseUrl("https://server.example.net:32200/", "32200") == "https://server.example.net:32200", "case5c https with port preserved");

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

            // 8. Redesigned "Soulwarden Community Edition" window: title, maximized start,
            //    embedded Aeternum background, core guest controls present, setup assistant gone.
            Exception? uiError = null;
            var uiThread = new Thread(() =>
            {
                try
                {
                    var w = new MainWindow();
                    Check(w.Title == "Soulwarden Community Edition", "case8a window title is Soulwarden Community Edition");
                    Check(w.WindowState == WindowState.Maximized, "case8b window opens maximized");
                    Check(w.WindowStartupLocation == WindowStartupLocation.CenterScreen, "case8c restore position centered");
                    Check(w.Width >= 1000 && w.Height >= 700 && w.MinWidth <= 800 && w.MinHeight <= 640, "case8d clean restore size and minimum size");

                    foreach (string name in new[]
                    {
                        "PlayButton", "RefreshButton", "UpdateHookButton", "UpdateLauncherButton", "SyncProgressBar",
                        "ClientDot", "HookDot", "PatchDot", "PatchStatusText", "StatusDot",
                        "UsernameBox", "PasswordBox", "SignInButton", "SignOutButton",
                        "TsRadio", "LanRadio", "CustomRadio", "HostBox", "HttpPortBox", "DtlsPortBox", "NameBox",
                        "FolderExpander", "GameDirBox", "LogBox", "StatusLine",
                    })
                        Check(w.FindName(name) != null, "case8e control present: " + name);

                    foreach (string gone in new[]
                    {
                        "SetupExpander", "SetupToggleButton", "DepotDot", "DepotFolderBox", "DepotCmd1Box", "DepotCmd2Box",
                        "TargetInstallDirBox", "AssembleButton", "Step1Border",
                    })
                        Check(w.FindName(gone) == null, "case8f setup assistant control removed: " + gone);

                    var hero = Application.GetResourceStream(new Uri("pack://application:,,,/SoulwardenGuestLauncher;component/Assets/hero-aeternum.jpg"));
                    Check(hero != null && hero.Stream.Length > 100000, "case8g Aeternum background embedded in the exe");
                    if (hero != null)
                    {
                        var decoder = BitmapDecoder.Create(hero.Stream, BitmapCreateOptions.PreservePixelFormat, BitmapCacheOption.OnLoad);
                        var frame = decoder.Frames[0];
                        Check(frame.PixelWidth == 1920 && frame.PixelHeight == 1080, "case8h background is 1920x1080");
                    }

                    bool imageBrush = false;
                    if (w.Content is System.Windows.Controls.Grid root)
                    {
                        foreach (var child in root.Children)
                            if (child is System.Windows.Controls.Border b && b.Background is ImageBrush)
                                imageBrush = true;
                    }
                    Check(imageBrush, "case8i full-bleed background image brush applied");

                    string xamlText = DescribeText(w);
                    Check(!xamlText.Contains("download_" + "depot", StringComparison.OrdinalIgnoreCase), "case8j no depot download command in UI text");
                    Check(!xamlText.Contains("DEPOT SETUP", StringComparison.OrdinalIgnoreCase), "case8k no depot setup assistant in UI text");
                    Check(xamlText.Contains("COMMUNITY EDITION", StringComparison.Ordinal), "case8l header shows COMMUNITY EDITION");
                    w.Close();
                }
                catch (Exception ex)
                {
                    uiError = ex;
                }
            });
            uiThread.SetApartmentState(ApartmentState.STA);
            uiThread.Start();
            uiThread.Join();
            Check(uiError == null, "case8m redesigned window loads without error" + (uiError == null ? "" : ": " + uiError.GetType().Name + " " + uiError.Message));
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

    private static string DescribeText(DependencyObject root)
    {
        var sb = new StringBuilder();
        void Walk(DependencyObject d)
        {
            if (d is System.Windows.Controls.TextBlock tb) sb.AppendLine(tb.Text);
            if (d is System.Windows.Controls.TextBox tx) sb.AppendLine(tx.Text);
            if (d is System.Windows.Controls.ContentControl cc && cc.Content is string cs) sb.AppendLine(cs);
            if (d is Window win) sb.AppendLine(win.Title);
            foreach (object child in LogicalTreeHelper.GetChildren(d))
                if (child is DependencyObject c) Walk(c);
        }
        Walk(root);
        return sb.ToString();
    }
}
