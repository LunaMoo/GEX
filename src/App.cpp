// GEX - Graphical Explorer
// Core application logic: scanning, navigation, selection, file actions, settings.
#include "App.h"
#include "IconCache.h"
#include "Icons.h"
#include "Util.h"
#include <ctime>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cfloat>
#include <cwctype>

namespace gex
{
    // ===================================================================== lifecycle
    void App::Init(void* hwnd, const std::wstring& startPath)
    {
        m_hwnd = hwnd;
        shell::Init(hwnd);
        m_elevated = IsProcessElevated();
        const std::wstring dir = AppDataDirectory();
        m_settingsPath = JoinPath(dir, L"gex_settings.ini");
        m_iniPath = ToUtf8(JoinPath(dir, L"gex_layout.ini"));
        ImGui::GetIO().IniFilename = m_iniPath.c_str();
        LoadSettings();
        SetupStyle();
        m_drives = shell::ListDrives();
        m_drivesRefreshed = 0.0;
        m_tmMain.showLabels = m_tmExplorer.showLabels = m_set.treemapLabels;
        m_tmMain.cushion = m_tmExplorer.cushion = m_set.treemapCushion;
        snprintf(m_liveExcludeBuf, sizeof(m_liveExcludeBuf), "%s", m_set.liveExclude.c_str());
        shell::RegisterDropTarget(this);
        m_folderWatcher.reset(new Watcher());
        m_folderWatcher->SetNotify([]() { shell::WakeUiThread(); });   // redraw as soon as the open folder changes
        m_conRun.SetNotify([]() { shell::WakeUiThread(); });          // command line output arrives
        m_activePane = m_set.activePane;
        InitTabs();
        ApplySystemSettings();

        // starting mode
        if (!m_set.explorerMode) m_set.analyzerMode = true;
        int mode = m_set.startMode == 2 ? m_set.mode : m_set.startMode;
        if (mode == Mode_Explorer && !m_set.explorerMode) mode = Mode_Analyzer;
        if (mode == Mode_Analyzer && !m_set.analyzerMode) mode = Mode_Explorer;
        m_mode = mode;
        m_set.mode = mode;
        if (!startPath.empty())
        {
            if (m_startAnalyze || !m_set.explorerMode) StartScan(startPath);
            else OpenPath(startPath);
        }
        else if (IsBrowse()) BrowseTo(DefaultBrowsePath(), false);
    }

    void App::OpenPath(const std::wstring& path)
    {
        if (m_set.explorerMode)
        {
            const bool wasBrowse = IsBrowse() && m_tree && m_cur;
            SetMode(Mode_Explorer);
            if (wasBrowse && m_set.tabsEnabled && !m_tabs[m_activePane].empty()) NewTab(m_activePane, path, true);   // like Explorer: a new tab
            else BrowseTo(path);
        }
        else StartScan(path);
    }

    void App::ApplySystemSettings()
    {
        if (m_secondary) return;   // the main window owns the tray icon and the shortcut
        sys::SetTrayIcon(m_set.trayIcon);
        sys::SetCloseToTray(m_set.closeToTray);
        m_hotkeyOk = sys::SetHotkey(m_set.hotkeyMods, m_set.hotkeyVk);
        m_hotkeyRetries = 0;
        m_hotkeyRetryAt = 0.0;
        m_startWithWindows = sys::StartsWithWindows();
    }

    void App::Shutdown()
    {
        shell::RevokeDropTarget();
        if (IsBrowse() && m_tree && m_cur) m_set.browsePath = m_tree->FullPath(m_cur);
        m_folderWatcher->Stop();
        for (auto& side : m_tabs) for (auto& t : side) t->watcher->Stop();
        m_set.liveExclude = m_liveExcludeBuf;
        if (!m_secondary)   // extra windows don't overwrite the main window's folders and tabs
        {
            SaveTabs();
            SaveSettings();
        }
        m_watcher.Stop();
        if (m_rbFuture.valid()) m_rbFuture.wait();
        m_scanner.Cancel();
        m_subScanner.Cancel();
        m_scanner.Wait();
        m_subScanner.Wait();
    }

    bool App::NeedsFastRefresh() const
    {
        return m_scanner.IsRunning() || m_subScanner.IsRunning() || !m_subQueue.empty() || m_deferred != Deferred::None || m_boxSelecting || m_extDrag || !m_pendingDrops.empty();
    }

    bool App::NeedsSlowRefresh() const
    {
        return m_watcher.IsRunning() || !m_scheduled.empty() || m_conRun.IsRunning();
    }

    // ===================================================================== settings
    void App::LoadSettings()
    {
        FILE* f = _wfopen(m_settingsPath.c_str(), L"rb");
        if (!f) return;
        char line[4096];
        while (fgets(line, sizeof(line), f))
        {
            char* eq = strchr(line, '=');
            if (!eq) continue;
            *eq = 0;
            std::string key = line, val = eq + 1;
            while (!val.empty() && (val.back() == '\n' || val.back() == '\r')) val.pop_back();
            auto b = [&](bool& v) { v = val == "1"; };
            if (key == "showHidden") b(m_set.showHidden);
            else if (key == "showSystem") b(m_set.showSystem);
            else if (key == "threads") m_set.threads = atoi(val.c_str());
            else if (key == "nativeMenu") b(m_set.nativeMenuByDefault);
            else if (key == "treemapInExplorer") b(m_set.treemapInExplorer);
            else if (key == "treemapSplit") m_set.treemapSplit = (float)atof(val.c_str());
            else if (key == "treemapLabels") b(m_set.treemapLabels);
            else if (key == "treemapCushion") b(m_set.treemapCushion);
            else if (key == "liveUpdateTree") b(m_set.liveUpdateTree);
            else if (key == "liveFilesOnly") b(m_set.liveFilesOnly);
            else if (key == "recentWindow") m_set.recentWindow = atoi(val.c_str());
            else if (key == "lastPath") m_set.lastPath = ToWide(val);
            else if (key == "liveExclude") m_set.liveExclude = val;
            else if (key == "fastNtfs") b(m_set.fastNtfs);
            else if (key == "mode") m_set.mode = atoi(val.c_str()) == 1 ? 1 : 0;
            else if (key == "startMode") m_set.startMode = std::clamp(atoi(val.c_str()), 0, 2);
            else if (key == "explorerMode") b(m_set.explorerMode);
            else if (key == "analyzerMode") b(m_set.analyzerMode);
            else if (key == "startFolder") m_set.startFolder = atoi(val.c_str()) == 1 ? 1 : 0;
            else if (key == "browsePath") m_set.browsePath = ToWide(val);
            else if (key == "liveFolder") b(m_set.liveFolder);
            else if (key == "folderSizes") b(m_set.folderSizes);
            else if (key == "explorerTree") b(m_set.explorerTree);
            else if (key == "explorerDriveBar") b(m_set.explorerDriveBar);
            else if (key == "tabTreemap") b(m_set.tabTreemap);
            else if (key == "tabLargest") b(m_set.tabLargest);
            else if (key == "tabTypes") b(m_set.tabTypes);
            else if (key == "tabRecent") b(m_set.tabRecent);
            else if (key == "recycleCard") b(m_set.recycleCard);
            else if (key == "pasteAsFile") b(m_set.pasteAsFile);
            else if (key == "renameAfterPaste") b(m_set.renameAfterPaste);
            else if (key == "consoleEnabled") b(m_set.consoleEnabled);
            else if (key == "consoleVisible") b(m_set.consoleVisible);
            else if (key == "dualEnabled") m_set.dualEnabled = atoi(val.c_str()) != 0;
            else if (key == "dualVisible") m_set.dualVisible = atoi(val.c_str()) != 0;
            else if (key == "paneSplit") m_set.paneSplit = std::clamp((float)atof(val.c_str()), 0.15f, 0.85f);
            else if (key == "otherPanePath") m_set.otherPanePath = ToWide(val);
            else if (key == "tabsEnabled") m_set.tabsEnabled = atoi(val.c_str()) != 0;
            else if (key == "tabs0") m_set.tabs[0] = ToWide(val);
            else if (key == "tabs1") m_set.tabs[1] = ToWide(val);
            else if (key == "tabIdx0") m_set.tabIdx[0] = atoi(val.c_str());
            else if (key == "tabIdx1") m_set.tabIdx[1] = atoi(val.c_str());
            else if (key == "hotkeyNewWindow") m_set.hotkeyNewWindow = atoi(val.c_str()) != 0;
            else if (key == "activePane") m_set.activePane = atoi(val.c_str()) == 1 ? 1 : 0;
            else if (key == "consoleSplit") m_set.consoleSplit = std::clamp((float)atof(val.c_str()), 0.1f, 0.8f);
            else if (key == "trayIcon") b(m_set.trayIcon);
            else if (key == "closeToTray") b(m_set.closeToTray);
            else if (key == "hotkeyMods") m_set.hotkeyMods = (uint32_t)strtoul(val.c_str(), nullptr, 10) & 0xF;
            else if (key == "hotkeyVk") m_set.hotkeyVk = (uint32_t)strtoul(val.c_str(), nullptr, 10) & 0xFF;
            else if (key == "treeStyle") m_set.treeStyle = atoi(val.c_str()) == 1 ? 1 : 0;
            else if (key == "treeSizesLeft") b(m_set.treeSizesFirst);
            else if (key.rfind("cat", 0) == 0 || key == "folderColor")
            {
                float r, g, bl;
                if (sscanf(val.c_str(), "%f,%f,%f", &r, &g, &bl) == 3)
                {
                    float* c = key == "folderColor" ? FolderColor() : GetCategoryInfo(atoi(key.c_str() + 3)).color;
                    c[0] = r; c[1] = g; c[2] = bl;
                }
            }
        }
        fclose(f);
        m_set.treemapSplit = std::clamp(m_set.treemapSplit, 0.1f, 0.9f);
    }

