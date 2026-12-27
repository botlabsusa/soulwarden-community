using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace SoulwardenLauncher;

/// <summary>Phase 2 Solo Tuning section: reads/writes /admin/v1/tuning on the selected backend.</summary>
public partial class MainWindow
{
    private readonly Dictionary<string, SoloTuning> _presets = new()
    {
        ["vanilla"] = SoloTuning.BuiltInPreset("vanilla"),
        ["solo-balanced"] = SoloTuning.BuiltInPreset("solo-balanced"),
        ["solo-relaxed"] = SoloTuning.BuiltInPreset("solo-relaxed"),
    };
    private SoloTuning? _serverTuning;      // last state read from / written to the server
    private string _serverLabel = "server";
    private bool _tuningSync;               // true while populating controls programmatically
    private bool _tuningEdited;             // user changed something since last sync
    private bool _tuningBusy;
    private int _tuningSeq;
    private CancellationTokenSource? _tuningCts;
    private readonly System.Windows.Threading.DispatcherTimer _tuningDebounce = new() { Interval = TimeSpan.FromMilliseconds(500) };

    private void InitTuning()
    {
        _tuningDebounce.Tick += async (_, _) => { _tuningDebounce.Stop(); await LoadTuningAsync(); };
    }

    private void ScheduleTuningLoad()
    {
        _tuningDebounce.Stop();
        _tuningDebounce.Start();
    }

    private string CurrentToken()
    {
        string ini = _cfg.AdminToken;
        try { ini = IniDocument.Load(_iniPath).Get("AdminToken")?.Trim() ?? ini; } catch { }
        return TuningClient.ResolveToken(ini) ?? "";
    }

    private static string ServerLabel(string host) =>
        string.IsNullOrWhiteSpace(host) ? "server" : host;

    private async Task LoadTuningAsync()
    {
        string host = HostBox.Text.Trim();
        string port = HttpPortBox.Text.Trim();
        if (!ValidHost(host) || !ValidPort(port, out _))
        {
            SetTuningResultKind("Invalid host or port", LogLevel.Warn);
            return;
        }
        int seq = ++_tuningSeq;
        _tuningCts?.Cancel();
        _tuningCts = new CancellationTokenSource();
        string token = CurrentToken();
        UpdateRoleBadge(token.Length > 0);
        if (token.Length == 0)
        {
            _serverTuning = null;
            SetAdminEnabled(false);
            SetTuningResultKind("AdminToken not configured (Guest mode)", LogLevel.Warn);
            return;
        }
        SetAdminEnabled(true);
        TuningReply r;
        try { r = await TuningClient.GetAsync(host, port, token.Length == 0 ? null : token, _tuningCts.Token); }
        catch (OperationCanceledException) { return; }
        if (seq != _tuningSeq) return;
        _serverLabel = ServerLabel(host);
        if (r.Ok)
        {
            if (r.Presets != null)
                foreach (var kv in r.Presets) _presets[kv.Key] = kv.Value;
            if (!string.IsNullOrWhiteSpace(r.Notes)) RespecCheck.ToolTip = r.Notes;
            bool keepEdits = _tuningEdited;
            _serverTuning = r.Tuning!.Clone();
            if (!keepEdits)
            {
                PopulateTuning(r.Tuning!);
                SetTuningResultKind($"Synced with {_serverLabel} · {SoloTuning.PresetLabel(CurrentPresetName())}", LogLevel.Ok);
            }
            else
            {
                UpdateDirtyStatus();
            }
        }
        else
        {
            _serverTuning = null;
            string msg = r.State == TuningResultKind.Offline ? $"Server offline · {_serverLabel}" : r.Message;
            if (_tuningEdited) msg += " · unsaved changes kept";
            SetTuningResultKind(msg, r.State == TuningResultKind.Offline ? LogLevel.Error : LogLevel.Warn);
        }
    }

    private Slider[] TuningSliders => new[] { CharXpSlider, WeaponXpSlider, TradeXpSlider, CoinSlider, LootSlider, EliteHpSlider, EliteDmgSlider, TaxSlider, ListingSlider };

    private void PopulateTuning(SoloTuning t)
    {
        _tuningSync = true;
        try
        {
            CharXpSlider.Value = t.CharacterXp;
            WeaponXpSlider.Value = t.WeaponMasteryXp;
            TradeXpSlider.Value = t.TradeSkillXp;
            CoinSlider.Value = t.Coin;
            LootSlider.Value = t.Loot;
            EliteHpSlider.Value = t.EliteHp;
            EliteDmgSlider.Value = t.EliteDamage;
            FactionCheck.IsChecked = t.RemoveFactionCooldown;
            RespecCheck.IsChecked = t.FreeRespec;
            CosmeticsCheck.IsChecked = t.UnlockCosmetics;
            TaxSlider.Value = Math.Clamp(t.TradingPostTax, 0, 0.25);
            ListingSlider.Value = Math.Clamp(t.TradingPostListingFee, 0, 0.25);
            BuybackCheck.IsChecked = t.SoloMarketAutoBuyback;
            FtuePrologueCheck.IsChecked = t.FtuePrologue;
            BeachBaselineCheck.IsChecked = t.BeachArrivalBaseline;
            RestedXpCheck.IsChecked = t.RestedXpEnabled;
            PopulatePhase56(t);
            UpdateValueLabels();
            SelectPresetRadio(t.Classify(_presets));
        }
        finally { _tuningSync = false; }
        UpdateHeaderBadge();
    }

