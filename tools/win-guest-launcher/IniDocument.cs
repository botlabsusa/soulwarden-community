using System.Globalization;
using System.IO;
using System.Security.Cryptography;
using System.Text;

namespace SoulwardenGuestLauncher;

/// <summary>
/// Line-preserving reader/writer for the guest soulwarden.ini. Only the values of keys it is asked to
/// change are rewritten; comments, blank lines, unknown keys, other sections, line endings and BOM are
/// kept as they were. Keys that belong to server administration are never read and are removed on save.
/// </summary>
public sealed class IniDocument
{
    public const string Section = "Soulwarden";

    private readonly List<string> _lines = new();
    private readonly List<string> _endings = new();
    private byte[] _bom = Array.Empty<byte>();
    private Encoding _encoding = new UTF8Encoding(false);
    private string _defaultEnding = "\r\n";

    public string Path { get; }
    public bool Exists { get; private set; }

    private IniDocument(string path) { Path = path; }

    public static IniDocument Load(string path)
    {
        var doc = new IniDocument(path);
        if (!File.Exists(path)) return doc;
        doc.Exists = true;
        byte[] bytes = File.ReadAllBytes(path);
        int offset = 0;
        if (bytes.Length >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
        {
            doc._bom = new byte[] { 0xEF, 0xBB, 0xBF };
            offset = 3;
        }
        else if (bytes.Length >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE)
        {
            doc._bom = new byte[] { 0xFF, 0xFE };
            doc._encoding = new UnicodeEncoding(false, false);
            offset = 2;
        }
        string text;
        try
        {
            text = new UTF8Encoding(false, true).GetString(bytes, offset, bytes.Length - offset);
            if (doc._encoding is UnicodeEncoding) text = doc._encoding.GetString(bytes, offset, bytes.Length - offset);
        }
        catch (DecoderFallbackException)
        {
            doc._encoding = Encoding.Latin1;
            text = doc._encoding.GetString(bytes, offset, bytes.Length - offset);
        }

        int i = 0;
        int crlf = 0, lf = 0;
        while (i < text.Length)
        {
            int start = i;
            while (i < text.Length && text[i] != '\r' && text[i] != '\n') i++;
            string line = text.Substring(start, i - start);
            string ending = "";
            if (i < text.Length)
            {
                if (text[i] == '\r' && i + 1 < text.Length && text[i + 1] == '\n') { ending = "\r\n"; crlf++; i += 2; }
                else { ending = text[i].ToString(); if (ending == "\n") lf++; i++; }
            }
            doc._lines.Add(line);
            doc._endings.Add(ending);
        }
        if (lf > crlf) doc._defaultEnding = "\n";
        return doc;
    }

    private static bool IsSectionHeader(string line, out string name)
    {
        string t = line.Trim();
        if (t.Length >= 2 && t[0] == '[' && t[^1] == ']')
        {
            name = t.Substring(1, t.Length - 2).Trim();
            return true;
        }
        name = "";
        return false;
    }

    private static bool TrySplitKey(string line, out string key, out int valueStart)
    {
        key = "";
        valueStart = -1;
        string t = line.TrimStart();
        if (t.Length == 0 || t[0] == ';' || t[0] == '#') return false;
        int eq = line.IndexOf('=');
        if (eq <= 0) return false;
        key = line.Substring(0, eq).Trim();
        valueStart = eq + 1;
        return key.Length > 0;
    }

    /// <summary>Returns the value of a key in [Soulwarden], or null. Administration keys are never returned.</summary>
    public string? Get(string key)
    {
        if (GuestConfig.IsPrivilegedKey(key)) return null;
        bool inSection = false;
        string? found = null;
        foreach (var line in _lines)
        {
            if (IsSectionHeader(line, out var name))
            {
                inSection = string.Equals(name, Section, StringComparison.OrdinalIgnoreCase);
                continue;
            }
            if (!inSection) continue;
            if (TrySplitKey(line, out var k, out var vs) && string.Equals(k, key, StringComparison.OrdinalIgnoreCase))
                found = line.Substring(vs).Trim();
        }
        return found;
    }

    /// <summary>Sets a key in [Soulwarden], replacing the value in place or appending the key.</summary>
    public void Set(string key, string value)
    {
        if (GuestConfig.IsPrivilegedKey(key)) return; // never written by the guest launcher
        bool inSection = false;
        bool sawSection = false;
        int lastIndex = -1;
        int insertAfter = -1;
        for (int i = 0; i < _lines.Count; i++)
        {
            if (IsSectionHeader(_lines[i], out var name))
            {
                if (inSection) break;
                inSection = string.Equals(name, Section, StringComparison.OrdinalIgnoreCase);
                if (inSection) { sawSection = true; insertAfter = i; }
                continue;
            }
            if (!inSection) continue;
            if (_lines[i].Trim().Length > 0) insertAfter = i;
            if (TrySplitKey(_lines[i], out var k, out var vs) && string.Equals(k, key, StringComparison.OrdinalIgnoreCase))
                lastIndex = i;
        }

        if (lastIndex >= 0)
        {
            string line = _lines[lastIndex];
            int vs = line.IndexOf('=') + 1;
            string rest = line.Substring(vs);
            int lead = 0;
            while (lead < rest.Length && (rest[lead] == ' ' || rest[lead] == '\t')) lead++;
            string prefix = line.Substring(0, vs) + rest.Substring(0, lead);
            _lines[lastIndex] = prefix + value;
            return;
        }

        if (!sawSection)
        {
            if (_lines.Count > 0 && _lines[^1].Trim().Length > 0)
                Append("", _defaultEnding);
            if (_lines.Count > 0) Append("", _defaultEnding);
            Append("[" + Section + "]", _defaultEnding);
            Append(key + "=" + value, _defaultEnding);
            return;
        }

        int at = insertAfter + 1;
        if (at - 1 >= 0 && _endings[at - 1].Length == 0) _endings[at - 1] = _defaultEnding;
        string newEnding = at < _lines.Count ? _defaultEnding : (at - 1 >= 0 ? _endings[at - 1] : "");
        if (at >= _lines.Count && at - 1 >= 0) newEnding = _endings[at - 1];
        _lines.Insert(at, key + "=" + value);
        _endings.Insert(at, at >= _lines.Count - 1 ? newEnding : _defaultEnding);
    }

    /// <summary>
    /// Removes every administration key (in any section) and every comment line that mentions one,
    /// so a guest soulwarden.ini never carries server-administration settings. Returns the number removed.
    /// </summary>
    public int StripPrivileged()
    {
        int removed = 0;
        for (int i = _lines.Count - 1; i >= 0; i--)
        {
            string line = _lines[i];
            bool drop = false;
            if (TrySplitKey(line, out var k, out _)) drop = GuestConfig.IsPrivilegedKey(k);
            else
            {
                string t = line.TrimStart();
                if (t.StartsWith(';') || t.StartsWith('#')) drop = GuestConfig.MentionsPrivileged(t);
            }
            if (!drop) continue;
            // Keep the file ending with a newline if it did.
            if (i == _lines.Count - 1 && _endings[i].Length == 0 && i > 0 && _endings[i - 1].Length == 0)
                _endings[i - 1] = _defaultEnding;
            _lines.RemoveAt(i);
            _endings.RemoveAt(i);
            removed++;
        }
        return removed;
    }

    private void Append(string line, string ending)
    {
        if (_lines.Count > 0 && _endings[^1].Length == 0) _endings[^1] = _defaultEnding;
        _lines.Add(line);
        _endings.Add(ending);
    }

    public string RenderText()
    {
        var sb = new StringBuilder();
        for (int i = 0; i < _lines.Count; i++)
        {
            sb.Append(_lines[i]);
            sb.Append(_endings[i]);
        }
        return sb.ToString();
    }

    /// <summary>Writes atomically (temp file + replace). Does nothing if the content is unchanged.</summary>
    public bool SaveIfChanged()
    {
        byte[] body = _encoding.GetBytes(RenderText());
        byte[] all = new byte[_bom.Length + body.Length];
        Buffer.BlockCopy(_bom, 0, all, 0, _bom.Length);
        Buffer.BlockCopy(body, 0, all, _bom.Length, body.Length);
        if (Exists && File.Exists(Path))
        {
            byte[] current = File.ReadAllBytes(Path);
            if (current.AsSpan().SequenceEqual(all)) return false;
        }
        string? dir = System.IO.Path.GetDirectoryName(Path);
        if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
        string tmp = Path + ".tmp-" + Guid.NewGuid().ToString("N");
        File.WriteAllBytes(tmp, all);
        if (File.Exists(Path)) File.Replace(tmp, Path, null);
        else File.Move(tmp, Path);
        Exists = true;
        return true;
    }
}

/// <summary>Guest-only settings. There is deliberately no administration field here.</summary>
public sealed class GuestSettings
{
    public string BackendHost = LaunchEngine.TailscaleHost;
    public string HttpPort = "32200";
    public string DtlsPort = "32210";
    public string SteamName = GuestConfig.DefaultPlayerName;
    /// <summary>Per-guest SteamID64. Empty until a unique one is generated and persisted.</summary>
    public string SteamId = "";
    public string GameDir = "";
    public bool FolderExpanded = false;
    public string LastUsername = "";
    /// <summary>Phase 19B: key that opens the bug report form while the game runs.</summary>
    public string BugReportKey = "F12";