    void App::SaveSettings()
    {
        FILE* f = _wfopen(m_settingsPath.c_str(), L"wb");
        if (!f) return;
        fprintf(f, "showHidden=%d\nshowSystem=%d\nthreads=%d\nnativeMenu=%d\ntreemapInExplorer=%d\ntreemapSplit=%.3f\n",
            m_set.showHidden, m_set.showSystem, m_set.threads, m_set.nativeMenuByDefault, m_set.treemapInExplorer, m_set.treemapSplit);
        fprintf(f, "treemapLabels=%d\ntreemapCushion=%d\nliveUpdateTree=%d\nliveFilesOnly=%d\nrecentWindow=%d\n",
            m_set.treemapLabels, m_set.treemapCushion, m_set.liveUpdateTree, m_set.liveFilesOnly, m_set.recentWindow);
        fprintf(f, "lastPath=%s\nliveExclude=%s\n", ToUtf8(m_set.lastPath).c_str(), m_set.liveExclude.c_str());
        fprintf(f, "treeStyle=%d\ntreeSizesLeft=%d\nfastNtfs=%d\n", m_set.treeStyle, m_set.treeSizesFirst, m_set.fastNtfs);
        fprintf(f, "mode=%d\nstartMode=%d\nexplorerMode=%d\nanalyzerMode=%d\nstartFolder=%d\nbrowsePath=%s\n", m_set.mode, m_set.startMode,
            m_set.explorerMode, m_set.analyzerMode, m_set.startFolder, ToUtf8(m_set.browsePath).c_str());
        fprintf(f, "liveFolder=%d\nfolderSizes=%d\nexplorerTree=%d\nexplorerDriveBar=%d\n", m_set.liveFolder, m_set.folderSizes,
            m_set.explorerTree, m_set.explorerDriveBar);
        fprintf(f, "tabTreemap=%d\ntabLargest=%d\ntabTypes=%d\ntabRecent=%d\nrecycleCard=%d\npasteAsFile=%d\nrenameAfterPaste=%d\n",
            m_set.tabTreemap, m_set.tabLargest, m_set.tabTypes, m_set.tabRecent, m_set.recycleCard, m_set.pasteAsFile, m_set.renameAfterPaste);
        fprintf(f, "consoleEnabled=%d\nconsoleVisible=%d\nconsoleSplit=%.3f\n", m_set.consoleEnabled, m_set.consoleVisible, m_set.consoleSplit);
        fprintf(f, "dualEnabled=%d\ndualVisible=%d\npaneSplit=%.3f\notherPanePath=%s\nactivePane=%d\n", m_set.dualEnabled, m_set.dualVisible,
            m_set.paneSplit, ToUtf8(m_set.otherPanePath).c_str(), m_set.activePane);
        fprintf(f, "tabsEnabled=%d\ntabs0=%s\ntabs1=%s\ntabIdx0=%d\ntabIdx1=%d\nhotkeyNewWindow=%d\n", m_set.tabsEnabled,
            ToUtf8(m_set.tabs[0]).c_str(), ToUtf8(m_set.tabs[1]).c_str(), m_set.tabIdx[0], m_set.tabIdx[1], m_set.hotkeyNewWindow);
        fprintf(f, "trayIcon=%d\ncloseToTray=%d\nhotkeyMods=%u\nhotkeyVk=%u\n", m_set.trayIcon, m_set.closeToTray,
            (unsigned)m_set.hotkeyMods, (unsigned)m_set.hotkeyVk);
        for (int i = 0; i < Cat_COUNT; ++i)
        {
            const float* c = GetCategoryInfo(i).color;
            fprintf(f, "cat%d=%.3f,%.3f,%.3f\n", i, c[0], c[1], c[2]);
        }
        const float* fc = FolderColor();
        fprintf(f, "folderColor=%.3f,%.3f,%.3f\n", fc[0], fc[1], fc[2]);
        fclose(f);
    }

    // ===================================================================== scanning
    void App::StartScan(const std::wstring& pathIn)
    {
        const std::wstring path = NormalizeDirPath(pathIn);
        if (!m_set.analyzerMode) { m_set.analyzerMode = true; SaveSettings(); }   // scanning needs the Analyzer
        SetMode(Mode_Analyzer);
        m_scanner.Cancel();
        m_scanner.Wait();
        m_scanner.TakeResult();
        if (!m_scanner.Start(path, m_set.threads, m_set.fastNtfs))
        {
            m_errorText = "Cannot open \"" + ToUtf8(path) + "\".\nThe folder does not exist or access was denied.";
            m_openError = true;
            return;
        }
        m_set.lastPath = path;
    }

    void App::PollScanner()
    {
        if (!m_scanner.HasResult()) return;
        std::unique_ptr<FileTree> tree = m_scanner.TakeResult();
        if (!tree) return;
        if (m_mode != Mode_Analyzer) { m_stash = std::move(tree); return; }   // shown when switching to the Analyzer
        // Remember where the user was, to restore it in the new tree
        std::wstring curPath = (m_tree && m_cur) ? m_tree->FullPath(m_cur) : std::wstring();
        m_tree = std::move(tree);
        m_back.clear(); m_fwd.clear();
        ClearSelection();
        m_cur = m_tree->root;
        if (!curPath.empty())
            if (Node* n = m_tree->Find(curPath)) if (n->IsDir()) m_cur = n;
        ResetViews();
        m_tmRoot = m_cur;
        m_syncTreeToCur = true;
        m_subQueue.clear();
        m_drivesRefreshed = -100.0;
        if (m_watchPathBuf[0] == 0) snprintf(m_watchPathBuf, sizeof(m_watchPathBuf), "%s", ToUtf8(m_tree->rootPath).c_str());
    }

    void App::QueueSubtreeScan(const std::wstring& path)
    {
        for (auto& q : m_subQueue) if (PathEquals(q, path)) return;
        if (!m_subPath.empty() && PathEquals(m_subPath, path) && m_subScanner.IsRunning()) return;
        m_subQueue.push_back(path);
    }

    void App::PollSubScans()
    {
        if (m_subScanner.HasResult())
        {
            std::unique_ptr<FileTree> sub = m_subScanner.TakeResult();
            if (m_tree && sub)
                if (Node* n = m_tree->Find(m_subPath))
                    if (n->IsDir()) m_tree->Graft(n, std::move(sub));
            m_subPath.clear();
        }
        if (!m_subScanner.IsRunning() && !m_subScanner.HasResult() && !m_subQueue.empty() && m_tree)
        {
            m_subPath = m_subQueue.front();
            m_subQueue.pop_front();
            if (!m_tree->Find(m_subPath) || !m_subScanner.Start(m_subPath, m_set.threads)) m_subPath.clear();
        }
    }

    void App::ShallowRefresh(Node* dir)
    {
        if (!m_tree || !dir || !dir->IsDir() || dir->IsRemoved()) return;
        const std::wstring dirPath = m_tree->FullPath(dir);
        std::vector<shell::DirEntry> entries;
        if (!shell::ListDirectory(dirPath, entries))
        {
            if (!shell::Exists(dirPath)) m_tree->RemoveNode(dir);
            else { dir->flags |= NF_Error; dir->flags &= (uint8_t)~NF_Shallow; }   // access denied
            return;
        }
        std::unordered_map<std::string, Node*> existing;
        for (Node* c : dir->children) existing[ToLowerAscii(c->name)] = c;
        std::vector<Node*> keep;
        for (auto& e : entries)
        {
            const std::string name = ToUtf8(e.name);
            auto it = existing.find(ToLowerAscii(name));
            if (it != existing.end())
            {
                Node* n = it->second;
                existing.erase(it);
                if (n->IsDir() != e.st.isDir) m_tree->RemoveNode(n);  // file became folder or vice versa
                else
                {
                    if (n->name != name) m_tree->Rename(n, name);
                    if (!n->IsDir() && (n->size != e.st.size || n->mtime != e.st.mtime)) m_tree->UpdateFile(n, e.st.size, e.st.mtime, e.st.attrs);
                    if (n->IsDir()) { n->attrs = e.st.attrs; n->mtime = e.st.mtime; }
                    continue;
                }
            }
            if (e.st.isDir)
            {
                Node* n = m_tree->AddDir(dir, name, e.st.mtime, e.st.attrs);
                if (!n) continue;
                if (e.st.attrs & 0x400 /*FILE_ATTRIBUTE_REPARSE_POINT*/) n->flags |= NF_Reparse;
                else if (IsBrowse()) n->flags |= NF_Shallow | NF_SizeUnknown;   // listed when opened
                else QueueSubtreeScan(JoinPath(dirPath, e.name));
            }
            else
                m_tree->AddFile(dir, name, e.st.size, e.st.mtime, e.st.attrs);
        }
        for (auto& kv : existing) m_tree->RemoveNode(kv.second);  // vanished
        dir->flags &= (uint8_t)~(NF_Error | NF_Shallow);
        PruneSelection();
    }

