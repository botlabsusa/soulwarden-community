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

    private ClientManifest? _manifest;
    private GuestSession? _session;
    private bool _orbBreathing;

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
        InitPvpPanel();
        InitTradePanel();
        InitBugReport();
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
        if (string.Equals(host, LaunchEngine.TailscaleHost, StringComparison.OrdinalIgnoreCase)) TsRadio.IsChecked = true;
        else if (string.Equals(host, LaunchEngine.LanHost, StringComparison.OrdinalIgnoreCase)) LanRadio.IsChecked = true;
        else CustomRadio.IsChecked = true;

        HostBox.Text = host;
        HttpPortBox.Text = _cfg.HttpPort;
        DtlsPortBox.Text = _cfg.DtlsPort;
        NameBox.Text = _cfg.SteamName;
        UsernameBox.Text = _cfg.LastUsername;
        FolderExpander.IsExpanded = _cfg.FolderExpanded;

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
        }
        else
        {
            GameDirStatus.Text = gameDir == null
                ? "Game folder not found. Open GAME FOLDER & LOGS and click Browse."
                : "Bin64\\NewWorld.exe was not found in " + gameDir;
            GameDirStatus.Foreground = Amber;
            FolderSummary.Text = "not found - click Browse";
        }
        FooterInfo.Text = (ok ? "Game: " + gameDir : "Game folder not found") + "   ·   settings: " + _iniPath;
    }

    private void UpdateHostEditable()
    {
        bool custom = CustomRadio.IsChecked == true;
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
            HostBox.Text = LaunchEngine.TailscaleHost;
            ResetPorts();
        }
        UpdateHostEditable();
        if (CustomRadio.IsChecked == true) HostBox.Focus();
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

        // 1. Run CA probe and manifest fetch in parallel.
        var probeTask = LaunchEngine.ProbeAsync(host, port, cts.Token);
        var manifestTask = GuestApiClient.FetchManifestAsync(host, port, cts.Token);

        ProbeResult probe;
        ManifestFetchResult manifestRes;
        try
        {
            await Task.WhenAll(probeTask, manifestTask);
            probe = probeTask.Result;
            manifestRes = manifestTask.Result;
        }
        catch (OperationCanceledException)
        {
            return;
        }
        if (cts.IsCancellationRequested) return;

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

        // 4. Inspect Client Build (22469132), Hook (steam_api64.dll), and Launcher self-update.
        await UpdateClientAndPatchPillsAsync(cts.Token);
        if (cts.IsCancellationRequested) return;

        // 5. Automatic guest client updates (startup / background refresh when the server is reachable).
        if (probe.CaOk && manifestRes.Ok && manifestRes.Manifest != null)
            await AutoSyncGuestFilesAsync(host, port);
    }

    private async Task UpdateClientAndPatchPillsAsync(CancellationToken ct)
    {
        UpdateGameFolder();
        string? gameDir = LaunchEngine.ResolveGameDir(LaunchEngine.LauncherDir, _cfg.GameDir);
        string expectedExeSha = _manifest?.RequiredExeSha256 ?? LaunchEngine.ExpectedExeHash;
        bool clientReady = false;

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
                ClientDetailText.Text = "assets\\ folder missing from the game folder";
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
            ClientDetailText.Text = "Open GAME FOLDER & LOGS and click Browse";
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
            StatusLine.Text = "Client build 22469132 not ready — open GAME FOLDER & LOGS and click Browse.";
        else if (hookNeedsUpdate)
            StatusLine.Text = "A Soulwarden hook update is available — click Update Hook.";
        else if (launcherNeedsUpdate)
            StatusLine.Text = "A newer SoulwardenGuestLauncher.exe is available — click Update Launcher.";
        else if (_manifest?.RequireGuestAuth == true && _session == null)
            StatusLine.Text = "Server requires Guest Sign In before playing.";
        else
            StatusLine.Text = "Ready to play Soulwarden.";
        UpdatePatchPill(clientReady, hookNeedsUpdate, launcherNeedsUpdate, _manifest != null);
    }

    // ─── Guest Sign In / Sign Out ──────────────────────────────────────────────

    private void UpdateAuthUi()
    {
        UpdatePvpPanelForSession();
        UpdateTradePanelForSession();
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
            // Right after guest sign-in: refresh the manifest and auto-sync mismatched guest files.
            await AutoSyncAfterSignInAsync();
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

    // ─── Automatic Guest Client Updates ────────────────────────────────────────

    private bool _autoSyncRunning;
    private string? _autoHookAttemptedSha;
    private bool _autoLauncherRestarting;

    /// <summary>Only Windows guest files are ever auto-synced; Linux launcher scripts are ignored.</summary>
    private static bool IsWindowsGuestFile(PatchFileInfo f, string expectedName)
    {
        if (!string.Equals(f.Name, expectedName, StringComparison.OrdinalIgnoreCase)) return false;
        if (f.Name.EndsWith(".sh", StringComparison.OrdinalIgnoreCase) || f.Name.EndsWith(".py", StringComparison.OrdinalIgnoreCase))
            return false;
        return true;
    }

    private PatchFileInfo? WindowsPatchFile(string name)
    {
        if (_manifest == null) return null;
        foreach (var f in _manifest.PatchFiles)
            if (IsWindowsGuestFile(f, name))
                return f;
        return null;
    }

    private async Task AutoSyncAfterSignInAsync()
    {
        string host = string.IsNullOrWhiteSpace(HostBox.Text) ? LaunchEngine.TailscaleHost : HostBox.Text.Trim();
        string port = string.IsNullOrWhiteSpace(HttpPortBox.Text) ? "32200" : HttpPortBox.Text.Trim();
        if (string.IsNullOrWhiteSpace(host)) return;
        var manifestRes = await GuestApiClient.FetchManifestAsync(host, port);
        if (!manifestRes.Ok || manifestRes.Manifest == null) return;
        _manifest = manifestRes.Manifest;
        await AutoSyncGuestFilesAsync(host, port);
        await UpdateClientAndPatchPillsAsync(CancellationToken.None);
    }

    /// <summary>
    /// Auto-syncs steam_api64.dll (when a game folder is configured) and SoulwardenGuestLauncher.exe
    /// against the server manifest. Runs on the UI thread but awaits network/disk work asynchronously.
    /// </summary>
    private async Task AutoSyncGuestFilesAsync(string host, string port)
    {
        if (_autoSyncRunning || _busySync || _launching || _autoLauncherRestarting || _manifest == null) return;
        if (string.IsNullOrWhiteSpace(host)) return;
        _autoSyncRunning = true;
        try
        {
            // 1. Hook: Bin64/steam_api64.dll inside the configured game folder.
            PatchFileInfo? hookInfo = WindowsPatchFile("steam_api64.dll");
            string? gameDir = LaunchEngine.ResolveGameDir(LaunchEngine.LauncherDir, _cfg.GameDir);
            if (hookInfo != null && !string.IsNullOrEmpty(hookInfo.Sha256) && gameDir != null && LaunchEngine.HasGame(gameDir))
            {
                string target = Path.Combine(gameDir, "Bin64", "steam_api64.dll");
                string? local = File.Exists(target) ? await LaunchEngine.CachedSha256Async(target) : null;
                if (!string.Equals(local, hookInfo.Sha256, StringComparison.OrdinalIgnoreCase) &&
                    !string.Equals(_autoHookAttemptedSha, hookInfo.Sha256, StringComparison.OrdinalIgnoreCase))
                {
                    _autoHookAttemptedSha = hookInfo.Sha256;
                    AppendLog("Auto-update: downloading verified steam_api64.dll from server…", LogLevel.Info);
                    var res = await GuestApiClient.DownloadVerifiedAsync(host, port, hookInfo, target, backupOriginalOnce: true);
                    AppendLog("Auto-update: " + res.Detail, res.Ok ? LogLevel.Ok : LogLevel.Warn);
                    if (res.Ok) await UpdateClientAndPatchPillsAsync(CancellationToken.None);
                }
            }

            // 2. Launcher self-update through the existing safe self-swap flow.
            PatchFileInfo? launcherInfo = WindowsPatchFile("SoulwardenGuestLauncher.exe");
            string? selfExe = Environment.ProcessPath;
            if (launcherInfo != null && !string.IsNullOrEmpty(launcherInfo.Sha256) &&
                !string.IsNullOrEmpty(selfExe) && File.Exists(selfExe) &&
                selfExe.EndsWith(".exe", StringComparison.OrdinalIgnoreCase))
            {
                string selfHash = await LaunchEngine.CachedSha256Async(selfExe);
                if (!string.Equals(selfHash, launcherInfo.Sha256, StringComparison.OrdinalIgnoreCase))
                {
                    // Loop guard: remember the SHA we tried to install; if the swap did not stick, do not retry automatically.
                    string marker = selfExe + ".autoupdate";
                    string previous = "";
                    try { if (File.Exists(marker)) previous = File.ReadAllText(marker).Trim(); } catch { }
                    if (string.Equals(previous, launcherInfo.Sha256, StringComparison.OrdinalIgnoreCase))
                    {
                        AppendLog("Auto-update: launcher update was already attempted; use Update Launcher to retry.", LogLevel.Warn);
                        return;
                    }
                    string stagedNew = selfExe + ".new";
                    AppendLog("Auto-update: downloading verified SoulwardenGuestLauncher.exe…", LogLevel.Info);
                    var res = await GuestApiClient.DownloadVerifiedAsync(host, port, launcherInfo, stagedNew, backupOriginalOnce: false);
                    if (!res.Ok)
                    {
                        AppendLog("Auto-update: " + res.Detail, LogLevel.Warn);
                        return;
                    }
                    try { File.WriteAllText(marker, launcherInfo.Sha256); } catch { }
                    AppendLog("Auto-update: launcher update verified. Restarting SoulwardenGuestLauncher.exe…", LogLevel.Ok);
                    _autoLauncherRestarting = true;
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
                else
                {
                    try { if (File.Exists(selfExe + ".autoupdate")) File.Delete(selfExe + ".autoupdate"); } catch { }
                }
            }
        }
        catch (Exception ex)
        {
            AppendLog("Auto-update skipped: " + ex.Message, LogLevel.Warn);
        }
        finally
        {
            _autoSyncRunning = false;
        }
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

    /// <summary>Auto-Patch pill: hook and launcher updates advertised by the server manifest.</summary>
    private void UpdatePatchPill(bool clientReady, bool hookNeedsUpdate, bool launcherNeedsUpdate, bool manifestOk)
    {
        if (!manifestOk)
        {
            PatchDot.Fill = Grey;
            PatchStatusText.Text = "Waiting for server manifest";
            PatchDetailText.Text = "manifest.json is checked on Verify & Sync";
        }
        else if (hookNeedsUpdate || launcherNeedsUpdate)
        {
            PatchDot.Fill = Amber;
            PatchStatusText.Text = hookNeedsUpdate && launcherNeedsUpdate
                ? "Hook and launcher updates available"
                : hookNeedsUpdate ? "Hook update available" : "Launcher update available";
            PatchDetailText.Text = "Use the update button above · SHA-256 verified";
        }
        else
        {
            PatchDot.Fill = clientReady ? Green : Amber;
            PatchStatusText.Text = "Up to date";
            PatchDetailText.Text = "Hook and launcher match the server manifest";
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
