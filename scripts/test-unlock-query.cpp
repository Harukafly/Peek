#include "ui/main_window.h"
#include "unlock/unlock_query.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>

namespace {

struct Gate {
    std::mutex mutex;
    std::condition_variable cv;
    bool entered{};
    bool release{};
    std::wstring seen;

    void Wait(const std::wstring& path) {
        std::unique_lock lock(mutex);
        seen = path;
        entered = true;
        cv.notify_all();
        cv.wait(lock, [&] { return release; });
    }

    bool WaitEntered(DWORD timeout_ms) {
        std::unique_lock lock(mutex);
        return cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return entered; });
    }

    void Release() {
        std::lock_guard lock(mutex);
        release = true;
        cv.notify_all();
    }

    std::wstring Seen() {
        std::lock_guard lock(mutex);
        return seen;
    }
};

void PumpFor(DWORD duration_ms) {
    const ULONGLONG deadline = GetTickCount64() + duration_ms;
    while (GetTickCount64() < deadline) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        Sleep(10);
    }
}

bool PumpUntil(DWORD timeout_ms, bool (*ready)(peek::MainWindow&), peek::MainWindow& window) {
    const ULONGLONG deadline = GetTickCount64() + timeout_ms;
    while (GetTickCount64() < deadline) {
        PumpFor(20);
        if (ready(window)) return true;
    }
    return ready(window);
}

bool NotBusy(peek::MainWindow& window) { return !window.TestUnlockBusy(); }

int Fail(const char* message) {
    std::cerr << "FAIL " << message << "\n";
    return 1;
}

int RunExitChild(const wchar_t* ready_name) {
    HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, ready_name);
    if (!ready) return 2;
    auto entered = std::make_shared<std::atomic_bool>(false);
    peek::EventStore events;
    peek::ProcessResolver resolver;
    peek::UnlockService unlock(resolver);
    peek::IconCache icons;
    auto window = std::make_unique<peek::MainWindow>(events, unlock, icons);
    window->SetUnlockQueryFunction([entered](const std::wstring& path) {
        entered->store(true);
        Sleep(INFINITE);
        peek::UnlockQueryResult result;
        result.path = path;
        return result;
    });
    std::wstring error;
    if (!window->Create(GetModuleHandleW(nullptr), SW_HIDE, error)) return 3;
    window->TestBeginUnlock(L"C:\\exit-blocked");
    const ULONGLONG deadline = GetTickCount64() + 3000;
    while (!entered->load() && GetTickCount64() < deadline) Sleep(10);
    if (!entered->load()) return 4;
    SetEvent(ready);
    DestroyWindow(window->Handle());
    MSG message{};
    const ULONGLONG quit_deadline = GetTickCount64() + 2000;
    bool quit = false;
    while (GetTickCount64() < quit_deadline) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) quit = true;
            else {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
        if (quit) break;
        Sleep(10);
    }
    window.reset();
    CloseHandle(ready);
    return quit ? 0 : 5;
}

