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
            var cfg1 = new GuestSettings { BackendHost = "203.0.113.10", SteamName = "Friend" };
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
            Check(GuestApiClient.BuildBaseUrl("203.0.113.10", "32200") == "http://203.0.113.10:32200", "case5a plain IP -> http");
            Check(GuestApiClient.BuildBaseUrl("https://server.example.invalid", "32200") == "https://server.example.invalid:32200", "case5b https scheme preserved");
            Check(GuestApiClient.BuildBaseUrl("https://server.example.invalid:32200/", "32200") == "https://server.example.invalid:32200", "case5c https with port preserved");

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
                        "SetupExpander", "SetupToggleButton",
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
            // 9. Phase 18C PvP Match panel and guest PvP status formatting.
            Check(GuestApiClient.FormatPvpStatus("{\"state\":\"notInWorld\",\"queues\":{\"Arena3v3\":1,\"OutpostRush\":0,\"War\":2,\"CaptureTheFlag\":0}}")
                  == "Not in the game world. Log into the game world to join a match.  ·  Queued players: Arena 3v3 1, Outpost Rush 0, War 2, Capture the Flag 0",
                  "case9a notInWorld status line with queue counts");
            Check(GuestApiClient.FormatPvpStatus("{\"state\":\"queued\",\"mode\":\"OutpostRush\",\"queuedSeconds\":12,\"queues\":{\"Arena3v3\":0}}").StartsWith("Queued for Outpost Rush (12 s).", StringComparison.Ordinal),
                  "case9b queued status line");
            Check(GuestApiClient.FormatPvpStatus("{\"state\":\"inMatch\",\"mode\":\"Arena3v3\",\"team\":2,\"scores\":[3,1],\"timeLeftSeconds\":125}").StartsWith("In match: Arena 3v3 · team 2 · score 3–1 · 2:05 left", StringComparison.Ordinal),
                  "case9c in-match status line");
            Check(new PvpGuestResult(false, 409, "", "").FriendlyMessage() == "Log into the game world first.", "case9d 409 friendly message");
            Check(new PvpGuestResult(false, 401, "", "").FriendlyMessage().Contains("sign in again"), "case9e 401 friendly message");
            Check(new PvpGuestResult(false, 429, "", "").FriendlyMessage().Contains("10 seconds"), "case9f 429 friendly message");
            Check(GuestApiClient.FormatPvpFlag("{\"flag\":{\"pvpFlag\":true,\"pending\":false}}") == "PvP flag: on.", "p20a flag status on");
            Check(GuestApiClient.FormatPvpFlag("{\"flag\":{\"pvpFlag\":false}}") == "PvP flag: off.", "p20a flag status off");
            Check(GuestApiClient.ReadPvpFlag("{\"flag\":{\"pvpFlag\":true}}") == true, "p20a flag read");
            Check(new PvpGuestResult(false, 409, "", "You can only change the PvP flag in a settlement.").FriendlyMessage() == "You can only change the PvP flag in a settlement.", "p20a 409 rule message");
            Check(new PvpGuestResult(false, 429, "", "", "7").FriendlyMessage() == "Too many PvP requests. Wait 7 seconds and try again.", "p20a 429 Retry-After");
            using (var td = System.Text.Json.JsonDocument.Parse(BugReportCore.BuildBody("bug", "Door stuck", null)))
                Check(!td.RootElement.TryGetProperty("screenshot", out _), "p20a text-only guest body omits screenshot");
            Exception? pvpUiError = null;
            var pvpThread = new Thread(() =>
            {
                try
                {
                    var w = new MainWindow();
                    foreach (string name in new[] { "PvpPanel", "PvpArenaRadio", "PvpOprRadio", "PvpWarRadio", "PvpCtfRadio", "PvpJoinButton", "PvpLeaveButton", "PvpFlagCheck", "PvpStatusText" })
                        Check(w.FindName(name) != null, "case9g PvP control present: " + name);
                    Check(w.FindName("PvpJoinButton") is System.Windows.Controls.Button jb && !jb.IsEnabled, "case9h Join match disabled until guest sign-in");
                    Check(w.FindName("PvpArenaRadio") is System.Windows.Controls.RadioButton ar && ar.IsChecked == true, "case9i Arena 3v3 preselected");
                }
                catch (Exception ex) { pvpUiError = ex; }
            });
            pvpThread.SetApartmentState(ApartmentState.STA);
            pvpThread.Start();
            pvpThread.Join();
            Check(pvpUiError == null, "case9j PvP panel loads without error" + (pvpUiError == null ? "" : ": " + pvpUiError.Message));
            // 10. Phase 19B bug reports: body building, size capping, no paths, status handling.
            byte[] tinyJpeg = { 0xFF, 0xD8, 0xFF, 0xD9 };
            string body = BugReportCore.BuildBody("quest", "  Door stuck  ", tinyJpeg);
            using (var bd = System.Text.Json.JsonDocument.Parse(body))
            {
                var root = bd.RootElement;
                var keys = root.EnumerateObject().Select(p => p.Name).OrderBy(n => n).ToArray();
                Check(keys.SequenceEqual(new[] { "category", "client", "description", "screenshot" }), "case10a body has exactly category, description, screenshot, client");
                Check(root.GetProperty("category").GetString() == "quest" && root.GetProperty("description").GetString() == "Door stuck", "case10b category and trimmed description");
                var shot = root.GetProperty("screenshot");
                Check(shot.GetProperty("mime").GetString() == "image/jpeg" && shot.GetProperty("data").GetString() == Convert.ToBase64String(tinyJpeg), "case10c screenshot mime and base64 data");
                var client = root.GetProperty("client");
                Check(client.GetProperty("launcherKind").GetString() == "windows-guest" && client.GetProperty("clientBuild").GetString() == "22469132"
                      && client.EnumerateObject().Count() == 3, "case10d client context fields");
            }
            Check(BugReportCore.BuildBody("nope", "x", tinyJpeg).Contains("\"category\":\"other\""), "case10e unknown category becomes other");
            string longDesc = new string('a', 4500);
            using (var ld = System.Text.Json.JsonDocument.Parse(BugReportCore.BuildBody("bug", longDesc, tinyJpeg)))
                Check(ld.RootElement.GetProperty("description").GetString()!.Length == 4000, "case10f description capped at 4000");
            Check(!BugReportCore.LooksLikePath(body), "case10g body contains no file path");
            Check(BugReportCore.LooksLikePath("see C:\\Games\\x") && BugReportCore.LooksLikePath("\\\\server\\share") && !BugReportCore.LooksLikePath("ratio 3:4 ok"), "case10h path detection");

            // Size capping: noisy 3840x2160 image must end at most 2560 wide and under 2.5 MiB.
            var noisy = new System.Windows.Media.Imaging.WriteableBitmap(3840, 2160, 96, 96, System.Windows.Media.PixelFormats.Bgr32, null);
            var pixels = new byte[3840 * 2160 * 4];
            new Random(19).NextBytes(pixels);
            noisy.WritePixels(new System.Windows.Int32Rect(0, 0, 3840, 2160), pixels, 3840 * 4, 0);
            var fitted = BugReportCore.FitJpeg(noisy);
            Check(fitted.Width <= 2560 && fitted.Jpeg.Length <= BugReportCore.TargetImageBytes, $"case10i 4K noise capped: {fitted.Width}x{fitted.Height} q{fitted.Quality} {fitted.Jpeg.Length} bytes");
            Check(fitted.Jpeg.Length > 3 && fitted.Jpeg[0] == 0xFF && fitted.Jpeg[1] == 0xD8, "case10j encoded bytes are JPEG");
            var small = new System.Windows.Media.Imaging.WriteableBitmap(1280, 720, 96, 96, System.Windows.Media.PixelFormats.Bgr32, null);
            var fittedSmall = BugReportCore.FitJpeg(small);
            Check(fittedSmall.Width == 1280 && fittedSmall.Quality == 85, "case10k small capture keeps size and quality 85");
            var forced = BugReportCore.FitJpeg(noisy, 300 * 1024);
            Check(forced.Jpeg.Length <= 300 * 1024, $"case10l lower target forces smaller image: {forced.Width} px q{forced.Quality} {forced.Jpeg.Length} bytes");

            Check(BugReportCore.InterpretReply(201, "{\"ok\":true,\"id\":\"20261229-010203-abc123\"}", null) is { Ok: true } r201 && r201.Message.Contains("20261229-010203-abc123"), "case10m 201 shows report id");
            Check(BugReportCore.InterpretReply(401, "", null).Message.Contains("sign in again"), "case10n 401 asks to sign in again");
            Check(BugReportCore.InterpretReply(413, "", null).Message.Contains("too large"), "case10o 413 too large");
            var r429 = BugReportCore.InterpretReply(429, "", "125");
            Check(r429.Message.Contains("3 minutes") && r429.RetryAfterSeconds == 125, "case10p 429 shows wait time from Retry-After");
            Check(BugReportCore.InterpretReply(507, "", null).Message.Contains("storage"), "case10q 507 storage full");
            Check(BugReportCore.NormalizeKey("f9") == "F9" && BugReportCore.NormalizeKey("F11") == "F12" && BugReportCore.NormalizeKey(null) == "F12", "case10r key setting normalized, F11 not allowed");
            Check(BugReportCore.VirtualKey("F12") == 0x7B && BugReportCore.VirtualKey("F10") == 0x79, "case10s virtual key codes");

            // 11. Phase 20C Trading Post and Storage tabs.
            string sell = GuestApiClient.BuildMarketSellBody(3, 2, 1250, 14, null);
            Check(sell == "{\"action\":\"sell\",\"bagSlot\":3,\"quantity\":2,\"unitPriceCents\":1250,\"durationDays\":14}", "p20c sell body without settlement: " + sell);
            Check(GuestApiClient.BuildMarketSellBody(3, 2, 1250, 7, 12).Contains("\"settlementId\":12"), "p20c sell body with settlement");
            Check(GuestApiClient.BuildMarketBuyBody(5, 1) == "{\"action\":\"buy\",\"orderId\":5,\"quantity\":1}", "p20c buy body");
            Check(GuestApiClient.BuildMarketCancelBody(5) == "{\"action\":\"cancel\",\"orderId\":5}", "p20c cancel body");
            Check(GuestApiClient.BuildStorageDepositBody(12, 0, null) == "{\"action\":\"deposit\",\"settlementId\":12,\"bagSlot\":0}", "p20c deposit body, blank quantity omitted");
            Check(GuestApiClient.BuildStorageWithdrawBody(9, 4) == "{\"action\":\"withdraw\",\"storageItemId\":9,\"quantity\":4}", "p20c withdraw body");
            Check(GuestApiClient.BuildStorageSearchBody("iron ingot") == "{\"action\":\"search\",\"query\":\"iron ingot\"}", "p20c storage search body");
            foreach (string b in new[] { sell, GuestApiClient.BuildMarketBuyBody(1, 1), GuestApiClient.BuildStorageDepositBody(1, 1, 1), GuestApiClient.BuildStorageSearchBody("x") })
                Check(!b.Contains("character") && !b.Contains("steamId") && !b.Contains("account"), "p20c body names no character or account");
            Check(GuestApiClient.TryParseCoins("12.50", out long c1) && c1 == 1250 && GuestApiClient.TryParseCoins("7", out long c2) && c2 == 700
                  && GuestApiClient.TryParseCoins("0,25", out long c3) && c3 == 25, "p20c coin price parsing");
            Check(!GuestApiClient.TryParseCoins("0", out _) && !GuestApiClient.TryParseCoins("-3", out _) && !GuestApiClient.TryParseCoins("abc", out _) && !GuestApiClient.TryParseCoins("", out _), "p20c bad prices refused");
            var orders = GuestApiClient.ParseMarketOrders("{\"ok\":true,\"orders\":[{\"orderId\":4,\"itemId\":\"iron_ingot\",\"name\":\"Iron Ingot\",\"quantity\":10,\"unitPriceCents\":150,\"buyPriceWithTaxCents\":158,\"gearScore\":0,\"status\":\"open\",\"isSynthetic\":true}]}");
            Check(orders.Count == 1 && orders[0].OrderId == 4 && orders[0].Name == "Iron Ingot" && orders[0].Price == "1.50" && orders[0].WithTax == "1.58" && orders[0].Seller == "Trading Post", "p20c market orders parsed");
            var sheds = GuestApiClient.ParseSheds("{\"ok\":true,\"settlementCount\":1,\"sheds\":[{\"settlementId\":12,\"settlementName\":\"Windsward\",\"itemCount\":2,\"currentWeight\":3.5,\"maxWeight\":1000.0}]}");
            Check(sheds.Count == 1 && sheds[0].SettlementId == 12 && sheds[0].Name == "Windsward" && sheds[0].ItemCount == 2, "p20c sheds parsed");
            var (shed, items) = GuestApiClient.ParseShed("{\"ok\":true,\"settlementId\":12,\"settlementName\":\"Windsward\",\"itemCount\":1,\"currentWeight\":1.2,\"maxWeight\":1000.0,\"items\":[{\"storageItemId\":7,\"settlementId\":12,\"itemId\":\"iron_ore\",\"quantity\":4,\"gearScore\":0,\"weight\":1.2}]}");
            Check(shed?.Name == "Windsward" && items.Count == 1 && items[0].StorageItemId == 7 && items[0].Weight == "1.2" && items[0].Settlement == "Windsward", "p20c shed items parsed");
            var found = GuestApiClient.ParseStorageSearch("{\"ok\":true,\"count\":1,\"items\":[{\"storageItemId\":7,\"settlementId\":12,\"itemId\":\"iron_ore\",\"quantity\":4,\"gearScore\":0}]}", new Dictionary<long, string> { [12] = "Windsward" });
            Check(found.Count == 1 && found[0].Settlement == "Windsward" && found[0].Quantity == 4, "p20c storage search parsed");
            Check(new GuestTradeResult(false, 409, "", "not_in_world", "x", 10).FriendlyMessage().Contains("not in the game world"), "p20c 409 friendly hint");
            Check(new GuestTradeResult(false, 429, "", "rate_limited", "", 7).FriendlyMessage() == "Too many Trading Post or storage requests. Wait 7 seconds and try again.", "p20c 429 uses Retry-After");
            Check(new GuestTradeResult(false, 400, "", "market_refused", "cannot buy your own trading post order", 10).FriendlyMessage() == "cannot buy your own trading post order", "p20c refusal shows server message");
            Exception? tradeUiError = null;
            var tradeThread = new Thread(() =>
            {
                try
                {
                    var w = new MainWindow();
                    foreach (string name in new[] { "TradePanel", "TradeTabs", "MarketSearchBox", "MarketGrid", "MyOrdersGrid", "MarketBuyButton", "MarketCancelButton", "MarketSellButton",
                                                    "SellBagSlotBox", "SellDurationCombo", "StorageShedCombo", "StorageGrid", "StorageWithdrawButton", "StorageDepositButton", "StorageSearchButton",
                                                    "MarketStatusText", "StorageStatusText" })
                        Check(w.FindName(name) != null, "p20c control present: " + name);
                    Check(w.FindName("MarketBuyButton") is System.Windows.Controls.Button tb && !tb.IsEnabled, "p20c Buy disabled until guest sign-in");
                    Check(w.FindName("SellDurationCombo") is System.Windows.Controls.ComboBox dc && dc.Items.Count == 5 && (dc.SelectedItem as string) == "14 days", "p20c durations 1/3/7/14/28, 14 preselected");
                    Check(w.WindowState == WindowState.Maximized, "p20c window still opens maximized");
                    w.Close();
                }
                catch (Exception ex) { tradeUiError = ex; }
            });
            tradeThread.SetApartmentState(ApartmentState.STA);
            tradeThread.Start();
            tradeThread.Join();
            Check(tradeUiError == null, "p20c Trading Post and Storage tabs load without error" + (tradeUiError == null ? "" : ": " + tradeUiError.Message));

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
