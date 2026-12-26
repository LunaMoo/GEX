// GEX - Graphical Explorer
// Application state + Dear ImGui user interface.
#pragma once
#include "FileTree.h"
#include "Scanner.h"
#include "ShellOps.h"
#include "Treemap.h"
#include "Watcher.h"
#include "ConsoleLog.h"
#include "ConsoleRunner.h"
#include "SystemIntegration.h"
#include "imgui.h"
#include <deque>
#include <functional>
#include <map>
#include <future>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gex
{
    struct Settings
    {
        bool  showHidden = true;          // hidden files are always counted; this only affects lists
        bool  showSystem = true;
        int   threads = 0;                // 0 = auto
        bool  fastNtfs = true;            // read the NTFS MFT directly when running as administrator
        bool  nativeMenuByDefault = false;// right click shows the Windows menu directly
        bool  treemapInExplorer = true;
        float treemapSplit = 0.42f;       // fraction of explorer height used by the treemap
        bool  treemapLabels = true;
        bool  treemapCushion = true;
        bool  liveUpdateTree = true;      // apply monitor events to scan results
        bool  liveFilesOnly = false;
        int   recentWindow = 1;           // index into recent-window table
        float leftPaneWidth = 330.0f;
        int   treeStyle = 0;              // folder tree: 0 classic lines with [+]/[-], 1 arrows
        bool  treeSizesFirst = false;     // folder tree: size columns on the left instead of pinned on the right
        std::wstring lastPath;
        // modes and optional features (anything turned off costs no memory or CPU)
        int   mode = 0;                   // last used: 0 Explorer, 1 Analyzer
        int   startMode = 2;              // 0 Explorer, 1 Analyzer, 2 last used
        bool  explorerMode = true;
        bool  analyzerMode = true;
        int   startFolder = 0;            // Explorer mode: 0 last folder, 1 home folder
        std::wstring browsePath;          // last Explorer mode folder
        bool  liveFolder = true;          // Explorer mode: update the open folder live
        bool  folderSizes = false;        // Explorer mode: calculate folder sizes in the background
        bool  explorerTree = true;        // Explorer mode: folder tree + quick access on the left
        bool  explorerDriveBar = false;   // Explorer mode: drive cards above the list
        bool  tabTreemap = true, tabLargest = true, tabTypes = true, tabRecent = true;
        bool  recycleCard = true;
        bool  pasteAsFile = true;         // paste copied pictures as .png and text as .txt
        bool  renameAfterPaste = true;
        bool  consoleEnabled = false;     // Explorer mode: built-in command line available (Ctrl+`)
        bool  consoleVisible = true;      // ...and currently shown under the file list
        float consoleSplit = 0.32f;       // fraction of the Explorer view used by the command line
        bool  dualEnabled = false;        // Explorer mode: side-by-side panes available (Commander style)
        bool  dualVisible = true;         // ...and currently shown
        float paneSplit = 0.5f;
        std::wstring otherPanePath;       // folder of the pane that was not active (older settings)
        int   activePane = 0;             // 0 = left, 1 = right
        bool  tabsEnabled = true;         // Explorer mode: tabs above the file list
        std::wstring tabs[2];             // open tabs per side, '|' separated
        int   tabIdx[2] = { 0, 0 };
        bool  hotkeyNewWindow = true;     // the global shortcut opens another window when GEX is already on screen
        // desktop integration
        bool  trayIcon = true;
        bool  closeToTray = true;
        uint32_t hotkeyMods = 0x8 | 0x4;  // Win+Shift
        uint32_t hotkeyVk = 'E';
        std::string  liveExclude = "";    // ';' separated substrings
    };

    // A table of nodes (explorer folder contents, flat search results, ...)
    struct ListState
    {
        std::vector<Node*> rows;
        uint64_t key = ~0ull;
        uint64_t version = 0;            // tree version the rows were built from
        double   builtAt = -1.0;
        int      sortCol = -1;
        bool     sortAsc = false;
        bool     sortDirty = true;
        int      anchor = -1;            // shift-click anchor (row index)
        int      focus = -1;             // keyboard focus (row index)
        bool     scrollToFocus = false;
        uint64_t totalSize = 0;          // sum of rows
        // rubber-band selection
        bool     boxPending = false;     // mouse down, waiting for the drag threshold
        bool     boxActive = false;
        ImVec2   boxStart = ImVec2(0, 0);// content space of the table's scrolling window
        std::vector<Node*> boxBase;      // selection kept when Ctrl was held
        // row geometry (content space), measured while drawing
        float    rowY0 = -1e30f;
        float    pitch = 0.0f;
        int      measuredRow = -1;
        float    measuredY = 0.0f;
    };

    enum ListMode { List_Explorer, List_Flat, List_FlatRecent, List_Browse };   // Browse = Explorer mode file list
    inline bool IsFolderList(ListMode m) { return m == List_Explorer || m == List_Browse; }

    struct RecentEntry
    {
        std::wstring path;
        std::string  nameUtf8, dirUtf8;
        uint64_t firstTime = 0, lastTime = 0;
        uint64_t size = 0, prevSize = 0;
        uint32_t lastAction = 0;
        uint32_t count = 0;
        uint32_t attrs = 0;
        uint8_t  category = Cat_Other;
        bool     isDir = false;
        bool     exists = true;
        bool     selected = false;
    };

    struct TypeStat
    {
        std::string key;          // category name or extension
        int      cat = Cat_Other;
        int      catIndex = -1;   // >= 0 when grouping by category
        uint64_t size = 0;
        uint64_t count = 0;
    };

    class App final : public shell::DropHandler
    {
    public:
        void Init(void* hwnd, const std::wstring& startPath);
        void Shutdown();
        void Frame();                 // build the UI (between NewFrame and Render)
        void PostFrame();             // run blocking native UI (menus, drag & drop, dialogs) after Present
        bool NeedsFastRefresh() const;// scanning / animations -> render continuously
        bool NeedsSlowRefresh() const;// live monitor running -> refresh a few times per second
        bool WantsQuit() const { return m_quit; }
        void SetUiScale(float s) { m_uiScale = s; }
        bool StartHidden() const { return m_startHidden; }
        void OpenSettings() { m_showSettings = true; }
        void RequestQuit() { m_quit = true; }
        void OpenPath(const std::wstring& path);     // from the command line or a second GEX.exe
        void SetStartArgs(bool tray, bool analyze, bool secondary = false) { m_startHidden = tray; m_startAnalyze = analyze; m_secondary = secondary; }
        bool HotkeyOpensNewWindow() const { return m_set.hotkeyNewWindow; }
        bool IsSecondary() const { return m_secondary; }

        // shell::DropHandler: files dragged onto the GEX window
        uint32_t OnDragOver(const std::vector<std::wstring>& paths, int x, int y, uint32_t keys, uint32_t allowed) override;
        void     OnDragLeave() override;
        void     OnDrop(const std::vector<std::wstring>& paths, int x, int y, uint32_t keys, uint32_t effect) override;

    private:
        // ---- scanning
        void StartScan(const std::wstring& path);
        void PollScanner();
        void QueueSubtreeScan(const std::wstring& path);
        void PollSubScans();
        void ShallowRefresh(Node* dir);
        void ValidatePaths(const std::vector<std::wstring>& paths);
        void ScheduleRefresh(const std::wstring& dir, double delay);
        void PollScheduledRefresh();

        // ---- modes (Explorer = instant browsing, Analyzer = scan + size views)
        enum { Mode_Explorer = 0, Mode_Analyzer = 1 };
        bool IsBrowse() const { return m_mode == Mode_Explorer; }
        void SetMode(int mode);
        bool BrowseTo(const std::wstring& path, bool addHistory = true);
        std::wstring DefaultBrowsePath() const;
        void EnterFolder(Node* dir);                 // Explorer mode: list, watch, size the open folder
        void PollFolderWatcher();
        void ResetViews();                           // forget every pointer into the current tree
        void DrawBrowseView();
        void DrawQuickAccess();
        void DrawSettings();
        void ApplySystemSettings();
        bool PasteClipboardAsFile(Node* dir, uint32_t kind);

        // ---- side-by-side panes (Explorer mode, optional). The active pane lives in the normal
        // members (m_tree, m_cur, selection...); the other side's current tab is kept in m_tabs and swapped in to draw it.
        struct PaneState
        {
            std::unique_ptr<FileTree> tree;
            Node* cur = nullptr;
            Node* reveal = nullptr;
            std::vector<std::wstring> back, fwd;
            std::vector<Node*> sel;
            std::unordered_set<const Node*> selSet;
            ListState list;
            char filter[256] = {};
            std::unique_ptr<Watcher> watcher;
            std::unordered_set<const Node*> treeOpen;
            std::wstring lazyPath;        // folder to open when the tab is first shown
            int uid = 0;
        };
        bool DualActive() const { return IsBrowse() && m_set.dualEnabled && m_set.dualVisible; }
        void SwapPane();                              // active side <-> other side's current tab
        void AdoptSwappedSide();                      // after SwapPane(): make the other side the active one
        void SwapState(PaneState& p);
        std::unique_ptr<PaneState> MakePane(const std::wstring& path);
        PaneState& OtherPane() { const int s = 1 - m_activePane; return *m_tabs[s][(size_t)m_tabIdx[s]]; }
        const PaneState& OtherPane() const { const int s = 1 - m_activePane; return *m_tabs[s][(size_t)m_tabIdx[s]]; }
        void OpenCurrent();                           // load (first time) or refresh the folder in the members, start watching
        void ShowOtherSide();
        std::wstring PanePath(int index) const;
        std::wstring StatePath(const PaneState& p) const;
        void InitTabs();
        void SaveTabs();
        void NewTab(int side, const std::wstring& path, bool activate);
        void SelectTab(int side, int index);
        void CloseTab(int side, int index);
        void CloseOtherTabs();
        void DrawTabBar(int side);
        void ProcessTabRequests();
        void OpenNewWindow(const std::wstring& path);
        void DrawPaneHeader(int index);
        void DrawPane(int index, ImVec2 size);
        void DrawFolderContents(ImVec2 size, int paneIndex);
        void RefreshBothPanes();
        void RequestTransfer(bool move);

        // ---- built-in command line (Explorer mode, optional)
        void DrawConsole(ImVec2 size);
        void PollConsole();
        void RunConsoleCommand(const std::string& line);
        void RunFileInConsole(const std::wstring& path);
        void ShowConsole(bool show);
        std::wstring ConsoleDir() const;
        void LoadConsoleHistory();
        void SaveConsoleHistory();
        static int ConsoleInputCallback(struct ImGuiInputTextCallbackData* data);

        // ---- navigation / selection
        void Navigate(Node* dir, bool addHistory = true);
        void GoBack();
        void GoForward();
        void GoUp();
        void Activate(Node* n);       // double click / Enter
        void Reveal(Node* n);         // navigate to parent and select n
        bool IsSelected(const Node* n) const { return m_selSet.count(n) != 0; }
        void SelectOnly(Node* n);
        void ToggleSelect(Node* n);
        void ClearSelection();
        void SetSelection(const std::vector<Node*>& nodes);
        void PruneSelection();
        std::vector<std::wstring> PathsOf(const std::vector<Node*>& nodes) const;
        std::vector<std::wstring> SelectionPaths() const { return PathsOf(m_sel); }
        uint64_t SelectionSize() const;

        // ---- actions (operate on paths so they work for every view)
        void OpenItemMenu(const std::vector<std::wstring>& paths, bool forceNative);
        void OpenBackgroundMenu(Node* dir, bool forceNative);
        void RequestDelete(const std::vector<std::wstring>& paths, bool permanent);
        void RequestRename(const std::wstring& path);
        void DoCopy(const std::vector<std::wstring>& paths, bool cut);
        void DoPaste(Node* destDir);
        void DoNewFolder(Node* dir);
        void DoOpen(const std::vector<std::wstring>& paths);
        void AfterExternalChange(const std::vector<std::wstring>& paths);
        void HandleListShortcuts(ListState& st, ListMode mode);
        void HandleGlobalShortcuts();
        void ExportCsv(const std::vector<Node*>& rows);

        // ---- UI pieces
        void SetupStyle();
        void DrawMenuBar();
        void DrawToolbar();
        void DrawDriveStrip();
        void DrawScanProgress();
        void DrawWelcome();
        void DrawStatusBar();
        void DrawFolderTree();
        void DrawFolderTreeNode(Node* n, int depth, std::vector<uint8_t>& more);
        void DrawTabs();
        void DrawExplorerTab();
        void DrawTreemapTab();
        void DrawTopTab();
        void DrawTypesTab();
        void DrawRecentTab();
        void DrawLiveMonitor();
        void DrawRecentFromScan();
        void DrawPopups();
        void DrawItemContextMenu();
        void DrawBackgroundContextMenu();
        void DrawNodeTooltip(Node* n, uint64_t referenceSize);
        void DrawTreemapView(Treemap& tm, const char* id, Node* root, ImVec2 size, bool navigateOnDouble);
        void DrawNodeList(const char* id, ListState& st, ListMode mode, uint64_t key,
                          const std::function<void(std::vector<Node*>&)>& build, ImVec2 size,
                          uint64_t percentOf, int defaultSortCol = 1);
        void DrawNameCell(Node* n, const std::wstring* fullPathHint);
        void DrawSizeBar(uint64_t size, uint64_t total, int colorCat);
        void SortRows(ListState& st);
        void BeginBoxSelect(ListState& st, bool additive);
        void UpdateBoxSelect(ListState& st);
        bool PassesFilter(const Node* n) const;

        // ---- drop targets (rebuilt every frame from what is visible)
        enum DropKind { Drop_Folder, Drop_Analyze, Drop_Treemap };
        struct DropZone { ImVec2 min, max; Node* dir; int kind; Treemap* tm; FileTree* tree; };   // tree: the pane's tree
        void AddDropZone(ImVec2 a, ImVec2 b, Node* dir, int kind, Treemap* tm = nullptr);
        bool ResolveDrop(const std::vector<std::wstring>& paths, ImVec2 p, uint32_t keys, uint32_t allowed,
                         uint32_t& effect, Node*& dir, int& kind, const DropZone*& zone);
        void DrawDropOverlay();
        void RunPendingDrops();

        // ---- Recycle Bin
        void RefreshRecycleBin();
        void PollRecycleBin();
        void RequestEmptyRecycleBin(const std::wstring& root);
        void AfterRecycleBinChanged();
        void DrawRecycleBinCard(ImVec2 size);

        // ---- live monitor
        void StartWatcher(const std::wstring& path);
        void PollWatcher();
        void ApplyEventToTree(const FsEvent& ev);
        void ComputeTypeStats();

        // ---- settings
        void LoadSettings();
        void SaveSettings();

        // ---------------------------------------------------------------- state
        void*        m_hwnd = nullptr;
        bool         m_quit = false;
        bool         m_elevated = false;
        Settings     m_set;
        std::wstring m_settingsPath;
        std::string  m_iniPath;

        Scanner                   m_scanner;
        std::unique_ptr<FileTree> m_tree;            // tree of the active mode
        std::unique_ptr<FileTree> m_stash;           // tree of the other mode, kept while switching
        int                       m_mode = Mode_Explorer;
        std::unique_ptr<Watcher>  m_folderWatcher;   // Explorer mode: the open folder (one per pane)
        bool                      m_startHidden = false;
        bool                      m_startAnalyze = false;
        bool                      m_showSettings = false;
        bool                      m_hotkeyOk = true;
        double                    m_hotkeyRetryAt = 0.0;
        int                       m_hotkeyRetries = 0;
        bool                      m_startWithWindows = false;

        // side-by-side panes
        // tabs: m_tabs[side][i]. The active side's current tab lives in the members (its slot holds an
        // empty placeholder); every other tab keeps its state in its slot.
        std::vector<std::unique_ptr<PaneState>> m_tabs[2];
        int                       m_tabIdx[2] = { 0, 0 };
        int                       m_tabUid = 0;
        int                       m_tabForceSel[2] = { -1, -1 };
        int                       m_tabSelSide = -1, m_tabSelIdx = -1, m_tabCloseSide = -1, m_tabCloseIdx = -1;
        struct NewTabReq { int side; std::wstring path; bool activate; };
        std::vector<NewTabReq>    m_newTabReqs;
        int                       m_tabCycleReq = 0;
        bool                      m_closeOtherTabsReq = false;
        bool                      m_dualWas = false;
        std::wstring              m_lazyPath;           // members' part of PaneState
        bool                      m_secondary = false;  // an extra window (no tray, no hotkey, session not saved)
        int                       m_activePane = 0;     // 0 = left, 1 = right
        bool                      m_paneSwitchReq = false, m_swapSidesReq = false;
        int                       m_focusPaneReq = -1;
        bool                      m_listKeysAllowed = true;   // false while the inactive pane is drawn
        bool                      m_focusListReq = false;     // give keyboard focus to the active pane's list
        bool                      m_drawingPane = false;
        std::wstring              m_analyzeReq;               // "Analyze this folder", run after the frame's views
        std::vector<std::wstring> m_xferPaths;          // F5 / F6 dialog
        char                      m_xferDest[2048] = {};
        bool                      m_xferMove = false, m_openXfer = false;

        // built-in command line
        ConsoleLog                m_con;
        ConsoleRunner             m_conRun;
        char                      m_conInput[4096] = {};
        std::vector<std::string>  m_conHistory;
        int                       m_conHistPos = -1;
        bool                      m_conHistoryLoaded = false;
        std::map<std::wstring, std::wstring> m_conEnv;   // "set NAME=value" typed in GEX
        std::string               m_conCommand;
        double                    m_conStartedAt = 0.0;
        bool                      m_conWasRunning = false;
        bool                      m_conFocus = false;
        uint64_t                  m_conSeenVersion = 0;
        int                       m_conSelA = -1, m_conSelB = -1;
        std::vector<shell::DriveInfo> m_drives;
        double                    m_drivesRefreshed = -100.0;

        Scanner                   m_subScanner;
        std::deque<std::wstring>  m_subQueue;
        std::wstring              m_subPath;
        struct Scheduled { std::wstring dir; double at; };
        std::vector<Scheduled>    m_scheduled;

        Node*              m_cur = nullptr;      // current explorer folder
        std::vector<std::wstring> m_back, m_fwd;   // history as paths (survives rescans and drive switches)
        std::vector<Node*> m_sel;
        std::unordered_set<const Node*> m_selSet;
        bool               m_syncTreeToCur = false;
        Node*              m_reveal = nullptr;   // scroll the explorer list to this node
        std::unordered_set<const Node*> m_treeOpen;   // expanded folders in the folder tree
        float              m_treeNameWidth = 0.0f, m_treeNameWidthNext = 0.0f; // folder tree: name column content width
        float              m_treeScrollX = 0.0f, m_treeColX = 0.0f, m_treeColW = 1.0f, m_treeGrabOffset = 0.0f; // name column's own scrolling
        bool               m_editingPath = false;
        char               m_pathBuf[2048] = {};
        char               m_filter[256] = {};   // explorer filter
        bool               m_focusFilter = false;

        int  m_activeTab = 0;
        int  m_requestTab = -1;
        enum { Tab_Explorer, Tab_Treemap, Tab_Top, Tab_Types, Tab_Recent };

        ListState m_explorerList, m_topList, m_typeFilesList, m_recentScanList;
        Treemap   m_tmExplorer, m_tmMain;
        Node*     m_tmRoot = nullptr;
        Node*     m_tmHover = nullptr;

        // Top files tab
        int   m_topMode = 0;          // 0 files, 1 folders
        char  m_topSearch[256] = {};
        int   m_topCat = -1;          // -1 all
        int   m_topMinSize = 0;
        bool  m_topScopeCur = false;

        // Types tab
        int   m_typeGroupMode = 0;    // 0 categories, 1 extensions
        bool  m_typeScopeCur = false;
        std::vector<TypeStat> m_typeStats;
        uint64_t m_typeStatsKey = ~0ull;
        double   m_typeStatsAt = -1.0;
        uint64_t m_typeStatsVersion = 0;
        uint64_t m_typeTotal = 0;
        std::string m_typeSelKey;

        // Live monitor
        Watcher  m_watcher;
        bool     m_watchPaused = false;
        char     m_watchPathBuf[1024] = {};
        char     m_liveFilter[256] = {};
        char     m_liveExcludeBuf[512] = {};
        std::vector<RecentEntry> m_recent;
        std::unordered_map<std::wstring, size_t> m_recentIndex;
        std::vector<int> m_recentOrder;
        bool     m_recentDirty = true;
        uint64_t m_recentFilterKey = 0;
        double   m_recentSortedAt = -1.0;
        int      m_recentSortCol = 0;
        bool     m_recentSortAsc = false;
        int      m_recentAnchor = -1;
        uint64_t m_liveTreeUpdates = 0;

        // Context menu / modal state
        std::vector<std::wstring> m_ctxPaths;
        Node*        m_ctxBgDir = nullptr;
        bool         m_openItemCtx = false, m_openBgCtx = false;
        std::vector<std::wstring> m_delPaths;
        bool         m_delPermanent = false;
        uint64_t     m_delSize = 0;
        bool         m_openDelete = false;
        std::wstring m_renamePath;
        char         m_renameBuf[512] = {};
        bool         m_openRename = false;
        bool         m_openAbout = false, m_openShortcuts = false;
        std::string  m_errorText;
        bool         m_openError = false;

        // Drag & drop into GEX
        std::vector<DropZone> m_dropZones, m_dropZonesBuild;
        bool         m_extDrag = false;
        ImVec2       m_dropPos = ImVec2(0, 0);
        uint32_t     m_dropEffect = 0;
        Node*        m_dropDir = nullptr;
        int          m_dropKind = -1;
        ImVec2       m_dropMin = ImVec2(0, 0), m_dropMax = ImVec2(0, 0);
        size_t       m_dropCount = 0;
        struct PendingDrop { std::vector<std::wstring> paths; std::wstring dest; bool move; bool analyze; };
        std::vector<PendingDrop> m_pendingDrops;

        // Recycle Bin
        std::future<shell::RecycleBinInfo> m_rbFuture;
        shell::RecycleBinInfo m_rb;
        bool         m_rbKnown = false;
        double       m_rbQueriedAt = -100.0;
        bool         m_rbRefreshSoon = false;
        std::wstring m_rbEmptyRoot;          // "" = all drives
        bool         m_openEmptyRb = false;

        // Deferred blocking actions, executed in PostFrame()
        enum class Deferred { None, NativeMenu, NativeBgMenu, DragOut, PickFolder, PickWatchFolder, Properties, EmptyRecycleBin };
        Deferred     m_deferred = Deferred::None;
        std::vector<std::wstring> m_deferredPaths;
        std::wstring m_deferredDir;
        bool         m_deferredExtended = false;
        bool         m_dragArmed = false;
        bool         m_boxSelecting = false;   // a selection box is being dragged (keep rendering)
        float        m_uiScale = 1.0f;
    };
}
