using System.Globalization;
using System.Net.Http;
using System.Text;
using System.Text.Json;

namespace SoulwardenGuestLauncher;

/// <summary>Result of a guest Trading Post or storage call (Phase 20C). StatusCode is 0 when the server could not be reached.</summary>
public sealed record GuestTradeResult(bool Ok, int StatusCode, string Body, string Error, string Message, int RetryAfterSeconds)
{
    public string FriendlyMessage()
    {
        if (Ok) return "";
        string server = string.IsNullOrWhiteSpace(Message) ? Error : Message;
        return StatusCode switch
        {
            0 => "Could not reach the Soulwarden server (" + Message + ").",
            401 => "Your sign-in has expired. Please sign in again.",
            403 => "The server refused this request.",
            409 => "Your character is not in the game world. Log into the game with PLAY SOULWARDEN, then try again.",
            429 => $"Too many Trading Post or storage requests. Wait {RetryAfterSeconds} seconds and try again.",
            _ => string.IsNullOrWhiteSpace(server) ? $"Request failed (HTTP {StatusCode})." : server,
        };
    }
}

public sealed class MarketOrderRow
{
    public long OrderId { get; set; }
    public string Name { get; set; } = "";
    public string ItemId { get; set; } = "";
    public long Quantity { get; set; }
    public string Price { get; set; } = "";
    public string WithTax { get; set; } = "";
    public long GearScore { get; set; }
    public string Status { get; set; } = "";
    public string Seller { get; set; } = "";
    public long UnitPriceCents { get; set; }
    public long BuyPriceWithTaxCents { get; set; }
}

public sealed class StorageItemRow
{
    public long StorageItemId { get; set; }
    public long SettlementId { get; set; }
    public string Settlement { get; set; } = "";
    public string ItemId { get; set; } = "";
    public long Quantity { get; set; }
    public long GearScore { get; set; }
    public string Weight { get; set; } = "";
}

public sealed record StorageShedInfo(long SettlementId, string Name, long ItemCount, double CurrentWeight, double MaxWeight);

/// <summary>Phase 20C: guest Trading Post (/v1/market) and storage (/v1/storage) calls with this launcher's guest session.</summary>
public static partial class GuestApiClient
{
    public static readonly int[] MarketDurations = { 1, 3, 7, 14, 28 };

    public static Task<GuestTradeResult> MarketBrowseAsync(string host, string port, string token, string query, CancellationToken ct = default)
    {
        string path = "/v1/market?limit=200";
        if (!string.IsNullOrWhiteSpace(query)) path += "&query=" + Uri.EscapeDataString(query.Trim());
        return SendTradeAsync(HttpMethod.Get, host, port, token, path, null, ct);
    }

    public static Task<GuestTradeResult> MarketMineAsync(string host, string port, string token, CancellationToken ct = default)
        => SendTradeAsync(HttpMethod.Get, host, port, token, "/v1/market?mine=1", null, ct);

    public static Task<GuestTradeResult> MarketBuyAsync(string host, string port, string token, long orderId, long quantity, CancellationToken ct = default)
        => SendTradeAsync(HttpMethod.Post, host, port, token, "/v1/market", BuildMarketBuyBody(orderId, quantity), ct);

    public static Task<GuestTradeResult> MarketCancelAsync(string host, string port, string token, long orderId, CancellationToken ct = default)
        => SendTradeAsync(HttpMethod.Post, host, port, token, "/v1/market", BuildMarketCancelBody(orderId), ct);

    public static Task<GuestTradeResult> MarketSellAsync(string host, string port, string token, long bagSlot, long quantity, long unitPriceCents,
                                                         int durationDays, long? settlementId, CancellationToken ct = default)
        => SendTradeAsync(HttpMethod.Post, host, port, token, "/v1/market", BuildMarketSellBody(bagSlot, quantity, unitPriceCents, durationDays, settlementId), ct);

    public static Task<GuestTradeResult> StorageAllAsync(string host, string port, string token, CancellationToken ct = default)
        => SendTradeAsync(HttpMethod.Get, host, port, token, "/v1/storage", null, ct);

