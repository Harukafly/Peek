#include "app.h"
#include "self_test.h"

#include <windows.h>
#include <shellapi.h>

#include <string>

#ifdef PEEK_PREVIEWS
namespace peek { int RenderSamples(); }
#endif

#ifndef PEEK_PREVIEWS
namespace {

constexpr wchar_t kNormalMutexName[] = L"Local\\Peek.NormalLaunch";
constexpr wchar_t kNormalWindowProp[] = L"Peek.NormalMainWindow";
constexpr wchar_t kMainClassName[] = L"Peek.MainWindow";
constexpr ULONGLONG kHandoffTimeoutMs = 10000;
constexpr DWORD kHandoffSliceMs = 50;

class NormalLaunchMutex {
public:
    NormalLaunchMutex() = default;
    NormalLaunchMutex(const NormalLaunchMutex&) = delete;
    NormalLaunchMutex& operator=(const NormalLaunchMutex&) = delete;
    ~NormalLaunchMutex() { Close(); }

    enum class Result { Acquired, Duplicate, Failed };

    Result Acquire() {
        Close();
        handle_ = CreateMutexW(nullptr, FALSE, kNormalMutexName);
        if (!handle_) return Result::Failed;
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            Close();
            return Result::Duplicate;
        }
        return Result::Acquired;
    }

    void Close() {
        if (!handle_) return;
        CloseHandle(handle_);
        handle_ = nullptr;
    }

private:
    HANDLE handle_{};
};

struct FindNormalWindow {
    HWND hwnd{};
    int matches{};
};

BOOL CALLBACK FindNormalWindowProc(HWND hwnd, LPARAM lparam) {
    auto* state = reinterpret_cast<FindNormalWindow*>(lparam);
    wchar_t class_name[64]{};
    if (!GetClassNameW(hwnd, class_name, static_cast<int>(sizeof(class_name) / sizeof(class_name[0])))) return TRUE;
    if (lstrcmpW(class_name, kMainClassName) != 0) return TRUE;
    if (!GetPropW(hwnd, kNormalWindowProp)) return TRUE;
    ++state->matches;
    state->hwnd = state->matches == 1 ? hwnd : nullptr;
    return TRUE;
}

HWND FindUniqueNormalWindow() {
    FindNormalWindow state;
    EnumWindows(FindNormalWindowProc, reinterpret_cast<LPARAM>(&state));
    if (state.matches != 1 || !state.hwnd || !IsWindow(state.hwnd)) return nullptr;
    if (!GetPropW(state.hwnd, kNormalWindowProp)) return nullptr;
    return state.hwnd;
}

bool TryActivateNormalWindow() {
    HWND hwnd = FindUniqueNormalWindow();
    if (!hwnd || !IsWindow(hwnd) || !GetPropW(hwnd, kNormalWindowProp)) return false;
    if (!ShowWindowAsync(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW)) return false;
    if (!IsWindow(hwnd) || !GetPropW(hwnd, kNormalWindowProp)) return false;
    SetForegroundWindow(hwnd);
    return true;
}

int RunNormalInstance(HINSTANCE instance, int show_command) {
    const ULONGLONG deadline = GetTickCount64() + kHandoffTimeoutMs;
    for (;;) {
        NormalLaunchMutex mutex;
        const auto lock = mutex.Acquire();
        if (lock == NormalLaunchMutex::Result::Failed) {
            MessageBoxW(nullptr, L"Peek could not create its single-instance lock.", L"Peek", MB_ICONERROR);
            return 1;
        }
        if (lock == NormalLaunchMutex::Result::Acquired) {
            peek::App app;
            return app.Run(instance, show_command);
        }

        if (TryActivateNormalWindow()) return 0;
        if (GetTickCount64() >= deadline) {
            MessageBoxW(nullptr,
                L"Peek could not confirm a running normal window. The previous instance may still be starting or exiting.",
                L"Peek", MB_ICONERROR);
            return 1;
        }
        Sleep(kHandoffSliceMs);
    }
}

} // namespace
#endif

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show_command) {
#ifdef PEEK_PREVIEWS
    return peek::RenderSamples();
#else
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 2 && std::wstring(argv[1]) == L"--self-test") {
        const std::wstring report = argc >= 3 ? argv[2] : L"";
        LocalFree(argv);
        return peek::RunSelfTest(report);
    }
    const bool unlock_mode = argv && argc == 3 && std::wstring(argv[1]) == L"--unlock";
    if (argv) LocalFree(argv);
    if (unlock_mode) {
        peek::App app;
        return app.Run(instance, show_command);
    }
    return RunNormalInstance(instance, show_command);
#endif
}
