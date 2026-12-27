using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;

namespace SoulwardenLauncher;

/// <summary>
/// Phase 5C / 5E / 6D tuning controls on the Solo Tuning &amp; Economy tab: Solo/Co-op scaling presets, expedition enemy
/// multipliers, death durability loss, and the six fast-travel / Azoth knobs. Saved together with the rest of the tuning.
/// </summary>
public partial class MainWindow
{
    private sealed record Phase56Field(string Name, Func<Slider> Slider, Func<TextBox> Input, double Min, double Max, string Suffix);

    private Phase56Field[] Phase56Fields => new[]
    {
        new Phase56Field("ExpHp", () => ExpHpSlider, () => ExpHpInput, 0.15, 2.0, "x"),
        new Phase56Field("ExpDmg", () => ExpDmgSlider, () => ExpDmgInput, 0.15, 2.0, "x"),
        new Phase56Field("DeathLoss", () => DeathLossSlider, () => DeathLossInput, 0, 50, "%"),
        new Phase56Field("FtBase", () => FtBaseSlider, () => FtBaseInput, 0, 500, ""),
        new Phase56Field("FtDist", () => FtDistSlider, () => FtDistInput, 0, 50, ""),
        new Phase56Field("FtLoad", () => FtLoadSlider, () => FtLoadInput, 0, 50, ""),
        new Phase56Field("FtMult", () => FtMultSlider, () => FtMultInput, 0, 5, "x"),
        new Phase56Field("ShrineRadius", () => ShrineRadiusSlider, () => ShrineRadiusInput, 5, 150, " m"),
    };

    private Slider[] Phase56Sliders => new[] { ExpHpSlider, ExpDmgSlider, DeathLossSlider, FtBaseSlider, FtDistSlider, FtLoadSlider, FtMultSlider, ShrineRadiusSlider };

    private static string FormatPhase56(double v, string suffix)
    {
        string s = Math.Round(v, 2).ToString("0.##", CultureInfo.InvariantCulture);
        if (suffix == "x" && !s.Contains('.')) s += ".0";
        return s + suffix;
    }

    private void UpdatePhase56Labels()
    {
        foreach (var f in Phase56Fields)
        {
            var input = f.Input();
            if (!input.IsKeyboardFocusWithin) input.Text = FormatPhase56(f.Slider().Value, f.Suffix);
        }
    }

    private void PopulatePhase56(SoloTuning t)
    {
        bool prev = _tuningSync;
        _tuningSync = true;
        try
        {
            ExpHpSlider.Value = Math.Clamp(t.ExpeditionHp, 0.15, 2.0);
            ExpDmgSlider.Value = Math.Clamp(t.ExpeditionDamage, 0.15, 2.0);
            DeathLossSlider.Value = Math.Clamp(t.DeathDurabilityLoss, 0, 50);
            FtBaseSlider.Value = Math.Clamp(t.FtBaseAzoth, 0, 500);
            FtDistSlider.Value = Math.Clamp(t.FtAzothPer100m, 0, 50);
            FtLoadSlider.Value = Math.Clamp(t.FtAzothPer10Load, 0, 50);
            FtMultSlider.Value = Math.Clamp(t.FtCostMultiplier, 0, 5);
            ShrineRadiusSlider.Value = Math.Clamp(t.ShrineRadius, 5, 150);
            RequireDiscoveredCheck.IsChecked = t.RequireDiscovered;
            UpdatePhase56Labels();
            SelectScalingRadio(SoloTuning.ClassifyScaling(ExpHpSlider.Value, ExpDmgSlider.Value));
        }
        finally { _tuningSync = prev; }
    }