    public static Task<GuestTradeResult> StorageShedAsync(string host, string port, string token, long settlementId, CancellationToken ct = default)
        => SendTradeAsync(HttpMethod.Get, host, port, token, "/v1/storage?settlement=" + settlementId.ToString(CultureInfo.InvariantCulture), null, ct);

    public static Task<GuestTradeResult> StorageDepositAsync(string host, string port, string token, long settlementId, long bagSlot, long? quantity, CancellationToken ct = default)
        => SendTradeAsync(HttpMethod.Post, host, port, token, "/v1/storage", BuildStorageDepositBody(settlementId, bagSlot, quantity), ct);

    public static Task<GuestTradeResult> StorageWithdrawAsync(string host, string port, string token, long storageItemId, long? quantity, CancellationToken ct = default)
        => SendTradeAsync(HttpMethod.Post, host, port, token, "/v1/storage", BuildStorageWithdrawBody(storageItemId, quantity), ct);

    public static Task<GuestTradeResult> StorageSearchAsync(string host, string port, string token, string query, CancellationToken ct = default)
        => SendTradeAsync(HttpMethod.Post, host, port, token, "/v1/storage", BuildStorageSearchBody(query), ct);

    // Bodies never carry character, characterId, steamId or account: the server refuses those with 400.
    public static string BuildMarketBuyBody(long orderId, long quantity)
        => JsonSerializer.Serialize(new Dictionary<string, object> { ["action"] = "buy", ["orderId"] = orderId, ["quantity"] = quantity });

    public static string BuildMarketCancelBody(long orderId)
        => JsonSerializer.Serialize(new Dictionary<string, object> { ["action"] = "cancel", ["orderId"] = orderId });

    public static string BuildMarketSellBody(long bagSlot, long quantity, long unitPriceCents, int durationDays, long? settlementId)
    {
        var body = new Dictionary<string, object>
        {
            ["action"] = "sell", ["bagSlot"] = bagSlot, ["quantity"] = quantity,
            ["unitPriceCents"] = unitPriceCents, ["durationDays"] = durationDays,
        };
        if (settlementId is long s) body["settlementId"] = s;
        return JsonSerializer.Serialize(body);
    }

    public static string BuildStorageDepositBody(long settlementId, long bagSlot, long? quantity)
    {
        var body = new Dictionary<string, object> { ["action"] = "deposit", ["settlementId"] = settlementId, ["bagSlot"] = bagSlot };
        if (quantity is long q) body["quantity"] = q;
        return JsonSerializer.Serialize(body);
    }

    public static string BuildStorageWithdrawBody(long storageItemId, long? quantity)
    {
        var body = new Dictionary<string, object> { ["action"] = "withdraw", ["storageItemId"] = storageItemId };
        if (quantity is long q) body["quantity"] = q;
        return JsonSerializer.Serialize(body);
    }

    public static string BuildStorageSearchBody(string query)
        => JsonSerializer.Serialize(new Dictionary<string, object> { ["action"] = "search", ["query"] = query ?? "" });

    /// <summary>Parses a coin amount such as "12", "12.5" or "12,50" into cents. Returns false for zero, negative or malformed input.</summary>
    public static bool TryParseCoins(string? text, out long cents)
    {
        cents = 0;
        string t = (text ?? "").Trim().Replace(',', '.');
        if (t.Length == 0) return false;
        if (!decimal.TryParse(t, NumberStyles.AllowDecimalPoint, CultureInfo.InvariantCulture, out decimal coins)) return false;
        if (coins <= 0 || coins > 100_000_000m) return false;
        decimal c = decimal.Round(coins * 100m, 0, MidpointRounding.AwayFromZero);
        if (c < 1) return false;
        cents = (long)c;
        return true;
    }

    public static string FormatCoins(long cents)
        => (cents / 100m).ToString("0.00", CultureInfo.InvariantCulture);

