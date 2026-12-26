// GEX - Graphical Explorer
// Runs one command line through cmd.exe with its output captured through a pipe (no console
// window), for the built-in command line. Header is free of <windows.h>.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace gex
{
    class ConsoleRunner
    {
    public:
        ~ConsoleRunner();

        // Runs "cmd.exe /D /S /C <command>" in 'cwd' with UTF-8 output (chcp 65001).
        // 'env' overrides/extends the inherited environment (case-insensitive names).
        bool Start(const std::wstring& command, const std::wstring& cwd, const std::map<std::wstring, std::wstring>& env);
        bool IsRunning() const { return m_running.load(); }
        void SendInput(const std::string& utf8Line);   // typed into the running program (adds a line break)
        void Stop();                                   // ends the command and everything it started
        std::string TakeOutput();                      // UTF-8 text produced since the last call
        int  ExitCode() const { return m_exitCode.load(); }
        bool WasStopped() const { return m_stopped.load(); }
        void SetNotify(std::function<void()> f) { m_notify = std::move(f); }   // called from worker threads

        // helpers for the command line
        static std::wstring ResolvePath(const std::wstring& base, const std::wstring& arg);   // like "cd" would
        static std::map<std::wstring, std::wstring> CurrentEnvironment();

    private:
        void ReaderThread();
        void WaiterThread();
        void Cleanup();

        void* m_process = nullptr;   // HANDLE
        void* m_job = nullptr;
        void* m_outRead = nullptr;
        void* m_inWrite = nullptr;
        void* m_readerHandle = nullptr;
        std::thread m_reader, m_waiter;
        std::atomic<bool> m_running{ false };
        std::atomic<bool> m_stopped{ false };
        std::atomic<int>  m_exitCode{ 0 };
        std::mutex  m_mutex;
        std::string m_text;
        std::function<void()> m_notify;
    };
}