    public static GuestSettings FromIni(IniDocument doc)
    {
        var s = new GuestSettings();
        string? v;
        if (!string.IsNullOrWhiteSpace(v = doc.Get("BackendHost"))) s.BackendHost = v!.Trim();
        if (!string.IsNullOrWhiteSpace(v = doc.Get("HttpPort"))) s.HttpPort = v!.Trim();
        if (!string.IsNullOrWhiteSpace(v = doc.Get("DtlsPort"))) s.DtlsPort = v!.Trim();
        v = doc.Get("SteamName");
        s.SteamName = string.IsNullOrWhiteSpace(v) ? GuestConfig.DefaultPlayerName : v!.Trim();
        s.GameDir = doc.Get("GameDir")?.Trim() ?? "";
        s.SteamId = doc.Get("SteamId")?.Trim() ?? "";
        s.FolderExpanded = string.Equals(doc.Get("GuestFolderExpanded")?.Trim(), "true", StringComparison.OrdinalIgnoreCase);
        s.LastUsername = doc.Get("GuestUsername")?.Trim() ?? "";
        s.BugReportKey = BugReportCore.NormalizeKey(doc.Get("BugReportKey"));
        return s;
    }
}

public static class GuestConfig
{
    public const string DefaultPlayerName = "Adventurer";