int RunParentExitTest() {
    wchar_t module[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, module, MAX_PATH)) return Fail("module path");
    const std::wstring ready_name = L"Local\\PeekUnlockExitReady-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64());
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, ready_name.c_str());
    if (!ready) return Fail("ready event");
    std::wstring command = L"\"" + std::wstring(module) + L"\" --unlock-exit-child " + ready_name;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(module, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &child)) {
        CloseHandle(ready);
        return Fail("start exit child");
    }
    const DWORD ready_wait = WaitForSingleObject(ready, 5000);
    const DWORD exit_wait = ready_wait == WAIT_OBJECT_0 ? WaitForSingleObject(child.hProcess, 5000) : WAIT_TIMEOUT;
    DWORD code = 1;
    if (exit_wait == WAIT_OBJECT_0) GetExitCodeProcess(child.hProcess, &code);
    else {
        TerminateProcess(child.hProcess, 9);
        WaitForSingleObject(child.hProcess, 3000);
    }
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    CloseHandle(ready);
    if (ready_wait != WAIT_OBJECT_0) return Fail("exit child did not enter the blocked query");
    if (exit_wait != WAIT_OBJECT_0) return Fail("exit child did not quit while the query stayed blocked");
    if (code != 0) return Fail("exit child returned a failure code");
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 3 && std::wstring(argv[1]) == L"--unlock-exit-child") return RunExitChild(argv[2]);

    {
        peek::UnlockQuery query;
        auto gate = std::make_shared<Gate>();
        if (!query.Start(L"C:\\ready", [gate](const std::wstring& path) {
                gate->Wait(path);
                peek::UnlockQueryResult result;
                result.path = path;
                result.error = L"Lock query failed: 5";
                return result;
            })) return Fail("start ready query");
        if (!gate->WaitEntered(2000)) return Fail("ready query did not start");
        gate->Release();
        peek::UnlockQueryResult result;
        const ULONGLONG deadline = GetTickCount64() + 2000;
        while (!query.TryTake(result) && GetTickCount64() < deadline) Sleep(10);
        if (result.path != L"C:\\ready" || result.error != L"Lock query failed: 5")
            return Fail("completed query result mismatch");
        if (query.Busy()) return Fail("completed query stayed busy");
    }

    {
        peek::UnlockQuery query;
        if (!query.Start(L"C:\\throw", [](const std::wstring&) -> peek::UnlockQueryResult {
                throw 1;
            })) return Fail("start throwing query");
        peek::UnlockQueryResult result;
        const ULONGLONG deadline = GetTickCount64() + 2000;
        while (!query.TryTake(result) && GetTickCount64() < deadline) Sleep(10);
        if (result.error != L"Lock query failed.") return Fail("exception was not converted to a query error");
    }

    {
        peek::UnlockQuery query;
        auto gate = std::make_shared<Gate>();
        if (!query.Start(L"C:\\blocked", [gate](const std::wstring& path) {
                gate->Wait(path);
                peek::UnlockQueryResult result;
                result.path = path;
                return result;
            })) return Fail("start blocked query");
        if (!gate->WaitEntered(2000)) return Fail("blocked query did not start");
        if (query.Start(L"C:\\second", [](const std::wstring&) { return peek::UnlockQueryResult{}; }))
            return Fail("second query started while busy");
        const auto begin = std::chrono::steady_clock::now();
        query.Abandon();
        if (std::chrono::steady_clock::now() - begin > std::chrono::milliseconds(500))
            return Fail("abandon waited for blocked query");
        gate->Release();
    }

    peek::EventStore events;
    peek::ProcessResolver resolver;
    peek::UnlockService unlock(resolver);
    peek::IconCache icons;
    auto window = std::make_unique<peek::MainWindow>(events, unlock, icons);
    auto first = std::make_shared<Gate>();
    auto second = std::make_shared<Gate>();
    window->SetUnlockQueryFunction([first, second](const std::wstring& path) {
        if (path == L"C:\\A") first->Wait(path);
        else second->Wait(path);
        peek::UnlockQueryResult result;
        result.path = path;
        return result;
    });
    std::wstring error;
    if (!window->Create(GetModuleHandleW(nullptr), SW_HIDE, error)) return Fail("window create");
    window->TestBeginUnlock(L"C:\\A");
    if (!first->WaitEntered(2000) || !window->TestUnlockBusy()) return Fail("query A did not start");
    window->TestBeginUnlock(L"C:\\B");
    if (second->WaitEntered(200)) return Fail("query B started before query A finished");
    ShowWindow(window->Handle(), SW_HIDE);
    PumpFor(150);
    if (!window->TestUnlockBusy()) return Fail("hiding the window cancelled the query");
    ShowWindow(window->Handle(), SW_SHOW);
    PumpFor(50);
    if (!window->TestUnlockBusy() || window->TestUnlockPath() != L"C:\\B")
        return Fail("showing the window lost the pending path");
    first->Release();
    const ULONGLONG follow_deadline = GetTickCount64() + 3000;
    while (GetTickCount64() < follow_deadline && second->Seen() != L"C:\\B") PumpFor(20);
    if (second->Seen() != L"C:\\B") return Fail("query B did not start after query A");
    if (second->Seen() != L"C:\\B") return Fail("follow-up query used the wrong path");
    second->Release();
    if (!PumpUntil(3000, NotBusy, *window)) return Fail("query B did not complete");
    if (!window->TestUnlockError().empty()) return Fail("completed UI query reported an error");
    DestroyWindow(window->Handle());
    window.reset();

    if (const int exit_test = RunParentExitTest()) return exit_test;
    std::cout << "PASS\n";
    return 0;
}