    void App::ValidatePaths(const std::vector<std::wstring>& paths)
    {
        if (!m_tree) return;
        for (auto& p : paths)
        {
            Node* n = m_tree->Find(p);
            if (!n) continue;
            shell::Stat st;
            if (!shell::GetStat(p, st)) m_tree->RemoveNode(n);
            else if (!n->IsDir()) m_tree->UpdateFile(n, st.size, st.mtime, st.attrs);
        }
        for (auto& r : m_recent)
            if (r.selected && !shell::Exists(r.path)) r.exists = false;
        PruneSelection();
    }

    void App::ScheduleRefresh(const std::wstring& dir, double delay)
    {
        m_scheduled.push_back({ dir, ImGui::GetTime() + delay });
    }

    void App::PollScheduledRefresh()
    {
        if (m_scheduled.empty() || !m_tree) { if (!m_tree) m_scheduled.clear(); return; }
        const double now = ImGui::GetTime();
        std::vector<std::wstring> due;
        for (size_t i = 0; i < m_scheduled.size();)
        {
            if (m_scheduled[i].at <= now) { due.push_back(m_scheduled[i].dir); m_scheduled.erase(m_scheduled.begin() + (ptrdiff_t)i); }
            else ++i;
        }
        for (auto& d : due)
            if (Node* n = m_tree->Find(d)) ShallowRefresh(n);
    }

    void App::AfterExternalChange(const std::vector<std::wstring>& paths)
    {
        if (!m_tree) return;
        ValidatePaths(paths);
        std::vector<std::wstring> parents;
        for (auto& p : paths)
        {
            std::wstring parent = ParentPath(p);
            bool dup = false;
            for (auto& q : parents) if (PathEquals(q, parent)) dup = true;
            if (!dup) parents.push_back(parent);
        }
        for (auto& p : parents)
        {
            if (Node* n = m_tree->Find(p)) ShallowRefresh(n);
            ScheduleRefresh(p, 1.5);   // shell verbs (extract, compress...) often run asynchronously
            ScheduleRefresh(p, 6.0);
        }
    }

    // ===================================================================== navigation / selection
    void App::Navigate(Node* dir, bool addHistory)
    {
        if (!dir || !dir->IsDir() || dir->IsRemoved() || dir == m_cur) return;
        if (addHistory && m_cur && m_tree) { m_back.push_back(m_tree->FullPath(m_cur)); m_fwd.clear(); }
        m_cur = dir;
        m_explorerList.focus = -1; m_explorerList.anchor = -1;
        m_filter[0] = 0;
        m_syncTreeToCur = true;
        m_tmRoot = dir;
        m_editingPath = false;
        if (IsBrowse()) EnterFolder(dir);
    }

    // History holds paths: going back works even after rescans, drive switches and deletions.
    void App::GoBack()
    {
        while (!m_back.empty())
        {
            const std::wstring p = m_back.back(); m_back.pop_back();
            const std::wstring cur = (m_tree && m_cur) ? m_tree->FullPath(m_cur) : std::wstring();
            if (IsBrowse())
            {
                if (BrowseTo(p, false)) { if (!cur.empty()) m_fwd.push_back(cur); return; }
            }
            else if (Node* n = m_tree ? m_tree->Find(p) : nullptr)
            {
                if (n->IsDir()) { if (!cur.empty()) m_fwd.push_back(cur); Navigate(n, false); return; }
            }
        }
    }

    void App::GoForward()
    {
        while (!m_fwd.empty())
        {
            const std::wstring p = m_fwd.back(); m_fwd.pop_back();
            const std::wstring cur = (m_tree && m_cur) ? m_tree->FullPath(m_cur) : std::wstring();
            if (IsBrowse())
            {
                if (BrowseTo(p, false)) { if (!cur.empty()) m_back.push_back(cur); return; }
            }
            else if (Node* n = m_tree ? m_tree->Find(p) : nullptr)
            {
                if (n->IsDir()) { if (!cur.empty()) m_back.push_back(cur); Navigate(n, false); return; }
            }
        }
    }

    void App::GoUp()
    {
        if (m_cur && m_cur->parent)
        {
            Node* child = m_cur;
            Navigate(m_cur->parent);
            SelectOnly(child);
            m_reveal = child;
        }
    }

    void App::Activate(Node* n)
    {
        if (!n || n->IsRemoved()) return;
        if (n->IsDir())
        {
            if (n->flags & NF_Reparse) { shell::OpenItem(m_tree->FullPath(n)); return; }
            Navigate(n);
            m_requestTab = Tab_Explorer;
        }
        else
            shell::OpenItem(m_tree->FullPath(n));
    }

    void App::Reveal(Node* n)
    {
        if (!n || n->IsRemoved()) return;
        Navigate(n->IsDir() && n == m_tree->root ? n : n->parent);
        SelectOnly(n);
        m_reveal = n;
        m_requestTab = Tab_Explorer;
    }

    void App::SelectOnly(Node* n)
    {
        m_sel.clear(); m_selSet.clear();
        if (n) { m_sel.push_back(n); m_selSet.insert(n); }
    }

    void App::ToggleSelect(Node* n)
    {
        if (!n) return;
        if (m_selSet.count(n)) { m_selSet.erase(n); m_sel.erase(std::remove(m_sel.begin(), m_sel.end(), n), m_sel.end()); }
        else { m_selSet.insert(n); m_sel.push_back(n); }
    }

    void App::ClearSelection() { m_sel.clear(); m_selSet.clear(); }

    void App::SetSelection(const std::vector<Node*>& nodes)
    {
        m_sel = nodes;
        m_selSet.clear();
        m_selSet.insert(nodes.begin(), nodes.end());
    }

    void App::PruneSelection()
    {
        bool any = false;
        for (Node* n : m_sel) if (n->IsRemoved()) { any = true; break; }
        if (any)
        {
            std::vector<Node*> keep;
            for (Node* n : m_sel) if (!n->IsRemoved()) keep.push_back(n);
            SetSelection(keep);
        }
        if (m_cur && m_cur->IsRemoved())
        {
            Node* p = m_cur;
            while (p && p->IsRemoved()) p = p->parent;
            m_cur = p ? p : (m_tree ? m_tree->root : nullptr);
        }
        if (m_tmRoot && m_tmRoot->IsRemoved()) m_tmRoot = m_cur;
    }

    std::vector<std::wstring> App::PathsOf(const std::vector<Node*>& nodes) const
    {
        std::vector<std::wstring> out;
        if (!m_tree) return out;
        for (Node* n : nodes) if (!n->IsRemoved()) out.push_back(m_tree->FullPath(n));
        return out;
    }

    uint64_t App::SelectionSize() const
    {
        uint64_t s = 0;
        for (Node* n : m_sel) s += n->size;
        return s;
    }

    // ===================================================================== actions
    void App::OpenItemMenu(const std::vector<std::wstring>& paths, bool forceNative)
    {
        if (paths.empty()) return;
        m_ctxPaths = paths;
        if (forceNative || m_set.nativeMenuByDefault)
        {
            m_deferred = Deferred::NativeMenu;
            m_deferredPaths = paths;
            m_deferredExtended = shell::IsShiftDown();
        }
        else
            m_openItemCtx = true;
    }

    void App::OpenBackgroundMenu(Node* dir, bool forceNative)
    {
        if (!dir) return;
        m_ctxBgDir = dir;
        if (forceNative || m_set.nativeMenuByDefault)
        {
            m_deferred = Deferred::NativeBgMenu;
            m_deferredDir = m_tree->FullPath(dir);
            m_deferredExtended = shell::IsShiftDown();
        }
        else
            m_openBgCtx = true;
    }

    void App::RequestDelete(const std::vector<std::wstring>& paths, bool permanent)
    {
        if (paths.empty()) return;
        m_delPaths = paths;
        m_delPermanent = permanent;
        m_delSize = 0;
        for (auto& p : paths)
        {
            if (Node* n = m_tree ? m_tree->Find(p) : nullptr) { m_delSize += n->size; continue; }
            shell::Stat st;
            if (shell::GetStat(p, st)) m_delSize += st.size;
        }
        m_openDelete = true;
    }

    void App::RequestRename(const std::wstring& path)
    {
        m_renamePath = path;
        snprintf(m_renameBuf, sizeof(m_renameBuf), "%s", ToUtf8(FileNameOf(path)).c_str());
        m_openRename = true;
    }

    void App::DoCopy(const std::vector<std::wstring>& paths, bool cut)
    {
        shell::SetClipboardFiles(paths, cut);
    }

