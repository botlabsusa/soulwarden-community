using System.Globalization;
using System.IO;
using System.Net.Http;
using System.Text;
using System.Text.Json;

namespace SoulwardenLauncher;

/// <summary>Solo-offline tuning values, mirroring the backend's solo-tuning.json / /admin/v1/tuning.</summary>
public sealed class SoloTuning
{
    public const double RewardMin = 1.0, RewardMax = 5.0;
    public const double EnemyMin = 0.25;
    /// <summary>Backend clamps elite/boss HP and damage to 1.0 (kMaxEnemyMultiplier), so the sliders stop there.</summary>
    public const double EnemyMax = 1.0;
    public const double Step = 0.05;

    public string Preset = "vanilla";
    public double CharacterXp = 1.0;
    public double WeaponMasteryXp = 1.0;
    public double TradeSkillXp = 1.0;
    public double Coin = 1.0;
    public double Loot = 1.0;
    public double EliteHp = 1.0;
    public double EliteDamage = 1.0;
    public bool RemoveFactionCooldown;
    public bool FreeRespec;
    public bool UnlockCosmetics;
    public double TradingPostTax = 0.05;
    public double TradingPostListingFee = 0.03;
    public bool SoloMarketAutoBuyback;
    // Aeternum parity toggles: independent of the preset (the backend keeps them across preset changes).
    public bool FtuePrologue;
    public bool BeachArrivalBaseline = true;
    public bool RestedXpEnabled = true;
    // Phase 5C / 5E / 6D: independent of the economy preset (the backend keeps them across preset changes).
    public double DeathDurabilityLoss = 10.0;
    public double FtBaseAzoth = 50.0;
    public double FtAzothPer100m = 5.0;
    public double FtAzothPer10Load = 4.0;
    public double FtCostMultiplier = 1.0;
    public double ShrineRadius = 30.0;
    public bool RequireDiscovered = true;
    public string ScalingPreset = "full_group";
    public double ExpeditionHp = 1.0;
    public double ExpeditionDamage = 1.0;

    public const double ExpeditionMin = 0.15, ExpeditionMax = 2.0;

    public SoloTuning Clone() => (SoloTuning)MemberwiseClone();

    /// <summary>Built-in preset values (used until the server's own preset table is fetched).</summary>
    public static SoloTuning BuiltInPreset(string name)
    {
        var t = new SoloTuning();
        switch (name)
        {
            case "solo-balanced":
                t.Preset = name;
                t.CharacterXp = 1.5; t.WeaponMasteryXp = 2.0; t.TradeSkillXp = 2.0; t.Coin = 1.5; t.Loot = 1.5;
                t.EliteHp = 0.65; t.EliteDamage = 0.75;
                t.RemoveFactionCooldown = true; t.FreeRespec = true;
                t.TradingPostTax = 0.02; t.TradingPostListingFee = 0.01; t.SoloMarketAutoBuyback = true;
                break;
            case "solo-relaxed":
                t.Preset = name;
                t.CharacterXp = 2.5; t.WeaponMasteryXp = 3.0; t.TradeSkillXp = 3.0; t.Coin = 2.5; t.Loot = 2.0;
                t.EliteHp = 0.45; t.EliteDamage = 0.55;
                t.RemoveFactionCooldown = true; t.FreeRespec = true;
                t.TradingPostTax = 0.0; t.TradingPostListingFee = 0.0; t.SoloMarketAutoBuyback = true;
                break;
        }
        return t;
    }

    private static bool Same(double a, double b) => Math.Abs(a - b) < 0.001;

    /// <summary>Same gameplay values (cosmetics excluded, like the backend's preset classification).</summary>
    public bool SameValues(SoloTuning o) =>
        Same(CharacterXp, o.CharacterXp) && Same(WeaponMasteryXp, o.WeaponMasteryXp) && Same(TradeSkillXp, o.TradeSkillXp)
        && Same(Coin, o.Coin) && Same(Loot, o.Loot) && Same(EliteHp, o.EliteHp) && Same(EliteDamage, o.EliteDamage)
        && RemoveFactionCooldown == o.RemoveFactionCooldown && FreeRespec == o.FreeRespec
        && Same(TradingPostTax, o.TradingPostTax) && Same(TradingPostListingFee, o.TradingPostListingFee)
        && SoloMarketAutoBuyback == o.SoloMarketAutoBuyback;

    public bool SameAll(SoloTuning o) => SameValues(o) && UnlockCosmetics == o.UnlockCosmetics
        && FtuePrologue == o.FtuePrologue && BeachArrivalBaseline == o.BeachArrivalBaseline && RestedXpEnabled == o.RestedXpEnabled
        && SamePhase56(o);

