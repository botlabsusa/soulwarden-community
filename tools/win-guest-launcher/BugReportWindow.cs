using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace SoulwardenGuestLauncher;

/// <summary>Phase 19B: small always-on-top bug report form.</summary>
public sealed class BugReportWindow : Window
{
    private readonly BugScreenshot? _shot;
    private readonly CheckBox _includeShot = new() { Content = "Include screenshot", IsChecked = true, Margin = new Thickness(0, 0, 0, 8) };
    private readonly Func<(string host, string port)> _target;
    private readonly Func<GuestSession?> _session;
    private readonly Func<string, string, Task<GuestSession?>> _signIn;
    private readonly IntPtr _gameHwnd;

    private readonly ComboBox _category = new();
    private readonly TextBox _description = new();
    private readonly TextBlock _counter = new();
    private readonly TextBlock _status = new();
    private readonly Button _send = new() { Content = "Send", MinWidth = 90, Height = 30, IsDefault = false };
    private readonly Button _cancel = new() { Content = "Cancel", MinWidth = 90, Height = 30, IsCancel = true };
    private readonly StackPanel _signInPanel = new();
    private readonly TextBox _user = new();
    private readonly PasswordBox _pass = new();
    private readonly Button _signInButton = new() { Content = "Sign In", MinWidth = 80, Height = 28 };
    private bool _sending;
    private bool _sessionRejected;

