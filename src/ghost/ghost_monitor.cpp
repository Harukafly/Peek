#include "ghost/ghost_monitor.h"

#include <psapi.h>
#include <algorithm>
#include <wbemidl.h>
#include <wrl/client.h>

#include <iomanip>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace peek {

using Microsoft::WRL::ComPtr;
GhostMonitor* GhostMonitor::instance_ = nullptr;

namespace {

DWORD WmiDword(IWbemClassObject* object, const wchar_t* name) {
    VARIANT value;
    VariantInit(&value);
    DWORD result = 0;
    if (SUCCEEDED(object->Get(name, 0, &value, nullptr, nullptr))) {
        if (value.vt == VT_UI4 || value.vt == VT_UINT) result = value.ulVal;
        else if (value.vt == VT_I4 || value.vt == VT_INT) result = static_cast<DWORD>(value.lVal);
    }
    VariantClear(&value);
    return result;
}

std::wstring WmiString(IWbemClassObject* object, const wchar_t* name) {
    VARIANT value;
    VariantInit(&value);
    std::wstring result;
    if (SUCCEEDED(object->Get(name, 0, &value, nullptr, nullptr)) && value.vt == VT_BSTR && value.bstrVal) {
        result = value.bstrVal;
    }
    VariantClear(&value);
    return result;
}

WindowInfo SnapshotWindow(HWND hwnd) {
    WindowInfo info;
    info.hwnd = hwnd;
    GetWindowThreadProcessId(hwnd, &info.pid);
    wchar_t text[512]{};
    const int title_len = GetWindowTextW(hwnd, text, static_cast<int>(std::size(text)));
    if (title_len > 0) info.title.assign(text, title_len);
    const int class_len = GetClassNameW(hwnd, text, static_cast<int>(std::size(text)));
    if (class_len > 0) info.class_name.assign(text, class_len);
    GetWindowRect(hwnd, &info.bounds);
    return info;
}

std::wstring HResultText(const wchar_t* operation, HRESULT result) {
    std::wstringstream text;
    text << operation << L" failed (0x" << std::uppercase << std::hex
         << static_cast<unsigned long>(result) << L").";
    return text.str();
}

// Same x64 layout as SYSTEM_BASICPROCESS_INFORMATION, including on older SDKs.
struct BasicRow {
    ULONG next;
    HANDLE pid, parent;
    ULONG64 sequence;
    struct { USHORT length, capacity; PWSTR data; } name;
};

struct Snapshot {
    using Query = LONG (NTAPI*)(ULONG, void*, ULONG, ULONG*);
    Query query = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"));
    std::vector<BYTE> buffer = std::vector<BYTE>(65536);
    std::vector<DWORD> ids = std::vector<DWORD>(1024);

    template<class Visit> bool Read(Visit visit) {
        while (query) {
            ULONG bytes{};
            const auto status = query(252, buffer.data(), static_cast<ULONG>(buffer.size()), &bytes);
            if (status == static_cast<LONG>(0xc0000004) && buffer.size() < 8388608) {
                buffer.resize(buffer.size()*2);
                continue;
            }
            if (status < 0 || bytes < sizeof(BasicRow)) { query = nullptr; break; }
            for (size_t pos = 0; pos + sizeof(BasicRow) <= bytes;) {
                auto& row = *reinterpret_cast<const BasicRow*>(buffer.data()+pos);
                visit(HandleToULong(row.pid), HandleToULong(row.parent), row.sequence, row.name.data, row.name.length/2);
                if (!row.next) return true;
                pos += row.next;
            }
            return false;
        }
        DWORD bytes{};
        while (EnumProcesses(ids.data(), static_cast<DWORD>(ids.size()*sizeof(DWORD)), &bytes)) {
            if (bytes == ids.size()*sizeof(DWORD)) { ids.resize(ids.size()*2); continue; }
            for (size_t i=0; i<bytes/sizeof(DWORD); ++i) visit(ids[i],0,0,nullptr,0);
            return bytes != 0;
        }
        return false;
    }
};

} // namespace

GhostMonitor::GhostMonitor(EventStore& store, ProcessResolver& resolver, Notify notify)
    : store_(store), resolver_(resolver), notify_(std::move(notify)) {}

GhostMonitor::~GhostMonitor() { Stop(); }