    void App::DoPaste(Node* destDir)
    {
        if (!m_tree || !destDir || !destDir->IsDir()) return;
        const uint32_t clip = shell::ClipboardContent();
        if (!(clip & shell::kClipFiles))
        {
            // Explorer can't do this: a copied picture becomes a .png, copied text a .txt
            if (!m_set.pasteAsFile) return;
            if (clip & shell::kClipText) PasteClipboardAsFile(destDir, shell::kClipText);      // Office etc. also put a picture of the text
            else if (clip & shell::kClipImage) PasteClipboardAsFile(destDir, shell::kClipImage);
            return;
        }
        std::vector<std::wstring> files;
        bool cut = false;
        if (!shell::GetClipboardFiles(files, cut)) return;
        const std::wstring dest = m_tree->FullPath(destDir);
        if (shell::CopyOrMoveItems(files, dest, cut))
        {
            if (cut) { shell::ClearClipboard(); ValidatePaths(files); AfterExternalChange(files); }
            ShallowRefresh(destDir);
            ScheduleRefresh(dest, 1.0);
        }
    }

    void App::DoNewFolder(Node* dir)
    {
        if (!m_tree || !dir) return;
        std::wstring created;
        if (shell::CreateNewFolder(m_tree->FullPath(dir), &created))
        {
            ShallowRefresh(dir);
            if (Node* n = m_tree->Find(created)) { SelectOnly(n); m_reveal = n; }
            RequestRename(created); // like Explorer: type the name right away
        }
        else
        {
            m_errorText = "Could not create a folder here (access denied?).";
            m_openError = true;
        }
    }

    void App::DoOpen(const std::vector<std::wstring>& paths)
    {
        if (paths.size() == 1 && m_tree)
            if (Node* n = m_tree->Find(paths[0])) { Activate(n); return; }
        for (size_t i = 0; i < paths.size() && i < 16; ++i) shell::OpenItem(paths[i]);
    }

    void App::ExportCsv(const std::vector<Node*>& rows)
    {
        if (!m_tree || rows.empty()) return;
        const std::wstring path = JoinPath(AppDataDirectory(), L"gex_export.csv");
        FILE* f = _wfopen(path.c_str(), L"wb");
        if (!f) return;
        fputs("\xEF\xBB\xBF" "Path,Size (bytes),Size,Type,Modified\r\n", f);
        for (Node* n : rows)
        {
            std::string p = m_tree->FullPathUtf8(n);
            std::string q;
            for (char c : p) { if (c == '"') q += '"'; q += c; }
            fprintf(f, "\"%s\",%llu,%s,%s,%s\r\n", q.c_str(), (unsigned long long)n->size, FormatSize(n->size).c_str(),
                CategoryName(n->ColorCategory()), FormatFileTime(n->mtime).c_str());
        }
        fclose(f);
        shell::ShowInExplorer({ path });
    }

    // ===================================================================== live monitor
    void App::StartWatcher(const std::wstring& path)
    {
        m_watchPaused = false;
        if (!m_watcher.Start(path))
        {
            m_errorText = m_watcher.LastError();
            m_openError = true;
        }
    }

    void App::PollWatcher()
    {
        if (m_watchPaused) return;
        std::vector<FsEvent> events;
        m_watcher.Drain(events, 20000);
        if (events.empty()) return;

        std::vector<std::string> excludes;
        {
            std::string all = ToLowerAscii(m_liveExcludeBuf);
            size_t pos = 0;
            while (pos <= all.size())
            {
                size_t end = all.find(';', pos);
                if (end == std::string::npos) end = all.size();
                std::string token = all.substr(pos, end - pos);
                while (!token.empty() && token.front() == ' ') token.erase(token.begin());
                while (!token.empty() && token.back() == ' ') token.pop_back();
                if (!token.empty()) excludes.push_back(token);
                pos = end + 1;
            }
        }

        for (const FsEvent& ev : events)
        {
            if (m_set.liveUpdateTree && m_tree) ApplyEventToTree(ev);
            if (m_set.liveFilesOnly && ev.isDir) continue;
            const std::string pathUtf8 = ToUtf8(ev.path);
            bool excluded = false;
            for (auto& ex : excludes) if (ContainsNoCase(pathUtf8, ex)) { excluded = true; break; }
            if (excluded) continue;

            auto it = m_recentIndex.find(ev.path);
            RecentEntry* e = nullptr;
            if (it == m_recentIndex.end())
            {
                m_recentIndex[ev.path] = m_recent.size();
                m_recent.emplace_back();
                e = &m_recent.back();
                e->path = ev.path;
                e->nameUtf8 = ToUtf8(FileNameOf(ev.path));
                e->dirUtf8 = ToUtf8(ParentPath(ev.path));
                e->firstTime = ev.time;
                e->category = (uint8_t)ClassifyName(e->nameUtf8);
                e->prevSize = ev.size;
            }
            else
            {
                e = &m_recent[it->second];
                e->prevSize = e->size;
            }
            e->lastTime = ev.time;
            e->lastAction = ev.action;
            e->count++;
            if (ev.action == Fs_Removed || ev.action == Fs_RenamedOld) e->exists = false;
            else
            {
                e->exists = ev.exists;
                if (ev.exists) { e->size = ev.size; e->attrs = ev.attrs; e->isDir = ev.isDir; }
            }
        }
        // Keep the list bounded
        const size_t kMax = 60000;
        if (m_recent.size() > kMax)
        {
            std::sort(m_recent.begin(), m_recent.end(), [](const RecentEntry& a, const RecentEntry& b) { return a.lastTime > b.lastTime; });
            m_recent.resize(kMax / 2);
            m_recentIndex.clear();
            for (size_t i = 0; i < m_recent.size(); ++i) m_recentIndex[m_recent[i].path] = i;
            m_recentAnchor = -1;
        }
        m_recentDirty = true;
    }

    void App::ApplyEventToTree(const FsEvent& ev)
    {
        if (!m_tree->Contains(ev.path)) return;
        Node* n = m_tree->Find(ev.path);
        if (ev.action == Fs_Removed || ev.action == Fs_RenamedOld)
        {
            if (n && n != m_tree->root) { m_tree->RemoveNode(n); ++m_liveTreeUpdates; }
            return;
        }
        if (!ev.exists) return;
        if (n)
        {
            if (!n->IsDir() && !ev.isDir && (n->size != ev.size || n->mtime != ev.mtime))
            {
                m_tree->UpdateFile(n, ev.size, ev.mtime, ev.attrs);
                ++m_liveTreeUpdates;
            }
            return;
        }
        Node* parent = m_tree->Find(ParentPath(ev.path));
        if (!parent || !parent->IsDir()) return;
        const std::string name = ToUtf8(FileNameOf(ev.path));
        if (ev.isDir)
        {
            Node* d = m_tree->AddDir(parent, name, ev.mtime, ev.attrs);
            if (d && (ev.attrs & 0x400)) d->flags |= NF_Reparse;
            else if (d && IsBrowse()) d->flags |= NF_Shallow | NF_SizeUnknown;
            else if (d) QueueSubtreeScan(ev.path); // moved-in folders arrive as one event
        }
        else
            m_tree->AddFile(parent, name, ev.size, ev.mtime, ev.attrs);
        ++m_liveTreeUpdates;
    }

    // ===================================================================== deferred native UI
    void App::PostFrame()
    {
        const Deferred d = m_deferred;
        m_deferred = Deferred::None;
        ImGuiIO& io = ImGui::GetIO();
        switch (d)
        {
        case Deferred::None: break;
        case Deferred::NativeMenu:
        {
            int x, y; shell::GetCursorScreenPos(x, y);
            const shell::MenuResult r = shell::ShowNativeContextMenu(m_deferredPaths, x, y, m_deferredExtended);
            io.AddMouseButtonEvent(1, false);
            if (r == shell::MenuResult::Rename && !m_deferredPaths.empty()) RequestRename(m_deferredPaths[0]);
            else if (r == shell::MenuResult::Delete) RequestDelete(m_deferredPaths, shell::IsShiftDown());
            else if (r == shell::MenuResult::Invoked) AfterExternalChange(m_deferredPaths);
            break;
        }
        case Deferred::NativeBgMenu:
        {
            int x, y; shell::GetCursorScreenPos(x, y);
            const shell::MenuResult r = shell::ShowNativeBackgroundMenu(m_deferredDir, x, y, m_deferredExtended);
            io.AddMouseButtonEvent(1, false);
            if (r == shell::MenuResult::Invoked && m_tree)
            {
                if (Node* n = m_tree->Find(m_deferredDir)) ShallowRefresh(n);
                ScheduleRefresh(m_deferredDir, 1.0);
                ScheduleRefresh(m_deferredDir, 4.0);
            }
            break;
        }
        case Deferred::DragOut:
        {
            shell::DragOut(m_deferredPaths);
            io.AddMouseButtonEvent(0, false);
            AfterExternalChange(m_deferredPaths); // a move removes the sources
            break;
        }
        case Deferred::PickFolder:
        {
            std::wstring out;
            if (shell::PickFolder(out)) StartScan(out);
            break;
        }
        case Deferred::PickWatchFolder:
        {
            std::wstring out;
            if (shell::PickFolder(out)) snprintf(m_watchPathBuf, sizeof(m_watchPathBuf), "%s", ToUtf8(out).c_str());
            break;
        }
        case Deferred::Properties:
            shell::ShowProperties(m_deferredPaths);
            break;
        case Deferred::EmptyRecycleBin:
            shell::EmptyRecycleBin(m_deferredDir);
            io.AddMouseButtonEvent(0, false);
            AfterRecycleBinChanged();
            break;
        }
        RunPendingDrops();
    }