    private SoloTuning ReadTuningUi()
    {
        var t = new SoloTuning
        {
            CharacterXp = CharXpSlider.Value,
            WeaponMasteryXp = WeaponXpSlider.Value,
            TradeSkillXp = TradeXpSlider.Value,
            Coin = CoinSlider.Value,
            Loot = LootSlider.Value,
            EliteHp = EliteHpSlider.Value,
            EliteDamage = EliteDmgSlider.Value,
            RemoveFactionCooldown = FactionCheck.IsChecked == true,
            FreeRespec = RespecCheck.IsChecked == true,
            UnlockCosmetics = CosmeticsCheck.IsChecked == true,
            TradingPostTax = TaxSlider.Value,
            TradingPostListingFee = ListingSlider.Value,
            SoloMarketAutoBuyback = BuybackCheck.IsChecked == true,
            FtuePrologue = FtuePrologueCheck.IsChecked == true,
            BeachArrivalBaseline = BeachBaselineCheck.IsChecked == true,
            RestedXpEnabled = RestedXpCheck.IsChecked == true,
        };
        ReadPhase56Ui(t);
        t.Preset = t.Classify(_presets);
        return t;
    }

    private string CurrentPresetName()
    {
        if (PresetVanilla.IsChecked == true) return "vanilla";
        if (PresetBalanced.IsChecked == true) return "solo-balanced";
        if (PresetRelaxed.IsChecked == true) return "solo-relaxed";
        return "custom";
    }

    private void SelectPresetRadio(string preset)
    {
        PresetVanilla.IsChecked = preset == "vanilla";
        PresetBalanced.IsChecked = preset == "solo-balanced";
        PresetRelaxed.IsChecked = preset == "solo-relaxed";
        PresetCustom.IsChecked = preset is not ("vanilla" or "solo-balanced" or "solo-relaxed");
    }

    private void UpdateValueLabels()
    {
        CharXpValue.Text = SoloTuning.FormatMultiplier(CharXpSlider.Value);
        WeaponXpValue.Text = SoloTuning.FormatMultiplier(WeaponXpSlider.Value);
        TradeXpValue.Text = SoloTuning.FormatMultiplier(TradeXpSlider.Value);
        CoinValue.Text = SoloTuning.FormatMultiplier(CoinSlider.Value);
        LootValue.Text = SoloTuning.FormatMultiplier(LootSlider.Value);
        EliteHpValue.Text = SoloTuning.FormatMultiplier(EliteHpSlider.Value);
        EliteDmgValue.Text = SoloTuning.FormatMultiplier(EliteDmgSlider.Value);
        TaxValue.Text = SoloTuning.FormatPercent(TaxSlider.Value);
        ListingValue.Text = SoloTuning.FormatPercent(ListingSlider.Value);
    }

    private void UpdateHeaderBadge()
    {
        string p = CurrentPresetName();
        bool dirty = IsTuningDirty();
        TuningHeaderText.Text = SoloTuning.PresetLabel(p) + (CosmeticsCheck.IsChecked == true ? " · cosmetics unlocked" : "") + (dirty ? " · unsaved" : "");
        TuningHeaderText.Foreground = Brush(dirty ? "#E0A93B" : p == "vanilla" ? "#9AA5B4" : "#F1D38E");
    }

    private bool IsTuningDirty()
    {
        if (!_tuningEdited) return false;
        if (_serverTuning == null) return true;
        return !ReadTuningUi().SameAll(_serverTuning);
    }

    private void UpdateDirtyStatus()
    {
        if (IsTuningDirty())
            SetTuningResultKind($"Unsaved changes · click Apply to Server (or they are sent when you press Play)", LogLevel.Warn);
        else if (_serverTuning != null)
            SetTuningResultKind($"Synced with {_serverLabel} · {SoloTuning.PresetLabel(_serverTuning.Classify(_presets))}", LogLevel.Ok);
        UpdateHeaderBadge();
    }

    private void Preset_Checked(object sender, RoutedEventArgs e)
    {
        if (_loading || _tuningSync) return;
        string preset = (sender as RadioButton)?.Tag as string ?? "custom";
        if (preset != "custom")
        {
            var p = _presets.TryGetValue(preset, out var v) ? v : SoloTuning.BuiltInPreset(preset);
            var t = p.Clone();
            t.UnlockCosmetics = CosmeticsCheck.IsChecked == true; // presets never change the cosmetics unlock
            _tuningSync = true;
            try
            {
                CharXpSlider.Value = t.CharacterXp;
                WeaponXpSlider.Value = t.WeaponMasteryXp;
                TradeXpSlider.Value = t.TradeSkillXp;
                CoinSlider.Value = t.Coin;
                LootSlider.Value = t.Loot;
                EliteHpSlider.Value = t.EliteHp;
                EliteDmgSlider.Value = t.EliteDamage;
                FactionCheck.IsChecked = t.RemoveFactionCooldown;
                RespecCheck.IsChecked = t.FreeRespec;
                TaxSlider.Value = Math.Clamp(t.TradingPostTax, 0, 0.25);
                ListingSlider.Value = Math.Clamp(t.TradingPostListingFee, 0, 0.25);
                BuybackCheck.IsChecked = t.SoloMarketAutoBuyback;
                UpdateValueLabels();
            }
            finally { _tuningSync = false; }
        }
        _tuningEdited = true;
        UpdateDirtyStatus();
    }