    public bool SamePhase56(SoloTuning o) =>
        Same(DeathDurabilityLoss, o.DeathDurabilityLoss) && Same(FtBaseAzoth, o.FtBaseAzoth) && Same(FtAzothPer100m, o.FtAzothPer100m)
        && Same(FtAzothPer10Load, o.FtAzothPer10Load) && Same(FtCostMultiplier, o.FtCostMultiplier) && Same(ShrineRadius, o.ShrineRadius)
        && RequireDiscovered == o.RequireDiscovered && Same(ExpeditionHp, o.ExpeditionHp) && Same(ExpeditionDamage, o.ExpeditionDamage);

    /// <summary>Phase 6D scaling preset names and their expedition enemy HP / damage multipliers.</summary>
    public static readonly (string Name, double Hp, double Damage)[] ScalingPresets =
    {
        ("solo", 0.30, 0.70),
        ("duo", 0.50, 0.80),
        ("trio", 0.70, 0.90),
        ("full_group", 1.00, 1.00),
    };

    public static string ClassifyScaling(double hp, double damage)
    {
        foreach (var (name, h, d) in ScalingPresets)
            if (Same(hp, h) && Same(damage, d)) return name;
        return "custom";
    }

    public static string ScalingLabel(string preset) => preset switch
    {
        "solo" => "Solo (1p)",
        "duo" => "Duo (2p)",
        "trio" => "Trio (3p)",
        "full_group" => "Full Group (5p)",
        _ => "Custom",
    };

    /// <summary>Classifies like the backend: vanilla / solo-balanced / solo-relaxed when values match, else custom.</summary>
    public string Classify(IReadOnlyDictionary<string, SoloTuning> presets)
    {
        foreach (var name in new[] { "vanilla", "solo-balanced", "solo-relaxed" })
        {
            var p = presets.TryGetValue(name, out var v) ? v : BuiltInPreset(name);
            if (SameValues(p)) return name;
        }
        return "custom";
    }

    public static string PresetLabel(string preset) => preset switch
    {
        "vanilla" => "Vanilla 1x",
        "solo-balanced" => "Solo Balanced",
        "solo-relaxed" => "Solo Relaxed",
        _ => "Custom",
    };

    public static string FormatMultiplier(double v) =>
        Math.Round(v, 2).ToString("0.00", CultureInfo.InvariantCulture).TrimEnd('0').TrimEnd('.') is var s
            ? (s.Contains('.') ? s : s + ".0") + "x"
            : "";

    public static string FormatPercent(double rate) =>
        Math.Round(rate * 100.0, 1).ToString("0.#", CultureInfo.InvariantCulture) + "%";

    public static SoloTuning FromJson(JsonElement e)
    {
        var t = new SoloTuning();
        if (e.ValueKind != JsonValueKind.Object) return t;
        double Num(string k, double d) => e.TryGetProperty(k, out var v) && v.ValueKind == JsonValueKind.Number ? v.GetDouble() : d;
        bool Bool(string k, bool d) => e.TryGetProperty(k, out var v) && (v.ValueKind == JsonValueKind.True || v.ValueKind == JsonValueKind.False) ? v.GetBoolean() : d;
        if (e.TryGetProperty("preset", out var p) && p.ValueKind == JsonValueKind.String) t.Preset = p.GetString() ?? "custom";
        t.CharacterXp = Num("characterXpMultiplier", 1.0);
        t.WeaponMasteryXp = Num("weaponMasteryXpMultiplier", 1.0);
        t.TradeSkillXp = Num("tradeSkillXpMultiplier", 1.0);
        t.Coin = Num("coinMultiplier", 1.0);
        t.Loot = Num("lootDropMultiplier", 1.0);
        t.EliteHp = Num("eliteBossHpMultiplier", 1.0);
        t.EliteDamage = Num("eliteBossDamageMultiplier", 1.0);
        t.RemoveFactionCooldown = Bool("removeFactionChangeCooldown", false);
        t.FreeRespec = Bool("freeFastTravelAndRespec", false);
        t.UnlockCosmetics = Bool("unlockAllStoreCosmetics", false);
        t.TradingPostTax = Num("tradingPostTaxRate", 0.05);
        t.TradingPostListingFee = Num("tradingPostListingFeeRate", 0.03);
        t.SoloMarketAutoBuyback = Bool("soloMarketAutoBuyback", false);
        t.FtuePrologue = Bool("ftuePrologue", false);
        t.BeachArrivalBaseline = Bool("beachArrivalBaseline", true);
        t.RestedXpEnabled = Bool("restedXpEnabled", true);
        t.DeathDurabilityLoss = Num("deathDurabilityLossPercent", 10.0);
        t.FtBaseAzoth = Num("fastTravelBaseAzoth", 50.0);
        t.FtAzothPer100m = Num("fastTravelAzothPer100m", 5.0);
        t.FtAzothPer10Load = Num("fastTravelAzothPer10Load", 4.0);
        t.FtCostMultiplier = Num("fastTravelCostMultiplier", 1.0);
        t.ShrineRadius = Num("shrineDiscoveryRadius", 30.0);
        t.RequireDiscovered = Bool("requireDiscoveredDestination", true);
        t.ExpeditionHp = Num("expeditionEnemyHpMultiplier", 1.0);
        t.ExpeditionDamage = Num("expeditionEnemyDamageMultiplier", 1.0);
        t.ScalingPreset = e.TryGetProperty("scalingPreset", out var sp) && sp.ValueKind == JsonValueKind.String
            ? sp.GetString() ?? "custom" : ClassifyScaling(t.ExpeditionHp, t.ExpeditionDamage);
        return t;
    }