    // ===================================================================== frame
    void App::Frame()
    {
        icons::NewFrame();
        m_tmHover = nullptr;   // set again by the treemap while hovered
        m_dropZonesBuild.clear();
        PollScanner();
        PollSubScans();
        PollScheduledRefresh();
        PollWatcher();
        PollFolderWatcher();
        PollConsole();
        if (m_set.recycleCard) PollRecycleBin();
        PruneSelection();
        // the hotkey may still belong to a GEX that is closing (e.g. "Restart as administrator"): retry a few times
        if (!m_hotkeyOk && m_set.hotkeyVk && m_hotkeyRetries < 6 && ImGui::GetTime() > m_hotkeyRetryAt)
        {
            m_hotkeyOk = sys::SetHotkey(m_set.hotkeyMods, m_set.hotkeyVk);
            ++m_hotkeyRetries;
            m_hotkeyRetryAt = ImGui::GetTime() + 2.0;
        }
        if (ImGui::GetTime() - m_drivesRefreshed > 10.0)
        {
            m_drives = shell::ListDrives();
            m_drivesRefreshed = ImGui::GetTime();
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_dragArmed = false;
        m_boxSelecting = false;   // set again by an active selection box this frame

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        ImGui::Begin("##GEX", nullptr, flags);
        ImGui::PopStyleVar(2);

        DrawMenuBar();
        DrawToolbar();
        if (!IsBrowse() || m_set.explorerDriveBar) DrawDriveStrip();
        if (!IsBrowse() && m_scanner.IsRunning()) DrawScanProgress();

        const float statusH = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
        ProcessTabRequests();
        const bool dual = DualActive();
        if (dual != m_dualWas)
        {
            if (dual) ShowOtherSide();
            else OtherPane().watcher->Stop();
            m_dualWas = dual;
        }
        if (dual)
        {
            if (m_paneSwitchReq) { SwapPane(); AdoptSwappedSide(); m_focusListReq = true; m_syncTreeToCur = true; }
            if (m_swapSidesReq)
            {
                std::swap(m_tabs[0], m_tabs[1]); std::swap(m_tabIdx[0], m_tabIdx[1]);
                m_activePane = 1 - m_activePane; m_focusListReq = true;
            }
        }
        else m_focusListReq = false;
        m_paneSwitchReq = m_swapSidesReq = false;
        if (IsBrowse())
        {
            if (m_set.explorerTree)
            {
                ImGui::BeginChild("##left", ImVec2(m_set.leftPaneWidth * m_uiScale, -statusH), ImGuiChildFlags_ResizeX | ImGuiChildFlags_Borders);
                DrawQuickAccess();
                DrawFolderTree();
                ImGui::EndChild();
                ImGui::SameLine();
            }
            ImGui::BeginChild("##right", ImVec2(0, -statusH));
            DrawBrowseView();
            ImGui::EndChild();
        }
        else if (!m_tree)
        {
            ImGui::BeginChild("##welcome", ImVec2(0, -statusH));
            DrawWelcome();
            ImGui::EndChild();
        }
        else
        {
            ImGui::BeginChild("##left", ImVec2(m_set.leftPaneWidth * m_uiScale, -statusH), ImGuiChildFlags_ResizeX | ImGuiChildFlags_Borders);
            DrawFolderTree();
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::BeginChild("##right", ImVec2(0, -statusH));
            DrawTabs();
            ImGui::EndChild();
        }
        if (!m_analyzeReq.empty()) { const std::wstring p = m_analyzeReq; m_analyzeReq.clear(); StartScan(p); }
        DrawStatusBar();
        HandleGlobalShortcuts();
        DrawPopups();
        DrawSettings();
        DrawDropOverlay();
        ImGui::End();
        m_dropZones.swap(m_dropZonesBuild);   // used by OLE drag callbacks until the next frame
    }

    // ===================================================================== shortcuts
    void App::HandleGlobalShortcuts()
    {
        ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return;
        const bool text = io.WantTextInput;
        if ((io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle + 1)) GoBack();
        if ((io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_RightArrow)) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle + 2)) GoForward();
        if (io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_UpArrow)) GoUp();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_GraveAccent) && IsBrowse() && m_set.consoleEnabled)
            ShowConsole(!m_set.consoleVisible);
        if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_D, false) && IsBrowse() && m_set.dualEnabled)
        { m_set.dualVisible = !m_set.dualVisible; SaveSettings(); }
        if (IsBrowse() && m_set.tabsEnabled && io.KeyCtrl)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Tab, true)) m_tabCycleReq = io.KeyShift ? -1 : 1;
            if (ImGui::IsKeyPressed(ImGuiKey_T, false) && !io.KeyShift) m_newTabReqs.push_back({ m_activePane, PanePath(m_activePane), true });
            if (ImGui::IsKeyPressed(ImGuiKey_W, false) && !io.KeyShift)
            { m_tabCloseSide = m_activePane; m_tabCloseIdx = m_tabIdx[m_activePane]; }
        }
        if (io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_N, false))
            OpenNewWindow(IsBrowse() ? PanePath(m_activePane) : std::wstring());
        if (text) return;
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F)) m_focusFilter = true;
        const bool dual = DualActive();
        if (dual)
        {
            // Commander keys (Norton / Total Commander)
            if (ImGui::IsKeyPressed(ImGuiKey_Tab, false) && !io.KeyCtrl && !io.KeyAlt) m_paneSwitchReq = true;
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_U, false)) m_swapSidesReq = true;
            if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_R, false)) RefreshBothPanes();
            if (!io.KeyCtrl && !io.KeyAlt)
            {
                if (ImGui::IsKeyPressed(ImGuiKey_F3, false) && !m_sel.empty())
                {
                    if (m_sel.size() == 1) Activate(m_sel[0]); else DoOpen(SelectionPaths());
                }
                if (ImGui::IsKeyPressed(ImGuiKey_F4, false))
                    for (const auto& p : SelectionPaths()) shell::EditItem(p);
                if (ImGui::IsKeyPressed(ImGuiKey_F5, false)) RequestTransfer(false);
                if (ImGui::IsKeyPressed(ImGuiKey_F6, false)) RequestTransfer(true);
                if (ImGui::IsKeyPressed(ImGuiKey_F7, false) && m_cur) DoNewFolder(m_cur);
                if (ImGui::IsKeyPressed(ImGuiKey_F8, false) && !m_sel.empty()) RequestDelete(SelectionPaths(), io.KeyShift);
            }
        }
        if ((io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_L)) || (!dual && ImGui::IsKeyPressed(ImGuiKey_F4)) || (io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_D)))
        {
            if (m_tree && m_cur) { m_editingPath = true; snprintf(m_pathBuf, sizeof(m_pathBuf), "%s", m_tree->FullPathUtf8(m_cur).c_str()); }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F5) && m_tree && !(dual && !io.KeyCtrl && !io.KeyAlt))
        {
            if (IsBrowse()) { if (m_cur) EnterFolder(m_cur); }
            else if (io.KeyCtrl) StartScan(m_tree->rootPath);
            else if (m_cur) QueueSubtreeScan(m_tree->FullPath(m_cur));
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_M) && m_set.explorerMode && m_set.analyzerMode)
            SetMode(IsBrowse() ? Mode_Analyzer : Mode_Explorer);
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Comma)) m_showSettings = true;
        if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_N) && m_cur) DoNewFolder(m_cur);
        if (io.KeyCtrl && !io.KeyShift && !IsBrowse())
        {
            for (int i = 0; i < 5; ++i) if (ImGui::IsKeyPressed((ImGuiKey)(ImGuiKey_1 + i))) m_requestTab = i;
        }
    }

    void App::HandleListShortcuts(ListState& st, ListMode mode)
    {
        ImGuiIO& io = ImGui::GetIO();
        if (io.WantTextInput || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return;
        if (!m_listKeysAllowed) return;   // the inactive side-by-side pane
        if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) return;
        const int n = (int)st.rows.size();

        // Keyboard movement
        int move = 0;
        const int page = std::max(1, (int)(ImGui::GetContentRegionAvail().y / ImGui::GetFrameHeightWithSpacing()) - 1);
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) move = 1;
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) move = -1;
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) move = page;
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) move = -page;
        if (ImGui::IsKeyPressed(ImGuiKey_Home)) move = -1000000000;
        if (ImGui::IsKeyPressed(ImGuiKey_End)) move = 1000000000;
        if (move != 0 && n > 0 && !io.KeyAlt)
        {
            int f = st.focus < 0 ? (move > 0 ? -1 : n) : st.focus;
            f = (int)std::clamp((long long)f + move, 0LL, (long long)n - 1);
            st.focus = f;
            st.scrollToFocus = true;
            if (io.KeyShift && st.anchor >= 0)
            {
                std::vector<Node*> range;
                const int a = std::min(st.anchor, f), b = std::max(st.anchor, f);
                for (int i = a; i <= b; ++i) range.push_back(st.rows[(size_t)i]);
                SetSelection(range);
            }
            else if (!io.KeyCtrl)
            {
                SelectOnly(st.rows[(size_t)f]);
                st.anchor = f;
            }
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Space) && st.focus >= 0 && st.focus < n) ToggleSelect(st.rows[(size_t)st.focus]);

        const auto paths = SelectionPaths();
        if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))
        {
            if (io.KeyAlt) { m_deferred = Deferred::Properties; m_deferredPaths = paths; }
            else if (!m_sel.empty())
            {
                if (m_sel.size() == 1) Activate(m_sel[0]);
                else DoOpen(paths);
            }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && IsFolderList(mode)) GoUp();
        if (ImGui::IsKeyPressed(ImGuiKey_Delete) && !paths.empty()) RequestDelete(paths, io.KeyShift);
        if (ImGui::IsKeyPressed(ImGuiKey_F2) && paths.size() == 1) RequestRename(paths[0]);
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A))
        {
            std::vector<Node*> all(st.rows.begin(), st.rows.end());
            SetSelection(all);
        }
        if (io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_C) && !paths.empty()) DoCopy(paths, false);
        if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_C) && !paths.empty())
        {
            std::string all;
            for (auto& p : paths) { if (!all.empty()) all += "\r\n"; all += ToUtf8(p); }
            shell::SetClipboardText(all);
        }
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_X) && !paths.empty()) DoCopy(paths, true);
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V) && IsFolderList(mode)) DoPaste(m_cur);
        if ((io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_F10)) || ImGui::IsKeyPressed(ImGuiKey_Menu))
        {
            if (!paths.empty()) OpenItemMenu(paths, io.KeyShift);
            else if (IsFolderList(mode)) OpenBackgroundMenu(m_cur, io.KeyShift);
        }
    }
}

