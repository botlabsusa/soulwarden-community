using System.Net.Http;
using System.Text;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace SoulwardenLauncher;

public sealed class BugReportRow
{
    public string Id { get; set; } = "";
    public string Time { get; set; } = "";
    public string Category { get; set; } = "";
    public string Character { get; set; } = "";
    public string Status { get; set; } = "";
    public string Preview { get; set; } = "";
    public string Label => $"{Time}   {Category}   {Character}   [{Status}]\n{Preview}";
}

/// <summary>Phase 19B: Bug Reports tab in the Admin Launcher.</summary>
public partial class MainWindow
{
    private bool _bugAdminBusy;
    private string _bugSelectedId = "";
    private string _bugDetailStatus = "";
    private byte[]? _bugShotBytes;
    private static readonly HttpClient BugShotHttp = new(new HttpClientHandler
    {
        UseProxy = false,
        AllowAutoRedirect = false,
        ServerCertificateCustomValidationCallback = (_, _, _, _) => true,
    })
    { Timeout = TimeSpan.FromSeconds(30) };

    private static string BugStr(JsonElement o, string name)
        => o.ValueKind == JsonValueKind.Object && o.TryGetProperty(name, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() ?? "" : "";

    private static string BugLocalTime(string iso)
    {
        if (DateTime.TryParse(iso, System.Globalization.CultureInfo.InvariantCulture,
                System.Globalization.DateTimeStyles.AdjustToUniversal | System.Globalization.DateTimeStyles.AssumeUniversal, out var t))
            return t.ToLocalTime().ToString("yyyy-MM-dd HH:mm", System.Globalization.CultureInfo.InvariantCulture);
        return iso;
    }

    internal static List<BugReportRow> ParseBugReportList(JsonElement root)
    {
        var rows = new List<BugReportRow>();
        if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("reports", out var arr) || arr.ValueKind != JsonValueKind.Array)
            return rows;
        foreach (var r in arr.EnumerateArray())
        {
            string preview = BugStr(r, "descriptionPreview");
            int nl = preview.IndexOfAny(new[] { '\n', '\r' });
            if (nl >= 0) preview = preview[..nl];
            string character = BugStr(r, "character");
            rows.Add(new BugReportRow
            {
                Id = BugStr(r, "id"),
                Time = BugLocalTime(BugStr(r, "createdAt")),
                Category = BugStr(r, "category"),
                Character = string.IsNullOrEmpty(character) ? "(not in world)" : character,
                Status = BugStr(r, "status"),
                Preview = preview,
            });
        }
        return rows; // the server returns newest first
    }

    private string BugFilter()
    {
        int i = BugStatusFilter.SelectedIndex;
        return i == 1 ? "resolved" : i == 2 ? "all" : "open";
    }

    private void BugReportsLine(string text, LogLevel level) => SetLine(BugReportsStatus, BugReportsDot, text, level);

    private async void BugReportsRefresh_Click(object sender, RoutedEventArgs e) => await LoadBugReportsAsync();

    private async void BugStatusFilter_Changed(object sender, SelectionChangedEventArgs e)
    {
        if (!IsLoaded || BugReportsPanel.Visibility != Visibility.Visible) return;
        await LoadBugReportsAsync();
    }

    private async Task LoadBugReportsAsync()
    {
        if (_bugAdminBusy) return;
        if (!TryAdminTarget(out string host, out string port, out string token))
        {
            BugReportsLine(CurrentToken().Length == 0 ? "AdminToken not configured (Guest mode)" : "Invalid host or port", LogLevel.Warn);
            return;
        }
        _bugAdminBusy = true;
        try
        {
            var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/bugreports?status=" + BugFilter(), token, null);
            if (!r.Ok) { BugReportsLine("Could not load bug reports: " + r.Message, LevelOf(r)); return; }
            var rows = ParseBugReportList(r.Doc!.RootElement);
            string keep = _bugSelectedId;
            BugReportsList.ItemsSource = rows;
            BugReportsList.DisplayMemberPath = "Label";
            int idx = rows.FindIndex(x => x.Id == keep);
            if (idx >= 0) BugReportsList.SelectedIndex = idx;
            else ClearBugReportDetail();
            var root = r.Doc.RootElement;
            string storage = "";
            if (root.TryGetProperty("storage", out var st) && st.ValueKind == JsonValueKind.Object)
                storage = $" · stored {st.GetProperty("reports").GetRawText()} of {st.GetProperty("maxReports").GetRawText()}";
            string open = root.TryGetProperty("openCount", out var oc) ? oc.GetRawText() : "?";
            BugReportsLine($"{rows.Count} {BugFilter()} report(s), {open} open{storage}.", LogLevel.Info);
        }
        catch (Exception ex) { BugReportsLine("Could not load bug reports: " + ex.Message, LogLevel.Error); }
        finally { _bugAdminBusy = false; }
    }