bool GhostMonitor::Start(std::wstring& error) {
    error.clear();
    if (instance_) {
        error = L"Only one Ghost monitor can run in a process.";
        return false;
    }
    instance_ = this;
    stopping_ = false;
    wmi_available_ = false;
    source_ = ProcessSource::None;
    poll_baseline_ready_ = false;
    last_wmi_status_ = 0;
    wmi_error_.clear();
    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    wmi_ready_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    poll_ready_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop_event_ || !wmi_ready_ || !poll_ready_) {
        error = L"Ghost synchronization events could not be created.";
        if (stop_event_) { CloseHandle(stop_event_); stop_event_ = nullptr; }
        if (wmi_ready_) { CloseHandle(wmi_ready_); wmi_ready_ = nullptr; }
        if (poll_ready_) { CloseHandle(poll_ready_); poll_ready_ = nullptr; }
        instance_ = nullptr;
        return false;
    }
    create_destroy_hook_ = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_DESTROY, nullptr,
        WinEventCallback, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    show_hide_hook_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE, nullptr,
        WinEventCallback, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    wmi_thread_ = std::thread([this] { WmiLoop(); });
    WaitForSingleObject(wmi_ready_, 3000);
    bool using_wmi = false;
    {
        std::lock_guard lock(source_mutex_);
        using_wmi = source_ == ProcessSource::Wmi;
    }
    if (!using_wmi) {
        BeginPolling();
        {
            std::lock_guard lock(source_mutex_);
            using_wmi = source_ == ProcessSource::Wmi;
        }
    }
    if (!using_wmi) {
        {
            std::lock_guard lock(status_mutex_);
            error = wmi_error_.empty() ? L"WMI process trace could not be started." : wmi_error_;
        }
        error += L" Using lightweight process snapshots.";
        if (WaitForSingleObject(poll_ready_, 3000) != WAIT_OBJECT_0) {
            error = L"The process snapshot fallback did not become ready.";
            Stop();
            return false;
        }
    }
    if (!create_destroy_hook_ && !show_hide_hook_ && !using_wmi && !poll_thread_.joinable()) {
        error = L"Neither process nor window monitoring could be started.";
        Stop();
        return false;
    }
    return true;
}

void GhostMonitor::Stop() {
    {
        std::lock_guard lock(source_mutex_);
        stopping_ = true;
    }
    if (stop_event_) SetEvent(stop_event_);
    if (create_destroy_hook_) { UnhookWinEvent(create_destroy_hook_); create_destroy_hook_ = nullptr; }
    if (show_hide_hook_) { UnhookWinEvent(show_hide_hook_); show_hide_hook_ = nullptr; }
    if (wmi_thread_.joinable()) wmi_thread_.join();
    if (poll_thread_.joinable()) poll_thread_.join();
    if (wmi_ready_) { CloseHandle(wmi_ready_); wmi_ready_ = nullptr; }
    if (poll_ready_) { CloseHandle(poll_ready_); poll_ready_ = nullptr; }
    if (stop_event_) { CloseHandle(stop_event_); stop_event_ = nullptr; }
    source_ = ProcessSource::None;
    wmi_available_ = false;
    poll_baseline_ready_ = false;
    if (instance_ == this) instance_ = nullptr;
}

void GhostMonitor::SetTestFault(TestFault fault) { test_fault_ = fault; }

void GhostMonitor::InjectNextResult(HRESULT status) {
    injected_next_ = status;
    inject_next_ = true;
}

GhostMonitor::Status GhostMonitor::CurrentStatus() {
    Status status;
    {
        std::lock_guard lock(source_mutex_);
        status.source = source_;
    }
    status.poll_baseline_ready = poll_baseline_ready_;
    {
        std::lock_guard lock(status_mutex_);
        status.last_wmi_status = last_wmi_status_;
        status.detail = wmi_error_;
    }
    return status;
}

bool GhostMonitor::NextEndsTrace(HRESULT status) {
    return status != WBEM_S_NO_ERROR && status != WBEM_S_TIMEDOUT;
}

bool GhostMonitor::ClaimWmi() {
    std::lock_guard lock(source_mutex_);
    if (stopping_ || source_ != ProcessSource::None) return false;
    source_ = ProcessSource::Wmi;
    wmi_available_ = true;
    return true;
}

void GhostMonitor::BeginPolling() {
    std::lock_guard lock(source_mutex_);
    if (stopping_ || source_ == ProcessSource::Wmi || source_ == ProcessSource::Poll) return;
    source_ = ProcessSource::Poll;
    wmi_available_ = false;
    if (!poll_thread_.joinable()) poll_thread_ = std::thread([this] { PollLoop(); });
}

void GhostMonitor::FallBackFromWmi(HRESULT status, std::wstring message) {
    {
        std::lock_guard lock(status_mutex_);
        last_wmi_status_ = status;
        wmi_error_ = std::move(message);
    }
    {
        std::lock_guard lock(source_mutex_);
        if (stopping_) return;
        if (source_ == ProcessSource::Wmi) source_ = ProcessSource::None;
        wmi_available_ = false;
    }
    BeginPolling();
    if (notify_) notify_();
}