namespace gex
{
    // ===================================================================== Recycle Bin
    void App::RefreshRecycleBin()
    {
        if (m_rbFuture.valid()) { m_rbRefreshSoon = true; return; }   // one query at a time
        std::vector<std::wstring> roots;
        for (auto& d : m_drives)
            if (d.ready && (d.type == 3 /*DRIVE_FIXED*/ || d.type == 2 /*DRIVE_REMOVABLE*/)) roots.push_back(d.root);
        m_rbQueriedAt = ImGui::GetTime();
        // SHQueryRecycleBin walks the bins; do it off the UI thread
        m_rbFuture = std::async(std::launch::async, [roots]() { return shell::QueryRecycleBin(roots); });
    }

    void App::PollRecycleBin()
    {
        if (m_rbFuture.valid() && m_rbFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            m_rb = m_rbFuture.get();
            m_rbKnown = true;
        }
        const double now = ImGui::GetTime();
        if (!m_rbFuture.valid() && (m_rbRefreshSoon || now - m_rbQueriedAt > 15.0) && !m_drives.empty())
        {
            m_rbRefreshSoon = false;
            RefreshRecycleBin();
        }
    }

    void App::RequestEmptyRecycleBin(const std::wstring& root)
    {
        m_rbEmptyRoot = root;
        m_openEmptyRb = true;
        m_rbRefreshSoon = true;   // show up-to-date numbers in the dialog
    }

    void App::AfterRecycleBinChanged()
    {
        m_rbRefreshSoon = true;
        m_drivesRefreshed = -100.0;   // free space changed
        // keep the scan results honest: the hidden $Recycle.Bin folders hold the deleted files
        if (m_tree)
            for (auto& d : m_drives)
            {
                const std::wstring bin = JoinPath(d.root, L"$Recycle.Bin");
                if (m_tree->Find(bin)) QueueSubtreeScan(bin);
            }
    }
}

namespace gex
{
    // ===================================================================== drag & drop into GEX
    void App::AddDropZone(ImVec2 a, ImVec2 b, Node* dir, int kind, Treemap* tm)
    {
        // only the part visible in the current (scrolling) window counts
        const ImVec2 cmin = ImGui::GetWindowPos();
        const ImVec2 cmax(cmin.x + ImGui::GetWindowWidth(), cmin.y + ImGui::GetWindowHeight());
        a.x = std::max(a.x, cmin.x); a.y = std::max(a.y, cmin.y);
        b.x = std::min(b.x, cmax.x); b.y = std::min(b.y, cmax.y);
        if (b.x <= a.x || b.y <= a.y) return;
        if (kind != Drop_Analyze && (!dir || dir->IsRemoved() || !dir->IsDir() || (dir->flags & NF_Reparse))) return;
        m_dropZonesBuild.push_back({ a, b, dir, kind, tm, m_tree.get() });
    }

    bool App::ResolveDrop(const std::vector<std::wstring>& paths, ImVec2 p, uint32_t keys, uint32_t allowed,
                          uint32_t& effect, Node*& dir, int& kind, const DropZone*& zone)
    {
        effect = shell::kDropNone; dir = nullptr; kind = -1; zone = nullptr;
        // the smallest zone under the cursor wins (a folder row beats the list background)
        float best = 3.4e38f;
        for (const DropZone& z : m_dropZones)
            if (p.x >= z.min.x && p.x < z.max.x && p.y >= z.min.y && p.y < z.max.y)
            {
                const float area = (z.max.x - z.min.x) * (z.max.y - z.min.y);
                if (area < best) { best = area; zone = &z; }
            }
        if (!zone) return false;
        kind = zone->kind;
        if (kind == Drop_Analyze)
        {
            effect = (allowed & shell::kDropCopy) ? shell::kDropCopy : (allowed & shell::kDropLink);
            return effect != 0;
        }
        dir = zone->dir;
        if (kind == Drop_Treemap && zone->tm)
            if (Node* n = zone->tm->HitTest(p))
                dir = n->IsDir() && !(n->flags & NF_Reparse) ? n : n->parent;
        FileTree* tree = zone->tree;   // a side-by-side pane may show another tree than the active one
        if (!tree || !dir || dir->IsRemoved()) return false;

        const std::wstring dest = tree->FullPath(dir);
        bool allHere = true;
        for (const auto& s : paths)
        {
            if (PathEquals(s, dest) || PathStartsWith(dest, s)) return false;   // a folder into itself
            if (!PathEquals(ParentPath(s), dest)) allHere = false;
        }
        // Explorer rules: same drive = move, other drive = copy; Shift forces move, Ctrl forces copy.
        bool move;
        if (keys & shell::kKeyCtrl) move = false;
        else if (keys & shell::kKeyShift) move = true;
        else
        {
            const std::wstring& s = paths[0];
            move = s.size() > 1 && dest.size() > 1 && s[1] == L':' && dest[1] == L':' && towupper(s[0]) == towupper(dest[0]);
        }
        if (allHere && move) return false;   // already there
        effect = move ? shell::kDropMove : shell::kDropCopy;
        if (!(effect & allowed)) effect = (allowed & shell::kDropCopy) ? shell::kDropCopy : shell::kDropNone;
        return effect != shell::kDropNone;
    }

    uint32_t App::OnDragOver(const std::vector<std::wstring>& paths, int x, int y, uint32_t keys, uint32_t allowed)
    {
        // OLE owns the mouse during a drag: feed its position to Dear ImGui so rows highlight under the cursor
        m_dropPos = ImVec2((float)x, (float)y);
        ImGui::GetIO().AddMousePosEvent(m_dropPos.x, m_dropPos.y);
        m_extDrag = true;
        m_dropCount = paths.size();
        const DropZone* zone = nullptr;
        ResolveDrop(paths, m_dropPos, keys, allowed, m_dropEffect, m_dropDir, m_dropKind, zone);
        if (zone) { m_dropMin = zone->min; m_dropMax = zone->max; }
        return m_dropEffect;
    }

    void App::OnDragLeave()
    {
        m_extDrag = false;
        m_dropEffect = 0;
        m_dropDir = nullptr;
        ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    }

    void App::OnDrop(const std::vector<std::wstring>& paths, int x, int y, uint32_t keys, uint32_t allowed)
    {
        m_extDrag = false;
        uint32_t effect; Node* dir; int kind; const DropZone* zone;
        if (!ResolveDrop(paths, ImVec2((float)x, (float)y), keys, allowed, effect, dir, kind, zone)) return;
        PendingDrop d;
        d.paths = paths;
        d.analyze = kind == Drop_Analyze;
        d.move = effect == shell::kDropMove;
        if (d.analyze)
        {
            shell::Stat st;
            d.dest = (shell::GetStat(paths[0], st) && st.isDir) ? paths[0] : ParentPath(paths[0]);
        }
        else d.dest = zone->tree->FullPath(dir);
        // the file operation runs after the drop returns (it shows its own progress UI)
        m_pendingDrops.push_back(std::move(d));
    }

    void App::RunPendingDrops()
    {
        std::vector<PendingDrop> drops;
        drops.swap(m_pendingDrops);
        for (auto& d : drops)
        {
            if (d.analyze) { StartScan(d.dest); continue; }
            if (shell::CopyOrMoveItems(d.paths, d.dest, d.move))
            {
                if (d.move) AfterExternalChange(d.paths);
                if (m_tree)
                    if (Node* n = m_tree->Find(d.dest)) ShallowRefresh(n);
                ScheduleRefresh(d.dest, 1.5);
                if (DualActive()) RefreshBothPanes();
            }
        }
    }