    private void ClearBugReportDetail()
    {
        _bugSelectedId = "";
        _bugDetailStatus = "";
        _bugShotBytes = null;
        BugDetailText.Text = "Select a report to see its details.";
        BugShotImage.Source = null;
        BugNoteBox.Text = "";
        UpdateBugButtons();
    }

    private void UpdateBugButtons()
    {
        bool has = !string.IsNullOrEmpty(_bugSelectedId) && _adminEnabled;
        BugResolveButton.IsEnabled = has && _bugDetailStatus == "open";
        BugReopenButton.IsEnabled = has && _bugDetailStatus == "resolved";
        BugDeleteButton.IsEnabled = has;
        BugNoteBox.IsEnabled = has;
    }

    private async void BugReportsList_Changed(object sender, SelectionChangedEventArgs e)
    {
        if (BugReportsList.SelectedItem is not BugReportRow row) return;
        await LoadBugReportDetailAsync(row.Id);
    }

    private async Task LoadBugReportDetailAsync(string id)
    {
        if (!TryAdminTarget(out string host, out string port, out string token)) return;
        try
        {
            var r = await AdminApi.SendAsync(HttpMethod.Get, host, port, "/admin/v1/bugreports/" + Uri.EscapeDataString(id), token, null);
            if (!r.Ok) { BugReportsLine("Could not load report: " + r.Message, LevelOf(r)); return; }
            var root = r.Doc!.RootElement;
            if (!root.TryGetProperty("report", out var rep)) return;
            _bugSelectedId = BugStr(rep, "id");
            _bugDetailStatus = BugStr(rep, "status");
            var sb = new StringBuilder();
            sb.Append("Report ").Append(_bugSelectedId).Append("  ·  ").Append(_bugDetailStatus).Append("  ·  ").Append(BugStr(rep, "category")).Append('\n');
            sb.Append("Filed: ").Append(BugLocalTime(BugStr(rep, "createdAt"))).Append('\n');
            if (rep.TryGetProperty("account", out var acc)) sb.Append("Account: ").Append(BugStr(acc, "username")).Append('\n');
            if (rep.TryGetProperty("character", out var ch))
            {
                string name = BugStr(ch, "name");
                bool inWorld = ch.TryGetProperty("inWorld", out var iw) && iw.ValueKind == JsonValueKind.True;
                sb.Append("Character: ").Append(string.IsNullOrEmpty(name) ? "(none)" : name).Append(inWorld ? " (in world)" : " (not in world)").Append('\n');
            }
            if (rep.TryGetProperty("zone", out var z))
            {
                sb.Append("Zone: ").Append(BugStr(z, "level"));
                string terr = BugStr(z, "territory");
                if (!string.IsNullOrEmpty(terr)) sb.Append(" · ").Append(terr);
                if (z.TryGetProperty("territoryId", out var tid)) sb.Append(" (territory ").Append(tid.GetRawText()).Append(')');
                sb.Append('\n');
            }
            if (rep.TryGetProperty("position", out var pos) && pos.ValueKind == JsonValueKind.Object)
                sb.Append("Position: ").Append(pos.GetProperty("x").GetRawText()).Append(", ").Append(pos.GetProperty("y").GetRawText()).Append(", ").Append(pos.GetProperty("z").GetRawText()).Append('\n');
            if (rep.TryGetProperty("client", out var cl))
                sb.Append("Client: launcher ").Append(BugStr(cl, "launcherVersion")).Append(" (").Append(BugStr(cl, "launcherKind")).Append(") · build ").Append(BugStr(cl, "clientBuild")).Append('\n');
            if (_bugDetailStatus == "resolved")
            {
                sb.Append("Resolved: ").Append(BugLocalTime(BugStr(rep, "resolvedAt")));
                string note = BugStr(rep, "resolutionNote");
                if (!string.IsNullOrEmpty(note)) sb.Append(" · ").Append(note);
                sb.Append('\n');
            }
            sb.Append('\n').Append(BugStr(rep, "description"));
            BugDetailText.Text = sb.ToString();
            UpdateBugButtons();
            await LoadBugScreenshotAsync(host, port, token, _bugSelectedId);
        }
        catch (Exception ex) { BugReportsLine("Could not load report: " + ex.Message, LogLevel.Error); }
    }

    private async Task LoadBugScreenshotAsync(string host, string port, string token, string id)
    {
        _bugShotBytes = null;
        BugShotImage.Source = null;
        foreach (string scheme in new[] { "http", "https" })
        {
            try
            {
                using var req = new HttpRequestMessage(HttpMethod.Get, $"{scheme}://{LaunchEngine.FormatHost(host)}:{port}/admin/v1/bugreports/{Uri.EscapeDataString(id)}/screenshot");
                req.Headers.TryAddWithoutValidation("X-Soulwarden-Admin", token);
                using var resp = await BugShotHttp.SendAsync(req);
                if (!resp.IsSuccessStatusCode) { BugReportsLine($"Screenshot not available (HTTP {(int)resp.StatusCode}).", LogLevel.Warn); return; }
                byte[] bytes = await resp.Content.ReadAsByteArrayAsync();
                if (_bugSelectedId != id) return;
                _bugShotBytes = bytes;
                BugShotImage.Source = DecodeBugImage(bytes, 640);
                return;
            }
            catch { }
        }
        BugReportsLine("Screenshot could not be loaded (server offline).", LogLevel.Warn);
    }

