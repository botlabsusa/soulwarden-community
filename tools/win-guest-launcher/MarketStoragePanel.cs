using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;

namespace SoulwardenGuestLauncher;

// Phase 20C: Trading Post and Storage tabs for guests. They use the friend-safe guest routes
// (/v1/market, /v1/storage) with this launcher's guest session and act only on the signed-in
// guest's own in-world character.
public partial class MainWindow
{
    private bool _tradeBusy;
    private DateTime _tradeBlockedUntil = DateTime.MinValue;
    private readonly DispatcherTimer _tradeCooldown = new() { Interval = TimeSpan.FromSeconds(1) };
    private List<StorageShedInfo> _sheds = new();
    private bool _storageShowingSearch;

    private void InitTradePanel()
    {
        _tradeCooldown.Tick += (_, _) =>
        {
            if (DateTime.UtcNow >= _tradeBlockedUntil)
            {
                _tradeCooldown.Stop();
                UpdateTradePanelForSession();
            }
        };
        Closed += (_, _) => _tradeCooldown.Stop();
        foreach (int d in GuestApiClient.MarketDurations)
            SellDurationCombo.Items.Add(d + (d == 1 ? " day" : " days"));
        SellDurationCombo.SelectedIndex = Array.IndexOf(GuestApiClient.MarketDurations, 14);
        UpdateTradePanelForSession();
    }

    /// <summary>Called from UpdateAuthUi whenever the guest signs in, out, or the session expires.</summary>
    private void UpdateTradePanelForSession()
    {
        if (TradePanel == null) return;
        bool signedIn = _session != null;
        bool cooling = DateTime.UtcNow < _tradeBlockedUntil;
        bool on = signedIn && !_tradeBusy && !cooling;
        foreach (var b in new[] { MarketSearchButton, MarketRefreshButton, MarketMineButton, MarketBuyButton, MarketCancelButton, MarketSellButton,
                                  StorageRefreshButton, StorageWithdrawButton, StorageDepositButton, StorageSearchButton })
            b.IsEnabled = on;
        if (!signedIn)
        {
            MarketGrid.ItemsSource = null;
            MyOrdersGrid.ItemsSource = null;
            StorageGrid.ItemsSource = null;
            StorageShedCombo.Items.Clear();
            _sheds = new();
            MarketStatusText.Text = "Sign in with your guest account to use the Trading Post.";
            StorageStatusText.Text = "Sign in with your guest account to use storage.";
        }
        else
        {
            if (MarketStatusText.Text.StartsWith("Sign in", StringComparison.Ordinal))
                MarketStatusText.Text = "Log into the game world, then search the Trading Post or open My Orders.";
            if (StorageStatusText.Text.StartsWith("Sign in", StringComparison.Ordinal))
                StorageStatusText.Text = "Log into the game world, then click Refresh to list your storage sheds.";
        }
    }

    private (string host, string port) TradeTarget() => PvpTarget();

    private static bool TryWhole(string? text, long min, out long value)
        => long.TryParse((text ?? "").Trim(), NumberStyles.None, CultureInfo.InvariantCulture, out value) && value >= min;

    private static long? OptionalQuantity(string? text, out bool bad)
    {
        bad = false;
        if (string.IsNullOrWhiteSpace(text)) return null;
        if (TryWhole(text, 1, out long q)) return q;
        bad = true;
        return null;
    }

    private long? SelectedShedId()
        => StorageShedCombo.SelectedItem is ComboBoxItem { Tag: long id } ? id : null;

    /// <summary>Runs one call, shows failures, applies Retry-After, and returns the reply body on success.</summary>
    private async Task<string?> RunTradeAsync(TextBlock status, string working, Func<string, string, string, Task<GuestTradeResult>> call)
    {
        if (_tradeBusy) return null;
        if (_session == null)
        {
            status.Text = "Sign in with your guest account first.";
            return null;
        }
        if (DateTime.UtcNow < _tradeBlockedUntil)
        {
            int left = Math.Max(1, (int)Math.Ceiling((_tradeBlockedUntil - DateTime.UtcNow).TotalSeconds));
            status.Text = $"Too many Trading Post or storage requests. Wait {left} seconds and try again.";
            return null;
        }
        _tradeBusy = true;
        UpdateTradePanelForSession();
        status.Text = working;
        try
        {
            var (host, port) = TradeTarget();
            string token = _session.SessionToken;
            var res = await call(host, port, token);
            if (res.Ok) return res.Body;
            status.Text = res.FriendlyMessage();
            AppendLog("Trading Post / storage: " + status.Text, LogLevel.Warn);
            if (res.StatusCode == 429)
            {
                _tradeBlockedUntil = DateTime.UtcNow.AddSeconds(res.RetryAfterSeconds);
                _tradeCooldown.Start();
            }
            return null;
        }
        catch (Exception ex)
        {
            status.Text = "Request failed: " + ex.Message;
            return null;
        }
        finally
        {
            _tradeBusy = false;
            UpdateTradePanelForSession();
        }
    }