    private static async Task<GuestTradeResult> SendTradeAsync(HttpMethod method, string host, string httpPort, string sessionToken,
                                                              string path, string? body, CancellationToken ct)
    {
        if (string.IsNullOrWhiteSpace(sessionToken))
            return new GuestTradeResult(false, 401, "", "unauthorized", "Sign in first.", 10);
        string url = $"{BuildBaseUrl(host, httpPort)}{path}";
        try
        {
            using var req = new HttpRequestMessage(method, url);
            req.Headers.Add("X-Soulwarden-Session", sessionToken);
            if (body != null)
                req.Content = new StringContent(body, Encoding.UTF8, "application/json");
            using var resp = await ApiHttp.SendAsync(req, ct);
            string text = await resp.Content.ReadAsStringAsync(ct);
            int code = (int)resp.StatusCode;
            int retry = 10;
            string? retryText = null;
            if (resp.Headers.TryGetValues("Retry-After", out var values)) retryText = values.FirstOrDefault();
            retryText ??= resp.Headers.RetryAfter?.Delta is TimeSpan d ? ((int)Math.Ceiling(d.TotalSeconds)).ToString(CultureInfo.InvariantCulture) : null;
            if (int.TryParse(retryText, NumberStyles.Integer, CultureInfo.InvariantCulture, out int r) && r > 0) retry = Math.Min(r, 600);
            string error = "", message = "";
            try
            {
                using var doc = JsonDocument.Parse(text);
                if (doc.RootElement.ValueKind == JsonValueKind.Object)
                {
                    error = GetString(doc.RootElement, "error") ?? "";
                    message = GetString(doc.RootElement, "message") ?? "";
                }
            }
            catch { }
            bool ok = resp.IsSuccessStatusCode;
            if (ok)
            {
                try { using var doc = JsonDocument.Parse(text); ok = doc.RootElement.ValueKind == JsonValueKind.Object; }
                catch { ok = false; }
                if (!ok) message = "Unexpected reply from the server.";
            }
            return new GuestTradeResult(ok, code, text, error, message, retry);
        }
        catch (Exception ex)
        {
            return new GuestTradeResult(false, 0, "", "", ShortErr(ex), 10);
        }
    }

    private static long L(JsonElement o, string p)
    {
        if (o.ValueKind != JsonValueKind.Object || !o.TryGetProperty(p, out var el)) return 0;
        if (el.ValueKind == JsonValueKind.Number && el.TryGetInt64(out long v)) return v;
        if (el.ValueKind == JsonValueKind.Number && el.TryGetDouble(out double d)) return (long)Math.Round(d);
        return 0;
    }

    private static double D(JsonElement o, string p)
    {
        if (o.ValueKind == JsonValueKind.Object && o.TryGetProperty(p, out var el) && el.ValueKind == JsonValueKind.Number && el.TryGetDouble(out double d)) return d;
        return 0;
    }

    private static string S(JsonElement o, string p)
    {
        if (o.ValueKind != JsonValueKind.Object || !o.TryGetProperty(p, out var el)) return "";
        return el.ValueKind switch
        {
            JsonValueKind.String => el.GetString() ?? "",
            JsonValueKind.Number => el.GetRawText(),
            _ => "",
        };
    }