    private void ReadPhase56Ui(SoloTuning t)
    {
        t.ExpeditionHp = ExpHpSlider.Value;
        t.ExpeditionDamage = ExpDmgSlider.Value;
        t.DeathDurabilityLoss = DeathLossSlider.Value;
        t.FtBaseAzoth = FtBaseSlider.Value;
        t.FtAzothPer100m = FtDistSlider.Value;
        t.FtAzothPer10Load = FtLoadSlider.Value;
        t.FtCostMultiplier = FtMultSlider.Value;
        t.ShrineRadius = ShrineRadiusSlider.Value;
        t.RequireDiscovered = RequireDiscoveredCheck.IsChecked == true;
        t.ScalingPreset = SoloTuning.ClassifyScaling(t.ExpeditionHp, t.ExpeditionDamage);
    }

    private void SelectScalingRadio(string preset)
    {
        ScaleSolo.IsChecked = preset == "solo";
        ScaleDuo.IsChecked = preset == "duo";
        ScaleTrio.IsChecked = preset == "trio";
        ScaleFull.IsChecked = preset == "full_group";
        ScaleCustom.IsChecked = preset is not ("solo" or "duo" or "trio" or "full_group");
    }

    private void ScalingPreset_Checked(object sender, RoutedEventArgs e)
    {
        if (_loading || _tuningSync) return;
        string preset = (sender as RadioButton)?.Tag as string ?? "custom";
        foreach (var (name, hp, dmg) in SoloTuning.ScalingPresets)
        {
            if (name != preset) continue;
            _tuningSync = true;
            try
            {
                ExpHpSlider.Value = hp;
                ExpDmgSlider.Value = dmg;
                UpdatePhase56Labels();
            }
            finally { _tuningSync = false; }
        }
        _tuningEdited = true;
        UpdateDirtyStatus();
    }

    private void Phase56Slider_Changed(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (!IsLoaded || _tuningSync) return;
        UpdatePhase56Labels();
        _tuningSync = true;
        try { SelectScalingRadio(SoloTuning.ClassifyScaling(ExpHpSlider.Value, ExpDmgSlider.Value)); }
        finally { _tuningSync = false; }
        _tuningEdited = true;
        UpdateDirtyStatus();
    }

    private void Phase56Check_Click(object sender, RoutedEventArgs e)
    {
        if (_loading || _tuningSync) return;
        _tuningEdited = true;
        UpdateDirtyStatus();
    }

    private void Phase56Input_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter && sender is TextBox tb)
        {
            CommitPhase56Input(tb);
            e.Handled = true;
        }
    }

    private void Phase56Input_Commit(object sender, RoutedEventArgs e)
    {
        if (sender is TextBox tb) CommitPhase56Input(tb);
    }

    /// <summary>Parses a typed value ("0.5", "0.5x", "10%", "30 m"), clamps it to the server range, and moves the slider.</summary>
    private void CommitPhase56Input(TextBox tb)
    {
        var f = Phase56Fields.FirstOrDefault(x => x.Name == (tb.Tag as string));
        if (f == null) return;
        string text = tb.Text.Trim().TrimEnd('x', 'X', '%', 'm', 'M', ' ').Replace(',', '.');
        if (!_adminEnabled || !double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out double v) || !double.IsFinite(v))
        {
            tb.Text = FormatPhase56(f.Slider().Value, f.Suffix);
            return;
        }
        v = Math.Clamp(v, f.Min, f.Max);
        var slider = f.Slider();
        if (Math.Abs(slider.Value - v) > 0.0001) slider.Value = v; // raises Phase56Slider_Changed
        tb.Text = FormatPhase56(slider.Value, f.Suffix);
    }

    private void SetPhase56Enabled(bool enabled)
    {
        foreach (var s in Phase56Sliders) s.IsEnabled = enabled;
        foreach (var f in Phase56Fields) f.Input().IsEnabled = enabled;
        foreach (var r in new[] { ScaleSolo, ScaleDuo, ScaleTrio, ScaleFull, ScaleCustom }) r.IsEnabled = enabled;
        RequireDiscoveredCheck.IsEnabled = enabled;
    }
}
