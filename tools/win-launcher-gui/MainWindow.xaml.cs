using System.IO;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;

namespace SoulwardenLauncher;

public partial class MainWindow : Window
{
    private readonly string _iniPath = Path.Combine(LaunchEngine.LauncherDir, "soulwarden.ini");
    private LauncherSettings _cfg = new();
    private bool _loading = true;
    private bool _launching;
    private readonly DispatcherTimer _poll = new() { Interval = TimeSpan.FromSeconds(8) };
    private readonly DispatcherTimer _saveDebounce = new() { Interval = TimeSpan.FromMilliseconds(600) };
    private CancellationTokenSource? _probeCts;
    private int _probeSeq;

    public MainWindow()
    {
        InitializeComponent();
        Loaded += MainWindow_Loaded;
        _poll.Tick += async (_, _) => await ProbeAsync();
        _saveDebounce.Tick += (_, _) => { _saveDebounce.Stop(); SaveSettings(); };
        InitTuning();
        InitBugReport();
    }

    private void MainWindow_Loaded(object sender, RoutedEventArgs e)
    {
        LoadSettings();
        _loading = false;
        _poll.Start();
        _ = ProbeAsync();
        TuningExpander_RefreshAdmin();
        _ = LoadTuningAsync();
    }

    private void LoadSettings()
    {
        try
        {
            var doc = IniDocument.Load(_iniPath);
            _cfg = LauncherSettings.FromIni(doc);
            if (!doc.Exists) SetStatus("soulwarden.ini not found beside the launcher; using defaults.", LogLevel.Warn);
        }
        catch (Exception ex)
        {
            SetStatus("Could not read soulwarden.ini: " + ex.Message, LogLevel.Error);
        }
        string host = _cfg.BackendHost;
        if (string.Equals(host, LaunchEngine.LanHost, StringComparison.OrdinalIgnoreCase)) LanRadio.IsChecked = true;
        else if (!string.IsNullOrEmpty(LaunchEngine.TailscaleHost) && string.Equals(host, LaunchEngine.TailscaleHost, StringComparison.OrdinalIgnoreCase)) TsRadio.IsChecked = true;
        else CustomRadio.IsChecked = true;
        HostBox.Text = host;
        HttpPortBox.Text = _cfg.HttpPort;
        DtlsPortBox.Text = _cfg.DtlsPort;
        NameBox.Text = _cfg.SteamName;
        SteamIdBox.Text = string.IsNullOrEmpty(_cfg.SteamId) ? "(built-in default)" : _cfg.SteamId;
        OverlayCheck.IsChecked = _cfg.EnableAdminOverlay;
        OptionsExpander.IsExpanded = _cfg.OptionsExpanded;
        TuningExpander.IsExpanded = _cfg.SoloTuningExpanded;
        UpdateHostEditable();
        UpdateFooter();
    }

    private void UpdateFooter()
    {
        string? gameDir = LaunchEngine.ResolveGameDir(LaunchEngine.LauncherDir, _cfg.GameDir);
        string game = gameDir == null ? "game folder not found" : "game: " + gameDir;
        string token = string.IsNullOrEmpty(_cfg.AdminToken) ? "AdminToken: not set" : "AdminToken: set";
        FooterInfo.Text = $"{game}   ·   config: {_iniPath}   ·   {token}   ·   CLI fallback: Play-Soulwarden.bat";
    }

    private void UpdateHostEditable()
    {
        bool custom = CustomRadio.IsChecked == true || (TsRadio.IsChecked == true && string.IsNullOrEmpty(LaunchEngine.TailscaleHost));
        HostBox.IsReadOnly = !custom;
        HostBox.Opacity = custom ? 1.0 : 0.75;
    }

    private void Conn_Checked(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        if (LanRadio.IsChecked == true) HostBox.Text = LaunchEngine.LanHost;
        else if (TsRadio.IsChecked == true && !string.IsNullOrEmpty(LaunchEngine.TailscaleHost)) HostBox.Text = LaunchEngine.TailscaleHost;
        UpdateHostEditable();
        if (CustomRadio.IsChecked == true || (TsRadio.IsChecked == true && string.IsNullOrEmpty(LaunchEngine.TailscaleHost))) HostBox.Focus();
        ScheduleSave();
        _ = ProbeAsync();
        _tuningEdited = false;
        ScheduleTuningLoad();
    }

    private void Field_Changed(object sender, System.Windows.Controls.TextChangedEventArgs e)
    {
        if (_loading) return;
        ScheduleSave();
        if (sender == HostBox || sender == HttpPortBox)
        {
            _poll.Stop();
            _poll.Start();
            _ = ProbeAsync();
            _tuningEdited = false;
            ScheduleTuningLoad();
        }
    }

