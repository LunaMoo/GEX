// GEX - Graphical Explorer
#include "SystemIntegration.h"
#include "Util.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

namespace gex::sys
{
    static HWND   g_hwnd = nullptr;
    static Events g_events;
    static bool   g_trayVisible = false;
    static bool   g_closeToTray = true;
    static bool   g_hotkeyActive = false;
    static UINT   g_taskbarCreated = 0;
    static HANDLE g_instanceMutex = nullptr;
    static bool   g_secondary = false;

    static constexpr UINT    kTrayMsg = WM_APP + 1;
    static constexpr UINT    kTrayId = 1;
    static constexpr int     kHotkeyId = 0x4745;          // 'GE'
    static constexpr ULONG_PTR kCopyDataOpen = 0x47455801; // "GEX\1"
    static constexpr const wchar_t* kWindowClass = L"GEX_MainWindow";
    static constexpr const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

    void SetSecondary(bool secondary) { g_secondary = secondary; }
    const wchar_t* WindowClassName() { return g_secondary ? L"GEX_ExtraWindow" : L"GEX_MainWindow"; }

    bool LaunchNewWindow(const std::wstring& path)
    {
        wchar_t exe[MAX_PATH * 4];
        const DWORD n = ::GetModuleFileNameW(nullptr, exe, (DWORD)(sizeof(exe) / sizeof(exe[0])));
        if (!n) return false;
        std::wstring cmd = L"\"" + std::wstring(exe, n) + L"\" --window";
        if (!path.empty())
        {
            std::wstring p = path;
            if (p.size() > 1 && p.back() == L'\\') p.push_back(L'\\');   // "C:\" would escape the closing quote
            cmd += L" \"" + p + L"\"";
        }
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!::CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
        ::AllowSetForegroundWindow(pi.dwProcessId);
        ::CloseHandle(pi.hThread);
        ::CloseHandle(pi.hProcess);
        return true;
    }

    void Init(void* hwnd, Events events)
    {
        g_hwnd = (HWND)hwnd;
        g_events = std::move(events);
        g_taskbarCreated = ::RegisterWindowMessageW(L"TaskbarCreated");   // Explorer restarted -> re-add the icon
    }

    void Shutdown()
    {
        SetTrayIcon(false);
        SetHotkey(0, 0);
    }

    // ------------------------------------------------------------------ tray icon
    static bool AddTrayIcon()
    {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = g_hwnd;
        nid.uID = kTrayId;
        nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
        nid.uCallbackMessage = kTrayMsg;
        nid.hIcon = (HICON)::LoadImageW(::GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
                                        ::GetSystemMetrics(SM_CXSMICON), ::GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
        if (!nid.hIcon) nid.hIcon = ::LoadIconW(nullptr, (LPCWSTR)IDI_APPLICATION);
        wcscpy_s(nid.szTip, L"GEX - Graphical Explorer");
        if (!::Shell_NotifyIconW(NIM_ADD, &nid)) return false;
        nid.uVersion = NOTIFYICON_VERSION_4;
        ::Shell_NotifyIconW(NIM_SETVERSION, &nid);
        return true;
    }

    void SetTrayIcon(bool visible)
    {
        if (g_secondary) visible = false;
        if (visible == g_trayVisible || !g_hwnd) return;
        if (visible) g_trayVisible = AddTrayIcon();
        else
        {
            NOTIFYICONDATAW nid{};
            nid.cbSize = sizeof(nid);
            nid.hWnd = g_hwnd;
            nid.uID = kTrayId;
            ::Shell_NotifyIconW(NIM_DELETE, &nid);
            g_trayVisible = false;
        }
    }

    bool TrayVisible() { return g_trayVisible; }
    void SetCloseToTray(bool enabled) { g_closeToTray = enabled; }

    static void ShowTrayMenu()
    {
        HMENU menu = ::CreatePopupMenu();
        ::AppendMenuW(menu, MF_STRING, 1, L"Open GEX");
        ::AppendMenuW(menu, MF_STRING, 5, L"New window");
        ::AppendMenuW(menu, MF_STRING, 2, L"Settings...");
        ::AppendMenuW(menu, MF_STRING | (StartsWithWindows() ? MF_CHECKED : 0), 4, L"Start with Windows");
        ::AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        ::AppendMenuW(menu, MF_STRING, 3, L"Exit");
        ::SetMenuDefaultItem(menu, 1, FALSE);
        POINT pt{};
        ::GetCursorPos(&pt);
        ::SetForegroundWindow(g_hwnd);   // required so the menu closes when clicking elsewhere
        const int cmd = (int)::TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, g_hwnd, nullptr);
        ::PostMessageW(g_hwnd, WM_NULL, 0, 0);
        ::DestroyMenu(menu);
        if (cmd == 1 && g_events.onActivate) g_events.onActivate();
        if (cmd == 2 && g_events.onSettings) g_events.onSettings();
        if (cmd == 3 && g_events.onExit) g_events.onExit();
        if (cmd == 4) SetStartWithWindows(!StartsWithWindows());
        if (cmd == 5) LaunchNewWindow(std::wstring());
    }

