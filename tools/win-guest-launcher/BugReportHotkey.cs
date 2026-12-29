using System.Runtime.InteropServices;
using System.Windows.Interop;
using System.Windows.Threading;

namespace SoulwardenGuestLauncher;

/// <summary>
/// Phase 19B: global bug-report hotkey (default F12). Registered with RegisterHotKey only while a NewWorld.exe
/// process exists (checked every 3 s). If RegisterHotKey fails (for example F12 reserved by a debugger),
/// a low-level keyboard hook (WH_KEYBOARD_LL) is used instead, limited to the key while the game is in the foreground.
/// </summary>
public sealed class BugReportHotkey : IDisposable
{
    public enum Method { None, RegisterHotKey, KeyboardHook }

    private const int WM_HOTKEY = 0x0312;
    private const int HotkeyId = 0x5B12;
    private const uint MOD_NOREPEAT = 0x4000;
    private const int WH_KEYBOARD_LL = 13;
    private const int WM_KEYDOWN = 0x0100, WM_KEYUP = 0x0101, WM_SYSKEYDOWN = 0x0104, WM_SYSKEYUP = 0x0105;

    [DllImport("user32.dll", SetLastError = true)] private static extern bool RegisterHotKey(IntPtr hWnd, int id, uint fsModifiers, uint vk);
    [DllImport("user32.dll")] private static extern bool UnregisterHotKey(IntPtr hWnd, int id);
    private delegate IntPtr LowLevelKeyboardProc(int nCode, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll", SetLastError = true)] private static extern IntPtr SetWindowsHookEx(int idHook, LowLevelKeyboardProc lpfn, IntPtr hMod, uint dwThreadId);
    [DllImport("user32.dll")] private static extern bool UnhookWindowsHookEx(IntPtr hhk);
    [DllImport("user32.dll")] private static extern IntPtr CallNextHookEx(IntPtr hhk, int nCode, IntPtr wParam, IntPtr lParam);
    [DllImport("kernel32.dll")] private static extern IntPtr GetModuleHandle(string? lpModuleName);

    [StructLayout(LayoutKind.Sequential)]
    private struct KBDLLHOOKSTRUCT { public uint vkCode; public uint scanCode; public uint flags; public uint time; public IntPtr dwExtraInfo; }

    private readonly HwndSource _source;
    private readonly DispatcherTimer _watch = new() { Interval = TimeSpan.FromSeconds(3) };
    private readonly Action _onPressed;
    private readonly LowLevelKeyboardProc _hookProc;
    private IntPtr _hook = IntPtr.Zero;
    private bool _registered;
    private bool _hookKeyDown;
    private bool _disposed;
    private uint _vk;

    public string KeyName { get; private set; }
    public Method ActiveMethod { get; private set; } = Method.None;
    public bool GameRunning { get; private set; }
    public event Action? StateChanged;

    public BugReportHotkey(IntPtr ownerHwnd, string keyName, Action onPressed)
    {
        _onPressed = onPressed;
        KeyName = BugReportCore.NormalizeKey(keyName);
        _vk = BugReportCore.VirtualKey(KeyName);
        _hookProc = HookCallback;
        var p = new HwndSourceParameters("SoulwardenBugReportHotkey")
        {
            Width = 0, Height = 0, WindowStyle = 0,
            ParentWindow = new IntPtr(-3), // HWND_MESSAGE
        };
        _source = new HwndSource(p);
        _source.AddHook(WndProc);
        _watch.Tick += (_, _) => Refresh();
        _watch.Start();
        Refresh();
    }

    public string DescribeState()
    {
        if (!GameRunning) return $"{KeyName} bug report: waiting for the game to start.";
        return ActiveMethod switch
        {
            Method.RegisterHotKey => $"{KeyName} bug report: active (RegisterHotKey).",
            Method.KeyboardHook => $"{KeyName} bug report: active (keyboard hook fallback; works while the game is in the foreground).",
            _ => $"{KeyName} bug report: could not register the hotkey.",
        };
    }

    public void SetKey(string keyName)
    {
        string k = BugReportCore.NormalizeKey(keyName);
        if (k == KeyName) return;
        Release();
        KeyName = k;
        _vk = BugReportCore.VirtualKey(k);
        Refresh();
    }

    /// <summary>Checks the game process and registers or releases the hotkey.</summary>
    public void Refresh()
    {
        if (_disposed) return;
        var (running, _, _) = BugReportCapture.FindGame();
        bool changed = running != GameRunning;
        GameRunning = running;
        if (running)
        {
            if (!_registered && _hook == IntPtr.Zero)
            {
                if (RegisterHotKey(_source.Handle, HotkeyId, MOD_NOREPEAT, _vk))
                {
                    _registered = true;
                    ActiveMethod = Method.RegisterHotKey;
                }
                else
                {
                    _hook = SetWindowsHookEx(WH_KEYBOARD_LL, _hookProc, GetModuleHandle(null), 0);
                    ActiveMethod = _hook != IntPtr.Zero ? Method.KeyboardHook : Method.None;
                }
                changed = true;
            }
        }
        else if (_registered || _hook != IntPtr.Zero || ActiveMethod != Method.None)
        {
            Release();
            changed = true;
        }
        if (changed) StateChanged?.Invoke();
    }

    private void Release()
    {
        if (_registered)
        {
            UnregisterHotKey(_source.Handle, HotkeyId);
            _registered = false;
        }
        if (_hook != IntPtr.Zero)
        {
            UnhookWindowsHookEx(_hook);
            _hook = IntPtr.Zero;
        }
        _hookKeyDown = false;
        ActiveMethod = Method.None;
    }

    private IntPtr WndProc(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        if (msg == WM_HOTKEY && wParam.ToInt32() == HotkeyId)
        {
            handled = true;
            if (GameRunning) Fire();
        }
        return IntPtr.Zero;
    }

    private IntPtr HookCallback(int nCode, IntPtr wParam, IntPtr lParam)
    {
        if (nCode >= 0 && GameRunning)
        {
            var info = Marshal.PtrToStructure<KBDLLHOOKSTRUCT>(lParam);
            if (info.vkCode == _vk)
            {
                int m = wParam.ToInt32();
                var (_, _, pid) = BugReportCapture.FindGame();
                bool gameFront = BugReportCapture.IsGameForeground(pid);
                if ((m == WM_KEYDOWN || m == WM_SYSKEYDOWN) && gameFront)
                {
                    if (!_hookKeyDown)
                    {
                        _hookKeyDown = true;
                        System.Windows.Threading.Dispatcher.CurrentDispatcher.BeginInvoke(Fire);
                    }
                    return new IntPtr(1);
                }
                if ((m == WM_KEYUP || m == WM_SYSKEYUP) && _hookKeyDown)
                {
                    _hookKeyDown = false;
                    return new IntPtr(1);
                }
            }
        }
        return CallNextHookEx(_hook, nCode, wParam, lParam);
    }

    private void Fire()
    {
        try { _onPressed(); } catch { }
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        _watch.Stop();
        Release();
        _source.RemoveHook(WndProc);
        _source.Dispose();
    }
}