    void App::DrawDropOverlay()
    {
        if (!m_extDrag) return;
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        const bool ok = m_dropEffect != 0;
        const ImU32 col = ok ? IM_COL32(61, 220, 151, 255) : IM_COL32(255, 92, 92, 200);
        if (m_dropKind >= 0) dl->AddRect(m_dropMin, m_dropMax, col, 4.0f, 0, 2.0f);
        std::string label;
        if (!ok) label = "Can't drop here";
        else if (m_dropKind == Drop_Analyze) label = "Analyze dropped folder";
        else
        {
            label = std::string(m_dropEffect == shell::kDropMove ? "Move " : "Copy ") + std::to_string(m_dropCount) +
                    (m_dropCount == 1 ? " item to " : " items to ") + (m_dropDir ? m_dropDir->name : std::string());
            label += m_dropEffect == shell::kDropMove ? "   (Ctrl = copy)" : "   (Shift = move)";
        }
        const ImVec2 ts = ImGui::CalcTextSize(label.c_str());
        const ImVec2 p(m_dropPos.x + 22 * m_uiScale, m_dropPos.y + 26 * m_uiScale);
        dl->AddRectFilled(ImVec2(p.x - 6, p.y - 4), ImVec2(p.x + ts.x + 6, p.y + ts.y + 4), IM_COL32(28, 32, 48, 235), 5.0f);
        dl->AddRect(ImVec2(p.x - 6, p.y - 4), ImVec2(p.x + ts.x + 6, p.y + ts.y + 4), col, 5.0f);
        dl->AddText(p, IM_COL32(235, 238, 245, 255), label.c_str());
    }
}

namespace gex
{
    // ===================================================================== paste picture / text as a file
    bool App::PasteClipboardAsFile(Node* dir, uint32_t kind)
    {
        if (!m_tree || !dir) return false;
        const bool image = kind == shell::kClipImage;
        const std::wstring folder = m_tree->FullPath(dir);
        char stamp[64];
        const std::time_t t = std::time(nullptr);
        std::tm tm{};
        localtime_s(&tm, &t);
        std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H-%M-%S", &tm);
        const std::wstring base = std::wstring(image ? L"Pasted image " : L"Pasted text ") + ToWide(stamp);
        const std::wstring ext = image ? L".png" : L".txt";
        std::wstring path = JoinPath(folder, base + ext);
        for (int i = 2; shell::Exists(path) && i < 1000; ++i) path = JoinPath(folder, base + L" (" + std::to_wstring(i) + L")" + ext);

        std::string err;
        const bool ok = image ? shell::SaveClipboardImageAsPng(path, &err) : shell::SaveClipboardTextAsFile(path);
        if (!ok)
        {
            m_errorText = image ? "Could not save the picture: " + err : std::string("Could not save the text (empty clipboard or access denied).");
            m_openError = true;
            return false;
        }
        ShallowRefresh(dir);
        if (Node* n = m_tree->Find(path)) { SelectOnly(n); m_reveal = n; }
        if (m_set.renameAfterPaste) RequestRename(path);   // type a name right away, like a new folder
        return true;
    }

    // ===================================================================== modes
    void App::ResetViews()
    {
        ClearSelection();
        m_explorerList = ListState(); m_topList = ListState(); m_typeFilesList = ListState(); m_recentScanList = ListState();
        m_tmMain.Invalidate(); m_tmExplorer.Invalidate();
        m_tmRoot = nullptr; m_tmHover = nullptr; m_reveal = nullptr; m_ctxBgDir = nullptr;
        m_dropDir = nullptr;
        m_dropZones.clear(); m_dropZonesBuild.clear();   // OLE callbacks may arrive before the next frame
        m_treeOpen.clear();
        m_typeStatsKey = ~0ull;
        m_treeScrollX = 0.0f;
    }

    void App::SetMode(int mode)
    {
        if (mode == m_mode) return;
        if (mode == Mode_Explorer && !m_set.explorerMode) return;
        if (mode == Mode_Analyzer && !m_set.analyzerMode) return;
        const std::wstring curPath = (m_tree && m_cur) ? m_tree->FullPath(m_cur) : std::wstring();
        if (IsBrowse() && !curPath.empty()) m_set.browsePath = curPath;
        std::swap(m_tree, m_stash);
        m_mode = mode;
        m_set.mode = mode;
        ResetViews();
        m_cur = nullptr;
        m_back.clear(); m_fwd.clear();
        m_folderWatcher->Stop();
        m_subQueue.clear();
        m_requestTab = Tab_Explorer;
        if (IsBrowse())
            BrowseTo(curPath.empty() ? DefaultBrowsePath() : curPath, false);
        else if (m_tree)
        {
            Node* n = curPath.empty() ? nullptr : m_tree->Find(curPath);
            m_cur = (n && n->IsDir()) ? n : m_tree->root;
            m_tmRoot = m_cur;
            m_syncTreeToCur = true;
        }
        SaveSettings();
    }

    std::wstring App::DefaultBrowsePath() const
    {
        if (m_set.startFolder == 0 && !m_set.browsePath.empty())
        {
            shell::Stat st;
            if (shell::GetStat(m_set.browsePath, st) && st.isDir) return m_set.browsePath;
        }
        return shell::KnownFolder(shell::Folder_Home);
    }

    // Explorer mode: the tree is built lazily, one listed folder at a time (no scan).
    bool App::BrowseTo(const std::wstring& pathIn, bool addHistory)
    {
        std::wstring path = NormalizeDirPath(pathIn);
        shell::Stat st;
        if (!shell::GetStat(path, st))
        {
            m_errorText = "Cannot open \"" + ToUtf8(path) + "\".\nThe folder does not exist or is not reachable.";
            m_openError = true;
            return false;
        }
        std::wstring selectFile;
        if (!st.isDir) { selectFile = path; path = ParentPath(path); }

        // volume root: "C:\" or "\\server\share"
        std::wstring root;
        if (path.size() > 2 && path[0] == L'\\' && path[1] == L'\\')
        {
            size_t a = path.find(L'\\', 2);
            size_t b = a == std::wstring::npos ? std::wstring::npos : path.find(L'\\', a + 1);
            root = b == std::wstring::npos ? path : path.substr(0, b);
        }
        else root = path.substr(0, 3);

        if (!m_tree || !PathEquals(m_tree->rootPath, root))
        {
            const std::wstring from = (m_tree && m_cur && addHistory) ? m_tree->FullPath(m_cur) : std::wstring();
            ResetViews();
            m_cur = nullptr;
            m_tree.reset(new FileTree(root));
            m_tree->root->flags |= NF_Shallow | NF_SizeUnknown;
            if (!from.empty()) { m_back.push_back(from); m_fwd.clear(); addHistory = false; }
        }
        // walk down, listing each folder on the way the first time
        Node* n = m_tree->root;
        if (n->flags & NF_Shallow) ShallowRefresh(n);
        size_t pos = m_tree->rootPath.size();
        while (pos < path.size())
        {
            if (path[pos] == L'\\') { ++pos; continue; }
            size_t end = path.find(L'\\', pos);
            if (end == std::wstring::npos) end = path.size();
            const std::wstring part = JoinPath(m_tree->FullPath(n), path.substr(pos, end - pos));
            Node* next = m_tree->Find(part);
            if (!next) { ShallowRefresh(n); next = m_tree->Find(part); }
            if (!next || !next->IsDir()) break;
            n = next;
            if (n->flags & NF_Shallow) ShallowRefresh(n);
            pos = end + 1;
        }
        if (n == m_cur) EnterFolder(n);   // same folder: just refresh
        else Navigate(n, addHistory);
        if (!selectFile.empty())
            if (Node* f = m_tree->Find(selectFile)) { SelectOnly(f); m_reveal = f; }
        return true;
    }

    void App::EnterFolder(Node* dir)
    {
        if (!m_tree || !dir) return;
        ShallowRefresh(dir);   // Explorer re-reads a folder each time it is opened
        const std::wstring path = m_tree->FullPath(dir);
        m_set.browsePath = path;
        if (m_set.liveFolder) m_folderWatcher->Start(path, false);
        else m_folderWatcher->Stop();
        if (m_set.folderSizes)
        {
            m_subQueue.clear();   // sizes for this folder only, biggest wait first
            for (Node* c : dir->children)
                if (c->IsDir() && (c->flags & NF_SizeUnknown) && !(c->flags & NF_Reparse)) QueueSubtreeScan(m_tree->FullPath(c));
        }
    }

    void App::PollFolderWatcher()
    {
        if (!IsBrowse()) return;
        if (m_tree && m_folderWatcher->IsRunning())
        {
            std::vector<FsEvent> events;
            if (m_folderWatcher->Drain(events, 5000))
            {
                for (const FsEvent& ev : events) ApplyEventToTree(ev);
                PruneSelection();
            }
        }
        if (DualActive() && OtherPane().tree && OtherPane().watcher->IsRunning())
        {
            std::vector<FsEvent> events;
            if (OtherPane().watcher->Drain(events, 5000))
            {
                SwapPane();
                for (const FsEvent& ev : events) ApplyEventToTree(ev);
                PruneSelection();
                if (m_cur && m_cur->IsRemoved()) { Node* p = m_cur; while (p && p->IsRemoved()) p = p->parent; m_cur = p ? p : m_tree->root; }
                SwapPane();
            }
        }
    }

    // ===================================================================== side-by-side panes and tabs
    std::unique_ptr<App::PaneState> App::MakePane(const std::wstring& path)
    {
        auto p = std::make_unique<PaneState>();
        p->lazyPath = path;
        p->uid = ++m_tabUid;
        p->watcher.reset(new Watcher());
        p->watcher->SetNotify([]() { shell::WakeUiThread(); });
        return p;
    }