    /// <summary>Builds the POST body: a named preset (+ cosmetics), or the full custom field set.</summary>
    public string ToPostJson()
    {
        using var ms = new MemoryStream();
        using (var w = new Utf8JsonWriter(ms))
        {
            w.WriteStartObject();
            if (Preset is "vanilla" or "solo-balanced" or "solo-relaxed")
            {
                w.WriteString("preset", Preset);
            }
            else
            {
                w.WriteString("preset", "custom");
                w.WriteNumber("characterXpMultiplier", Math.Round(CharacterXp, 2));
                w.WriteNumber("weaponMasteryXpMultiplier", Math.Round(WeaponMasteryXp, 2));
                w.WriteNumber("tradeSkillXpMultiplier", Math.Round(TradeSkillXp, 2));
                w.WriteNumber("coinMultiplier", Math.Round(Coin, 2));
                w.WriteNumber("lootDropMultiplier", Math.Round(Loot, 2));
                w.WriteNumber("eliteBossHpMultiplier", Math.Round(EliteHp, 2));
                w.WriteNumber("eliteBossDamageMultiplier", Math.Round(EliteDamage, 2));
                w.WriteBoolean("removeFactionChangeCooldown", RemoveFactionCooldown);
                w.WriteBoolean("freeFastTravelAndRespec", FreeRespec);
                w.WriteNumber("tradingPostTaxRate", Math.Round(TradingPostTax, 4));
                w.WriteNumber("tradingPostListingFeeRate", Math.Round(TradingPostListingFee, 4));
                w.WriteBoolean("soloMarketAutoBuyback", SoloMarketAutoBuyback);
            }
            w.WriteBoolean("unlockAllStoreCosmetics", UnlockCosmetics);
            // Always sent (preset or custom): the backend applies these patch fields after any preset.
            w.WriteBoolean("ftuePrologue", FtuePrologue);
            w.WriteBoolean("beachArrivalBaseline", BeachArrivalBaseline);
            w.WriteBoolean("restedXpEnabled", RestedXpEnabled);
            // Phase 5C / 5E / 6D knobs: always sent as explicit values (applied by the backend after any preset).
            w.WriteNumber("deathDurabilityLossPercent", Math.Round(DeathDurabilityLoss, 2));
            w.WriteNumber("fastTravelBaseAzoth", Math.Round(FtBaseAzoth, 2));
            w.WriteNumber("fastTravelAzothPer100m", Math.Round(FtAzothPer100m, 2));
            w.WriteNumber("fastTravelAzothPer10Load", Math.Round(FtAzothPer10Load, 2));
            w.WriteNumber("fastTravelCostMultiplier", Math.Round(FtCostMultiplier, 3));
            w.WriteNumber("shrineDiscoveryRadius", Math.Round(ShrineRadius, 2));
            w.WriteBoolean("requireDiscoveredDestination", RequireDiscovered);
            w.WriteNumber("expeditionEnemyHpMultiplier", Math.Round(ExpeditionHp, 3));
            w.WriteNumber("expeditionEnemyDamageMultiplier", Math.Round(ExpeditionDamage, 3));
            w.WriteEndObject();
        }
        return Encoding.UTF8.GetString(ms.ToArray());
    }
}

public enum TuningResultKind { Ok, NoToken, Unauthorized, Offline, Error }

public sealed record TuningReply(TuningResultKind State, string Message, SoloTuning? Tuning,
    Dictionary<string, SoloTuning>? Presets, string? Notes)
{
    public bool Ok => State == TuningResultKind.Ok && Tuning != null;
}

