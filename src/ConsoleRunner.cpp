// GEX - Graphical Explorer
#include "ConsoleRunner.h"
#include "Util.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <vector>

namespace gex
{
    ConsoleRunner::~ConsoleRunner()
    {
        Stop();   // closing GEX ends what is still running, like closing a terminal
        if (m_reader.joinable()) m_reader.join();
        Cleanup();
    }

    void ConsoleRunner::Cleanup()
    {
        auto close = [](void*& h) { if (h) { ::CloseHandle((HANDLE)h); h = nullptr; } };
        close(m_process); close(m_job); close(m_outRead); close(m_inWrite);
    }

    std::map<std::wstring, std::wstring> ConsoleRunner::CurrentEnvironment()
    {
        std::map<std::wstring, std::wstring> env;
        wchar_t* block = ::GetEnvironmentStringsW();
        if (!block) return env;
        for (const wchar_t* p = block; *p; p += wcslen(p) + 1)
        {
            const wchar_t* eq = wcschr(p + 1, L'=');   // names like "=C:" start with '='
            if (!eq) continue;
            env[std::wstring(p, eq)] = eq + 1;
        }
        ::FreeEnvironmentStringsW(block);
        return env;
    }

    std::wstring ConsoleRunner::ResolvePath(const std::wstring& base, const std::wstring& argIn)
    {
        std::wstring arg = argIn;
        for (auto& c : arg) if (c == L'/') c = L'\\';
        std::wstring joined;
        if (arg.size() >= 2 && arg[1] == L':') joined = arg.size() == 2 ? arg + L"\\" : arg;            // D: or D:\x
        else if (arg.size() >= 2 && arg[0] == L'\\' && arg[1] == L'\\') joined = arg;                    // \\server\share
        else if (!arg.empty() && arg[0] == L'\\') joined = base.substr(0, 2) + arg;                      // \x = root of this drive
        else joined = JoinPath(base, arg);
        wchar_t buf[32768];
        const DWORD n = ::GetFullPathNameW(joined.c_str(), 32768, buf, nullptr);   // resolves . and ..
        return n && n < 32768 ? NormalizeDirPath(std::wstring(buf, n)) : NormalizeDirPath(joined);
    }

    static bool ValidUtf8(const std::string& s)
    {
        size_t i = 0;
        while (i < s.size())
        {
            const unsigned char c = (unsigned char)s[i];
            const int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
            if (n < 0 || i + (size_t)n >= s.size() + (n == 0 ? 1u : 0u)) return false;
            for (int k = 1; k <= n; ++k)
                if (((unsigned char)s[i + (size_t)k] >> 6) != 2) return false;
            i += (size_t)n + 1;
        }
        return true;
    }

    // Most programs follow "chcp 65001" and write UTF-8; older ones still use the OEM code page.
    static std::string DecodeOutput(const std::string& raw)
    {
        if (ValidUtf8(raw)) return raw;
        const int n = ::MultiByteToWideChar(CP_OEMCP, 0, raw.data(), (int)raw.size(), nullptr, 0);
        std::wstring w((size_t)n, L'\0');
        ::MultiByteToWideChar(CP_OEMCP, 0, raw.data(), (int)raw.size(), w.data(), n);
        return ToUtf8(w);
    }