    // ------------------------------------------------------------------ window
    void ShowMainWindow()
    {
        if (!g_hwnd) return;
        if (::IsIconic(g_hwnd)) ::ShowWindow(g_hwnd, SW_RESTORE);
        else ::ShowWindow(g_hwnd, SW_SHOW);
        ::SetForegroundWindow(g_hwnd);
        ::SetActiveWindow(g_hwnd);
    }

    void HideMainWindow()
    {
        if (g_hwnd) ::ShowWindow(g_hwnd, SW_HIDE);
    }

    bool MainWindowVisible() { return g_hwnd && ::IsWindowVisible(g_hwnd) && !::IsIconic(g_hwnd); }

    // ------------------------------------------------------------------ hotkey
    bool SetHotkey(uint32_t mods, uint32_t vk)
    {
        if (!g_hwnd) return false;
        if (g_hotkeyActive) { ::UnregisterHotKey(g_hwnd, kHotkeyId); g_hotkeyActive = false; }
        if (g_secondary) return true;
        if (vk == 0) return true;
        g_hotkeyActive = ::RegisterHotKey(g_hwnd, kHotkeyId, (mods & 0xF) | MOD_NOREPEAT, vk) != FALSE;
        return g_hotkeyActive;
    }

    std::string HotkeyName(uint32_t mods, uint32_t vk)
    {
        if (vk == 0) return "None";
        std::string s;
        if (mods & kModWin) s += "Win+";
        if (mods & kModCtrl) s += "Ctrl+";
        if (mods & kModAlt) s += "Alt+";
        if (mods & kModShift) s += "Shift+";
        if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) s += (char)vk;
        else if (vk >= VK_F1 && vk <= VK_F24) s += "F" + std::to_string(vk - VK_F1 + 1);
        else
        {
            wchar_t name[64] = {};
            const UINT sc = ::MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
            if (sc && ::GetKeyNameTextW((LONG)(sc << 16), name, 63) > 0) s += ToUtf8(name);
            else s += "Key " + std::to_string(vk);
        }
        return s;
    }

    // ------------------------------------------------------------------ messages
    bool HandleMessage(unsigned msg, uintptr_t wParam, intptr_t lParam, intptr_t* result)
    {
        if (msg == kTrayMsg)
        {
            switch (LOWORD(lParam))
            {
            case NIN_SELECT:
            case NIN_KEYSELECT:
            case WM_LBUTTONDBLCLK:
                if (g_events.onActivate) g_events.onActivate();
                break;
            case WM_CONTEXTMENU:
                ShowTrayMenu();
                break;
            }
            if (result) *result = 0;
            return true;
        }
        if (g_taskbarCreated && msg == g_taskbarCreated)
        {
            if (g_trayVisible) { g_trayVisible = false; SetTrayIcon(true); }
            return false;
        }
        if (msg == WM_HOTKEY && (int)wParam == kHotkeyId)
        {
            if (g_events.onHotkey) g_events.onHotkey(); else if (g_events.onActivate) g_events.onActivate();
            if (result) *result = 0;
            return true;
        }
        if (msg == WM_CLOSE && g_trayVisible && g_closeToTray)
        {
            HideMainWindow();
            if (result) *result = 0;
            return true;
        }
        if (msg == WM_COPYDATA)
        {
            const COPYDATASTRUCT* cds = (const COPYDATASTRUCT*)lParam;
            if (cds && cds->dwData == kCopyDataOpen)
            {
                std::wstring path;
                if (cds->lpData && cds->cbData >= sizeof(wchar_t))
                    path.assign((const wchar_t*)cds->lpData, cds->cbData / sizeof(wchar_t));
                while (!path.empty() && path.back() == L'\0') path.pop_back();
                if (path.empty()) { if (g_events.onHotkey) g_events.onHotkey(); else if (g_events.onActivate) g_events.onActivate(); }
                else
                {
                    if (g_events.onActivate) g_events.onActivate();
                    if (g_events.onOpenPath) g_events.onOpenPath(path);
                }
                if (result) *result = TRUE;
                return true;
            }
        }
        return false;
    }

    // ------------------------------------------------------------------ start with Windows
    static std::wstring RunCommand()
    {
        wchar_t exe[MAX_PATH * 4];
        const DWORD n = ::GetModuleFileNameW(nullptr, exe, (DWORD)(sizeof(exe) / sizeof(exe[0])));
        return L"\"" + std::wstring(exe, n) + L"\" --tray";
    }

    bool SetStartWithWindows(bool enabled)
    {
        HKEY key;
        if (::RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) return false;
        LSTATUS st;
        if (enabled)
        {
            const std::wstring cmd = RunCommand();
            st = ::RegSetValueExW(key, L"GEX", 0, REG_SZ, (const BYTE*)cmd.c_str(), (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
        }
        else
        {
            st = ::RegDeleteValueW(key, L"GEX");
            if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
        }
        ::RegCloseKey(key);
        return st == ERROR_SUCCESS;
    }

    bool StartsWithWindows()
    {
        wchar_t buf[MAX_PATH * 4];
        DWORD size = sizeof(buf);
        if (::RegGetValueW(HKEY_CURRENT_USER, kRunKey, L"GEX", RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return false;
        return _wcsicmp(buf, RunCommand().c_str()) == 0;   // points at this GEX.exe
    }

    // ------------------------------------------------------------------ single instance
    bool ForwardToRunningInstance(const std::wstring& path, bool forward)
    {
        g_instanceMutex = ::CreateMutexW(nullptr, FALSE, L"Local\\GEX_GraphicalExplorer_Instance");
        if (::GetLastError() != ERROR_ALREADY_EXISTS || !forward) return false;
        HWND other = nullptr;
        for (int i = 0; i < 20 && !other; ++i)   // the other instance may still be starting
        {
            other = ::FindWindowW(kWindowClass, nullptr);
            if (!other) ::Sleep(100);
        }
        if (!other) return false;
        DWORD pid = 0;
        ::GetWindowThreadProcessId(other, &pid);
        ::AllowSetForegroundWindow(pid);   // we were just started by the user, so we may pass focus on
        COPYDATASTRUCT cds{};
        cds.dwData = kCopyDataOpen;
        cds.cbData = (DWORD)((path.size() + 1) * sizeof(wchar_t));
        cds.lpData = (void*)path.c_str();
        DWORD_PTR res = 0;
        // fails when the running GEX is elevated and we are not (UIPI): then just start a second window
        return ::SendMessageTimeoutW(other, WM_COPYDATA, 0, (LPARAM)&cds, SMTO_ABORTIFHUNG, 3000, &res) != 0 && res == TRUE;
    }
}