    private void TuningSlider_Changed(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (!IsLoaded || _tuningSync) return;
        UpdateValueLabels();
        MarkTuningCustom();
    }

    private void Qol_Click(object sender, RoutedEventArgs e)
    {
        if (_loading || _tuningSync) return;
        MarkTuningCustom();
    }

    private void Cosmetics_Click(object sender, RoutedEventArgs e)
    {
        if (_loading || _tuningSync) return;
        _tuningEdited = true;
        UpdateDirtyStatus();
    }

    private void MarkTuningCustom()
    {
        _tuningEdited = true;
        _tuningSync = true;
        try { SelectPresetRadio(ReadTuningUi().Classify(_presets)); }
        finally { _tuningSync = false; }
        UpdateDirtyStatus();
    }

    private async void TuningApply_Click(object sender, RoutedEventArgs e) => await ApplyTuningAsync(fromPlay: false);

    private async void TuningReload_Click(object sender, RoutedEventArgs e)
    {
        _tuningEdited = false;
        await LoadTuningAsync();
    }

    /// <summary>POSTs the current UI tuning. Returns true on success. Never throws.</summary>
    private async Task<bool> ApplyTuningAsync(bool fromPlay)
    {
        if (_tuningBusy) return false;
        string host = HostBox.Text.Trim();
        string port = HttpPortBox.Text.Trim();
        if (!ValidHost(host) || !ValidPort(port, out _))
        {
            SetTuningResultKind("Invalid host or port", LogLevel.Warn);
            return false;
        }
        var ui = ReadTuningUi();
        string token = CurrentToken();
        UpdateRoleBadge(token.Length > 0);
        if (token.Length == 0)
        {
            SetAdminEnabled(false);
            SetTuningResultKind("AdminToken not configured (Guest mode) · changes not saved", LogLevel.Warn);
            return false;
        }
        _tuningBusy = true;
        TuningApplyButton.IsEnabled = false;
        TuningBusyBar.Visibility = Visibility.Visible;
        try
        {
            SetTuningResultKind("Saving tuning to " + ServerLabel(host) + "…", LogLevel.Info);
            var r = await TuningClient.PostAsync(host, port, token.Length == 0 ? null : token, ui);
            _serverLabel = ServerLabel(host);
            if (r.Ok)
            {
                if (r.Presets != null)
                    foreach (var kv in r.Presets) _presets[kv.Key] = kv.Value;
                _serverTuning = r.Tuning!.Clone();
                _tuningEdited = false;
                PopulateTuning(r.Tuning!);
                string label = SoloTuning.PresetLabel(r.Tuning!.Classify(_presets)) + (r.Tuning!.UnlockCosmetics ? " · cosmetics unlocked" : "");
                SetTuningResultKind($"Saved to {_serverLabel} · {label}", LogLevel.Ok);
                if (!fromPlay) SetStatus($"Solo tuning saved to {_serverLabel} ({label}). Applies live.", LogLevel.Ok);
                UpdateHeaderBadge();
                return true;
            }
            string msg = r.State == TuningResultKind.Offline ? $"Server offline · {_serverLabel}" : r.Message;
            SetTuningResultKind(msg + " · changes not saved", LogLevel.Error);
            return false;
        }
        catch (Exception ex)
        {
            SetTuningResultKind("Could not save tuning: " + ex.Message, LogLevel.Error);
            return false;
        }
        finally
        {
            _tuningBusy = false;
            TuningApplyButton.IsEnabled = true;
            TuningBusyBar.Visibility = Visibility.Collapsed;
        }
    }

    /// <summary>Called by Play: pushes unsaved tuning first; never blocks launching.</summary>
    private async Task PushTuningBeforePlayAsync()
    {
        if (!IsTuningDirty()) return;
        bool ok = await ApplyTuningAsync(fromPlay: true);
        if (!ok) SetStatus("Solo tuning changes were not saved to the server; launching anyway.", LogLevel.Warn);
    }

    private void TuningExpander_Toggled(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        ScheduleSave();
    }

    private static Brush Brush(string c) => (Brush)new BrushConverter().ConvertFromString(c)!;

    private void SetTuningResultKind(string text, LogLevel level)
    {
        TuningStatus.Text = text;
        TuningStatus.ToolTip = text;
        string c = level switch
        {
            LogLevel.Ok => "#4CC38A",
            LogLevel.Warn => "#E0A93B",
            LogLevel.Error => "#D9534F",
            _ => "#7E8998",
        };
        TuningDot.Fill = Brush(c);
    }
}