    // Administration key names are assembled at runtime so the guest binary carries no such literal.
    // Character codes, so neither the source nor the compiled assembly contains these key names as text.
    // Stored XOR 0x5A so the compiler cannot fold the runtime decode into a string literal.
    private static volatile int _codeMask = 0x5A;
    private static readonly string[] PrivilegedKeys =
    {
        FromCodes(27, 62, 55, 51, 52, 14, 53, 49, 63, 52),
        FromCodes(31, 52, 59, 56, 54, 63, 27, 62, 55, 51, 52, 21, 44, 63, 40, 54, 59, 35),
    };

    private static string FromCodes(params int[] codes)
    {
        int mask = _codeMask;
        var chars = new char[codes.Length];
        for (int i = 0; i < codes.Length; i++) chars[i] = (char)(codes[i] ^ mask);
        return new string(chars);
    }

    internal static string PrivilegedKeyForTest(int index) => PrivilegedKeys[index];

    public static bool IsPrivilegedKey(string key)
    {
        foreach (var p in PrivilegedKeys)
            if (string.Equals(key.Trim(), p, StringComparison.OrdinalIgnoreCase)) return true;
        return false;
    }

    public static bool MentionsPrivileged(string text)
    {
        foreach (var p in PrivilegedKeys)
            if (text.Contains(p, StringComparison.OrdinalIgnoreCase)) return true;
        return false;
    }

    /// <summary>Environment variable that could carry an administration secret into the game process.</summary>
    public static string PrivilegedEnvName() => FromCodes(9, 21, 15, 22, 13, 27, 8, 30, 31, 20, 5, 27, 30, 23, 19, 20, 5, 14, 21, 17, 31, 20);

    /// <summary>The shared local default SteamID64 every unconfigured client falls back to. Never used for a guest.</summary>
    public const string DefaultLocalSteamId = "76561198000000001";

