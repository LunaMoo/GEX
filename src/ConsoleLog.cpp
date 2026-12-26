// GEX - Graphical Explorer
#include "ConsoleLog.h"

namespace gex
{
    void ConsoleLog::EndLine()
    {
        m_lines.push_back(std::move(m_cur));
        m_cur = ConsoleLine();
        if (m_lines.size() > MaxLines)
        {
            const size_t drop = MaxLines / 10 + (m_lines.size() - MaxLines);
            m_lines.erase(m_lines.begin(), m_lines.begin() + (ptrdiff_t)drop);
        }
    }

    void ConsoleLog::Append(const std::string& s, uint8_t kind)
    {
        if (s.empty()) return;
        ++m_version;
        for (size_t i = 0; i < s.size(); ++i)
        {
            const unsigned char c = (unsigned char)s[i];
            // ANSI escape sequences (colours, cursor moves, window titles) are not shown
            switch (m_esc)
            {
            case 1: m_esc = c == '[' ? 2 : c == ']' ? 3 : 0; continue;
            case 2: if (c >= 0x40 && c <= 0x7E) m_esc = 0; continue;
            case 3: if (c == 0x07) m_esc = 0; else if (c == 0x1B) m_esc = 4; continue;
            case 4: m_esc = c == '\\' ? 0 : 3; continue;
            default: break;
            }
            if (c == 0x1B) { m_esc = 1; continue; }
            if (c == '\n') { m_cur.kind = m_cur.text.empty() ? kind : m_cur.kind; EndLine(); m_cr = false; continue; }
            if (c == '\r') { m_cr = true; continue; }
            if (m_cr)
            {
                // carriage return without a line feed: the program rewrites the line (progress bars)
                m_cur.text.clear();
                m_cr = false;
            }
            if (m_cur.text.empty()) m_cur.kind = kind;
            if (c == '\t')
            {
                do m_cur.text += ' '; while (m_cur.text.size() % 8);
                continue;
            }
            if (c == '\b')
            {
                // remove one whole UTF-8 character
                while (!m_cur.text.empty() && ((unsigned char)m_cur.text.back() & 0xC0) == 0x80) m_cur.text.pop_back();
                if (!m_cur.text.empty()) m_cur.text.pop_back();
                continue;
            }
            if (c < 0x20 || c == 0x7F) continue;   // other control characters (bell...)
            m_cur.text += (char)c;
        }
    }

    void ConsoleLog::AddLine(const std::string& text, uint8_t kind)
    {
        ++m_version;
        if (HasPartial()) EndLine();
        m_cr = false;
        m_esc = 0;
        m_cur.text = text;
        m_cur.kind = kind;
        EndLine();
    }

    void ConsoleLog::Clear()
    {
        m_lines.clear();
        m_cur = ConsoleLine();
        m_cr = false;
        m_esc = 0;
        ++m_version;
    }
}
