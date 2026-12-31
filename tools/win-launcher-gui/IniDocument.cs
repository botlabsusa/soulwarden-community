using System.IO;
using System.Text;

namespace SoulwardenLauncher;

/// <summary>
/// Line-preserving reader/writer for soulwarden.ini. Only the values of keys it is asked to
/// change are rewritten; comments, blank lines, unknown keys, other sections, AdminToken,
/// line endings and BOM are kept exactly as they were.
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

    /// <summary>Returns the value of a key in [Soulwarden], or null.</summary>
    public string? Get(string key)
    {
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
        bool inSection = false;
        bool sawSection = false;
        int lastIndex = -1;
        int insertAfter = -1; // last non-blank line of the section
        for (int i = 0; i < _lines.Count; i++)
        {
            if (IsSectionHeader(_lines[i], out var name))
            {
                if (inSection) break; // left our section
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
            // keep trailing whitespace/comment-free tail spacing as-is is unnecessary; values are simple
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

        // Insert after the last content line of the section.
        int at = insertAfter + 1;
        string endingForNew = _defaultEnding;
        if (at - 1 >= 0 && _endings[at - 1].Length == 0)
        {
            // previous line had no newline: give it one
            _endings[at - 1] = _defaultEnding;
        }
        string newEnding = at < _lines.Count ? _defaultEnding : (at - 1 >= 0 ? _endings[at - 1] : "");
        // If appending at end of file, keep whether file ended with newline.
        if (at >= _lines.Count && at - 1 >= 0) newEnding = _endings[at - 1];
        _lines.Insert(at, key + "=" + value);
        _endings.Insert(at, at >= _lines.Count - 1 ? newEnding : _defaultEnding);
    }

    private void Append(string line, string ending)
    {
        if (_lines.Count > 0 && _endings[^1].Length == 0) _endings[^1] = _defaultEnding;
        _lines.Add(line);
        _endings.Add(ending == "" ? "" : ending);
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
        string tmp = Path + ".tmp-" + Guid.NewGuid().ToString("N");
        File.WriteAllBytes(tmp, all);
        if (File.Exists(Path)) File.Replace(tmp, Path, null);
        else File.Move(tmp, Path);
        Exists = true;
        return true;
    }
}

public sealed class LauncherSettings
{
#if SOULWARDEN_PUBLIC
    public string BackendHost = "";
    public string HttpPort = "32200";
    public string DtlsPort = "32210";
    public string SteamId = "";
    public string SteamName = "Adventurer";
#else
    public string BackendHost = "";
    public string HttpPort = "32200";
    public string DtlsPort = "32210";
    public string SteamId = "";
    public string SteamName = "Adventurer";
#endif
    public string AdminToken = "";
    public string GameDir = "";
    public bool EnableAdminOverlay = true;
    public bool OptionsExpanded = true;
    public bool SoloTuningExpanded = false;

    public static bool ParseBool(string? s, bool fallback)
    {
        if (s == null) return fallback;
        s = s.Trim().ToLowerInvariant();
        if (s is "1" or "true" or "yes" or "on") return true;
        if (s is "0" or "false" or "no" or "off") return false;
        return fallback;
    }

    public static LauncherSettings FromIni(IniDocument doc)
    {
        var s = new LauncherSettings();
        string? v;
        if (!string.IsNullOrWhiteSpace(v = doc.Get("BackendHost"))) s.BackendHost = v!.Trim();
        if (!string.IsNullOrWhiteSpace(v = doc.Get("HttpPort"))) s.HttpPort = v!.Trim();
        if (!string.IsNullOrWhiteSpace(v = doc.Get("DtlsPort"))) s.DtlsPort = v!.Trim();
        s.SteamId = doc.Get("SteamId")?.Trim() ?? "";
        v = doc.Get("SteamName");
        if (v != null) s.SteamName = v.Trim();
        s.AdminToken = doc.Get("AdminToken")?.Trim() ?? "";
        s.GameDir = doc.Get("GameDir")?.Trim() ?? "";
        s.EnableAdminOverlay = ParseBool(doc.Get("EnableAdminOverlay"), true);
        s.OptionsExpanded = ParseBool(doc.Get("LauncherOptionsExpanded"), true);
        s.SoloTuningExpanded = ParseBool(doc.Get("LauncherSoloTuningExpanded"), false);
        return s;
    }
}