    private static BitmapImage DecodeBugImage(byte[] bytes, int decodeWidth)
    {
        var bmp = new BitmapImage();
        using var ms = new System.IO.MemoryStream(bytes);
        bmp.BeginInit();
        bmp.CacheOption = BitmapCacheOption.OnLoad;
        if (decodeWidth > 0) bmp.DecodePixelWidth = decodeWidth;
        bmp.StreamSource = ms;
        bmp.EndInit();
        bmp.Freeze();
        return bmp;
    }

    private void BugShotImage_Click(object sender, MouseButtonEventArgs e)
    {
        if (_bugShotBytes == null) return;
        try
        {
            var img = new Image { Source = DecodeBugImage(_bugShotBytes, 0), Stretch = Stretch.Uniform };
            var win = new Window
            {
                Title = "Bug report screenshot " + _bugSelectedId,
                Owner = this,
                WindowState = WindowState.Maximized,
                Background = Brushes.Black,
                Content = new ScrollViewer { Content = img, HorizontalScrollBarVisibility = ScrollBarVisibility.Auto, VerticalScrollBarVisibility = ScrollBarVisibility.Auto },
            };
            win.KeyDown += (_, k) => { if (k.Key == Key.Escape) win.Close(); };
            win.ShowDialog();
        }
        catch (Exception ex) { BugReportsLine("Could not open the screenshot: " + ex.Message, LogLevel.Warn); }
    }

    private async void BugResolve_Click(object sender, RoutedEventArgs e)
    {
        if (string.IsNullOrEmpty(_bugSelectedId) || !TryAdminTarget(out string host, out string port, out string token)) return;
        string note = BugNoteBox.Text.Trim();
        if (note.Length > 1000) { BugReportsLine("The note must be at most 1000 characters.", LogLevel.Warn); return; }
        string body = JsonBody(w => { if (note.Length > 0) w.WriteString("note", note); });
        string id = _bugSelectedId;
        var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/bugreports/" + Uri.EscapeDataString(id) + "/resolve", token, note.Length > 0 ? body : null);
        if (!r.Ok) { BugReportsLine("Resolve failed: " + r.Message, LevelOf(r)); return; }
        BugNoteBox.Text = "";
        await LoadBugReportsAsync();
        await LoadBugReportDetailAsync(id);
        BugReportsLine("Report " + id + " marked resolved.", LogLevel.Info);
    }

    private async void BugReopen_Click(object sender, RoutedEventArgs e)
    {
        if (string.IsNullOrEmpty(_bugSelectedId) || !TryAdminTarget(out string host, out string port, out string token)) return;
        string id = _bugSelectedId;
        var r = await AdminApi.SendAsync(HttpMethod.Post, host, port, "/admin/v1/bugreports/" + Uri.EscapeDataString(id) + "/reopen", token, null);
        if (!r.Ok) { BugReportsLine("Reopen failed: " + r.Message, LevelOf(r)); return; }
        await LoadBugReportsAsync();
        await LoadBugReportDetailAsync(id);
        BugReportsLine("Report " + id + " reopened.", LogLevel.Info);
    }

    private async void BugDelete_Click(object sender, RoutedEventArgs e)
    {
        if (string.IsNullOrEmpty(_bugSelectedId) || !TryAdminTarget(out string host, out string port, out string token)) return;
        string id = _bugSelectedId;
        if (MessageBox.Show(this, "Delete bug report " + id + " and its screenshot?\n\nThis cannot be undone.", "Delete bug report",
                MessageBoxButton.YesNo, MessageBoxImage.Warning, MessageBoxResult.No) != MessageBoxResult.Yes)
            return;
        var r = await AdminApi.SendAsync(HttpMethod.Delete, host, port, "/admin/v1/bugreports/" + Uri.EscapeDataString(id), token, null);
        if (!r.Ok) { BugReportsLine("Delete failed: " + r.Message, LevelOf(r)); return; }
        ClearBugReportDetail();
        await LoadBugReportsAsync();
        BugReportsLine("Report " + id + " deleted.", LogLevel.Info);
    }

    private UIElement[] BugReportControls() => new UIElement[]
    {
        BugStatusFilter, BugReportsRefreshButton, BugReportsList, BugNoteBox, BugResolveButton, BugReopenButton, BugDeleteButton,
    };
}