    public static List<MarketOrderRow> ParseMarketOrders(string json)
    {
        var rows = new List<MarketOrderRow>();
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (!doc.RootElement.TryGetProperty("orders", out var arr) || arr.ValueKind != JsonValueKind.Array) return rows;
            foreach (var o in arr.EnumerateArray())
            {
                if (o.ValueKind != JsonValueKind.Object) continue;
                long unit = L(o, "unitPriceCents");
                long withTax = o.TryGetProperty("buyPriceWithTaxCents", out _) ? L(o, "buyPriceWithTaxCents") : unit;
                bool synthetic = o.TryGetProperty("isSynthetic", out var sy) && sy.ValueKind == JsonValueKind.True;
                rows.Add(new MarketOrderRow
                {
                    OrderId = L(o, "orderId"),
                    ItemId = S(o, "itemId"),
                    Name = S(o, "name") is string n && n.Length > 0 ? n : S(o, "itemId"),
                    Quantity = L(o, "quantity"),
                    UnitPriceCents = unit,
                    BuyPriceWithTaxCents = withTax,
                    Price = FormatCoins(unit),
                    WithTax = FormatCoins(withTax),
                    GearScore = L(o, "gearScore"),
                    Status = S(o, "status"),
                    Seller = synthetic ? "Trading Post" : "Player",
                });
            }
        }
        catch { }
        return rows;
    }

    /// <summary>Tax and listing fee rates from a market reply, as a short text ("" when absent).</summary>
    public static string MarketRatesText(string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            var r = doc.RootElement;
            if (!r.TryGetProperty("taxRate", out var t) || t.ValueKind != JsonValueKind.Number) return "";
            string s = "Trading tax " + (t.GetDouble() * 100).ToString("0.##", CultureInfo.InvariantCulture) + "%";
            if (r.TryGetProperty("listingFeeRate", out var f) && f.ValueKind == JsonValueKind.Number)
                s += " · listing fee " + (f.GetDouble() * 100).ToString("0.##", CultureInfo.InvariantCulture) + "%";
            return s;
        }
        catch { return ""; }
    }

    public static List<StorageShedInfo> ParseSheds(string json)
    {
        var list = new List<StorageShedInfo>();
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (!doc.RootElement.TryGetProperty("sheds", out var arr) || arr.ValueKind != JsonValueKind.Array) return list;
            foreach (var s in arr.EnumerateArray())
                if (s.ValueKind == JsonValueKind.Object)
                    list.Add(new StorageShedInfo(L(s, "settlementId"), S(s, "settlementName"), L(s, "itemCount"), D(s, "currentWeight"), D(s, "maxWeight")));
        }
        catch { }
        return list;
    }

    /// <summary>Items of one shed reply (GET /v1/storage?settlement=).</summary>
    public static (StorageShedInfo? Shed, List<StorageItemRow> Items) ParseShed(string json)
    {
        var items = new List<StorageItemRow>();
        StorageShedInfo? shed = null;
        try
        {
            using var doc = JsonDocument.Parse(json);
            var r = doc.RootElement;
            if (r.ValueKind != JsonValueKind.Object) return (null, items);
            shed = new StorageShedInfo(L(r, "settlementId"), S(r, "settlementName"), L(r, "itemCount"), D(r, "currentWeight"), D(r, "maxWeight"));
            if (r.TryGetProperty("items", out var arr) && arr.ValueKind == JsonValueKind.Array)
                foreach (var i in arr.EnumerateArray())
                    items.Add(ReadStorageItem(i, shed.Name));
        }
        catch { }
        return (shed, items);
    }

    /// <summary>Items of a storage search reply.</summary>
    public static List<StorageItemRow> ParseStorageSearch(string json, IReadOnlyDictionary<long, string>? names = null)
    {
        var items = new List<StorageItemRow>();
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (!doc.RootElement.TryGetProperty("items", out var arr) || arr.ValueKind != JsonValueKind.Array) return items;
            foreach (var i in arr.EnumerateArray())
            {
                long sid = L(i, "settlementId");
                string name = names != null && names.TryGetValue(sid, out var n) ? n : sid.ToString(CultureInfo.InvariantCulture);
                items.Add(ReadStorageItem(i, name));
            }
        }
        catch { }
        return items;
    }

    private static StorageItemRow ReadStorageItem(JsonElement i, string settlement) => new()
    {
        StorageItemId = L(i, "storageItemId"),
        SettlementId = L(i, "settlementId"),
        Settlement = settlement,
        ItemId = S(i, "itemId"),
        Quantity = L(i, "quantity"),
        GearScore = L(i, "gearScore"),
        Weight = i.ValueKind == JsonValueKind.Object && i.TryGetProperty("weight", out _) ? D(i, "weight").ToString("0.0", CultureInfo.InvariantCulture) : "",
    };

    public static long? ReadLong(string json, string prop)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty(prop, out var el) && el.ValueKind == JsonValueKind.Number && el.TryGetInt64(out long v))
                return v;
        }
        catch { }
        return null;
    }

    public static bool ReadBool(string json, string prop)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            return doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty(prop, out var el) && el.ValueKind == JsonValueKind.True;
        }
        catch { return false; }
    }
}
