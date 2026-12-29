#pragma once

#include "core/event_store.h"
#include "core/process_resolver.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace peek {

class GhostMonitor {
public:
    using Notify = std::function<void()>;

    GhostMonitor(EventStore& store, ProcessResolver& resolver, Notify notify);
    ~GhostMonitor();
    bool Start(std::wstring& error);
    void Stop();

    enum class ProcessSource { None, Wmi, Poll };
    enum class TestFault { None, SubscribeFail, SlowStart };
    struct Status {
        ProcessSource source{ProcessSource::None};
        bool poll_baseline_ready{};
        HRESULT last_wmi_status{};
        std::wstring detail;
    };

    void SetTestFault(TestFault fault);
    void InjectNextResult(HRESULT status);
    [[nodiscard]] Status CurrentStatus();
    [[nodiscard]] static bool NextEndsTrace(HRESULT status);

private:
    static void CALLBACK WinEventCallback(HWINEVENTHOOK hook, DWORD event, HWND hwnd,
        LONG object_id, LONG child_id, DWORD event_thread, DWORD event_time);
    void OnWindowEvent(DWORD event, HWND hwnd);
    void WmiLoop();
    void PollLoop();
    bool ClaimWmi();
    void BeginPolling();
    void FallBackFromWmi(HRESULT status, std::wstring message);

    EventStore& store_;
    ProcessResolver& resolver_;
    Notify notify_;
    std::atomic_bool stopping_{false};
    std::atomic_bool wmi_available_{false};
    std::thread wmi_thread_;
    std::thread poll_thread_;
    HANDLE wmi_ready_{};
    HANDLE stop_event_{};
    HANDLE poll_ready_{};
    std::mutex status_mutex_;
    std::mutex source_mutex_;
    ProcessSource source_{ProcessSource::None};
    std::atomic_bool poll_baseline_ready_{false};
    std::atomic<TestFault> test_fault_{TestFault::None};
    std::atomic_bool inject_next_{false};
    std::atomic<HRESULT> injected_next_{0};
    HRESULT last_wmi_status_{};
    std::wstring wmi_error_;
    HWINEVENTHOOK create_destroy_hook_{};
    HWINEVENTHOOK show_hide_hook_{};
    std::mutex window_mutex_;
    std::unordered_map<HWND, std::chrono::system_clock::time_point> window_starts_;
    std::unordered_map<HWND, WindowInfo> window_cache_;
    static GhostMonitor* instance_;
};

} // namespace peek
