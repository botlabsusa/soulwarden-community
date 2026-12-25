using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;

namespace SoulwardenGuestLauncher;

public partial class MainWindow : Window
{
    private readonly string _iniPath = Path.Combine(LaunchEngine.LauncherDir, "soulwarden.ini");
    private GuestSettings _cfg = new();
    private bool _loading = true;
    private bool _launching;
    private bool _busySync;
    private bool _busyAssemble;
    private bool _autoExpandedSetupOnce;

    private ClientManifest? _manifest;
    private GuestSession? _session;
    private SteamDepotScan? _depotScan;
    private bool _orbBreathing;
    private bool _clientReady;
    private int _setupStep = 1;
    private string? _customDepotDir;

    private readonly DispatcherTimer _poll = new() { Interval = TimeSpan.FromSeconds(12) };
    private readonly DispatcherTimer _saveDebounce = new() { Interval = TimeSpan.FromMilliseconds(600) };
    private CancellationTokenSource? _refreshCts;
    private readonly StringBuilder _log = new();

    private static readonly Brush Green = new SolidColorBrush(Color.FromRgb(0x4C, 0xC3, 0x7A));
    private static readonly Brush Amber = new SolidColorBrush(Color.FromRgb(0xE0, 0xA8, 0x3A));
    private static readonly Brush Red = new SolidColorBrush(Color.FromRgb(0xE0, 0x5A, 0x4F));
    private static readonly Brush Grey = new SolidColorBrush(Color.FromRgb(0x5F, 0x6B, 0x7A));

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);

    public MainWindow()
    {
        InitializeComponent();
        Loaded += MainWindow_Loaded;
        _poll.Tick += async (_, _) => await RefreshAllAsync(isBackgroundPoll: true);
        _saveDebounce.Tick += (_, _) => { _saveDebounce.Stop(); SaveSettings(); };
    }

    private void Window_SourceInitialized(object? sender, EventArgs e)
    {
        try
        {
            var hwnd = new WindowInteropHelper(this).Handle;
            int on = 1;
            DwmSetWindowAttribute(hwnd, 20, ref on, sizeof(int));
            int round = 2;
            DwmSetWindowAttribute(hwnd, 33, ref round, sizeof(int));
            int caption = 0x001B140F;
            DwmSetWindowAttribute(hwnd, 35, ref caption, sizeof(int));
            int text = 0x00D8E1E6;
            DwmSetWindowAttribute(hwnd, 36, ref text, sizeof(int));
        }
        catch { }
    }

    private void MainWindow_Loaded(object sender, RoutedEventArgs e)
    {
        LoadSettings();
        _loading = false;
        _poll.Start();
        _ = RefreshAllAsync(isBackgroundPoll: false);
    }

    private void LoadSettings()
    {
        try
        {
            var doc = IniDocument.Load(_iniPath);
            _cfg = GuestSettings.FromIni(doc);
            if (!doc.Exists) AppendLog("No saved settings yet; using Tailscale defaults.", LogLevel.Info);
            bool hadSteamId = GuestConfig.IsValidUniqueGuestSteamId(_cfg.SteamId);
            LaunchEngine.EnsureGuestSteamId(_cfg, LaunchEngine.LauncherDir);
            if (!hadSteamId || !doc.Exists)
            {
                GuestConfig.WriteGuestIni(_iniPath, _cfg, includeLauncherKeys: true);
                AppendLog("Guest SteamId ready: " + _cfg.SteamId, LogLevel.Info);
            }
        }
        catch (Exception ex)
        {
            AppendLog("Could not read soulwarden.ini: " + ex.Message, LogLevel.Error);
        }

        string host = _cfg.BackendHost;
        if (!string.IsNullOrEmpty(LaunchEngine.TailscaleHost) && string.Equals(host, LaunchEngine.TailscaleHost, StringComparison.OrdinalIgnoreCase)) TsRadio.IsChecked = true;
        else if (string.Equals(host, LaunchEngine.LanHost, StringComparison.OrdinalIgnoreCase)) LanRadio.IsChecked = true;
        else CustomRadio.IsChecked = true;

        HostBox.Text = host;
        HttpPortBox.Text = _cfg.HttpPort;
        DtlsPortBox.Text = _cfg.DtlsPort;
        NameBox.Text = _cfg.SteamName;
        UsernameBox.Text = _cfg.LastUsername;
        FolderExpander.IsExpanded = _cfg.FolderExpanded;

        string defaultTarget = !string.IsNullOrWhiteSpace(_cfg.GameDir)
            ? _cfg.GameDir
            : (LaunchEngine.ResolveGameDir(LaunchEngine.LauncherDir, "") ?? @"C:\Games\Soulwarden");
        TargetInstallDirBox.Text = defaultTarget;

        UpdateHostEditable();
        UpdateGameFolder();
        UpdateAuthUi();
    }

    private void UpdateGameFolder()
    {
        string? gameDir = LaunchEngine.ResolveGameDir(LaunchEngine.LauncherDir, _cfg.GameDir);
        bool ok = gameDir != null && LaunchEngine.HasGame(gameDir);
        GameDirBox.Text = gameDir ?? "";
        if (ok)
        {
            GameDirStatus.Text = "Found Bin64\\NewWorld.exe in " + gameDir;
            GameDirStatus.Foreground = Green;
            FolderSummary.Text = gameDir;
            if (string.IsNullOrWhiteSpace(TargetInstallDirBox.Text))
                TargetInstallDirBox.Text = gameDir!;
        }
        else
        {
            GameDirStatus.Text = gameDir == null
                ? "Game folder not found. Use First-Time Setup above or click Browse."
                : "Bin64\\NewWorld.exe was not found in " + gameDir;
            GameDirStatus.Foreground = Amber;
            FolderSummary.Text = "not found - use First-Time Setup or Browse";
        }
        FooterInfo.Text = (ok ? "Game: " + gameDir : "Game folder not found") + "   ·   settings: " + _iniPath;
    }

    private void UpdateHostEditable()
    {
        bool custom = CustomRadio.IsChecked == true || (TsRadio.IsChecked == true && string.IsNullOrEmpty(LaunchEngine.TailscaleHost));
        HostBox.IsReadOnly = !custom;
        HostBox.Opacity = custom ? 1.0 : 0.75;
        HttpPortBox.IsReadOnly = !custom;
        DtlsPortBox.IsReadOnly = !custom;
        HttpPortBox.Opacity = custom ? 1.0 : 0.75;
        DtlsPortBox.Opacity = custom ? 1.0 : 0.75;
    }

    private void Conn_Checked(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        if (LanRadio.IsChecked == true)
        {
            HostBox.Text = LaunchEngine.LanHost;
            ResetPorts();
        }
        else if (TsRadio.IsChecked == true)
        {
            if (!string.IsNullOrEmpty(LaunchEngine.TailscaleHost)) HostBox.Text = LaunchEngine.TailscaleHost;
            else if (string.Equals(HostBox.Text.Trim(), LaunchEngine.LanHost, StringComparison.OrdinalIgnoreCase)) HostBox.Text = "";
            ResetPorts();
        }
        UpdateHostEditable();
        if (CustomRadio.IsChecked == true || (TsRadio.IsChecked == true && string.IsNullOrEmpty(LaunchEngine.TailscaleHost))) HostBox.Focus();
        ScheduleSave();
        _ = RefreshAllAsync(isBackgroundPoll: false);
    }

    private void ResetPorts()
    {
        if (string.IsNullOrWhiteSpace(HttpPortBox.Text)) HttpPortBox.Text = "32200";
        if (string.IsNullOrWhiteSpace(DtlsPortBox.Text)) DtlsPortBox.Text = "32210";
    }

    private void Field_Changed(object sender, System.Windows.Controls.TextChangedEventArgs e)
    {
        if (_loading) return;
        ScheduleSave();
        if (sender == HostBox || sender == HttpPortBox)
        {
            _poll.Stop();
            _poll.Start();
            _ = RefreshAllAsync(isBackgroundPoll: true);
        }
    }

    private void ScheduleSave()
    {
        _saveDebounce.Stop();
        _saveDebounce.Start();
    }

    private void Folder_Toggled(object sender, RoutedEventArgs e)
    {
        if (_loading) return;
        ScheduleSave();
    }

    private void CollectSettings()
    {
        _cfg.BackendHost = string.IsNullOrWhiteSpace(HostBox.Text) ? LaunchEngine.TailscaleHost : HostBox.Text.Trim();
        _cfg.HttpPort = string.IsNullOrWhiteSpace(HttpPortBox.Text) ? "32200" : HttpPortBox.Text.Trim();
        _cfg.DtlsPort = string.IsNullOrWhiteSpace(DtlsPortBox.Text) ? "32210" : DtlsPortBox.Text.Trim();
        _cfg.SteamName = GuestConfig.CleanPlayerName(NameBox.Text);
        _cfg.FolderExpanded = FolderExpander.IsExpanded;
        if (!string.IsNullOrWhiteSpace(UsernameBox.Text))
            _cfg.LastUsername = UsernameBox.Text.Trim();
    }

    private void SaveSettings()
    {
        try
        {
            CollectSettings();
            GuestConfig.WriteGuestIni(_iniPath, _cfg, includeLauncherKeys: true);
        }
        catch (Exception ex)
        {
            AppendLog("Could not save soulwarden.ini: " + ex.Message, LogLevel.Warn);
        }
    }

    private void Window_Closing(object? sender, System.ComponentModel.CancelEventArgs e)
    {
        _saveDebounce.Stop();
        SaveSettings();
    }

    private void SetupToggleButton_Click(object sender, RoutedEventArgs e)
    {
        SetupExpander.IsExpanded = !SetupExpander.IsExpanded;
    }

    private async void RefreshButton_Click(object sender, RoutedEventArgs e)
    {
        await RefreshAllAsync(isBackgroundPoll: false);
    }

    private async Task RefreshAllAsync(bool isBackgroundPoll)
    {
        _refreshCts?.Cancel();
        var cts = new CancellationTokenSource();
        _refreshCts = cts;

        string host = string.IsNullOrWhiteSpace(HostBox.Text) ? LaunchEngine.TailscaleHost : HostBox.Text.Trim();
        string port = string.IsNullOrWhiteSpace(HttpPortBox.Text) ? "32200" : HttpPortBox.Text.Trim();

        if (!isBackgroundPoll)
        {
            StatusDot.Fill = Amber;
            StatusText.Text = "Checking server…";
            StatusDetail.Text = $"{GuestApiClient.BuildBaseUrl(host, port)}/v1/tls/ca.pem";
        }

        // 1. Run CA probe, manifest fetch, and Steam depot scan in parallel.
        var probeTask = LaunchEngine.ProbeAsync(host, port, cts.Token);
        var manifestTask = GuestApiClient.FetchManifestAsync(host, port, cts.Token);
        var depotTask = Task.Run(() => SteamDepotAssistant.ScanSteamDepots(_customDepotDir), cts.Token);

        ProbeResult probe;
        ManifestFetchResult manifestRes;
        SteamDepotScan depotScan;
        try
        {
            await Task.WhenAll(probeTask, manifestTask, depotTask);
            probe = probeTask.Result;
            manifestRes = manifestTask.Result;
            depotScan = depotTask.Result;
        }
        catch (OperationCanceledException)
        {
            return;
        }
        if (cts.IsCancellationRequested) return;

        _depotScan = depotScan;
        if (manifestRes.Ok && manifestRes.Manifest != null)
            _manifest = manifestRes.Manifest;

        // 2. If signed in, verify session is still valid on background refresh.
        if (_session != null && probe.CaOk)
        {
            bool stillValid = await GuestApiClient.CheckMeAsync(host, port, _session.SessionToken, cts.Token);
            if (!stillValid && !cts.IsCancellationRequested)
            {
                _session = null;
                UpdateAuthUi();
                AppendLog("Guest session expired. Please sign in again.", LogLevel.Warn);
            }
        }
        if (cts.IsCancellationRequested) return;

        // 3. Update Server & Sign-In pill + Auth policy badge.
        bool reqAuth = _manifest?.RequireGuestAuth == true;
        AuthPolicyText.Text = reqAuth ? "Required by server" : "Optional · Guest Mode allowed";
        AuthPolicyText.Foreground = reqAuth ? Amber : new SolidColorBrush(Color.FromRgb(0xAE, 0xB8, 0xC6));

        if (probe.CaOk)
        {
            if (reqAuth && _session == null)
            {
                StatusDot.Fill = Amber;
                StatusText.Text = $"Online ({probe.LatencyMs} ms) · Sign-in required";
            }
            else if (_session != null)
            {
                StatusDot.Fill = Green;
                StatusText.Text = $"Online ({probe.LatencyMs} ms) · Signed in";
            }
            else
            {
                StatusDot.Fill = Green;
                StatusText.Text = $"Online ({probe.LatencyMs} ms) · Guest Mode";
            }
            StatusDetail.Text = _manifest != null
                ? $"{host}:{port} · server {_manifest.ServerVersion} (build {_manifest.RequiredClientBuild})"
                : $"{host}:{port} · TLS CA verified";
            ManifestSummary.Text = _manifest != null
                ? $"Server {_manifest.ServerVersion} · requires build {_manifest.RequiredClientBuild} · schema v{_manifest.SchemaVersion}"
                : $"Server online at {host}:{port} (manifest unavailable)";
        }
        else
        {
            StatusDot.Fill = Red;
            StatusText.Text = "Offline";
            StatusDetail.Text = $"{host}:{port} · {probe.Detail}";
            ManifestSummary.Text = $"Cannot reach {host}:{port} — check Tailscale and click Verify & Sync";
        }
        SetOrbBreathing(probe.CaOk);

        // 4. Update Steam Depot Cache pill & Setup Assistant scan summary.
        UpdateDepotUi(depotScan);

        // 5. Inspect Client Build (22469132), Hook (steam_api64.dll), and Launcher self-update.
        await UpdateClientAndPatchPillsAsync(cts.Token);
    }

    private void UpdateDepotUi(SteamDepotScan scan)
    {
        UpdateSetupStepper();
        DepotFolderBox.Text = scan.ContentRoot ?? "";
        if (scan.BothReady)
        {
            DepotDot.Fill = Green;
            DepotStatusText.Text = "Depots ready to assemble";
            DepotDetailText.Text = $"depot_1063731 ({scan.Depot1Files} files) + depot_1063732 ({scan.Depot2Files} files)";
            DepotScanSummary.Text = $"Found both build 22469132 depots in {scan.ContentRoot} (depot_1063731: {scan.Depot1Files} files, depot_1063732: {scan.Depot2Files} files). Ready to assemble!";
            DepotScanSummary.Foreground = Green;
        }
        else if (scan.SteamFound)
        {
            bool partial = scan.Depot1Found || scan.Depot2Found;
            DepotDot.Fill = partial ? Amber : Grey;
            DepotStatusText.Text = partial ? "Partial depot download" : "Steam found · depots not downloaded";
            DepotDetailText.Text = $"1063731: {(scan.Depot1Found ? scan.Depot1Files + " files" : "missing")} · 1063732: {(scan.Depot2Found ? scan.Depot2Files + " files" : "missing")}";
            DepotScanSummary.Text = $"Steam detected at {scan.SteamRoot}. Depot 1063731: {(scan.Depot1Found ? "found (" + scan.Depot1Files + " files)" : "missing")} · Depot 1063732: {(scan.Depot2Found ? "found (" + scan.Depot2Files + " files)" : "missing")}.";
            DepotScanSummary.Foreground = partial ? Amber : new SolidColorBrush(Color.FromRgb(0x8D, 0x98, 0xA8));
        }
        else
        {
            DepotDot.Fill = Grey;
            DepotStatusText.Text = "Steam not detected";
            DepotDetailText.Text = "Install Steam or click Browse Depot Folder…";
            DepotScanSummary.Text = "Steam install not auto-detected. Install Steam (or pick an existing depot folder with Browse Depot Folder…).";
            DepotScanSummary.Foreground = new SolidColorBrush(Color.FromRgb(0x8D, 0x98, 0xA8));
        }
    }

    private async Task UpdateClientAndPatchPillsAsync(CancellationToken ct)
    {
        UpdateGameFolder();
        string? gameDir = LaunchEngine.ResolveGameDir(LaunchEngine.LauncherDir, _cfg.GameDir);
        string expectedExeSha = _manifest?.RequiredExeSha256 ?? LaunchEngine.ExpectedExeHash;
        bool clientReady = false;
        _clientReady = false;

        if (gameDir != null && LaunchEngine.HasGame(gameDir))
        {
            string exePath = Path.Combine(gameDir, "Bin64", "NewWorld.exe");
            bool hasAssets = Directory.Exists(Path.Combine(gameDir, "assets"));
            string exeHash = await LaunchEngine.CachedSha256Async(exePath);
            if (ct.IsCancellationRequested) return;

            bool exeOk = string.Equals(exeHash, expectedExeSha, StringComparison.OrdinalIgnoreCase);
            clientReady = exeOk && hasAssets;

            if (clientReady)
            {
                ClientDot.Fill = Green;
                ClientStatusText.Text = "Verified · Build 22469132";
                ClientDetailText.Text = $"NewWorld.exe SHA-256 OK + assets\\ found";
            }
            else if (exeOk && !hasAssets)
            {
                ClientDot.Fill = Amber;
                ClientStatusText.Text = "NewWorld.exe OK · assets\\ missing";
                ClientDetailText.Text = "Run First-Time Setup to assemble both depots";
            }
            else
            {
                ClientDot.Fill = Red;
                ClientStatusText.Text = "Build hash mismatch";
                ClientDetailText.Text = $"Expected 22469132 ({expectedExeSha[..10]}…)";
            }
        }
        else
        {
            ClientDot.Fill = Amber;
            ClientStatusText.Text = "Not installed yet";
            ClientDetailText.Text = "Use First-Time Setup below or Browse";
        }

        _clientReady = clientReady;

        // Auto-expand First-Time Setup once on startup if build 22469132 isn't ready yet.
        if (!_autoExpandedSetupOnce)
        {
            _autoExpandedSetupOnce = true;
            if (!clientReady)
                SetupExpander.IsExpanded = true;
        }

        // Check Soulwarden Hook (steam_api64.dll) against manifest.
        PatchFileInfo? hookManifest = _manifest?.FindFile("steam_api64.dll");
        string? hookPath = gameDir != null ? Path.Combine(gameDir, "Bin64", "steam_api64.dll") : null;
        string? localHookHash = (hookPath != null && File.Exists(hookPath))
            ? await LaunchEngine.CachedSha256Async(hookPath)
            : null;
        if (ct.IsCancellationRequested) return;

        bool hookNeedsUpdate = false;
        if (hookManifest != null)
        {
            if (localHookHash != null && string.Equals(localHookHash, hookManifest.Sha256, StringComparison.OrdinalIgnoreCase))
            {
                HookDot.Fill = Green;
                HookStatusText.Text = "Up to date";
                HookDetailText.Text = $"SHA-256 {localHookHash[..12]}… matches server";
            }
            else
            {
                hookNeedsUpdate = true;
                HookDot.Fill = Amber;
                HookStatusText.Text = localHookHash == null ? "Not installed · Update ready" : "Update available";
                HookDetailText.Text = $"Server hook {hookManifest.SizeBytes / 1024} KB · click Update Hook";
            }
        }
        else if (localHookHash != null)
        {
            HookDot.Fill = Green;
            HookStatusText.Text = "Present in Bin64";
            HookDetailText.Text = $"SHA-256 {localHookHash[..12]}… (offline check)";
        }
        else
        {
            HookDot.Fill = Grey;
            HookStatusText.Text = "Not installed";
            HookDetailText.Text = "Connect to server and click Verify & Sync";
        }
        UpdateHookButton.Visibility = (hookNeedsUpdate && hookManifest != null && gameDir != null)
            ? Visibility.Visible
            : Visibility.Collapsed;

        // Check running SoulwardenGuestLauncher.exe against manifest.
        PatchFileInfo? launcherManifest = _manifest?.FindFile("SoulwardenGuestLauncher.exe");
        bool launcherNeedsUpdate = false;
        string? selfExe = Environment.ProcessPath;
        if (launcherManifest != null && !string.IsNullOrEmpty(selfExe) && File.Exists(selfExe) &&
            selfExe.EndsWith(".exe", StringComparison.OrdinalIgnoreCase))
        {
            string selfHash = await LaunchEngine.CachedSha256Async(selfExe);
            if (ct.IsCancellationRequested) return;
            if (!string.Equals(selfHash, launcherManifest.Sha256, StringComparison.OrdinalIgnoreCase))
                launcherNeedsUpdate = true;
        }
        UpdateLauncherButton.Visibility = launcherNeedsUpdate ? Visibility.Visible : Visibility.Collapsed;

        if (!clientReady)
            StatusLine.Text = "Client build 22469132 not ready — use First-Time Setup or Browse.";
        else if (hookNeedsUpdate)
            StatusLine.Text = "A Soulwarden hook update is available — click Update Hook.";
        else if (launcherNeedsUpdate)
            StatusLine.Text = "A newer SoulwardenGuestLauncher.exe is available — click Update Launcher.";
        else if (_manifest?.RequireGuestAuth == true && _session == null)
            StatusLine.Text = "Server requires Guest Sign In before playing.";
        else
            StatusLine.Text = "Ready to play Soulwarden.";
        UpdateSetupStepper();
    }

    // ─── Guest Sign In / Sign Out ──────────────────────────────────────────────

    private void UpdateAuthUi()
    {
        if (_session != null)
        {
            SignInFormPanel.Visibility = Visibility.Collapsed;
            SignedInPanel.Visibility = Visibility.Visible;
            SignedInHeadline.Text = $"Signed in as {_session.DisplayName} (@{_session.Username})";
            SignedInSubline.Text = $"Assigned SteamID64: {_session.SteamId}  ·  Session token active";
            NameBox.Text = _session.DisplayName;
        }
        else
        {
            SignInFormPanel.Visibility = Visibility.Visible;
            SignedInPanel.Visibility = Visibility.Collapsed;
        }
    }

    private void PasswordBox_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter) SignInButton_Click(sender, e);
    }

    private async void SignInButton_Click(object sender, RoutedEventArgs e)
    {
        string user = UsernameBox.Text.Trim();
        string pass = PasswordBox.Password;
        if (string.IsNullOrEmpty(user) || string.IsNullOrEmpty(pass))
        {
            AuthFeedbackText.Text = "Enter both your guest username and password.";
            AuthFeedbackText.Foreground = Amber;
            return;
        }

        SignInButton.IsEnabled = false;
        SignInButton.Content = "Signing in…";
        AuthFeedbackText.Text = "Authenticating with Soulwarden server…";
        AuthFeedbackText.Foreground = new SolidColorBrush(Color.FromRgb(0x8D, 0x98, 0xA8));

        try
        {
            string host = string.IsNullOrWhiteSpace(HostBox.Text) ? LaunchEngine.TailscaleHost : HostBox.Text.Trim();
            string port = string.IsNullOrWhiteSpace(HttpPortBox.Text) ? "32200" : HttpPortBox.Text.Trim();
            var res = await GuestApiClient.LoginAsync(host, port, user, pass);
            PasswordBox.Clear(); // Never keep plaintext password in UI or disk.

            if (!res.Ok || res.Session == null)
            {
                AuthFeedbackText.Text = res.Error;
                AuthFeedbackText.Foreground = Red;
                AppendLog("Guest sign-in failed: " + res.Error, LogLevel.Warn);
                return;
            }

            _session = res.Session;
            _cfg.LastUsername = _session.Username;
            _cfg.SteamId = _session.SteamId;
            _cfg.SteamName = _session.DisplayName;
            SaveSettings();
            UpdateAuthUi();
            AppendLog($"Signed in as {_session.DisplayName} (@{_session.Username}, SteamID {_session.SteamId}).", LogLevel.Ok);
            await RefreshAllAsync(isBackgroundPoll: true);
        }
        finally
        {
            SignInButton.IsEnabled = true;
            SignInButton.Content = "Sign In";
        }
    }

    private async void SignOutButton_Click(object sender, RoutedEventArgs e)
    {
        var tok = _session?.SessionToken;
        _session = null;
        UpdateAuthUi();
        AuthFeedbackText.Text = "Signed out.";
        AuthFeedbackText.Foreground = new SolidColorBrush(Color.FromRgb(0x8D, 0x98, 0xA8));
        if (!string.IsNullOrEmpty(tok))
        {
            string host = string.IsNullOrWhiteSpace(HostBox.Text) ? LaunchEngine.TailscaleHost : HostBox.Text.Trim();
            string port = string.IsNullOrWhiteSpace(HttpPortBox.Text) ? "32200" : HttpPortBox.Text.Trim();
            await GuestApiClient.LogoutAsync(host, port, tok);
        }
        AppendLog("Signed out of guest session.", LogLevel.Info);
        await RefreshAllAsync(isBackgroundPoll: true);
    }

    // ─── Auto-Patcher (Hook & Launcher Self-Update) ────────────────────────────

    private async void UpdateHookButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busySync) return;
        PatchFileInfo? hookInfo = _manifest?.FindFile("steam_api64.dll");
        string? gameDir = LaunchEngine.ResolveGameDir(LaunchEngine.LauncherDir, _cfg.GameDir);
        if (hookInfo == null || gameDir == null)
        {
            AppendLog("Select your game folder and connect to the server before updating the hook.", LogLevel.Warn);
            return;
        }

        _busySync = true;
        UpdateHookButton.IsEnabled = false;
        SyncProgressBar.Visibility = Visibility.Visible;
        SyncProgressBar.Value = 0;

        try
        {
            string host = string.IsNullOrWhiteSpace(HostBox.Text) ? LaunchEngine.TailscaleHost : HostBox.Text.Trim();
            string port = string.IsNullOrWhiteSpace(HttpPortBox.Text) ? "32200" : HttpPortBox.Text.Trim();
            string target = Path.Combine(gameDir, "Bin64", "steam_api64.dll");
            var prog = new Progress<double>(p => SyncProgressBar.Value = p * 100.0);
            AppendLog("Downloading verified steam_api64.dll from server…", LogLevel.Info);

            var res = await GuestApiClient.DownloadVerifiedAsync(host, port, hookInfo, target, backupOriginalOnce: true, prog);
            AppendLog(res.Detail, res.Ok ? LogLevel.Ok : LogLevel.Error);
            await RefreshAllAsync(isBackgroundPoll: true);
        }
        finally
        {
            _busySync = false;
            UpdateHookButton.IsEnabled = true;
            SyncProgressBar.Visibility = Visibility.Collapsed;
        }
    }

    private async void UpdateLauncherButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busySync) return;
        PatchFileInfo? launcherInfo = _manifest?.FindFile("SoulwardenGuestLauncher.exe");
        string? selfExe = Environment.ProcessPath;
        if (launcherInfo == null || string.IsNullOrEmpty(selfExe) || !selfExe.EndsWith(".exe", StringComparison.OrdinalIgnoreCase))
            return;

        _busySync = true;
        UpdateLauncherButton.IsEnabled = false;
        SyncProgressBar.Visibility = Visibility.Visible;
        SyncProgressBar.Value = 0;

        try
        {
            string host = string.IsNullOrWhiteSpace(HostBox.Text) ? LaunchEngine.TailscaleHost : HostBox.Text.Trim();
            string port = string.IsNullOrWhiteSpace(HttpPortBox.Text) ? "32200" : HttpPortBox.Text.Trim();
            string stagedNew = selfExe + ".new";
            var prog = new Progress<double>(p => SyncProgressBar.Value = p * 100.0);
            AppendLog("Downloading verified SoulwardenGuestLauncher.exe update…", LogLevel.Info);

            var res = await GuestApiClient.DownloadVerifiedAsync(host, port, launcherInfo, stagedNew, backupOriginalOnce: false, prog);
            if (!res.Ok)
            {
                AppendLog(res.Detail, LogLevel.Error);
                return;
            }

            AppendLog("Update verified! Restarting SoulwardenGuestLauncher.exe…", LogLevel.Ok);
            string bat = GuestApiClient.ScheduleLauncherSelfSwap(selfExe, stagedNew);
            Process.Start(new ProcessStartInfo
            {
                FileName = "cmd.exe",
                Arguments = $"/C \"{bat}\"",
                WindowStyle = ProcessWindowStyle.Hidden,
                CreateNoWindow = true,
                UseShellExecute = false,
            });
            Application.Current.Shutdown(0);
        }
        finally
        {
            _busySync = false;
            UpdateLauncherButton.IsEnabled = true;
            SyncProgressBar.Visibility = Visibility.Collapsed;
        }
    }

    // ─── First-Time Steam Depot Setup Assistant ────────────────────────────────


    /// <summary>Subtle breathing pulse on the server status orb while Online; static otherwise.</summary>
    private void SetOrbBreathing(bool online)
    {
        if (online == _orbBreathing) return;
        _orbBreathing = online;
        var sb = (System.Windows.Media.Animation.Storyboard)FindResource("OrbBreathStoryboard");
        if (online)
        {
            sb.Begin(this, true);
        }
        else
        {
            sb.Stop(this);
            StatusHalo.BeginAnimation(OpacityProperty, null);
            StatusHalo.Opacity = 0;
            StatusDot.BeginAnimation(OpacityProperty, null);
            StatusDot.Opacity = 1;
            StatusHaloScale.BeginAnimation(System.Windows.Media.ScaleTransform.ScaleXProperty, null);
            StatusHaloScale.BeginAnimation(System.Windows.Media.ScaleTransform.ScaleYProperty, null);
            StatusHaloScale.ScaleX = 1;
            StatusHaloScale.ScaleY = 1;
        }
    }

    /// <summary>Highlights the active First-Time Setup step with a 220 ms border color transition.</summary>
    private void UpdateSetupStepper()
    {
        bool depotsReady = _depotScan?.BothReady == true;
        int active = _clientReady ? 0 : depotsReady ? 3 : _setupStep;
        PaintStep(Step1Border, _clientReady ? "#2F5D45" : active == 1 ? "#D4A44C" : "#263140");
        PaintStep(Step2Border, _clientReady ? "#2F5D45" : active == 2 ? "#D4A44C" : depotsReady ? "#2F5D45" : "#263140");
        PaintStep(Step3Border, _clientReady ? "#4CC38A" : active == 3 ? "#D4A44C" : "#263140");
    }

    private static void PaintStep(System.Windows.Controls.Border step, string hex)
    {
        var target = (System.Windows.Media.Color)System.Windows.Media.ColorConverter.ConvertFromString(hex)!;
        var brush = step.BorderBrush as System.Windows.Media.SolidColorBrush;
        if (brush == null || brush.IsFrozen)
        {
            brush = new System.Windows.Media.SolidColorBrush(brush?.Color ?? target);
            step.BorderBrush = brush;
        }
        if (brush.Color == target && !brush.HasAnimatedProperties) return;
        var anim = new System.Windows.Media.Animation.ColorAnimation(target, TimeSpan.FromMilliseconds(220))
        {
            EasingFunction = new System.Windows.Media.Animation.CubicEase { EasingMode = System.Windows.Media.Animation.EasingMode.EaseOut }
        };
        brush.BeginAnimation(System.Windows.Media.SolidColorBrush.ColorProperty, anim);
    }

    private void OpenSteamConsole_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            SteamDepotAssistant.OpenSteamConsole();
            if (_setupStep < 2) _setupStep = 2;
            UpdateSetupStepper();
            AppendLog("Opened Steam Console (steam://open/console).", LogLevel.Ok);
        }
        catch (Exception ex)
        {
            AppendLog("Could not launch steam://open/console: " + ex.Message, LogLevel.Error);
        }
    }

    private void CopyDepot1_Click(object sender, RoutedEventArgs e)
    {
        Clipboard.SetText(SteamDepotAssistant.Depot1Command);
        CopyCmd1Btn.Content = "Copied!";
        if (_setupStep < 2) _setupStep = 2;
        UpdateSetupStepper();
        AppendLog("Copied depot 1063731 command to clipboard.", LogLevel.Info);
    }

    private void CopyDepot2_Click(object sender, RoutedEventArgs e)
    {
        Clipboard.SetText(SteamDepotAssistant.Depot2Command);
        CopyCmd2Btn.Content = "Copied!";
        AppendLog("Copied depot 1063732 command to clipboard.", LogLevel.Info);
    }

    private async void RescanDepots_Click(object sender, RoutedEventArgs e)
    {
        var scan = await Task.Run(() => SteamDepotAssistant.ScanSteamDepots(_customDepotDir));
        _depotScan = scan;
        UpdateDepotUi(scan);
    }

    private void BrowseDepotFolder_Click(object sender, RoutedEventArgs e)
    {
        var dlg = new Microsoft.Win32.OpenFolderDialog
        {
            Title = "Select Steam depot content folder (contains depot_1063731 and depot_1063732)"
        };
        if (!string.IsNullOrWhiteSpace(DepotFolderBox.Text) && Directory.Exists(DepotFolderBox.Text))
            dlg.InitialDirectory = DepotFolderBox.Text;
        if (dlg.ShowDialog(this) == true)
        {
            _customDepotDir = dlg.FolderName;
            _depotScan = SteamDepotAssistant.ScanSteamDepots(_customDepotDir);
            UpdateDepotUi(_depotScan);
        }
    }

    private void BrowseTargetDir_Click(object sender, RoutedEventArgs e)
    {
        var dlg = new Microsoft.Win32.OpenFolderDialog
        {
            Title = "Choose target folder for your assembled Soulwarden build 22469132 client"
        };
        if (!string.IsNullOrWhiteSpace(TargetInstallDirBox.Text) && Directory.Exists(TargetInstallDirBox.Text))
            dlg.InitialDirectory = TargetInstallDirBox.Text;
        if (dlg.ShowDialog(this) == true)
            TargetInstallDirBox.Text = dlg.FolderName;
    }

    private async void AssembleButton_Click(object sender, RoutedEventArgs e)
    {
        if (_busyAssemble) return;
        var scan = SteamDepotAssistant.ScanSteamDepots(_customDepotDir);
        _depotScan = scan;
        UpdateDepotUi(scan);

        if (!scan.BothReady || scan.Depot1Path == null || scan.Depot2Path == null)
        {
            AssemblyStatusText.Text = "Both depot_1063731 and depot_1063732 must finish downloading in Steam Console first.";
            AssemblyStatusText.Foreground = Amber;
            return;
        }

        string targetDir = TargetInstallDirBox.Text.Trim();
        if (string.IsNullOrWhiteSpace(targetDir))
        {
            AssemblyStatusText.Text = "Choose a target Soulwarden client folder first.";
            AssemblyStatusText.Foreground = Amber;
            return;
        }

        _busyAssemble = true;
        AssembleButton.IsEnabled = false;
        AssemblyProgressBar.Visibility = Visibility.Visible;
        AssemblyProgressBar.Value = 0;
        AssemblyStatusText.Text = "Merging depots into " + targetDir + "…";
        AssemblyStatusText.Foreground = new SolidColorBrush(Color.FromRgb(0xAE, 0xB8, 0xC6));

        try
        {
            var prog = new Progress<(int done, int total, string currentFile)>(p =>
            {
                if (p.total > 0) AssemblyProgressBar.Value = (double)p.done / p.total * 100.0;
                AssemblyStatusText.Text = $"Copying {p.done}/{p.total}: {p.currentFile}";
            });

            var res = await SteamDepotAssistant.AssembleDepotsAsync(scan.Depot1Path, scan.Depot2Path, targetDir, prog);
            if (!res.Ok)
            {
                AssemblyStatusText.Text = res.Detail;
                AssemblyStatusText.Foreground = Red;
                AppendLog("Depot assembly failed: " + res.Detail, LogLevel.Error);
                return;
            }
            AppendLog(res.Detail, LogLevel.Ok);

            // Download & verify steam_api64.dll into target Bin64 if manifest is available.
            PatchFileInfo? hookInfo = _manifest?.FindFile("steam_api64.dll");
            if (hookInfo != null)
            {
                AssemblyStatusText.Text = "Downloading & verifying Soulwarden steam_api64.dll hook…";
                string host = string.IsNullOrWhiteSpace(HostBox.Text) ? LaunchEngine.TailscaleHost : HostBox.Text.Trim();
                string port = string.IsNullOrWhiteSpace(HttpPortBox.Text) ? "32200" : HttpPortBox.Text.Trim();
                var dl = await GuestApiClient.DownloadVerifiedAsync(
                    host, port, hookInfo, Path.Combine(targetDir, "Bin64", "steam_api64.dll"), backupOriginalOnce: true);
                AppendLog(dl.Detail, dl.Ok ? LogLevel.Ok : LogLevel.Warn);
            }

            // Verify Bin64\NewWorld.exe SHA-256 against manifest.
            string exePath = Path.Combine(targetDir, "Bin64", "NewWorld.exe");
            string expectedSha = _manifest?.RequiredExeSha256 ?? LaunchEngine.ExpectedExeHash;
            string verified = await GuestApiClient.VerifyFileSha256Async(exePath, expectedSha);

            _cfg.GameDir = targetDir;
            SaveSettings();
            UpdateGameFolder();

            if (!string.IsNullOrEmpty(verified))
            {
                AssemblyStatusText.Text = $"Client assembled & verified (build 22469132)! You're ready to click Play.";
                AssemblyStatusText.Foreground = Green;
                AppendLog("Build 22469132 verified at " + targetDir, LogLevel.Ok);
            }
            else
            {
                AssemblyStatusText.Text = "Depots copied, but Bin64\\NewWorld.exe did not match build 22469132 SHA-256. Double-check both depot downloads.";
                AssemblyStatusText.Foreground = Amber;
                AppendLog("Assembled client hash mismatch for Bin64\\NewWorld.exe.", LogLevel.Warn);
            }

            await RefreshAllAsync(isBackgroundPoll: true);
        }
        catch (Exception ex)
        {
            AssemblyStatusText.Text = "Assembly error: " + ex.Message;
            AssemblyStatusText.Foreground = Red;
            AppendLog("Assembly error: " + ex.Message, LogLevel.Error);
        }
        finally
        {
            _busyAssemble = false;
            AssembleButton.IsEnabled = true;
            AssemblyProgressBar.Visibility = Visibility.Collapsed;
        }
    }

    // ─── Game Folder & Play ────────────────────────────────────────────────────

    private void Browse_Click(object sender, RoutedEventArgs e)
    {
        var dlg = new Microsoft.Win32.OpenFolderDialog { Title = "Pick the New World build 22469132 folder (contains Bin64)" };
        if (!string.IsNullOrWhiteSpace(GameDirBox.Text) && Directory.Exists(GameDirBox.Text)) dlg.InitialDirectory = GameDirBox.Text;
        if (dlg.ShowDialog(this) == true)
        {
            _cfg.GameDir = dlg.FolderName;
            UpdateGameFolder();
            SaveSettings();
            _ = RefreshAllAsync(isBackgroundPoll: true);
        }
    }

    private void AutoDetect_Click(object sender, RoutedEventArgs e)
    {
        _cfg.GameDir = "";
        UpdateGameFolder();
        SaveSettings();
        _ = RefreshAllAsync(isBackgroundPoll: true);
    }

    private void AppendLog(string message, LogLevel level)
    {
        _log.AppendLine($"{DateTime.Now:HH:mm:ss}  {message}");
        if (_log.Length > 20000) _log.Remove(0, _log.Length - 16000);
        LogBox.Text = _log.ToString();
        LogBox.ScrollToEnd();
        StatusLine.Text = message;
        LogDot.Fill = level switch
        {
            LogLevel.Ok => Green,
            LogLevel.Warn => Amber,
            LogLevel.Error => Red,
            _ => Grey,
        };
        if (level == LogLevel.Error && !FolderExpander.IsExpanded) FolderExpander.IsExpanded = true;
    }

    private async void PlayButton_Click(object sender, RoutedEventArgs e)
    {
        if (_launching) return;
        _launching = true;
        PlayButton.IsEnabled = false;
        PlayButton.Content = "Launching…";
        try
        {
            _saveDebounce.Stop();
            CollectSettings();
            if (string.IsNullOrWhiteSpace(NameBox.Text)) NameBox.Text = _cfg.SteamName;
            SaveSettings();

            bool reqAuth = _manifest?.RequireGuestAuth == true;
            var proc = await LaunchEngine.LaunchAsync(
                _cfg,
                _session?.SessionToken,
                reqAuth,
                (m, l) => Dispatcher.Invoke(() => AppendLog(m, l)));
            if (proc != null)
            {
                AppendLog($"New World started (PID {proc.Id}). Have fun!", LogLevel.Ok);
            }
        }
        catch (Exception ex)
        {
            AppendLog("Launch failed: " + ex.Message, LogLevel.Error);
        }
        finally
        {
            _launching = false;
            PlayButton.IsEnabled = true;
            PlayButton.Content = "▶  PLAY SOULWARDEN";
        }
    }
}