void CALLBACK GhostMonitor::WinEventCallback(HWINEVENTHOOK, DWORD event, HWND hwnd,
    LONG object_id, LONG child_id, DWORD, DWORD) {
    if (!instance_ || !hwnd || object_id != OBJID_WINDOW || child_id != CHILDID_SELF) return;
    instance_->OnWindowEvent(event, hwnd);
}

void GhostMonitor::OnWindowEvent(DWORD event, HWND hwnd) {
    if (GetAncestor(hwnd, GA_ROOT) != hwnd &&
        !(event == EVENT_OBJECT_DESTROY && window_cache_.contains(hwnd))) return;
    const auto now = std::chrono::system_clock::now();
    GhostEvent item;
    item.timestamp = now;

    {
        std::lock_guard lock(window_mutex_);
        if (event == EVENT_OBJECT_CREATE || event == EVENT_OBJECT_SHOW) {
            item.window = SnapshotWindow(hwnd);
            window_cache_[hwnd] = item.window;
            if (event == EVENT_OBJECT_CREATE) window_starts_[hwnd] = now;
            else window_starts_.try_emplace(hwnd, now);
            if (window_starts_.size() > 512) {
                auto oldest = std::min_element(window_starts_.begin(),window_starts_.end(),
                    [](auto& a, auto& b){return a.second < b.second;});
                window_cache_.erase(oldest->first);
                window_starts_.erase(oldest);
            }
        } else {
            if (auto found = window_cache_.find(hwnd); found != window_cache_.end()) item.window = found->second;
            else item.window = SnapshotWindow(hwnd);
            if (event == EVENT_OBJECT_DESTROY) {
                if (auto start = window_starts_.find(hwnd); start != window_starts_.end()) {
                    item.lifetime = std::chrono::duration_cast<std::chrono::milliseconds>(now - start->second);
                    item.has_lifetime = true;
                    window_starts_.erase(start);
                }
                window_cache_.erase(hwnd);
            }
        }
    }

    if (!item.window.pid) return;
    item.process = resolver_.Resolve(item.window.pid);
    switch (event) {
        case EVENT_OBJECT_CREATE: item.kind = GhostKind::WindowCreated; break;
        case EVENT_OBJECT_SHOW: item.kind = GhostKind::WindowShown; break;
        case EVENT_OBJECT_HIDE: item.kind = GhostKind::WindowHidden; break;
        case EVENT_OBJECT_DESTROY: item.kind = GhostKind::WindowDestroyed; break;
        default: return;
    }
    store_.Add(std::move(item));
    if (notify_) notify_();
}