    private void Overlay_Click(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        ScheduleSave();
    }

    private void Options_Toggled(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        ScheduleSave();
    }

    private void ScheduleSave()
    {
        _saveDebounce.Stop();
        _saveDebounce.Start();
    }

    private static bool ValidPort(string s, out int port) =>
        int.TryParse(s.Trim(), out port) && port >= 1 && port <= 65535;

    private static bool ValidHost(string s)
    {
        s = s.Trim();
        if (s.Length == 0 || s.Length > 253) return false;
        if (s.Contains("://") || s.Contains('/') || s.Contains('\\') || s.Any(char.IsWhiteSpace)) return false;
        return Uri.CheckHostName(s.Trim('[', ']')) != UriHostNameType.Unknown;
    }

    /// <summary>Collects UI values. Returns an error message if invalid.</summary>
    private string? Collect()
    {
        string host = HostBox.Text.Trim();
        if (!ValidHost(host)) return "Enter a valid server host (IP address or hostname, no http://).";
        if (!ValidPort(HttpPortBox.Text, out _)) return "HTTP port must be a number from 1 to 65535.";
        if (!ValidPort(DtlsPortBox.Text, out _)) return "DTLS port must be a number from 1 to 65535.";
        _cfg.BackendHost = host;
        _cfg.HttpPort = HttpPortBox.Text.Trim();
        _cfg.DtlsPort = DtlsPortBox.Text.Trim();
        _cfg.SteamName = NameBox.Text.Trim();
        _cfg.EnableAdminOverlay = OverlayCheck.IsChecked == true;
        _cfg.OptionsExpanded = OptionsExpander.IsExpanded;
        _cfg.SoloTuningExpanded = TuningExpander.IsExpanded;
        return null;
    }

    /// <summary>Writes UI settings to soulwarden.ini, preserving AdminToken, comments and unknown keys.</summary>
    private bool SaveSettings()
    {
        string? err = Collect();
        if (err != null) { SetStatus(err, LogLevel.Warn); return false; }
        try
        {
            var doc = IniDocument.Load(_iniPath);
            string? tokenBefore = doc.Get("AdminToken");
            doc.Set("BackendHost", _cfg.BackendHost);
            doc.Set("HttpPort", _cfg.HttpPort);
            doc.Set("DtlsPort", _cfg.DtlsPort);
            doc.Set("SteamName", _cfg.SteamName);
            doc.Set("EnableAdminOverlay", _cfg.EnableAdminOverlay ? "true" : "false");
            doc.Set("LauncherOptionsExpanded", _cfg.OptionsExpanded ? "true" : "false");
            doc.Set("LauncherSoloTuningExpanded", _cfg.SoloTuningExpanded ? "true" : "false");
            if (!string.Equals(doc.Get("AdminToken"), tokenBefore, StringComparison.Ordinal))
                throw new InvalidOperationException("refusing to change AdminToken");
            doc.SaveIfChanged();
            // Refresh token in case it was edited externally.
            _cfg.AdminToken = IniDocument.Load(_iniPath).Get("AdminToken")?.Trim() ?? "";
            UpdateFooter();
            return true;
        }
        catch (Exception ex)
        {
            SetStatus("Could not save soulwarden.ini: " + ex.Message, LogLevel.Error);
            return false;
        }
    }

    private async void PlayButton_Click(object sender, RoutedEventArgs e)
    {
        if (_launching) return;
        _saveDebounce.Stop();
        if (!SaveSettings()) return;
        _launching = true;
        PlayButton.IsEnabled = false;
        PlayButton.Content = "Launching…";
        try
        {
            bool tuningUnsaved = IsTuningDirty();
            if (tuningUnsaved) await PushTuningBeforePlayAsync();
            tuningUnsaved = tuningUnsaved && IsTuningDirty();
            var proc = await LaunchEngine.LaunchAsync(_cfg, SetStatus);
            if (proc != null)
            {
                if (tuningUnsaved)
                    SetStatus($"New World started (PID {proc.Id}) → {_cfg.BackendHost}:{_cfg.HttpPort}. Note: solo tuning changes were not saved to the server.", LogLevel.Warn);
                else
                    SetStatus($"New World started (PID {proc.Id}) → {_cfg.BackendHost}:{_cfg.HttpPort}. Have fun!", LogLevel.Ok);
            }
            else if (tuningUnsaved)
            {
                SetStatus(StatusLine.Text + "  ·  Solo tuning changes were not saved to the server.", LogLevel.Warn);
            }
        }
        catch (Exception ex)
        {
            SetStatus("Launch failed: " + ex.Message, LogLevel.Error);
        }
        finally
        {
            _launching = false;
            PlayButton.IsEnabled = true;
            PlayButton.Content = "▶  Play Soulwarden";
        }
    }

