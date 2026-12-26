# GEX - Graphical Explorer

A fast, colorful disk space analyzer and file manager for Windows, built with C++17, Win32, Direct3D 11 and [Dear ImGui](https://github.com/ocornut/imgui).

GEX scans a whole drive or folder (hidden and system files included), sorts everything by size, and lets you clean up with the same file operations Windows Explorer uses.

## Download

Prebuilt `GEX.exe` (Windows 10/11, x64) is attached to each [release](https://github.com/LunaMoo/GEX/releases). No installer: unzip and run.

## Build

1. Open `GEX.sln` in Visual Studio 2022 or 2026 (workload: *Desktop development with C++*).
2. Select **Release | x64** and build (Ctrl+Shift+B).
3. Run `bin\Release\GEX.exe`.

Dear ImGui **v1.93.0** is already bundled in `third_party\imgui`, so no download is needed.
To update it later, run `setup.bat` (needs git): `setup.bat v1.93.0`, or `setup.bat master` for the latest version.

If Visual Studio asks to retarget the project (different Windows SDK or toolset), accept it.

Optional command line: `GEX.exe "D:\Some\Folder"` starts scanning that folder.

## Features

GEX has two modes; switch with the buttons in the menu bar or **Ctrl+M**, and turn either off in *Settings*:

- **Explorer mode**: a clean, fast file manager for everyday use. Folders open instantly (no scan) and update live.
  On the left: Quick access (Home, Desktop, Downloads...), your drives and the folder tree. Folder sizes can be
  calculated in the background (off by default) or for one folder from its right-click menu.
  *Analyze this folder* switches to the Analyzer for it.
- **Analyzer mode**: everything below - scan, sizes, treemap, largest files, file types, live monitor.

**Everyday use**
- **System tray and global shortcut**: GEX stays in the tray and opens from anywhere with **Win+Shift+E**
  (Windows itself uses Win+E for Explorer); pick another key in *Settings*. Optionally starts with Windows, in the tray.
  Only one GEX runs: starting it again just brings it to the front.
- **Paste pictures and text as files**: Ctrl+V in a folder when the clipboard holds a picture (screenshot, copied
  image) saves it as a lossless `.png`; copied text becomes a `.txt`. Type a name right away, like a new folder.
- **Built-in command line** (optional, *Settings > Explorer mode*, then **Ctrl+`** or the toolbar button): a panel
  under the file list where you type `cmd` commands for the open folder and see the output of the programs you run
  from GEX (colours stripped, progress lines updated in place). `cd`, `d:` and `cls` work as in cmd and the file list
  follows `cd`; `set NAME=value` is remembered for later commands. While a program runs, what you type goes to it,
  and **Stop** ends it with everything it started. Up/Down: history (kept between sessions); Tab: complete file names.
  Right-click an `.exe`/`.bat`/`.cmd`/`.ps1`/`.py` file > *Run in command line*. Full-screen interactive programs
  (editors, REPL prompts) still want a real terminal: the *Terminal* button opens one in the same folder.
- **Everything optional**: *Settings* turns off any tab, the Recycle Bin card, the drive bar, the folder tree, live
  updates... Turned-off features use no memory or CPU, and GEX draws nothing while it sits in the tray.

**Scanning**
- Multithreaded scanner (`FindFirstFileExW` with large fetch). Uses about 3 threads on spinning hard drives and more on SSD/NVMe (auto-detected, adjustable in *View*).
- Counts hidden and system files, `pagefile.sys`, `hiberfil.sys` and so on. Junctions and symlinks are shown but not followed, so nothing is counted twice.
- Progress bar shows real progress for drive scans (bytes found vs. used space). *Stop* keeps the partial result.
- **Fast NTFS scan** (WizTree-style): when GEX runs as administrator it reads the NTFS master file table directly, so a whole drive takes seconds. It turns on automatically for NTFS drives and falls back to the normal scan otherwise (*View > Fast NTFS scan*). Hard-linked files are counted once in this mode, and NTFS metadata files (`$MFT`, `$LogFile`...) show up in the drive root.
- Long path support (`\\?\`) and network shares (`\\server\share`).
- *File > Restart as administrator* to include folders that need admin rights.

**Explorer tab** (works like Windows Explorer)
- Back / forward / up, clickable breadcrumb path (click empty space or Ctrl+L to type a path), folder tree on the left sorted by size with % bars. The tree's *View* button switches between a classic tree with lines and [+]/[-] boxes and Dear ImGui arrows, and between sizes pinned on the right (default) or on the left. Long folder names scroll with their own scrollbar under the name column (or Shift + mouse wheel) while sizes stay visible.
- Real Windows file icons, a size bar per row, sortable and reorderable columns, per-folder filter.
- Multi-select (Ctrl / Shift / Ctrl+A) and Explorer-style box selection: drag anywhere except on a name (other columns, empty space below the list) to draw a selection box. Hold Ctrl to add to the selection; the list auto-scrolls at the edges. Keyboard navigation, double click to open.
- Optional treemap under the list (drag the splitter to resize).

**Treemap tab**: a squarified, nested, cushion-shaded map of every file in the folder, colored by file type. Click to select, double click to zoom into a folder, right click for the menu.

**Largest tab**: every file (or folder) on the scanned drive, biggest first. Filter by name, type group, minimum size, or current folder only. *Export CSV* saves the list.

**File types tab**: group by media type (Videos, Music & Audio, Images, Archives, Documents, Source Code, Programs, Disc Images, Temp & Logs, Other) or by extension. Shows a donut chart and a table, and lists the files of the selected group. Click a color swatch to change a group's color.

**Recent changes tab**
- *Live monitor*: real-time list of created, modified, deleted and renamed files under any folder (`ReadDirectoryChangesW`). Shows size, growth and change count, with fresh changes highlighted. **Start / Pause / Resume / Stop / Clear**. Pause freezes the list while still recording changes. It can also update the scan results live, has a filter, and takes exclusions (e.g. `\AppData\Local\Temp; .log`).
- *Recently modified (from scan)*: files changed in the last 15 min / hour / day / week / month / year.

**File operations** (all lists, the tree and the treemap)
- Right click opens the GEX menu: Open, Open with, Show in Windows Explorer, Open in Treemap, Open terminal here, Cut / Copy / Paste, Copy path / name, Rename, Delete (Recycle Bin), Delete permanently, Rescan, Properties.
- *Show more options* or **Shift+F10** opens the real Windows context menu, including shell extensions like 7-Zip, Send to, antivirus scans and so on. Shift + right click shows the extended verbs. *View > Right click opens the Windows menu* makes it the default.
- Copy, cut and paste use the Windows clipboard, so they work both ways with Explorer.
- Drag files out of GEX (grab them by the name) into Explorer, the desktop or other apps.
- **Drop files into GEX** from Explorer or anywhere else: onto a folder row, a folder in the tree, the treemap or the path bar, or onto empty space in the file list for the current folder. Like Explorer, it moves on the same drive and copies across drives; Shift forces a move and Ctrl forces a copy. Dropping a folder onto the drive bar or the start screen analyzes it.
- **Recycle Bin**: the drive bar shows how much space the Recycle Bin uses (per drive in the tooltip). Click it to empty it, or right-click to open it or empty a single drive's bin. Also in *File > Empty Recycle Bin*.
- Copying, moving, deleting and renaming go through `IFileOperation`, with the usual Windows progress, conflict and undo behavior. GEX always asks before deleting.

## Keyboard shortcuts

| Keys | Action |
|---|---|
| Enter / double click | Open |
| Backspace, Alt+Up | Parent folder |
| Alt+Left / Alt+Right, mouse buttons 4/5 | Back / forward |
| Del / Shift+Del | Recycle Bin / delete permanently |
| F2 | Rename |
| Ctrl+C / Ctrl+X / Ctrl+V | Copy / cut / paste |
| Ctrl+Shift+C | Copy full path |
| Ctrl+A | Select all |
| Ctrl+Shift+N | New folder |
| Alt+Enter | Properties |
| Shift+F10, Menu key | Windows context menu |
| F5 / Ctrl+F5 | Refresh (Explorer mode) or rescan current folder / everything (Analyzer) |
| Ctrl+F | Filter current folder |
| Ctrl+L, F4, Alt+D | Type a path |
| Win+Shift+E | Open GEX from anywhere (configurable) |
| Ctrl+M | Switch Explorer / Analyzer mode |
| Ctrl+, | Settings |
| Ctrl+` | Show / hide the command line (Explorer mode) |
| Ctrl+1 to Ctrl+5 | Switch Analyzer tabs |
| Drag outside the names | Box select (Ctrl adds) |

## Notes

- Sizes are logical file sizes, as in Explorer's "Size" column, not "size on disk". Hard-linked files (e.g. in `C:\Windows\WinSxS`) are counted once per link, so that folder looks bigger than its real usage. OneDrive "online-only" files show their full size and are marked *Cloud* in the tooltip.
- Settings, window layout and CSV exports are stored in `%APPDATA%\GEX`.

## Project layout

```
GEX.sln / GEX.vcxproj     Visual Studio solution (x64 Debug/Release)
src/main.cpp              Win32 window, D3D11, fonts, idle-friendly main loop
src/App*.cpp, App.h       UI and application logic (AppUI = chrome/dialogs, AppViews = tabs)
src/Scanner.*             multithreaded scanner (+ MFT fast path)
src/MftReader.*           NTFS master file table parser
src/FileTree.*            in-memory tree (arena allocated) + live mutations
src/Watcher.*             ReadDirectoryChangesW live monitor
src/ShellOps.*            IFileOperation, IContextMenu, clipboard (incl. paste as PNG/TXT), drag & drop, properties
src/SystemIntegration.*   tray icon, global hotkey, single instance, start with Windows
src/AppConsole.cpp        built-in command line panel
src/ConsoleRunner.*       runs commands through cmd.exe with captured output (job object for Stop)
src/ConsoleLog.*          output lines: ANSI codes, \r progress updates, backspace, tabs
src/Treemap.*             squarified treemap renderer
src/IconCache.*           shell icons -> D3D11 textures
src/FileTypes.*           extension -> media group table and colors
third_party/imgui         Dear ImGui v1.93.0 (MIT license)
res/                      icon, manifest (PerMonitorV2 DPI, long paths), version info
```

## License

GEX is free software, released under the **GNU General Public License v3.0**. See [LICENSE](LICENSE).

It bundles [Dear ImGui](https://github.com/ocornut/imgui) by Omar Cornut and contributors, which is under the MIT license (`third_party/imgui/LICENSE.txt`).
