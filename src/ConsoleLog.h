// GEX - Graphical Explorer
// Text buffer for the built-in command line: turns raw program output into lines
// (drops ANSI colour/cursor codes, handles \r progress updates, backspace and tabs).
#pragma once
#include <cstdint>
#include <deque>
#include <string>

namespace gex
{
    enum ConsoleKind : uint8_t { Con_Output = 0, Con_Command, Con_Info, Con_Error, Con_Input };

    struct ConsoleLine
    {
        std::string text;
        uint8_t kind = Con_Output;
    };

    class ConsoleLog
    {
    public:
        void Append(const std::string& utf8, uint8_t kind = Con_Output);   // raw output, may hold partial lines
        void AddLine(const std::string& text, uint8_t kind);               // a whole line (ends any partial one)
        void Clear();

        size_t Count() const { return m_lines.size() + (HasPartial() ? 1 : 0); }
        const ConsoleLine& Line(size_t i) const { return i < m_lines.size() ? m_lines[i] : m_cur; }
        uint64_t Version() const { return m_version; }
        size_t MaxLines = 20000;

    private:
        bool HasPartial() const { return !m_cur.text.empty(); }
        void EndLine();
        std::deque<ConsoleLine> m_lines;
        ConsoleLine m_cur;
        bool m_cr = false;      // saw '\r' not yet followed by '\n'
        int  m_esc = 0;         // 0 text, 1 ESC, 2 CSI, 3 OSC, 4 OSC+ESC
        uint64_t m_version = 0;
    };
}