    public BugReportWindow(BugScreenshot? shot, Func<(string host, string port)> target, Func<GuestSession?> session,
                           Func<string, string, Task<GuestSession?>> signIn, IntPtr gameHwnd, string? lastUsername)
    {
        _shot = shot;
        _target = target;
        _session = session;
        _signIn = signIn;
        _gameHwnd = gameHwnd;

        Title = "Soulwarden Bug Report";
        Width = 520;
        SizeToContent = SizeToContent.Height;
        Topmost = true;
        ShowInTaskbar = true;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        ResizeMode = ResizeMode.NoResize;
        Background = new SolidColorBrush(Color.FromRgb(0x0F, 0x14, 0x1B));
        Foreground = new SolidColorBrush(Color.FromRgb(0xE6, 0xE1, 0xD6));
        FontFamily = new FontFamily("Segoe UI");
        FontSize = 13;

        var root = new StackPanel { Margin = new Thickness(16) };

        var top = new DockPanel { Margin = new Thickness(0, 0, 0, 10) };
        var thumb = new Image { Width = 200, Height = 112, Stretch = Stretch.Uniform, HorizontalAlignment = HorizontalAlignment.Left };
        if (shot != null) try
        {
            var bmp = new BitmapImage();
            using var ms = new System.IO.MemoryStream(shot.Jpeg);
            bmp.BeginInit();
            bmp.CacheOption = BitmapCacheOption.OnLoad;
            bmp.StreamSource = ms;
            bmp.EndInit();
            bmp.Freeze();
            thumb.Source = bmp;
        }
        catch { }
        var thumbBorder = new Border { BorderBrush = new SolidColorBrush(Color.FromRgb(0x3A, 0x46, 0x58)), BorderThickness = new Thickness(1), Child = thumb, Margin = new Thickness(0, 0, 12, 0) };
        DockPanel.SetDock(thumbBorder, Dock.Left);
        top.Children.Add(thumbBorder);
        var info = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        info.Children.Add(new TextBlock { Text = "Report a problem", FontSize = 17, FontWeight = FontWeights.SemiBold, Foreground = new SolidColorBrush(Color.FromRgb(0xF1, 0xD3, 0x8E)) });
        info.Children.Add(new TextBlock
        {
            Text = shot == null ? "No screenshot was captured. This report will be text only." : $"Screenshot attached: {shot.Width}×{shot.Height}, JPEG quality {shot.Quality}, {shot.Jpeg.Length / 1024} KB",
            Foreground = new SolidColorBrush(Color.FromRgb(0xAE, 0xB8, 0xC6)), TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 4, 0, 0),
        });
        info.Children.Add(new TextBlock
        {
            Text = $"Attached: launcher version {BugReportCore.LauncherVersion} (Windows guest) · client build {BugReportCore.ClientBuild}.\nThe server adds your character, zone and the time.",
            Foreground = new SolidColorBrush(Color.FromRgb(0x8D, 0x98, 0xA8)), TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 4, 0, 0),
        });
        top.Children.Add(info);
        root.Children.Add(top);
        if (shot == null)
        {
            _includeShot.IsChecked = false;
            _includeShot.IsEnabled = false;
            _includeShot.Content = "Include screenshot (none was captured)";
        }
        root.Children.Add(_includeShot);

        // Sign-in (only when not signed in)
        _signInPanel.Orientation = Orientation.Vertical;
        _signInPanel.Margin = new Thickness(0, 0, 0, 10);
        _signInPanel.Children.Add(new TextBlock { Text = "Sign in with your guest account to send a report:", Foreground = new SolidColorBrush(Color.FromRgb(0xE0, 0xA8, 0x3A)), Margin = new Thickness(0, 0, 0, 4) });
        var signRow = new DockPanel();
        _signInButton.Margin = new Thickness(8, 0, 0, 0);
        DockPanel.SetDock(_signInButton, Dock.Right);
        signRow.Children.Add(_signInButton);
        var fields = new System.Windows.Controls.Primitives.UniformGrid { Columns = 2 };
        _user.Margin = new Thickness(0, 0, 4, 0);
        _user.Text = lastUsername ?? "";
        _user.ToolTip = "Guest username";
        _pass.Margin = new Thickness(4, 0, 0, 0);
        _pass.ToolTip = "Guest password";
        fields.Children.Add(_user);
        fields.Children.Add(_pass);
        signRow.Children.Add(fields);
        _signInPanel.Children.Add(signRow);
        root.Children.Add(_signInPanel);
        _signInButton.Click += async (_, _) => await DoSignInAsync();
        _pass.KeyDown += async (_, e) => { if (e.Key == Key.Enter) await DoSignInAsync(); };

        var catRow = new DockPanel { Margin = new Thickness(0, 0, 0, 8) };
        catRow.Children.Add(new TextBlock { Text = "Category", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 10, 0) });
        foreach (string c in BugReportCore.Categories) _category.Items.Add(BugReportCore.CategoryLabel(c));
        _category.SelectedIndex = 0;
        _category.Width = 160;
        _category.HorizontalAlignment = HorizontalAlignment.Left;
        catRow.Children.Add(_category);
        root.Children.Add(catRow);

        root.Children.Add(new TextBlock { Text = "What happened?", Margin = new Thickness(0, 0, 0, 4) });
        _description.AcceptsReturn = true;
        _description.TextWrapping = TextWrapping.Wrap;
        _description.Height = 120;
        _description.MaxLength = BugReportCore.MaxDescriptionChars;
        _description.VerticalScrollBarVisibility = ScrollBarVisibility.Auto;
        _description.Background = new SolidColorBrush(Color.FromRgb(0x11, 0x17, 0x1F));
        _description.Foreground = Foreground;
        _description.CaretBrush = Foreground;
        _description.TextChanged += (_, _) => UpdateCounter();
        root.Children.Add(_description);
        _counter.HorizontalAlignment = HorizontalAlignment.Right;
        _counter.Foreground = new SolidColorBrush(Color.FromRgb(0x8D, 0x98, 0xA8));
        _counter.FontSize = 11.5;
        root.Children.Add(_counter);

        _status.TextWrapping = TextWrapping.Wrap;
        _status.Margin = new Thickness(0, 6, 0, 6);
        root.Children.Add(_status);

        var buttons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
        _send.Margin = new Thickness(0, 0, 8, 0);
        _send.Click += async (_, _) => await SendAsync();
        _cancel.Click += (_, _) => Close();
        buttons.Children.Add(_send);
        buttons.Children.Add(_cancel);
        root.Children.Add(buttons);

        Content = root;
        UpdateCounter();
        UpdateSignIn();
        Loaded += (_, _) => { if (_session() == null) _user.Focus(); else _description.Focus(); };
        Closed += (_, _) => BugReportCapture.FocusGame(_gameHwnd);
    }

    private void UpdateCounter() => _counter.Text = $"{_description.Text.Length} / {BugReportCore.MaxDescriptionChars}";

    private void UpdateSignIn()
    {
        bool signedIn = _session() != null && !_sessionRejected;
        _signInPanel.Visibility = signedIn ? Visibility.Collapsed : Visibility.Visible;
        _send.IsEnabled = signedIn && !_sending;
    }

    private async Task DoSignInAsync()
    {
        string u = _user.Text.Trim();
        string p = _pass.Password;
        if (u.Length == 0 || p.Length == 0) { SetStatus("Enter both your guest username and password.", warn: true); return; }
        _signInButton.IsEnabled = false;
        SetStatus("Signing in…");
        try
        {
            var s = await _signIn(u, p);
            _pass.Clear();
            if (s == null) { SetStatus("Sign-in failed. Check your guest username and password.", warn: true); return; }
            _sessionRejected = false;
            SetStatus("Signed in as " + s.DisplayName + ".");
            UpdateSignIn();
            _description.Focus();
        }
        finally { _signInButton.IsEnabled = true; }
    }

    private void SetStatus(string text, bool warn = false, bool ok = false)
    {
        _status.Text = text;
        _status.Foreground = new SolidColorBrush(ok ? Color.FromRgb(0x4C, 0xC3, 0x7A) : warn ? Color.FromRgb(0xE0, 0xA8, 0x3A) : Color.FromRgb(0xD6, 0xDC, 0xE5));
    }

    private async Task SendAsync()
    {
        if (_sending) return;
        var session = _sessionRejected ? null : _session();
        if (session == null) { UpdateSignIn(); SetStatus("Sign in with your guest account first.", warn: true); return; }
        string desc = _description.Text.Trim();
        if (desc.Length == 0) { SetStatus("Describe the problem before sending.", warn: true); return; }
        string category = BugReportCore.Categories[Math.Max(0, _category.SelectedIndex)];
        byte[]? jpeg = _includeShot.IsChecked == true && _shot != null ? _shot.Jpeg : null;
        string body = BugReportCore.BuildBody(category, desc, jpeg);
        _sending = true;
        _send.IsEnabled = false;
        _cancel.IsEnabled = false;
        SetStatus("Sending report…");
        var (host, port) = _target();
        var res = await BugReportClient.SubmitAsync(host, port, session.SessionToken, body);
        _sending = false;
        _cancel.IsEnabled = true;
        if (res.Ok)
        {
            SetStatus(res.Message + "  Thank you!", ok: true);
            _send.IsEnabled = false;
            _cancel.Content = "Close";
            _description.IsEnabled = false;
            return;
        }
        SetStatus(res.Message, warn: true);
        if (res.StatusCode == 401) { _sessionRejected = true; UpdateSignIn(); }
        else _send.IsEnabled = true;
    }
}