/// <summary>Authenticated client for GET/POST /admin/v1/tuning. Never logs or returns the token.</summary>
public static class TuningClient
{
    private static readonly HttpClient Http = new(new HttpClientHandler
    {
        UseProxy = false,
        AllowAutoRedirect = false,
        // Admin API is served on the same port as the status probe; accept the backend's own self-signed cert if TLS is ever enabled.
        ServerCertificateCustomValidationCallback = (_, _, _, _) => true,
    })
    { Timeout = TimeSpan.FromSeconds(4) };

    public static string? ResolveToken(string iniToken)
    {
        string? env = Environment.GetEnvironmentVariable("SOULWARDEN_ADMIN_TOKEN");
        if (!string.IsNullOrWhiteSpace(env)) return env.Trim();
        return string.IsNullOrWhiteSpace(iniToken) ? null : iniToken.Trim();
    }

    public static Task<TuningReply> GetAsync(string host, string port, string? token, CancellationToken ct = default) =>
        SendAsync(HttpMethod.Get, host, port, token, null, ct);

    public static Task<TuningReply> PostAsync(string host, string port, string? token, SoloTuning tuning, CancellationToken ct = default) =>
        SendAsync(HttpMethod.Post, host, port, token, tuning.ToPostJson(), ct);

    private static async Task<TuningReply> SendAsync(HttpMethod method, string host, string port, string? token, string? body, CancellationToken ct)
    {
        if (string.IsNullOrEmpty(token))
            return new TuningReply(TuningResultKind.NoToken, "AdminToken not configured (Guest mode)", null, null, null);

        // The live backend serves /admin on plain HTTP (same port as /healthz); fall back to HTTPS if that ever changes.
        TuningReply? last = null;
        foreach (string scheme in new[] { "http", "https" })
        {
            try
            {
                using var req = new HttpRequestMessage(method, $"{scheme}://{LaunchEngine.FormatHost(host)}:{port}/admin/v1/tuning");
                // The backend authenticates admin calls with the X-Soulwarden-Admin header (admin_access.cpp).
                req.Headers.TryAddWithoutValidation("X-Soulwarden-Admin", token);
                if (body != null) req.Content = new StringContent(body, Encoding.UTF8, "application/json");
                using var resp = await Http.SendAsync(req, ct);
                string text = await resp.Content.ReadAsStringAsync(ct);
                int code = (int)resp.StatusCode;
                if (code == 401 || code == 403)
                    return new TuningReply(TuningResultKind.Unauthorized, "AdminToken rejected by server", null, null, null);
                if (code != 200)
                    return new TuningReply(TuningResultKind.Error, $"Server returned HTTP {code}" + ErrorDetail(text), null, null, null);
                return Parse(text);
            }
            catch (OperationCanceledException) when (ct.IsCancellationRequested)
            {
                throw;
            }
            catch (Exception ex)
            {
                last = new TuningReply(TuningResultKind.Offline, "Server offline (" + ShortError(ex) + ")", null, null, null);
            }
        }
        return last!;
    }

    private static string ErrorDetail(string text)
    {
        try
        {
            using var doc = JsonDocument.Parse(text);
            foreach (var k in new[] { "error", "message" })
                if (doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty(k, out var v) && v.ValueKind == JsonValueKind.String)
                    return ": " + v.GetString();
        }
        catch { }
        return "";
    }

    public static TuningReply Parse(string text)
    {
        try
        {
            using var doc = JsonDocument.Parse(text);
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("tuning", out var t))
                return new TuningReply(TuningResultKind.Error, "Unexpected tuning response", null, null, null);
            var tuning = SoloTuning.FromJson(t);
            Dictionary<string, SoloTuning>? presets = null;
            if (root.TryGetProperty("presets", out var ps) && ps.ValueKind == JsonValueKind.Object)
            {
                presets = new Dictionary<string, SoloTuning>();
                foreach (var p in ps.EnumerateObject()) presets[p.Name] = SoloTuning.FromJson(p.Value);
            }
            string? notes = null;
            if (root.TryGetProperty("hooks", out var h) && h.ValueKind == JsonValueKind.Object
                && h.TryGetProperty("notes", out var n) && n.ValueKind == JsonValueKind.String)
                notes = n.GetString();
            return new TuningReply(TuningResultKind.Ok, "ok", tuning, presets, notes);
        }
        catch (Exception ex)
        {
            return new TuningReply(TuningResultKind.Error, "Could not parse tuning response: " + ex.Message, null, null, null);
        }
    }

    private static string ShortError(Exception ex)
    {
        if (ex is TaskCanceledException || ex is OperationCanceledException) return "timed out";
        var inner = ex.InnerException ?? ex;
        return inner.Message;
    }
}