    void App::SwapState(PaneState& p)
    {
        std::swap(m_tree, p.tree);
        std::swap(m_cur, p.cur);
        std::swap(m_reveal, p.reveal);
        std::swap(m_back, p.back);
        std::swap(m_fwd, p.fwd);
        std::swap(m_sel, p.sel);
        std::swap(m_selSet, p.selSet);
        std::swap(m_explorerList, p.list);
        std::swap(m_filter, p.filter);
        std::swap(m_folderWatcher, p.watcher);
        std::swap(m_treeOpen, p.treeOpen);
        std::swap(m_lazyPath, p.lazyPath);
    }

    void App::SwapPane() { SwapState(OtherPane()); }

    // After SwapPane() the members hold the other side's tab and its slot holds the old active tab;
    // move the slots so each side keeps its own tabs (the placeholder goes to the new active side).
    void App::AdoptSwappedSide()
    {
        const int a = m_activePane, b = 1 - m_activePane;
        auto& pa = m_tabs[a][(size_t)m_tabIdx[a]];
        auto& pb = m_tabs[b][(size_t)m_tabIdx[b]];
        std::swap(pa, pb);
        std::swap(pa->uid, pb->uid);
        m_activePane = b;
    }

    std::wstring App::StatePath(const PaneState& p) const
    {
        return (p.tree && p.cur) ? p.tree->FullPath(p.cur) : p.lazyPath;
    }

    std::wstring App::PanePath(int index) const
    {
        if (index == m_activePane) return (m_tree && m_cur) ? m_tree->FullPath(m_cur) : m_lazyPath;
        return StatePath(OtherPane());
    }

    // The members hold a tab that is about to be shown: list its folder the first time, otherwise refresh it.
    void App::OpenCurrent()
    {
        if (m_tree && m_cur) { EnterFolder(m_cur); return; }
        std::wstring path = m_lazyPath;
        shell::Stat st;
        if (path.empty() || !shell::GetStat(path, st)) path = DefaultBrowsePath();
        m_lazyPath.clear();
        if (!BrowseTo(path, false)) BrowseTo(shell::KnownFolder(shell::Folder_Home), false);
    }

    void App::ShowOtherSide()
    {
        const std::wstring keepBrowse = m_set.browsePath;   // EnterFolder records the open folder: keep the active side's
        SwapPane();
        OpenCurrent();
        SwapPane();
        m_set.browsePath = keepBrowse;
    }

    void App::InitTabs()
    {
        for (int s = 0; s < 2; ++s)
        {
            m_tabs[s].clear();
            if (m_set.startFolder == 0 && m_set.tabsEnabled && !m_secondary && !m_set.tabs[s].empty())
            {
                const std::wstring& all = m_set.tabs[s];
                size_t pos = 0;
                while (pos <= all.size())
                {
                    size_t end = all.find(L'|', pos);
                    if (end == std::wstring::npos) end = all.size();
                    if (end > pos) m_tabs[s].push_back(MakePane(all.substr(pos, end - pos)));
                    pos = end + 1;
                }
            }
            if (m_tabs[s].empty())
                m_tabs[s].push_back(MakePane(s == m_activePane ? std::wstring() : m_set.otherPanePath));
            m_tabIdx[s] = std::clamp(m_set.tabIdx[s], 0, (int)m_tabs[s].size() - 1);
            if (m_set.startFolder != 0 || !m_set.tabsEnabled) m_tabIdx[s] = 0;
        }
        // the active side's current tab is opened through the members (BrowseTo of the start folder)
        PaneState& slot = *m_tabs[m_activePane][(size_t)m_tabIdx[m_activePane]];
        slot.lazyPath.clear();
    }

    void App::SaveTabs()
    {
        for (int s = 0; s < 2; ++s)
        {
            std::wstring all;
            for (size_t i = 0; i < m_tabs[s].size(); ++i)
            {
                std::wstring p;
                if (s == m_activePane && (int)i == m_tabIdx[s])
                    p = IsBrowse() ? PanePath(s) : m_set.browsePath;
                else p = StatePath(*m_tabs[s][i]);
                if (p.empty()) continue;
                if (!all.empty()) all += L'|';
                all += p;
            }
            m_set.tabs[s] = all;
            m_set.tabIdx[s] = m_tabIdx[s];
        }
        m_set.otherPanePath = StatePath(OtherPane());
        m_set.activePane = m_activePane;
    }

    void App::NewTab(int side, const std::wstring& path, bool activate)
    {
        const size_t at = (size_t)m_tabIdx[side] + 1;
        m_tabs[side].insert(m_tabs[side].begin() + (ptrdiff_t)at, MakePane(path));
        if (activate) SelectTab(side, (int)at);
        else if (side == m_activePane || DualActive())
        {
            // load it in the background so the tab shows its folder name
            PaneState& p = *m_tabs[side][at];
            const std::wstring keepBrowse = m_set.browsePath;
            SwapState(p);
            OpenCurrent();
            m_folderWatcher->Stop();   // hidden tabs are not watched
            SwapState(p);
            m_set.browsePath = keepBrowse;
            m_tabForceSel[side] = m_tabIdx[side];
        }
    }

    void App::SelectTab(int side, int index)
    {
        auto& tabs = m_tabs[side];
        if (index < 0 || index >= (int)tabs.size()) return;
        m_tabForceSel[side] = index;
        if (index == m_tabIdx[side]) return;
        m_dropZones.clear(); m_dropZonesBuild.clear();
        if (side == m_activePane)
        {
            m_folderWatcher->Stop();                          // the tab being hidden
            SwapState(*tabs[(size_t)m_tabIdx[side]]);           // members -> its slot (the placeholder comes back)
            m_tabIdx[side] = index;
            SwapState(*tabs[(size_t)index]);                    // new tab -> members
            m_ctxBgDir = nullptr;
            m_syncTreeToCur = true;
            m_focusListReq = DualActive();
            OpenCurrent();
        }
        else
        {
            OtherPane().watcher->Stop();
            m_tabIdx[side] = index;
            if (DualActive()) ShowOtherSide();
        }
    }

    void App::CloseTab(int side, int index)
    {
        auto& tabs = m_tabs[side];
        if (tabs.size() < 2 || index < 0 || index >= (int)tabs.size()) return;
        if (index == m_tabIdx[side]) SelectTab(side, index + 1 < (int)tabs.size() ? index + 1 : index - 1);
        tabs[(size_t)index]->watcher->Stop();
        m_dropZones.clear(); m_dropZonesBuild.clear();
        tabs.erase(tabs.begin() + index);
        if (index < m_tabIdx[side]) --m_tabIdx[side];
        m_tabForceSel[side] = m_tabIdx[side];
    }

    void App::CloseOtherTabs()
    {
        for (int s = 0; s < 2; ++s)
            for (int i = (int)m_tabs[s].size() - 1; i >= 0; --i)
                if (i != m_tabIdx[s]) CloseTab(s, i);
    }

    // Tab changes asked for while drawing are applied here, between frames' views (nothing swapped).
    void App::ProcessTabRequests()
    {
        if (!IsBrowse())
        {
            m_newTabReqs.clear(); m_tabSelSide = m_tabCloseSide = -1; m_tabCycleReq = 0; m_closeOtherTabsReq = false;
            return;
        }
        if (m_closeOtherTabsReq) { m_closeOtherTabsReq = false; CloseOtherTabs(); }
        for (auto& r : m_newTabReqs) NewTab(r.side, r.path, r.activate);
        m_newTabReqs.clear();
        if (m_tabSelSide >= 0) SelectTab(m_tabSelSide, m_tabSelIdx);
        if (m_tabCloseSide >= 0) CloseTab(m_tabCloseSide, m_tabCloseIdx);
        m_tabSelSide = m_tabCloseSide = -1;
        if (m_tabCycleReq)
        {
            const int n = (int)m_tabs[m_activePane].size();
            SelectTab(m_activePane, ((m_tabIdx[m_activePane] + m_tabCycleReq) % n + n) % n);
            m_tabCycleReq = 0;
        }
    }

    void App::RefreshBothPanes()
    {
        if (m_cur) ShallowRefresh(m_cur);
        if (!DualActive() || !OtherPane().tree || !OtherPane().cur) return;
        SwapPane();
        ShallowRefresh(m_cur);
        if (m_cur && m_cur->IsRemoved()) { Node* p = m_cur; while (p && p->IsRemoved()) p = p->parent; m_cur = p ? p : m_tree->root; }
        PruneSelection();
        SwapPane();
    }

    void App::OpenNewWindow(const std::wstring& path)
    {
        if (!sys::LaunchNewWindow(path)) { m_errorText = "Could not open a new GEX window."; m_openError = true; }
    }

    // F5 / F6: copy or move the selection to the other pane's folder (asks first, target editable)
    void App::RequestTransfer(bool move)
    {
        if (!DualActive() || m_sel.empty()) return;
        const std::wstring dest = PanePath(1 - m_activePane);
        if (dest.empty()) return;
        m_xferPaths = SelectionPaths();
        m_xferMove = move;
        snprintf(m_xferDest, sizeof(m_xferDest), "%s", ToUtf8(dest).c_str());
        m_openXfer = true;
    }
}