void GhostMonitor::WmiLoop() {
    auto release_ready = [&] {
        if (wmi_ready_) SetEvent(wmi_ready_);
    };
    auto remember = [&](HRESULT status, std::wstring message) {
        std::lock_guard lock(status_mutex_);
        last_wmi_status_ = status;
        wmi_error_ = std::move(message);
    };
    if (test_fault_ == TestFault::SubscribeFail) {
        remember(WBEM_E_FAILED, L"WMI process subscription failed (test fault).");
        release_ready();
        return;
    }
    if (test_fault_ == TestFault::SlowStart && stop_event_) {
        WaitForSingleObject(stop_event_, 4000);
        if (stopping_) {
            release_ready();
            return;
        }
    }

    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(init)) {
        remember(init, HResultText(L"CoInitializeEx", init));
        release_ready();
        return;
    }

    ComPtr<IWbemLocator> locator;
    ComPtr<IWbemServices> services;
    ComPtr<IEnumWbemClassObject> start_events;
    ComPtr<IEnumWbemClassObject> stop_events;
    HRESULT status = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&locator));
    if (SUCCEEDED(status)) {
        BSTR ns = SysAllocString(L"ROOT\\CIMV2");
        const HRESULT connected = locator->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &services);
        SysFreeString(ns);
        if (SUCCEEDED(connected)) {
            status = CoSetProxyBlanket(services.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                                       RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
            auto subscribe = [&](const wchar_t* query_text, ComPtr<IEnumWbemClassObject>& target) {
                if (FAILED(status)) return status;
                BSTR language = SysAllocString(L"WQL");
                BSTR query = SysAllocString(query_text);
                const HRESULT subscribed = services->ExecNotificationQuery(language, query,
                    WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &target);
                SysFreeString(language);
                SysFreeString(query);
                return subscribed;
            };
            status = subscribe(L"SELECT * FROM Win32_ProcessStartTrace", start_events);
            if (SUCCEEDED(status)) status = subscribe(L"SELECT * FROM Win32_ProcessStopTrace", stop_events);
        } else status = connected;
    }

    const bool subscribed = start_events != nullptr && stop_events != nullptr;
    if (!subscribed) remember(status, HResultText(L"WMI process subscription", status));
    const bool claimed = subscribed && ClaimWmi();
    release_ready();
    if (!claimed) {
        stop_events.Reset();
        start_events.Reset();
        services.Reset();
        locator.Reset();
        CoFreeUnusedLibrariesEx(0, 0);
        CoUninitialize();
        return;
    }

    auto consume = [&](IEnumWbemClassObject* enumerator, GhostKind kind) {
        IWbemClassObject* objects[16]{};
        ULONG returned = 0;
        HRESULT next = WBEM_S_NO_ERROR;
        if (inject_next_.exchange(false)) {
            next = injected_next_.load();
        } else {
            next = enumerator->Next(100, static_cast<ULONG>(std::size(objects)), objects, &returned);
        }
        for (ULONG i = 0; i < returned; ++i) {
            if (!objects[i]) continue;
            if (!FAILED(next)) {
                const DWORD pid = WmiDword(objects[i], L"ProcessID");
                const DWORD parent = WmiDword(objects[i], L"ParentProcessID");
                const std::wstring name = WmiString(objects[i], L"ProcessName");
                if (pid) {
                    GhostEvent item;
                    item.timestamp = std::chrono::system_clock::now();
                    item.kind = kind;
                    item.process = resolver_.Resolve(pid, parent, name);
                    if (item.process.name.empty()) item.process.name = name;
                    if (!item.process.parent_pid) item.process.parent_pid = parent;
                    store_.Add(std::move(item));
                    if (notify_) notify_();
                }
            }
            objects[i]->Release();
            objects[i] = nullptr;
        }
        {
            std::lock_guard lock(status_mutex_);
            last_wmi_status_ = next;
        }
        return next;
    };

    HRESULT runtime_status = WBEM_S_NO_ERROR;
    while (!stopping_ && start_events && stop_events) {
        const HRESULT start_next = consume(start_events.Get(), GhostKind::ProcessStarted);
        if (NextEndsTrace(start_next)) { runtime_status = start_next; break; }
        const HRESULT stop_next = consume(stop_events.Get(), GhostKind::ProcessExited);
        if (NextEndsTrace(stop_next)) { runtime_status = stop_next; break; }
    }

    stop_events.Reset();
    start_events.Reset();
    services.Reset();
    locator.Reset();
    CoFreeUnusedLibrariesEx(0, 0);
    CoUninitialize();
    if (!stopping_ && NextEndsTrace(runtime_status) && runtime_status != WBEM_S_NO_ERROR) {
        FallBackFromWmi(runtime_status, HResultText(L"WMI process enumeration", runtime_status));
    } else {
        std::lock_guard lock(source_mutex_);
        if (source_ == ProcessSource::Wmi) source_ = ProcessSource::None;
        wmi_available_ = false;
    }
}

void GhostMonitor::PollLoop() {
    Snapshot snapshot;
    struct Seen { ULONG64 sequence; unsigned generation; std::wstring name; };
    std::unordered_map<DWORD, Seen> known;
    // Process details already live in the bounded EventStore until exit.
    unsigned generation = 0;
    bool baseline = true;
    do {
        ++generation;
        const auto now = std::chrono::system_clock::now();
        auto emit = [&](GhostKind kind, const ProcessInfo& process) {
            GhostEvent event;
            event.kind = kind;
            event.timestamp = now;
            event.process = process;
            store_.Add(std::move(event));
            if (notify_) notify_();
        };
        auto finish = [&](DWORD pid) {
            if (auto it = known.find(pid); it != known.end() && !it->second.name.empty()) {
                ProcessInfo info;
                info.pid = pid;
                info.name = std::move(it->second.name);
                emit(GhostKind::ProcessExited, info);
            }
        };
        bool ok = snapshot.Read([&](DWORD pid, DWORD parent, ULONG64 seq, PCWSTR name, size_t length) {
            if (!pid || pid == GetCurrentProcessId()) return;
            auto [it, added] = known.try_emplace(pid, Seen{seq,generation});
            auto& entry = it->second;
            entry.generation = generation;
            if (!added && (!seq || entry.sequence == seq)) return;
            if (!added) finish(pid);
            entry.sequence = seq;
            if (baseline) return;
            auto info = resolver_.Resolve(pid,parent,name ? std::wstring(name,length) : std::wstring{});
            if (info.name.empty()) return;
            emit(GhostKind::ProcessStarted,info);
            entry.name = std::move(info.name);
        });
        if (ok) {
            for (auto it=known.begin(); it!=known.end();) {
                if (it->second.generation == generation) { ++it; continue; }
                finish(it->first);
                it = known.erase(it);
            }
            if (baseline) { baseline = false; poll_baseline_ready_ = true; SetEvent(poll_ready_); }
        }
    } while (!stopping_ && WaitForSingleObject(stop_event_,snapshot.query ? 48 : 85) == WAIT_TIMEOUT);
}

} // namespace peek