    bool ConsoleRunner::Start(const std::wstring& command, const std::wstring& cwd, const std::map<std::wstring, std::wstring>& overrides)
    {
        if (m_running) return false;
        if (m_reader.joinable()) m_reader.join();
        Cleanup();
        m_stopped = false;
        m_exitCode = 0;

        SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
        HANDLE outRead = nullptr, outWrite = nullptr, inRead = nullptr, inWrite = nullptr;
        if (!::CreatePipe(&outRead, &outWrite, &sa, 0)) return false;
        if (!::CreatePipe(&inRead, &inWrite, &sa, 0)) { ::CloseHandle(outRead); ::CloseHandle(outWrite); return false; }
        ::SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);   // only the child's ends are inherited
        ::SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);

        // environment block: inherited + "set" done in GEX's command line
        std::map<std::wstring, std::wstring> env = CurrentEnvironment();
        // output is a pipe: ask Python to print as it goes instead of all at the end
        bool hasPyUnbuffered = false;
        for (const auto& kv : env) if (_wcsicmp(kv.first.c_str(), L"PYTHONUNBUFFERED") == 0) hasPyUnbuffered = true;
        if (!hasPyUnbuffered) env[L"PYTHONUNBUFFERED"] = L"1";
        for (const auto& kv : overrides)
        {
            for (auto it = env.begin(); it != env.end(); ++it)
                if (_wcsicmp(it->first.c_str(), kv.first.c_str()) == 0) { env.erase(it); break; }
            if (!kv.second.empty()) env[kv.first] = kv.second;
        }
        std::vector<std::pair<std::wstring, std::wstring>> sorted(env.begin(), env.end());
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return _wcsicmp(a.first.c_str(), b.first.c_str()) < 0; });
        std::wstring block;
        for (const auto& kv : sorted) { block += kv.first; block += L'='; block += kv.second; block += L'\0'; }
        block += L'\0';

        wchar_t comspec[MAX_PATH] = L"cmd.exe";
        ::GetEnvironmentVariableW(L"ComSpec", comspec, MAX_PATH);
        std::wstring cmdline = std::wstring(L"\"") + comspec + L"\" /D /S /C \"chcp 65001 >nul & " + command + L"\"";

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdInput = inRead;
        si.hStdOutput = outWrite;
        si.hStdError = outWrite;
        PROCESS_INFORMATION pi{};
        const BOOL ok = ::CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, TRUE,
                                         CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
                                         (void*)block.c_str(), cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
        ::CloseHandle(outWrite);
        ::CloseHandle(inRead);
        if (!ok)
        {
            ::CloseHandle(outRead);
            ::CloseHandle(inWrite);
            return false;
        }
        // a job lets "Stop" end the whole tree (cmd and what it started)
        HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
        if (job) ::AssignProcessToJobObject(job, pi.hProcess);
        ::ResumeThread(pi.hThread);
        ::CloseHandle(pi.hThread);

        m_process = pi.hProcess;
        m_job = job;
        m_outRead = outRead;
        m_inWrite = inWrite;
        m_running = true;
        m_reader = std::thread(&ConsoleRunner::ReaderThread, this);
        return true;
    }

    void ConsoleRunner::ReaderThread()
    {
        // Polling with PeekNamedPipe: a program started with "start" may keep the pipe open
        // after cmd has finished, so the end is decided by cmd exiting, not by the pipe closing.
        std::string pending;
        char buf[8192];
        ULONGLONG exitedAt = 0;
        for (;;)
        {
            DWORD avail = 0;
            const bool pipeOk = ::PeekNamedPipe((HANDLE)m_outRead, nullptr, 0, nullptr, &avail, nullptr) != FALSE;
            if (pipeOk && avail > 0)
            {
                DWORD got = 0;
                if (::ReadFile((HANDLE)m_outRead, buf, std::min<DWORD>(avail, sizeof(buf)), &got, nullptr) && got > 0)
                    pending.append(buf, got);
            }
            // hand over complete chunks (cut after a line break so multi-byte characters stay whole)
            const size_t cut = pending.find_last_of("\r\n");
            const bool flushAll = pending.size() > 16384 || !pipeOk || exitedAt != 0;
            const size_t len = flushAll ? pending.size() : (cut != std::string::npos ? cut + 1 : 0);
            if (len > 0)
            {
                const std::string text = DecodeOutput(pending.substr(0, len));
                pending.erase(0, len);
                { std::lock_guard<std::mutex> lk(m_mutex); m_text += text; }
                if (m_notify) m_notify();
            }
            if (!exitedAt && ::WaitForSingleObject((HANDLE)m_process, 0) == WAIT_OBJECT_0) exitedAt = ::GetTickCount64();
            if (!pipeOk || (exitedAt && avail == 0 && ::GetTickCount64() - exitedAt > 150)) break;
            if (!avail) ::Sleep(10);
        }
        DWORD code = 0;
        ::WaitForSingleObject((HANDLE)m_process, INFINITE);
        ::GetExitCodeProcess((HANDLE)m_process, &code);
        m_exitCode = (int)code;
        m_running = false;
        if (m_notify) m_notify();
    }

    void ConsoleRunner::SendInput(const std::string& utf8Line)
    {
        if (!m_running || !m_inWrite) return;
        const std::string line = utf8Line + "\r\n";
        DWORD written = 0;
        ::WriteFile((HANDLE)m_inWrite, line.data(), (DWORD)line.size(), &written, nullptr);
    }

    void ConsoleRunner::Stop()
    {
        if (!m_running) return;
        m_stopped = true;
        if (m_job) ::TerminateJobObject((HANDLE)m_job, 1);
        else if (m_process) ::TerminateProcess((HANDLE)m_process, 1);
    }

    std::string ConsoleRunner::TakeOutput()
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        std::string out;
        out.swap(m_text);
        return out;
    }
}