    private void RefreshButton_Click(object sender, RoutedEventArgs e)
    {
        _ = ProbeAsync();
        _ = LoadTuningAsync();
    }

    private async Task ProbeAsync()
    {
        string host = HostBox.Text.Trim();
        string port = HttpPortBox.Text.Trim();
        if (!ValidHost(host) || !ValidPort(port, out _))
        {
            SetBadge("Invalid host or port", "#C9553D", "#3A1F1A");
            SetOrbBreathing(false);
            return;
        }
        int seq = ++_probeSeq;
        _probeCts?.Cancel();
        _probeCts = new CancellationTokenSource();
        if (BadgeText.Text == "Checking server…") { }
        ProbeResult r;
        try { r = await LaunchEngine.ProbeAsync(host, port, _probeCts.Token); }
        catch (OperationCanceledException) { return; }
        if (seq != _probeSeq) return;
        string where = string.Equals(host, LaunchEngine.LanHost) ? "LAN" :
                       (!string.IsNullOrEmpty(LaunchEngine.TailscaleHost) && string.Equals(host, LaunchEngine.TailscaleHost)) ? "Tailscale" : host;
        if (r.AllOk) SetBadge($"Server online · {where}", "#4CC38A", "#142A20");
        else if (r.HealthOk || r.CaOk) SetBadge($"Server partial · {where}", "#E0A93B", "#2E2614");
        else SetBadge($"Server offline · {where}", "#D9534F", "#301A1A");
        SetOrbBreathing(r.AllOk);
        Badge.ToolTip = r.AllOk ? $"http://{host}:{port}/healthz OK · TLS CA verified" : r.Detail;
    }

    private bool _orbBreathing;

    /// <summary>Breathing pulse on the Online status orb; static when partial/offline/checking.</summary>
    private void SetOrbBreathing(bool online)
    {
        if (online == _orbBreathing) return;
        _orbBreathing = online;
        var sb = (System.Windows.Media.Animation.Storyboard)FindResource("OrbBreathStoryboard");
        if (online)
        {
            BadgeHalo.Fill = (Brush)new BrushConverter().ConvertFromString("#4CC38A")!;
            sb.Begin(this, true);
        }
        else
        {
            sb.Stop(this);
            BadgeHalo.BeginAnimation(OpacityProperty, null);
            BadgeHalo.Opacity = 0;
            BadgeDot.BeginAnimation(OpacityProperty, null);
            BadgeDot.Opacity = 1;
            BadgeHaloScale.BeginAnimation(System.Windows.Media.ScaleTransform.ScaleXProperty, null);
            BadgeHaloScale.BeginAnimation(System.Windows.Media.ScaleTransform.ScaleYProperty, null);
            BadgeHaloScale.ScaleX = 1;
            BadgeHaloScale.ScaleY = 1;
        }
    }

    private void SetBadge(string text, string dot, string bg)
    {
        BadgeText.Text = text;
        BadgeDot.Fill = (Brush)new BrushConverter().ConvertFromString(dot)!;
        Badge.Background = (Brush)new BrushConverter().ConvertFromString(bg)!;
    }

    private void SetStatus(string text, LogLevel level)
    {
        StatusLine.Text = text;
        StatusLine.ToolTip = text;
        string c = level switch
        {
            LogLevel.Ok => "#4CC38A",
            LogLevel.Warn => "#E0A93B",
            LogLevel.Error => "#D9534F",
            _ => "#7E8998",
        };
        LogDot.Fill = (Brush)new BrushConverter().ConvertFromString(c)!;
        StatusDetail.Text = DateTime.Now.ToString("h:mm:ss tt") + "  ·  " + level.ToString();
    }

    private void Window_Closing(object? sender, System.ComponentModel.CancelEventArgs e)
    {
        _saveDebounce.Stop();
        if (!_loading) SaveSettings();
    }

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);

    private void Window_SourceInitialized(object? sender, EventArgs e)
    {
        try
        {
            var hwnd = new WindowInteropHelper(this).Handle;
            int on = 1;
            DwmSetWindowAttribute(hwnd, 20, ref on, sizeof(int)); // immersive dark title bar
            int round = 2;
            DwmSetWindowAttribute(hwnd, 33, ref round, sizeof(int)); // rounded corners
            int caption = 0x001B140F; // COLORREF of #0F141B
            DwmSetWindowAttribute(hwnd, 35, ref caption, sizeof(int));
            int text = 0x00D8E1E6;
            DwmSetWindowAttribute(hwnd, 36, ref text, sizeof(int));
        }
        catch { }
    }
}
