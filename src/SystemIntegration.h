// GEX - Graphical Explorer
// Windows desktop integration: tray icon, global hotkey, single instance, start with Windows,
// close-to-tray. Header is free of <windows.h>.
#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace gex::sys
{
    // Modifier bits (same values as MOD_ALT/MOD_CONTROL/MOD_SHIFT/MOD_WIN)
    enum : uint32_t { kModAlt = 0x1, kModCtrl = 0x2, kModShift = 0x4, kModWin = 0x8 };

    struct Events
    {
        std::function<void()> onActivate;                    // tray click: show GEX
        std::function<void()> onHotkey;                      // global shortcut, or GEX.exe started again without a path
        std::function<void()> onSettings;                    // tray menu "Settings"
        std::function<void()> onExit;                        // tray menu "Exit"
        std::function<void(const std::wstring&)> onOpenPath; // another GEX.exe was started with a path
    };

    void Init(void* hwnd, Events events);
    // Extra windows are separate GEX processes started with --window: no tray, no hotkey, own window class.
    void SetSecondary(bool secondary);
    const wchar_t* WindowClassName();
    bool LaunchNewWindow(const std::wstring& path);   // start "GEX.exe --window [path]"
    void Shutdown();

    // Must be called first in WndProc. Handles tray clicks, the hotkey, close-to-tray and
    // messages from a second instance.
    bool HandleMessage(unsigned msg, uintptr_t wParam, intptr_t lParam, intptr_t* result);

    void SetTrayIcon(bool visible);
    void SetCloseToTray(bool enabled);          // only effective while the tray icon is visible
    bool TrayVisible();

    // Global hotkey (vk = virtual key code, 0 disables). Returns false if another program owns it.
    bool SetHotkey(uint32_t mods, uint32_t vk);
    std::string HotkeyName(uint32_t mods, uint32_t vk);

    void ShowMainWindow();                      // restore, show and bring to front
    void HideMainWindow();                      // hide to the tray
    bool MainWindowVisible();

    // HKCU\...\Run entry ("GEX.exe --tray")
    bool SetStartWithWindows(bool enabled);
    bool StartsWithWindows();

    // Single instance: returns true when another GEX is already running; that instance is
    // activated and receives 'path' (may be empty). Call before creating the window.
    // forward = false only claims the instance (used by "Restart as administrator").
    bool ForwardToRunningInstance(const std::wstring& path, bool forward = true);
}