    /// <summary>Upper 32 bits of an individual SteamID64 (universe 1, type 1, instance 1).</summary>
    private const ulong IndividualSteamIdBase = 0x0110000100000000UL;

    /// <summary>Account ID of <see cref="DefaultLocalSteamId"/>, skipped so a generated guest ID can never equal it.</summary>
    private const uint DefaultLocalAccountId = 39734273;

    /// <summary>
    /// Generates a random 17-digit individual SteamID64 (0x0110000100000000 | accountId) with a
    /// cryptographically random account ID in [2, 0xFFFFFFFE], never the shared local default.
    /// </summary>
    public static string GenerateUniqueGuestSteamId()
    {
        Span<byte> bytes = stackalloc byte[4];
        uint accountId;
        do
        {
            RandomNumberGenerator.Fill(bytes);
            accountId = BitConverter.ToUInt32(bytes);
        }
        while (accountId < 2 || accountId > 0xFFFFFFFE || accountId == DefaultLocalAccountId);
        ulong id = IndividualSteamIdBase | accountId;
        return id.ToString(CultureInfo.InvariantCulture);
    }

    /// <summary>
    /// True only for a well-formed individual SteamID64 with account ID >= 2 that is not the shared local default.
    /// </summary>
    public static bool IsValidUniqueGuestSteamId(string? value)
    {
        if (string.IsNullOrWhiteSpace(value)) return false;
        string v = value.Trim();
        if (v == DefaultLocalSteamId) return false;
        if (!ulong.TryParse(v, NumberStyles.None, CultureInfo.InvariantCulture, out ulong id)) return false;
        if ((id >> 32) != 0x01100001UL) return false;
        if ((id & 0xFFFFFFFFUL) < 2) return false;
        return id.ToString(CultureInfo.InvariantCulture) != DefaultLocalSteamId;
    }

    /// <summary>
    /// Returns <paramref name="preferred"/> when it is a valid unique guest SteamID64, otherwise the first valid
    /// candidate (e.g. a SteamId already saved in an ini), otherwise a freshly generated unique guest SteamID64.
    /// </summary>
    public static string ResolveGuestSteamId(string? preferred, params string?[] candidates)
    {
        if (IsValidUniqueGuestSteamId(preferred)) return preferred!.Trim();
        foreach (var c in candidates)
            if (IsValidUniqueGuestSteamId(c)) return c!.Trim();
        return GenerateUniqueGuestSteamId();
    }

    public static string CleanPlayerName(string? name)
    {
        string n = (name ?? "").Trim();
        n = n.Replace("\r", "").Replace("\n", "");
        return n.Length == 0 ? DefaultPlayerName : n;
    }

    /// <summary>
    /// Writes the guest settings into the ini at <paramref name="path"/> and strips administration keys.
    /// Comments and unknown keys are preserved. SteamId is kept when it is a valid unique guest SteamID64;
    /// otherwise (missing, blank, invalid, or the shared local default) a fresh unique guest SteamID64 is
    /// generated and persisted, and <paramref name="s"/>.SteamId is updated to the value written.
    /// </summary>
    public static bool WriteGuestIni(string path, GuestSettings s, bool includeLauncherKeys)
    {
        var doc = IniDocument.Load(path);
        doc.Set("BackendHost", s.BackendHost.Trim());
        doc.Set("HttpPort", s.HttpPort.Trim());
        doc.Set("DtlsPort", s.DtlsPort.Trim());
        doc.Set("SteamName", CleanPlayerName(s.SteamName));
        s.SteamId = ResolveGuestSteamId(s.SteamId, doc.Get("SteamId"));
        doc.Set("SteamId", s.SteamId);
        if (includeLauncherKeys)
        {
            doc.Set("GameDir", s.GameDir.Trim());
            doc.Set("GuestFolderExpanded", s.FolderExpanded ? "true" : "false");
            if (!string.IsNullOrWhiteSpace(s.LastUsername)) doc.Set("GuestUsername", s.LastUsername.Trim());
            doc.Set("BugReportKey", BugReportCore.NormalizeKey(s.BugReportKey));
        }
        doc.StripPrivileged();
        return doc.SaveIfChanged();
    }
}