    private static string BalanceText(string body)
        => GuestApiClient.ReadLong(body, "newBalanceCents") is long b ? $" Your balance: {GuestApiClient.FormatCoins(b)} coins." : "";

    // ---------------- Trading Post ----------------

    private async void MarketSearchButton_Click(object sender, RoutedEventArgs e) => await LoadMarketAsync(false);
    private async void MarketRefreshButton_Click(object sender, RoutedEventArgs e) => await LoadMarketAsync(false);
    private async void MarketMineButton_Click(object sender, RoutedEventArgs e) => await LoadMarketAsync(true);

    private async void MarketSearchBox_KeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == System.Windows.Input.Key.Enter) await LoadMarketAsync(false);
    }

    private async Task LoadMarketAsync(bool mine)
    {
        string? body = mine
            ? await RunTradeAsync(MarketStatusText, "Loading your orders…", (h, p, t) => GuestApiClient.MarketMineAsync(h, p, t))
            : await RunTradeAsync(MarketStatusText, "Searching the Trading Post…", (h, p, t) => GuestApiClient.MarketBrowseAsync(h, p, t, MarketSearchBox.Text));
        if (body == null) return;
        var rows = GuestApiClient.ParseMarketOrders(body);
        if (mine)
        {
            MyOrdersGrid.ItemsSource = rows;
            MarketTabs.SelectedIndex = 1;
        }
        else
        {
            MarketGrid.ItemsSource = rows;
            MarketTabs.SelectedIndex = 0;
        }
        string rates = GuestApiClient.MarketRatesText(body);
        MarketStatusText.Text = (mine ? $"Your orders: {rows.Count}." : $"Listings: {rows.Count}.") + (rates.Length > 0 ? "  " + rates : "");
    }

    private async void MarketBuyButton_Click(object sender, RoutedEventArgs e)
    {
        if (MarketGrid.SelectedItem is not MarketOrderRow row)
        {
            MarketStatusText.Text = "Select a listing first.";
            return;
        }
        if (!TryWhole(MarketBuyQtyBox.Text, 1, out long qty))
        {
            MarketStatusText.Text = "Enter a buy quantity of 1 or more.";
            return;
        }
        if (qty > row.Quantity)
        {
            MarketStatusText.Text = $"That listing has only {row.Quantity}.";
            return;
        }
        string? body = await RunTradeAsync(MarketStatusText, $"Buying {qty} × {row.Name}…", (h, p, t) => GuestApiClient.MarketBuyAsync(h, p, t, row.OrderId, qty));
        if (body == null) return;
        long bought = GuestApiClient.ReadLong(body, "quantity") ?? qty;
        string cost = GuestApiClient.ReadLong(body, "totalCostCents") is long c ? $" for {GuestApiClient.FormatCoins(c)} coins" : "";
        MarketStatusText.Text = $"Bought {bought} × {row.Name}{cost}." + BalanceText(body);
        string done = MarketStatusText.Text;
        AppendLog("Trading Post: " + done, LogLevel.Ok);
        await LoadMarketAsync(false);
        KeepTradeResult(MarketStatusText, done);
    }

    private async void MarketCancelButton_Click(object sender, RoutedEventArgs e)
    {
        if (MyOrdersGrid.SelectedItem is not MarketOrderRow row)
        {
            MarketStatusText.Text = "Open My Orders and select one of your orders first.";
            return;
        }
        string? body = await RunTradeAsync(MarketStatusText, $"Cancelling order {row.OrderId}…", (h, p, t) => GuestApiClient.MarketCancelAsync(h, p, t, row.OrderId));
        if (body == null) return;
        long returned = GuestApiClient.ReadLong(body, "returnedQuantity") ?? 0;
        string where = GuestApiClient.ReadBool(body, "returnedToStorage") ? " to your storage" : "";
        MarketStatusText.Text = $"Cancelled order {row.OrderId}: {returned} × {row.Name} returned{where}.";
        string done = MarketStatusText.Text;
        AppendLog("Trading Post: " + done, LogLevel.Ok);
        string? mine = await RunTradeAsync(MarketStatusText, "Loading your orders…", (h, p, t) => GuestApiClient.MarketMineAsync(h, p, t));
        if (mine != null) MyOrdersGrid.ItemsSource = GuestApiClient.ParseMarketOrders(mine);
        KeepTradeResult(MarketStatusText, done);
    }

    private async void MarketSellButton_Click(object sender, RoutedEventArgs e)
    {
        if (!TryWhole(SellBagSlotBox.Text, 0, out long slot))
        {
            MarketStatusText.Text = "Enter the bag slot number of the item (slots start at 0).";
            return;
        }
        if (!TryWhole(SellQtyBox.Text, 1, out long qty))
        {
            MarketStatusText.Text = "Enter a sell quantity of 1 or more.";
            return;
        }
        if (!GuestApiClient.TryParseCoins(SellPriceBox.Text, out long cents))
        {
            MarketStatusText.Text = "Enter a price per unit in coins, for example 12.50.";
            return;
        }
        int days = GuestApiClient.MarketDurations[Math.Max(0, SellDurationCombo.SelectedIndex)];
        long? settlement = null;
        if (!string.IsNullOrWhiteSpace(SellSettlementBox.Text))
        {
            if (!TryWhole(SellSettlementBox.Text, 0, out long s))
            {
                MarketStatusText.Text = "Settlement must be a number, or leave it blank for the default.";
                return;
            }
            settlement = s;
        }
        string? body = await RunTradeAsync(MarketStatusText, "Listing the item…",
            (h, p, t) => GuestApiClient.MarketSellAsync(h, p, t, slot, qty, cents, days, settlement));
        if (body == null) return;
        string fee = GuestApiClient.ReadLong(body, "listingFeeCents") is long f ? $" Listing fee {GuestApiClient.FormatCoins(f)} coins." : "";
        string earn = GuestApiClient.ReadLong(body, "earningPerUnitCents") is long ep ? $" You earn {GuestApiClient.FormatCoins(ep)} coins per unit when it sells." : "";
        MarketStatusText.Text = $"Listed {qty} from bag slot {slot} at {GuestApiClient.FormatCoins(cents)} coins each for {days} days." + fee + earn + BalanceText(body);
        AppendLog("Trading Post: " + MarketStatusText.Text, LogLevel.Ok);
    }

    // ---------------- Storage ----------------

    private async void StorageRefreshButton_Click(object sender, RoutedEventArgs e) => await LoadShedsAsync();

    private async Task LoadShedsAsync()
    {
        long? keep = SelectedShedId();
        string? body = await RunTradeAsync(StorageStatusText, "Loading your storage sheds…", (h, p, t) => GuestApiClient.StorageAllAsync(h, p, t));
        if (body == null) return;
        _sheds = GuestApiClient.ParseSheds(body);
        StorageShedCombo.SelectionChanged -= StorageShedCombo_SelectionChanged;
        StorageShedCombo.Items.Clear();
        int select = 0;
        for (int i = 0; i < _sheds.Count; i++)
        {
            var s = _sheds[i];
            StorageShedCombo.Items.Add(new ComboBoxItem { Content = $"{s.Name} ({s.ItemCount})", Tag = s.SettlementId });
            if (keep == s.SettlementId) select = i;
        }
        if (_sheds.Count > 0) StorageShedCombo.SelectedIndex = select;
        StorageShedCombo.SelectionChanged += StorageShedCombo_SelectionChanged;
        await LoadSelectedShedAsync();
    }

    private async void StorageShedCombo_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_tradeBusy || SelectedShedId() == null) return;
        await LoadSelectedShedAsync();
    }

    private async Task LoadSelectedShedAsync()
    {
        if (SelectedShedId() is not long id)
        {
            StorageStatusText.Text = _sheds.Count == 0 ? "No storage sheds were returned." : "Pick a settlement.";
            return;
        }
        string? body = await RunTradeAsync(StorageStatusText, "Loading the shed…", (h, p, t) => GuestApiClient.StorageShedAsync(h, p, t, id));
        if (body == null) return;
        var (shed, items) = GuestApiClient.ParseShed(body);
        StorageGrid.ItemsSource = items;
        _storageShowingSearch = false;
        StorageStatusText.Text = shed == null
            ? $"Items: {items.Count}."
            : $"{shed.Name}: {items.Count} item(s), weight {shed.CurrentWeight.ToString("0.0", CultureInfo.InvariantCulture)} / {shed.MaxWeight.ToString("0.0", CultureInfo.InvariantCulture)}.";
    }

    private async void StorageWithdrawButton_Click(object sender, RoutedEventArgs e)
    {
        if (StorageGrid.SelectedItem is not StorageItemRow row)
        {
            StorageStatusText.Text = "Select a stored item first.";
            return;
        }
        long? qty = OptionalQuantity(StorageWithdrawQtyBox.Text, out bool bad);
        if (bad)
        {
            StorageStatusText.Text = "Withdraw quantity must be 1 or more, or blank for the whole stack.";
            return;
        }
        string? body = await RunTradeAsync(StorageStatusText, $"Withdrawing {row.ItemId}…", (h, p, t) => GuestApiClient.StorageWithdrawAsync(h, p, t, row.StorageItemId, qty));
        if (body == null) return;
        long left = GuestApiClient.ReadLong(body, "remainingQuantity") ?? 0;
        string done = $"Withdrew {row.ItemId} ({(qty?.ToString(CultureInfo.InvariantCulture) ?? "whole stack")}); {left} left in storage.";
        AppendLog("Storage: " + done, LogLevel.Ok);
        await ReloadStorageViewAsync();
        KeepTradeResult(StorageStatusText, done);
    }

    private async void StorageDepositButton_Click(object sender, RoutedEventArgs e)
    {
        if (SelectedShedId() is not long id)
        {
            StorageStatusText.Text = "Click Refresh and pick a settlement first.";
            return;
        }
        if (!TryWhole(StorageDepositSlotBox.Text, 0, out long slot))
        {
            StorageStatusText.Text = "Enter the bag slot number of the item (slots start at 0).";
            return;
        }
        long? qty = OptionalQuantity(StorageDepositQtyBox.Text, out bool bad);
        if (bad)
        {
            StorageStatusText.Text = "Deposit quantity must be 1 or more, or blank for the whole stack.";
            return;
        }
        string? body = await RunTradeAsync(StorageStatusText, $"Depositing bag slot {slot}…", (h, p, t) => GuestApiClient.StorageDepositAsync(h, p, t, id, slot, qty));
        if (body == null) return;
        string item = "";
        try
        {
            using var doc = System.Text.Json.JsonDocument.Parse(body);
            if (doc.RootElement.TryGetProperty("itemId", out var el) && el.ValueKind == System.Text.Json.JsonValueKind.String) item = el.GetString() ?? "";
        }
        catch { }
        long moved = GuestApiClient.ReadLong(body, "quantity") ?? 0;
        string done = $"Deposited bag slot {slot}{(item.Length > 0 ? " (" + item + ")" : "")}; the stack in storage now holds {moved}.";
        AppendLog("Storage: " + done, LogLevel.Ok);
        await LoadShedsKeepingAsync(id);
        KeepTradeResult(StorageStatusText, done);
    }

    /// <summary>Keeps the result of a completed action visible after the list reloads, including a reload error.</summary>
    private void KeepTradeResult(TextBlock status, string done)
    {
        if (_session == null) return;
        string current = status.Text;
        status.Text = string.IsNullOrWhiteSpace(current) || current == done ? done : done + "  " + current;
    }

    private async Task LoadShedsKeepingAsync(long id)
    {
        string? body = await RunTradeAsync(StorageStatusText, "Refreshing…", (h, p, t) => GuestApiClient.StorageAllAsync(h, p, t));
        if (body != null)
        {
            _sheds = GuestApiClient.ParseSheds(body);
            StorageShedCombo.SelectionChanged -= StorageShedCombo_SelectionChanged;
            StorageShedCombo.Items.Clear();
            int select = 0;
            for (int i = 0; i < _sheds.Count; i++)
            {
                StorageShedCombo.Items.Add(new ComboBoxItem { Content = $"{_sheds[i].Name} ({_sheds[i].ItemCount})", Tag = _sheds[i].SettlementId });
                if (_sheds[i].SettlementId == id) select = i;
            }
            if (_sheds.Count > 0) StorageShedCombo.SelectedIndex = select;
            StorageShedCombo.SelectionChanged += StorageShedCombo_SelectionChanged;
        }
        await LoadSelectedShedAsync();
    }

    private async Task ReloadStorageViewAsync()
    {
        if (_storageShowingSearch) await SearchStorageAsync();
        else await LoadSelectedShedAsync();
    }

    private async void StorageSearchButton_Click(object sender, RoutedEventArgs e) => await SearchStorageAsync();

    private async void StorageSearchBox_KeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == System.Windows.Input.Key.Enter) await SearchStorageAsync();
    }

    private async Task SearchStorageAsync()
    {
        string q = StorageSearchBox.Text.Trim();
        string? body = await RunTradeAsync(StorageStatusText, "Searching your storage…", (h, p, t) => GuestApiClient.StorageSearchAsync(h, p, t, q));
        if (body == null) return;
        var names = new Dictionary<long, string>();
        foreach (var s in _sheds) names[s.SettlementId] = s.Name;
        var items = GuestApiClient.ParseStorageSearch(body, names);
        StorageGrid.ItemsSource = items;
        _storageShowingSearch = true;
        StorageStatusText.Text = $"Search \"{q}\": {items.Count} match(es) across your sheds. Pick a settlement to go back to one shed.";
    }
}
