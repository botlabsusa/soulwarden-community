using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace SoulwardenLauncher;

/// <summary>Phase 19D: small always-on-top bug report form of the Admin Launcher. Files as the selected character.</summary>
public sealed class AdminBugReportWindow : Window
{
    private readonly BugScreenshot? _shot;
    private readonly CheckBox _includeShot = new() { Content = "Include screenshot", IsChecked = true, Margin = new Thickness(0, 0, 0, 8) };
    private readonly Func<(string host, string port, string token)> _target;
    private readonly Func<Task<List<ChoiceItem>>> _loadCharacters;
    private readonly Func<string> _selectedCharacter;
    private readonly Action<string> _filed;
    private readonly IntPtr _gameHwnd;

    private readonly ComboBox _character = new();
    private readonly TextBlock _characterHint = new();
    private readonly ComboBox _category = new();
    private readonly TextBox _description = new();
    private readonly TextBlock _counter = new();
    private readonly TextBlock _status = new();
    private readonly Button _send = new() { Content = "Send", MinWidth = 90, Height = 30 };
    private readonly Button _cancel = new() { Content = "Cancel", MinWidth = 90, Height = 30, IsCancel = true };
    private bool _sending;
    private bool _sent;

    public bool Sent => _sent;

    public AdminBugReportWindow(BugScreenshot? shot, Func<(string host, string port, string token)> target,
                                Func<Task<List<ChoiceItem>>> loadCharacters, Func<string> selectedCharacter,
                                Action<string> filed, IntPtr gameHwnd)
    {
        _shot = shot;
        _target = target;
        _loadCharacters = loadCharacters;
        _selectedCharacter = selectedCharacter;
        _filed = filed;
        _gameHwnd = gameHwnd;

        Title = "Soulwarden Bug Report (Admin)";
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
            Text = $"Attached: launcher version {BugReportCore.LauncherVersion} (admin) · client build {BugReportCore.ClientBuild}.\nThe server adds the account, character, zone, position and the time.",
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

        var charRow = new DockPanel { Margin = new Thickness(0, 0, 0, 4) };
        charRow.Children.Add(new TextBlock { Text = "Character", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 10, 0), Width = 70 });
        _character.DisplayMemberPath = "Label";
        _character.MinWidth = 260;
        _character.HorizontalAlignment = HorizontalAlignment.Left;
        charRow.Children.Add(_character);
        root.Children.Add(charRow);
        _characterHint.Foreground = new SolidColorBrush(Color.FromRgb(0xE0, 0xA8, 0x3A));
        _characterHint.TextWrapping = TextWrapping.Wrap;
        _characterHint.Margin = new Thickness(0, 0, 0, 8);
        _characterHint.Visibility = Visibility.Collapsed;
        root.Children.Add(_characterHint);

        var catRow = new DockPanel { Margin = new Thickness(0, 0, 0, 8) };
        catRow.Children.Add(new TextBlock { Text = "Category", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 10, 0), Width = 70 });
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
        Loaded += async (_, _) => { await LoadCharactersAsync(); _description.Focus(); };
        Closed += (_, _) => { if (_gameHwnd != IntPtr.Zero) BugReportCapture.FocusGame(_gameHwnd); };
    }

    private async Task LoadCharactersAsync()
    {
        List<ChoiceItem> items;
        try { items = await _loadCharacters(); }
        catch { items = new List<ChoiceItem>(); }
        string want = _selectedCharacter();
        if (items.Count == 0 && want.Length > 0)
            items.Add(new ChoiceItem { Id = want, Label = "Selected character" });
        _character.ItemsSource = items;
        int idx = items.FindIndex(i => i.Id == want && want.Length > 0);
        _character.SelectedIndex = idx;
        if (items.Count == 0)
        {
            _characterHint.Text = "Could not list the characters of the admin account. Check that the server is online and AdminToken is set.";
            _characterHint.Visibility = Visibility.Visible;
        }
        else if (idx < 0)
        {
            _characterHint.Text = "No character is selected in the Admin Launcher. Choose the character this report is about.";
            _characterHint.Visibility = Visibility.Visible;
        }
    }

    private void UpdateCounter() => _counter.Text = $"{_description.Text.Length} / {BugReportCore.MaxDescriptionChars}";

    private void SetStatus(string text, bool warn = false, bool ok = false)
    {
        _status.Text = text;
        _status.Foreground = new SolidColorBrush(ok ? Color.FromRgb(0x4C, 0xC3, 0x7A) : warn ? Color.FromRgb(0xE0, 0xA8, 0x3A) : Color.FromRgb(0xD6, 0xDC, 0xE5));
    }

    private async Task SendAsync()
    {
        if (_sending || _sent) return;
        string character = (_character.SelectedItem as ChoiceItem)?.Id ?? "";
        if (character.Length == 0) { SetStatus("Choose the character this report is about.", warn: true); _character.Focus(); return; }
        string desc = _description.Text.Trim();
        if (desc.Length == 0) { SetStatus("Describe the problem before sending.", warn: true); return; }
        string category = BugReportCore.Categories[Math.Max(0, _category.SelectedIndex)];
        byte[]? jpeg = _includeShot.IsChecked == true && _shot != null ? _shot.Jpeg : null;
        string body = AdminBugReportClient.BuildBody(category, desc, jpeg, character);
        _sending = true;
        _send.IsEnabled = false;
        _cancel.IsEnabled = false;
        SetStatus("Sending report…");
        var (host, port, token) = _target();
        var res = await AdminBugReportClient.SubmitAsync(host, port, token, body);
        _sending = false;
        _cancel.IsEnabled = true;
        if (res.Ok)
        {
            _sent = true;
            SetStatus(res.Message + "  Thank you!", ok: true);
            _send.IsEnabled = false;
            _cancel.Content = "Close";
            _description.IsEnabled = false;
            _character.IsEnabled = false;
            try { _filed(res.Id); } catch { }
            return;
        }
        SetStatus(res.Message, warn: true);
        _send.IsEnabled = true;
        if (res.StatusCode == 404) await LoadCharactersAsync();
    }
}
