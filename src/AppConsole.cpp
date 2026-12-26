// GEX - Graphical Explorer
// Built-in command line for Explorer mode: type cmd commands under the file list and see
// the output of the programs run from GEX. Optional (Settings > Explorer mode).
#include "App.h"
#include "Icons.h"
#include "Util.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace gex
{
    static ImVec4 Hex(uint32_t rgb, float a = 1.0f)
    {
        return ImVec4(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, a);
    }

    static std::string Trim(const std::string& s)
    {
        size_t a = 0, b = s.size();
        while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
        while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
        return s.substr(a, b - a);
    }

    static std::string Unquote(std::string s)
    {
        s = Trim(s);
        if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
        return s;
    }

    std::wstring App::ConsoleDir() const
    {
        if (IsBrowse() && m_tree && m_cur) return m_tree->FullPath(m_cur);
        return shell::KnownFolder(shell::Folder_Home);
    }

    void App::ShowConsole(bool show)
    {
        m_set.consoleVisible = show;
        if (show) { m_conFocus = true; LoadConsoleHistory(); }
        SaveSettings();
    }

    // ------------------------------------------------------------------ history (kept between sessions)
    void App::LoadConsoleHistory()
    {
        if (m_conHistoryLoaded) return;
        m_conHistoryLoaded = true;
        FILE* f = _wfopen(JoinPath(AppDataDirectory(), L"gex_history.txt").c_str(), L"rb");
        if (!f) return;
        char line[4096];
        while (fgets(line, sizeof(line), f))
        {
            std::string s = line;
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            if (!s.empty()) m_conHistory.push_back(s);
        }
        fclose(f);
    }

    void App::SaveConsoleHistory()
    {
        if (m_conHistory.size() > 300) m_conHistory.erase(m_conHistory.begin(), m_conHistory.end() - 300);
        FILE* f = _wfopen(JoinPath(AppDataDirectory(), L"gex_history.txt").c_str(), L"wb");
        if (!f) return;
        for (const auto& s : m_conHistory) fprintf(f, "%s\n", s.c_str());
        fclose(f);
    }

    // ------------------------------------------------------------------ running commands
    void App::RunConsoleCommand(const std::string& raw)
    {
        const std::string line = Trim(raw);
        const std::wstring cwd = ConsoleDir();
        const std::string prompt = ToUtf8(cwd) + ">";

        // a program is running: what is typed goes to it (answers to prompts, input...)
        if (m_conRun.IsRunning())
        {
            m_con.AddLine(raw, Con_Input);
            m_conRun.SendInput(raw);
            return;
        }
        m_con.AddLine(prompt + line, Con_Command);
        if (line.empty()) return;
        if (m_conHistory.empty() || m_conHistory.back() != line) { m_conHistory.push_back(line); SaveConsoleHistory(); }
        m_conHistPos = -1;

        // ---- commands GEX handles itself (they change GEX's state, not a short-lived cmd.exe)
        const std::string lower = ToLowerAscii(line);
        size_t wordEnd = 0;
        while (wordEnd < lower.size() && lower[wordEnd] != ' ' && lower[wordEnd] != '\\' && lower[wordEnd] != '/' && lower[wordEnd] != '.' && lower[wordEnd] != '"') ++wordEnd;
        const std::string word = lower.substr(0, wordEnd);
        if (word == "cls" || word == "clear") { m_con.Clear(); m_conSelA = m_conSelB = -1; return; }
        if (word == "exit") { ShowConsole(false); return; }
        if (word == "cd" || word == "chdir")
        {
            std::string arg = Trim(line.substr(wordEnd));
            if (ToLowerAscii(arg).rfind("/d", 0) == 0) arg = Trim(arg.substr(2));
            arg = Unquote(arg);
            if (arg.empty()) { m_con.AddLine(ToUtf8(cwd), Con_Output); return; }
            const std::wstring target = ConsoleRunner::ResolvePath(cwd, ToWide(arg));
            shell::Stat st;
            if (!shell::GetStat(target, st) || !st.isDir) { m_con.AddLine("The system cannot find the path specified.", Con_Error); return; }
            BrowseTo(target);   // the file list follows
            return;
        }
        if (line.size() == 2 && line[1] == ':' && isalpha((unsigned char)line[0]))   // "d:" switches drive
        {
            const std::wstring root = std::wstring(1, (wchar_t)toupper((unsigned char)line[0])) + L":\\";
            shell::Stat st;
            if (!shell::GetStat(root, st)) { m_con.AddLine("The system cannot find the drive specified.", Con_Error); return; }
            BrowseTo(root);
            return;
        }
        if (word == "set")
        {
            // "set NAME=value" is remembered for later commands (a new cmd.exe runs each command)
            const std::string rest = Trim(line.substr(wordEnd));
            const size_t eq = rest.find('=');
            if (eq != std::string::npos && eq > 0 && rest[0] != '/')
            {
                std::string name = Unquote(rest.substr(0, eq)), value = rest.substr(eq + 1);
                if (!value.empty() && value.back() == '"' && !rest.empty() && rest[0] == '"') value.pop_back();
                m_conEnv[ToWide(name)] = ToWide(value);   // empty value removes it
                return;
            }
        }

        // ---- everything else: cmd.exe in the current folder
        if (!m_conRun.Start(ToWide(line), cwd, m_conEnv))
        {
            m_con.AddLine("Could not start cmd.exe.", Con_Error);
            return;
        }
        m_conCommand = line;
        m_conStartedAt = ImGui::GetTime();
        m_conWasRunning = true;
    }

    void App::RunFileInConsole(const std::wstring& path)
    {
        const std::string ext = ExtensionOf(ToUtf8(path));
        const std::string q = "\"" + ToUtf8(path) + "\"";
        std::string cmd = q;
        if (ext == "ps1") cmd = "powershell -NoProfile -ExecutionPolicy Bypass -File " + q;
        else if (ext == "py") cmd = "python " + q;
        if (!m_set.consoleVisible) ShowConsole(true);
        if (m_conRun.IsRunning()) { m_con.AddLine("Another command is still running - stop it first.", Con_Error); return; }
        RunConsoleCommand(cmd);
    }

    void App::PollConsole()
    {
        const std::string out = m_conRun.TakeOutput();
        if (!out.empty()) m_con.Append(out, Con_Output);
        if (m_conWasRunning && !m_conRun.IsRunning())
        {
            // anything printed in the last moments
            const std::string rest = m_conRun.TakeOutput();
            if (!rest.empty()) m_con.Append(rest, Con_Output);
            m_conWasRunning = false;
            char info[128];
            const double secs = ImGui::GetTime() - m_conStartedAt;
            if (m_conRun.WasStopped()) snprintf(info, sizeof(info), "[stopped after %.1f s]", secs);
            else snprintf(info, sizeof(info), "[exit code %d, %.1f s]", m_conRun.ExitCode(), secs);
            m_con.AddLine(info, (m_conRun.ExitCode() != 0 || m_conRun.WasStopped()) ? Con_Error : Con_Info);
            if (IsBrowse() && m_cur && !m_set.liveFolder) EnterFolder(m_cur);   // show files the command created
        }
    }

    // ------------------------------------------------------------------ input line: history (Up/Down) and Tab completion
    int App::ConsoleInputCallback(ImGuiInputTextCallbackData* d)
    {
        App* app = (App*)d->UserData;
        if (d->EventFlag == ImGuiInputTextFlags_CallbackHistory)
        {
            const int n = (int)app->m_conHistory.size();
            if (n == 0) return 0;
            int& pos = app->m_conHistPos;
            if (d->EventKey == ImGuiKey_UpArrow) pos = pos < 0 ? n - 1 : std::max(0, pos - 1);
            else if (d->EventKey == ImGuiKey_DownArrow) pos = pos < 0 ? -1 : (pos + 1 >= n ? -1 : pos + 1);
            d->DeleteChars(0, d->BufTextLen);
            if (pos >= 0) d->InsertChars(0, app->m_conHistory[(size_t)pos].c_str());
        }
        else if (d->EventFlag == ImGuiInputTextFlags_CallbackCompletion && app->m_tree && app->m_cur && app->IsBrowse())
        {
            // complete the last word with a name from the current folder
            const std::string text(d->Buf, (size_t)d->CursorPos);
            size_t start = text.find_last_of(" \"");
            start = start == std::string::npos ? 0 : start + 1;
            const std::string prefix = ToLowerAscii(text.substr(start));
            std::vector<const Node*> matches;
            for (const Node* c : app->m_cur->children)
                if (ToLowerAscii(c->name).rfind(prefix, 0) == 0) matches.push_back(c);
            if (matches.empty()) return 0;
            std::string common = matches[0]->name;
            for (const Node* m : matches)
            {
                size_t k = 0;
                while (k < common.size() && k < m->name.size() && tolower((unsigned char)common[k]) == tolower((unsigned char)m->name[k])) ++k;
                common.resize(k);
            }
            std::string insert = common;
            const bool quoteOpen = start > 0 && text[start - 1] == '"';
            if (matches.size() == 1 && insert.find(' ') != std::string::npos && !quoteOpen) insert = "\"" + insert + "\"";
            if (matches.size() == 1 && matches[0]->IsDir() && insert.back() != '"') insert += "\\";
            d->DeleteChars((int)start, d->CursorPos - (int)start);
            d->InsertChars((int)start, insert.c_str());
            if (matches.size() > 1)
            {
                std::string list;
                for (size_t i = 0; i < matches.size() && i < 40; ++i) { list += matches[i]->name; list += matches[i]->IsDir() ? "\\   " : "   "; }
                if (matches.size() > 40) list += "...";
                app->m_con.AddLine(list, Con_Info);
            }
        }
        return 0;
    }

    // ------------------------------------------------------------------ the panel
    void App::DrawConsole(ImVec2 size)
    {
        LoadConsoleHistory();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, Hex(0x0E1016));
        ImGui::BeginChild("##console", size, ImGuiChildFlags_Borders);
        ImGuiIO& io = ImGui::GetIO();
        const float s = m_uiScale;
        const bool running = m_conRun.IsRunning();

        // header
        ImGui::TextColored(Hex(0xB06BFF), "%s", g_haveIconFont ? ICON_TERMINAL "  Command line" : "Command line");
        ImGui::SameLine();
        if (running)
        {
            ImGui::TextColored(Hex(0x3DDC97), "running: %s   %.1f s", m_conCommand.c_str(), ImGui::GetTime() - m_conStartedAt);
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, Hex(0x8A2B2B));
            if (ImGui::SmallButton("Stop")) m_conRun.Stop();
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip("End the command and every program it started");
        }
        else ImGui::TextDisabled("cmd commands run in the open folder; cd, d:, cls, set and exit are handled by GEX");
        const float btnW = ImGui::CalcTextSize("Clear  Copy all  Terminal  Hide").x + ImGui::GetStyle().FramePadding.x * 8 + ImGui::GetStyle().ItemSpacing.x * 3;
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowWidth() - btnW - ImGui::GetStyle().WindowPadding.x));
        if (ImGui::SmallButton("Clear")) { m_con.Clear(); m_conSelA = m_conSelB = -1; }
        ImGui::SameLine();
        if (ImGui::SmallButton("Copy all"))
        {
            std::string all;
            for (size_t i = 0; i < m_con.Count(); ++i) { all += m_con.Line(i).text; all += "\r\n"; }
            shell::SetClipboardText(all);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Terminal")) shell::OpenTerminal(ConsoleDir());
        ImGui::SetItemTooltip("Open Windows Terminal here (for interactive programs)");
        ImGui::SameLine();
        if (ImGui::SmallButton("Hide")) ShowConsole(false);
        ImGui::SetItemTooltip("Hide the command line (Ctrl+`)");

        // output log
        const float inputH = ImGui::GetFrameHeightWithSpacing();
        ImGui::BeginChild("##conlog", ImVec2(0, -inputH), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
        const bool atBottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f;
        const float lineH = ImGui::GetTextLineHeight();
        ImGuiListClipper clip;
        clip.Begin((int)m_con.Count(), lineH);
        const int selLo = std::min(m_conSelA, m_conSelB), selHi = std::max(m_conSelA, m_conSelB);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
            {
                const ConsoleLine& l = m_con.Line((size_t)i);
                const ImVec2 pos = ImGui::GetCursorPos();
                ImGui::PushID(i);
                const bool sel = m_conSelA >= 0 && i >= selLo && i <= selHi;
                if (ImGui::Selectable("##l", sel, ImGuiSelectableFlags_AllowOverlap, ImVec2(std::max(ImGui::GetContentRegionAvail().x, ImGui::CalcTextSize(l.text.c_str()).x), lineH)))
                {
                    if (io.KeyShift && m_conSelA >= 0) m_conSelB = i;
                    else m_conSelA = m_conSelB = i;
                }
                ImGui::PopID();
                ImGui::SetCursorPos(pos);
                ImVec4 col = ImGui::GetStyleColorVec4(ImGuiCol_Text);
                switch (l.kind)
                {
                case Con_Command: col = Hex(0x9FD8FF); break;
                case Con_Info: col = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled); break;
                case Con_Error: col = Hex(0xFF8A8A); break;
                case Con_Input: col = Hex(0xFFC857); break;
                default: break;
                }
                ImGui::PushStyleColor(ImGuiCol_Text, col);
                ImGui::TextUnformatted(l.text.c_str());
                ImGui::PopStyleColor();
            }
        if (m_con.Version() != m_conSeenVersion)
        {
            if (atBottom) ImGui::SetScrollHereY(1.0f);   // follow new output unless the user scrolled up
            m_conSeenVersion = m_con.Version();
        }
        // copy
        if (ImGui::IsWindowFocused() && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C))
        {
            std::string txt;
            const size_t a = m_conSelA >= 0 ? (size_t)selLo : 0, b = m_conSelA >= 0 ? (size_t)selHi : (m_con.Count() ? m_con.Count() - 1 : 0);
            for (size_t i = a; i <= b && i < m_con.Count(); ++i) { txt += m_con.Line(i).text; if (i != b) txt += "\r\n"; }
            shell::SetClipboardText(txt);
        }
        if (ImGui::BeginPopupContextWindow("##conctx"))
        {
            if (ImGui::MenuItem("Copy", "Ctrl+C", false, m_conSelA >= 0))
            {
                std::string txt;
                for (int i = selLo; i <= selHi && i < (int)m_con.Count(); ++i) { txt += m_con.Line((size_t)i).text; if (i != selHi) txt += "\r\n"; }
                shell::SetClipboardText(txt);
            }
            if (ImGui::MenuItem("Copy all"))
            {
                std::string all;
                for (size_t i = 0; i < m_con.Count(); ++i) { all += m_con.Line(i).text; all += "\r\n"; }
                shell::SetClipboardText(all);
            }
            if (ImGui::MenuItem("Clear")) { m_con.Clear(); m_conSelA = m_conSelB = -1; }
            ImGui::EndPopup();
        }
        ImGui::EndChild();

        // input line with the prompt
        std::string prompt = running ? "input>" : ToUtf8(ConsoleDir()) + ">";
        const float maxPromptW = ImGui::GetContentRegionAvail().x * 0.45f;
        if (!running && ImGui::CalcTextSize(prompt.c_str()).x > maxPromptW)
        {
            // keep the end of a long path: "...\folder\sub>"
            while (prompt.size() > 4 && ImGui::CalcTextSize(("..." + prompt).c_str()).x > maxPromptW) prompt.erase(0, 1);
            prompt = "..." + prompt;
        }
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(running ? Hex(0xFFC857) : Hex(0x9FD8FF), "%s", prompt.c_str());
        if (running) ImGui::SetItemTooltip("A program is running: what you type is sent to it");
        ImGui::SameLine(0, 4 * s);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (m_conFocus) { ImGui::SetKeyboardFocusHere(); m_conFocus = false; }
        ImGui::PushStyleColor(ImGuiCol_FrameBg, Hex(0x161922));
        const ImGuiInputTextFlags flags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory |
                                          ImGuiInputTextFlags_CallbackCompletion | ImGuiInputTextFlags_EscapeClearsAll;
        if (ImGui::InputTextWithHint("##conin", running ? "type input for the running program" : "type a command (Up/Down: history, Tab: complete names)",
                                     m_conInput, sizeof(m_conInput), flags, &App::ConsoleInputCallback, this))
        {
            const std::string cmd = m_conInput;
            m_conInput[0] = 0;
            RunConsoleCommand(cmd);
            m_conFocus = true;   // keep typing
        }
        ImGui::PopStyleColor();
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
}
