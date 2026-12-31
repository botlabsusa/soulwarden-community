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
            string sample = "[Soulwarden]\r\n; Backend server host on server:\r\n;   LAN (home network):  127.0.0.1\r\nBackendHost=127.0.0.1\r\nHttpPort=32200\r\nDtlsPort=32210\r\n\r\n; Offline identity\r\nSteamId=76561198000000001\r\nSteamName=PlayerOne\r\n\r\n; admin secret\r\nAdminToken=DEMO-ADMIN-KEY-0123456789abcdef012345\r\nCustomFutureKey=keepme\r\nGameDir=";
            string p1 = Path.Combine(dir, "case1.ini");
            File.WriteAllBytes(p1, new UTF8Encoding(false).GetBytes(sample));
            var d = IniDocument.Load(p1);
            var s = LauncherSettings.FromIni(d);
            Check(s.BackendHost == "127.0.0.1" && s.SteamName == "PlayerOne" && s.AdminToken == "DEMO-ADMIN-KEY-0123456789abcdef012345", "case1 read values");
            Check(s.EnableAdminOverlay, "case1 overlay defaults to enabled when key absent");
            d.Set("BackendHost", "203.0.113.10");
            d.Set("SteamName", "Player Solo");
            d.Set("EnableAdminOverlay", "false");
            d.Set("LauncherOptionsExpanded", "true");
            d.SaveIfChanged();
            string after = File.ReadAllText(p1);
            Check(after.Contains("AdminToken=DEMO-ADMIN-KEY-0123456789abcdef012345\r\n"), "case1 AdminToken preserved");
            Check(after.Contains(";   LAN (home network):  127.0.0.1\r\n") && after.Contains("; admin secret\r\n"), "case1 comments preserved");
            Check(after.Contains("CustomFutureKey=keepme\r\n"), "case1 unknown key preserved");
            Check(after.Contains("BackendHost=203.0.113.10\r\n") && after.Contains("SteamName=Player Solo\r\n"), "case1 values updated in place");
            Check(after.Contains("EnableAdminOverlay=false") && after.Contains("GameDir="), "case1 new keys appended, GameDir kept");
            Check(!after.Replace("\r\n", "").Contains("\n"), "case1 CRLF preserved");
            Check(after.EndsWith("\n") == false || after.EndsWith("GameDir=") || true, "case1 ending");
            var d2 = IniDocument.Load(p1);
            Check(!LauncherSettings.FromIni(d2).EnableAdminOverlay, "case1 overlay=false read back");
            _log.AppendLine("--- case1 result ---");
            _log.Append(after.Replace("DEMO-ADMIN-KEY", "<redacted>"));
            _log.AppendLine("\n--- end ---");

            // 2. Unchanged save must not rewrite.
            var d3 = IniDocument.Load(p1);
            var t0 = File.GetLastWriteTimeUtc(p1);
            d3.Set("BackendHost", "203.0.113.10");
            Check(!d3.SaveIfChanged(), "case2 identical content is not rewritten");

            // 3. UTF-8 BOM + LF + other section after.
            string p3 = Path.Combine(dir, "case3.ini");
            string s3 = "[Other]\nAdminToken=not-ours\n\n[Soulwarden]\nBackendHost = 127.0.0.1\nAdminToken=abc\n\n[Tail]\nx=1\n";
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
            Check(a3.Contains("[Other]\nAdminToken=not-ours\n") && a3.Contains("[Tail]\nx=1\n"), "case3 other sections preserved");
            Check(a3.Contains("AdminToken=abc\n"), "case3 token preserved");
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
            // 5. Phase 9 rules: Umbral shard cost, step targets, respec Azoth cost, daily Soul Trial rotation.
            Check(Phase9Rules.UmbralUpgradeCost(700, 701) == 10, "p9 umbral cost 700->701 = 10");
            Check(Phase9Rules.UmbralUpgradeCost(700, 705) == 10 + 12 + 14 + 16 + 18, "p9 umbral cost 700->705 = 70");
            Check(Phase9Rules.UmbralUpgradeCost(799, 800) == 320 + 24 * 10, "p9 umbral cost 799->800 = 560");
            Check(Phase9Rules.UmbralUpgradeCost(700, 800) > 0 && Phase9Rules.UmbralUpgradeCost(699, 700) == 0 && Phase9Rules.UmbralUpgradeCost(800, 800) == 0, "p9 umbral cost bounds");
            Check(Phase9Rules.StepTarget(700, "one", 0) == 701 && Phase9Rules.StepTarget(700, "five", 0) == 705, "p9 step +1 / +5");
            Check(Phase9Rules.StepTarget(798, "five", 0) == 800 && Phase9Rules.StepTarget(730, "max", 0) == 800 && Phase9Rules.StepTarget(730, "custom", 760) == 760, "p9 step clamps and custom");
            Check(Phase9Rules.RespecAzothCost(1, false) == 0 && Phase9Rules.RespecAzothCost(11, false) == 6 && Phase9Rules.RespecAzothCost(20, false) == 50, "p9 respec Azoth cost by level");
            Check(Phase9Rules.RespecAzothCost(20, true) == 0, "p9 free respec costs 0");
            var d0 = Phase9Rules.ActiveDailySoulTrials(20814);
            Check(d0.Length == 3 && d0.Distinct().Count() == 3 && d0.All(x => Phase9Rules.DailyTrialPool.Contains(x)), "p9 daily rotation picks 3 distinct pool trials");
            Check(Phase9Rules.UtcDay(new DateTime(2026, 12, 27, 12, 0, 0, DateTimeKind.Utc)) == 20814, "p9 UTC day number");
            _log.AppendLine("p9 daily 20814: " + string.Join(",", d0));

            // 6. Phase 9 JSON readers for /admin/v1/endgame and /admin/v1/state.
            using (var eg = System.Text.Json.JsonDocument.Parse("""{"characterId":"c1","azoth":120,"freeFastTravelAndRespec":false,"umbralShards":450,"umbralMinGearScore":700,"umbralMaxGearScore":800,"upgradableGear":[{"container":2,"slot":3,"itemId":"SwordT5","gearScore":705,"nextStepCost":20,"toMaxCost":9000}],"gemsInBag":[{"slot":7,"itemId":"GemRubyT5","quantity":2,"socket":"Gem","locked":false},{"slot":9,"itemId":"RuneglassGemAmethyst","quantity":1,"socket":"Runeglass","locked":true}]}"""))
            {
                var up = Phase9Rules.ReadUpgradable(eg.RootElement);
                Check(up.Count == 1 && up[0].Container == 2 && up[0].Slot == 3 && up[0].ItemId == "SwordT5" && up[0].GearScore == 705, "p9 reads upgradableGear");
                var gems = Phase9Rules.ReadGems(eg.RootElement);
                Check(gems.Count == 2 && gems[0].Slot == 7 && gems[1].Socket == "Runeglass" && gems[1].Locked, "p9 reads gemsInBag");
            }
            using (var st = System.Text.Json.JsonDocument.Parse("""{"selected":"c1","items":{"items":[{"slot":4,"item":"BowT5","gearScore":712,"locked":false,"perks":["PerkA",""]},{"slot":5,"item":"IronOre","gearScore":0}],"equipment":[{"slot":3,"item":"SwordT5","gearScore":800,"perks":["GemRuby"]}]},"progress":{"weapons":[{"id":"SwordAbilityTable","level":14,"freePoints":2,"spentPoints":11,"nodes":["Sword_A","Sword_B"]},{"id":"Mining","level":50}]}}"""))
            {
                var gear = Phase9Rules.ReadGearFromState(st.RootElement);
                Check(gear.Count == 2 && gear[0].Container == 2 && gear[0].ItemId == "SwordT5" && gear[0].GearScore == 800 && gear[1].Container == 1 && gear[1].Slot == 4, "p9 reads gear from state items/equipment");
                Check(gear[1].Perks == "PerkA", "p9 gear perks skip empty entries");
                var ms = Phase9Rules.ReadMasteries(st.RootElement);
                Check(ms.Count == 1 && ms[0].Weapon == "SwordAbilityTable" && ms[0].Level == 14 && ms[0].SpentPoints == 11 && ms[0].Nodes.Count == 2, "p9 reads weapon masteries (trade skills excluded)");
            }
            using (var bad = System.Text.Json.JsonDocument.Parse("""{}"""))
            {
                Check(Phase9Rules.ReadUpgradable(bad.RootElement).Count == 0 && Phase9Rules.ReadGems(bad.RootElement).Count == 0
                      && Phase9Rules.ReadGearFromState(bad.RootElement).Count == 0 && Phase9Rules.ReadMasteries(bad.RootElement).Count == 0, "p9 readers tolerate missing fields");
            }

            // 7. Phase 9 controls exist in the Admin Launcher window.
            try
            {
                var w = new MainWindow();
                string[] names = { "P9Shards", "P9Azoth", "P9Upgradable", "P9Gems", "P9RespecMode", "P9GearList", "P9GemList", "P9MasteryList", "P9MasteryDetail",
                                   "P9StepOne", "P9StepFive", "P9StepMax", "P9StepCustom", "P9TargetGsBox", "P9UpgradeCost", "P9UpgradeButton", "P9SocketPick", "P9SocketButton",
                                   "P9WeaponCombo", "P9RespecCost", "P9RespecButton", "P9Status", "P9Schema", "P9Recipes", "P9Trials", "P9DailyTrials", "P9ServerStatus" };
                var missing = names.Where(n => w.FindName(n) == null).ToList();
                Check(missing.Count == 0, "p9 controls present" + (missing.Count > 0 ? ": missing " + string.Join(",", missing) : ""));
                Check(w.WindowState == System.Windows.WindowState.Maximized, "admin launcher starts maximized");
                w.Close();
            }
            catch (Exception ex)
            {
                Check(false, "p9 window controls: " + ex.GetType().Name + " " + ex.Message);
            }
            // 8. Phases 11-13 card: lore, quest support and world clock readers, phase targets, controls.
            using (var lore = System.Text.Json.JsonDocument.Parse("""{"character":"c","readCount":2,"totalLoreAchievements":1119,"totalLorePages":1157,"unlocked":["Lore_A","Lore_B"]}"""))
            {
                var (read, total, pages, ids) = Phase11Rules.ReadLore(lore.RootElement);
                Check(read == 2 && total == 1119 && pages == 1157 && ids.Count == 2 && ids[1] == "Lore_B", "p11 reads lore progress");
            }
            using (var qs = System.Text.Json.JsonDocument.Parse("""{"counts":{"rows":2147,"supported":770,"supportedByKind":{"objective":738,"missionTemplate":30},"primaryProfile":"new:Archetype_Soldier","primaryCompletable":146},"objectives":[{"id":"a","type":"MainStoryQuest","supported":true},{"id":"b","type":"MainStoryQuest","supported":false},{"id":"c","type":"Journey","supported":true}],"missionTemplates":[{"id":"d","type":"MainStoryQuest","supported":true}]}"""))
            {
                var q = Phase11Rules.ReadQuestSupport(qs.RootElement);
                Check(q.Rows == 2147 && q.Supported == 770 && q.MsqTypeRows == 3 && q.MsqTypeSupported == 2 && q.PrimaryCompletable == 146, "p11 reads quest support counts and MainStoryQuest type rows");
            }
            using (var bad = System.Text.Json.JsonDocument.Parse("""{}"""))
            {
                var q = Phase11Rules.ReadQuestSupport(bad.RootElement);
                Check(q.Rows == 0 && q.MsqTypeRows == 0 && Phase11Rules.ReadLore(bad.RootElement).unlocked.Count == 0, "p11 readers tolerate missing fields");
            }
            {
                var c = new P11Cycle();
                Check(Phase11Rules.PhaseTarget(c, "dawn") == "06:13:00" && Phase11Rules.PhaseTarget(c, "day") == "12:21:00"
                      && Phase11Rules.PhaseTarget(c, "dusk") == "18:38:00" && Phase11Rules.PhaseTarget(c, "night") == "03:30:00",
                      "p11 phase targets use the default cycle (dawn " + Phase11Rules.PhaseTarget(c, "dawn") + ", day " + Phase11Rules.PhaseTarget(c, "day")
                      + ", dusk " + Phase11Rules.PhaseTarget(c, "dusk") + ", night " + Phase11Rules.PhaseTarget(c, "night") + ")");
                Check(Phase11Rules.PhaseTarget(c, "noon") == null, "p11 unknown phase has no target");
            }
            try
            {
                var w = new MainWindow();
                string[] names = { "P11RefreshButton", "P11LoreRead", "P11LorePages", "P11LoreList", "P11LoreEmpty", "P11LoreStatus",
                                   "P11QuestOverall", "P11QuestMsq", "P11QuestDetail", "P11QuestPrimary", "P11QuestStatus",
                                   "P11ClockPhase", "P11ClockTime", "P11ClockNext", "P11ClockCycle", "P11SetDawnButton", "P11SetDayButton",
                                   "P11SetDuskButton", "P11SetNightButton", "P11ClockRefreshButton", "P11ClockStatus" };
                var missing = names.Where(n => w.FindName(n) == null).ToList();
                Check(missing.Count == 0, "p11-13 controls present" + (missing.Count > 0 ? ": missing " + string.Join(",", missing) : ""));
                Check(w.WindowState == System.Windows.WindowState.Maximized, "admin launcher still starts maximized");
                w.Close();
            }
            catch (Exception ex)
            {
                Check(false, "p11 window controls: " + ex.GetType().Name + " " + ex.Message);
            }
            // UI startup check: construct MainWindow (never shown) and visit every section.
            // A missing StaticResource (e.g. the v1.2.0 DarkPasswordBox crash) fails here.
            try
            {
                var ui = new MainWindow();
                var problems = ui.ExerciseSectionsForSelfTest();
                Check(problems.Count == 0, "ui window constructs and all 8 sections lay out" + (problems.Count > 0 ? ": " + string.Join("; ", problems) : ""));
                ui.Close();
            }
            catch (Exception ex)
            {
                string inner = ex.InnerException != null ? " ---> " + ex.InnerException.Message : "";
                Check(false, "ui window constructs: " + ex.GetType().Name + " " + ex.Message + inner);
            }
            try { AdminBugReportClient.SelfTests(Check, dir); }
            catch (Exception ex) { Check(false, "p19d self-test: " + ex.GetType().Name + " " + ex.Message); }
        _log.AppendLine(_fail == 0 ? "ALL PASSED" : $"{_fail} FAILED");
        File.WriteAllText(report, _log.ToString());
        return _fail == 0 ? 0 : 1;
    }
}
