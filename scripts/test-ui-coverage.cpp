#include "core/localization.h"
#include "ui/hotkey_map.h"
#include "ui/main_window.h"
#include "ui/shell_menu.h"
#include "ui/ui_test_os.h"

#include <objbase.h>
#include <windows.h>

#include <iostream>
#include <memory>
#include <string>

namespace {

int Fail(const char* message) {
    std::cerr << "FAIL " << message << "\n";
    return 1;
}

int S(int value, UINT dpi) { return MulDiv(value, static_cast<int>(dpi), 96); }

void Click(HWND hwnd, int x, int y, UINT dpi) {
    SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(S(x, dpi), S(y, dpi)));
}

bool CreateExclusiveDirectory(std::wstring& directory) {
    wchar_t temp[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, temp)) return false;
    GUID guid{};
    if (FAILED(CoCreateGuid(&guid))) return false;
    wchar_t name[64]{};
    if (!StringFromGUID2(guid, name, 64)) return false;
    const std::wstring created = std::wstring(temp) + L"PeekUiCoverage-" + name;
    if (!CreateDirectoryW(created.c_str(), nullptr)) return false;
    directory = created;
    return true;
}

bool DeleteOwnedDirectory(const std::wstring& directory) {
    WIN32_FIND_DATAW found{};
    HANDLE search = FindFirstFileW((directory + L"\\*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    do {
        if (lstrcmpW(found.cFileName, L".") == 0 || lstrcmpW(found.cFileName, L"..") == 0) continue;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ok = false;
            continue;
        }
        if (!DeleteFileW((directory + L"\\" + found.cFileName).c_str())) ok = false;
    } while (FindNextFileW(search, &found));
    if (GetLastError() != ERROR_NO_MORE_FILES) ok = false;
    if (!FindClose(search)) ok = false;
    if (!RemoveDirectoryW(directory.c_str())) ok = false;
    return ok;
}

struct IsolatedHive {
    HKEY key{};
    std::wstring directory;
    bool overridden{};

    bool Open() {
        if (!CreateExclusiveDirectory(directory)) return false;
        const std::wstring hive = directory + L"\\current-user.hiv";
        if (RegLoadAppKeyW(hive.c_str(), &key, KEY_ALL_ACCESS, REG_PROCESS_APPKEY, 0) != ERROR_SUCCESS) return false;
        if (RegOverridePredefKey(HKEY_CURRENT_USER, key) != ERROR_SUCCESS) return false;
        overridden = true;
        return true;
    }

    bool Close() {
        bool ok = true;
        if (overridden && RegOverridePredefKey(HKEY_CURRENT_USER, nullptr) != ERROR_SUCCESS) ok = false;
        overridden = false;
        if (key) {
            if (RegCloseKey(key) != ERROR_SUCCESS) ok = false;
            key = nullptr;
        }
        if (!directory.empty() && !DeleteOwnedDirectory(directory)) ok = false;
        directory.clear();
        return ok;
    }

    ~IsolatedHive() { Close(); }
};

bool SawTray(DWORD message) {
    for (DWORD event : peek::UiTestTrayEvents()) {
        if (event == message) return true;
    }
    return false;
}

bool SawHotkey(bool unregister, int id, UINT modifiers, UINT key, BOOL result) {
    for (const auto& event : peek::UiTestHotkeyEvents()) {
        if (event.unregister == unregister && event.id == id && event.result == result &&
            (unregister || (event.modifiers == modifiers && event.key == key))) {
            return true;
        }
    }
    return false;
}

int RunFileModeChild(const wchar_t* path) {
    IsolatedHive hive;
    if (!hive.Open()) return 6;
    peek::EventStore events;
    peek::ProcessResolver resolver;
    peek::UnlockService unlock(resolver);
    peek::IconCache icons;
    peek::MainWindow window(events, unlock, icons);
    window.SetUnlockQueryFunction([](const std::wstring& query_path) {
        peek::UnlockQueryResult result;
        result.path = query_path;
        return result;
    });
    std::wstring error;
    if (!window.Create(GetModuleHandleW(nullptr), SW_HIDE, error)) return 2;
    if (!window.TestFileMode() || window.TestUnlockPath() != path) return 3;
    if (SawTray(NIM_ADD) || !peek::UiTestHotkeyEvents().empty()) return 4;
    SendMessageW(window.Handle(), WM_CLOSE, 0, 0);
    if (IsWindow(window.Handle()) || SawTray(NIM_DELETE)) return 5;
    return hive.Close() ? 0 : 8;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 3 && std::wstring(argv[1]) == L"--unlock") return RunFileModeChild(argv[2]);

    if (peek::HotkeyModifiers(false) != (MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT))
        return Fail("default hotkey modifiers");
    if (peek::HotkeyModifiers(true) != (MOD_CONTROL | MOD_ALT | MOD_NOREPEAT))
        return Fail("alternate hotkey modifiers");
    if (lstrcmpW(peek::GetStrings(peek::Language::English).ghost_tab, L"Ghost") != 0 ||
        lstrcmpW(peek::GetStrings(peek::Language::ChineseSimplified).ghost_tab, L"闪现") != 0 ||
        lstrcmpW(peek::GetStrings(peek::Language::English).language_switch, L"中文") != 0 ||
        lstrcmpW(peek::GetStrings(peek::Language::ChineseSimplified).language_switch, L"EN") != 0) {
        return Fail("language strings");
    }

    IsolatedHive hive;
    if (!hive.Open()) return Fail("isolated registry hive");

    HKEY shell_hive{};
    const std::wstring shell_path = hive.directory + L"\\shell.hiv";
    if (RegLoadAppKeyW(shell_path.c_str(), &shell_hive, KEY_ALL_ACCESS, REG_PROCESS_APPKEY, 0) != ERROR_SUCCESS)
        return Fail("shell test hive");
    const std::wstring exe = L"C:\\Peek Test\\Peek.exe";
    const wchar_t* expected_command = L"\"C:\\Peek Test\\Peek.exe\" --unlock \"%1\"";
    if (peek::ApplyShellMenu(shell_hive, true, exe, false) != ERROR_SUCCESS || !peek::ShellMenuRegistered(shell_hive)) {
        RegCloseKey(shell_hive);
        return Fail("shell register");
    }
    wchar_t command[512]{};
    DWORD command_size = sizeof(command);
    if (RegGetValueW(shell_hive, peek::kShellMenuCommandKey, nullptr, RRF_RT_REG_SZ, nullptr, command, &command_size) != ERROR_SUCCESS ||
        lstrcmpW(command, expected_command) != 0) {
        RegCloseKey(shell_hive);
        return Fail("shell command value");
    }
    if (peek::ApplyShellMenu(shell_hive, false, exe, false) != ERROR_SUCCESS || peek::ShellMenuRegistered(shell_hive)) {
        RegCloseKey(shell_hive);
        return Fail("shell unregister");
    }
    HKEY command_key{};
    const LONG command_open = RegOpenKeyExW(shell_hive, peek::kShellMenuCommandKey, 0, KEY_READ, &command_key);
    if (command_open != ERROR_FILE_NOT_FOUND) {
        if (command_open == ERROR_SUCCESS) RegCloseKey(command_key);
        RegCloseKey(shell_hive);
        return Fail("shell command key remained");
    }
    if (RegCloseKey(shell_hive) != ERROR_SUCCESS) return Fail("close shell hive");

    peek::SaveLanguage(peek::Language::English);
    peek::UiTestClearOsLog();
    peek::EventStore events;
    peek::ProcessResolver resolver;
    peek::UnlockService unlock(resolver);
    peek::IconCache icons;
    auto window = std::make_unique<peek::MainWindow>(events, unlock, icons);
    std::wstring error;
    if (!window->Create(GetModuleHandleW(nullptr), SW_HIDE, error)) return Fail("window create");
    const UINT shift = MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT;
    const UINT alt = MOD_CONTROL | MOD_ALT | MOD_NOREPEAT;
    if (!SawTray(NIM_ADD) ||
        !SawHotkey(false, peek::MainWindow::kGhostHotkey, shift, 'G', TRUE) ||
        !SawHotkey(false, peek::MainWindow::kFocusHotkey, shift, 'F', TRUE) ||
        window->TestFileMode() || window->TestAltKeys()) {
        return Fail("normal create did not request tray add and shift hotkeys");
    }

    const UINT dpi = GetDpiForSystem();
    Click(window->Handle(), 160, 28, dpi);
    if (window->TestTab() != 1) return Fail("unlock tab click");
    Click(window->Handle(), 256, 28, dpi);
    if (window->TestTab() != 2) return Fail("focus tab click");
    Click(window->Handle(), 60, 28, dpi);
    if (window->TestTab() != 0) return Fail("ghost tab click");

    ShowWindow(window->Handle(), SW_HIDE);
    SendMessageW(window->Handle(), peek::MainWindow::kTrayMessage, 0, MAKELPARAM(WM_LBUTTONUP, 1));
    if (!IsWindowVisible(window->Handle())) return Fail("tray left click did not restore the window");
    ShowWindow(window->Handle(), SW_HIDE);
    SendMessageW(window->Handle(), peek::MainWindow::kTrayMessage, 0, MAKELPARAM(NIN_SELECT, 1));
    if (!IsWindowVisible(window->Handle())) return Fail("tray select did not restore the window");

    ShowWindow(window->Handle(), SW_HIDE);
    SendMessageW(window->Handle(), WM_HOTKEY, peek::MainWindow::kGhostHotkey, 0);
    if (window->TestTab() != 0 || !IsWindowVisible(window->Handle())) return Fail("ghost hotkey dispatch");
    SendMessageW(window->Handle(), WM_HOTKEY, peek::MainWindow::kFocusHotkey, 0);
    if (window->TestTab() != 2) return Fail("focus hotkey dispatch");

    peek::UiTestFailAlternateHotkeys(true);
    peek::UiTestClearOsLog();
    SendMessageW(window->Handle(), WM_COMMAND, 3101, 0);
    DWORD stored_alt = 0;
    DWORD stored_size = sizeof(stored_alt);
    const LONG alt_read = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Peek", L"AltKeys", RRF_RT_REG_DWORD,
                                       nullptr, &stored_alt, &stored_size);
    if (window->TestAltKeys() || peek::UiTestMessageBoxCount() != 1 ||
        !SawHotkey(false, peek::MainWindow::kGhostHotkey, alt, 'G', FALSE) ||
        !SawHotkey(false, peek::MainWindow::kFocusHotkey, alt, 'F', FALSE) ||
        !SawHotkey(false, peek::MainWindow::kGhostHotkey, shift, 'G', TRUE) ||
        !SawHotkey(false, peek::MainWindow::kFocusHotkey, shift, 'F', TRUE) ||
        alt_read != ERROR_FILE_NOT_FOUND) {
        return Fail("failed alternate bind did not roll back");
    }
    peek::UiTestFailAlternateHotkeys(false);

    peek::UiTestClearOsLog();
    SendMessageW(window->Handle(), WM_COMMAND, 3101, 0);
    stored_alt = 0;
    stored_size = sizeof(stored_alt);
    if (!window->TestAltKeys() ||
        !SawHotkey(false, peek::MainWindow::kGhostHotkey, alt, 'G', TRUE) ||
        !SawHotkey(false, peek::MainWindow::kFocusHotkey, alt, 'F', TRUE) ||
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Peek", L"AltKeys", RRF_RT_REG_DWORD, nullptr, &stored_alt, &stored_size) != ERROR_SUCCESS ||
        stored_alt != 1) {
        return Fail("alternate hotkey bind");
    }

    SendMessageW(window->Handle(), WM_COMMAND, peek::MainWindow::kChineseCommand, 0);
    if (window->CurrentLanguage() != peek::Language::ChineseSimplified) return Fail("chinese language command");
    if (peek::LoadLanguage() != peek::Language::ChineseSimplified) return Fail("chinese language was not saved in the isolated hive");
    SendMessageW(window->Handle(), WM_COMMAND, peek::MainWindow::kEnglishCommand, 0);
    if (window->CurrentLanguage() != peek::Language::English) return Fail("english language command");
    Click(window->Handle(), 364, 28, dpi);
    if (window->CurrentLanguage() != peek::Language::ChineseSimplified) return Fail("language button");

    peek::UiTestClearOsLog();
    if (!DestroyWindow(window->Handle())) return Fail("destroy window");
    if (!SawTray(NIM_DELETE) ||
        !SawHotkey(true, peek::MainWindow::kGhostHotkey, 0, 0, TRUE) ||
        !SawHotkey(true, peek::MainWindow::kFocusHotkey, 0, 0, TRUE)) {
        return Fail("destroy did not request tray delete and hotkey unregister");
    }
    window.reset();

    wchar_t module[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, module, MAX_PATH)) return Fail("module path");
    wchar_t sample[MAX_PATH]{};
    if (!GetTempFileNameW(hive.directory.c_str(), L"PKU", 0, sample)) return Fail("sample file");
    std::wstring command_line = L"\"" + std::wstring(module) + L"\" --unlock \"" + sample + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(module, command_line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &child))
        return Fail("start file-mode child");
    const DWORD wait = WaitForSingleObject(child.hProcess, 8000);
    DWORD code = 1;
    if (wait == WAIT_OBJECT_0) GetExitCodeProcess(child.hProcess, &code);
    else {
        TerminateProcess(child.hProcess, 9);
        WaitForSingleObject(child.hProcess, 3000);
    }
    if (!CloseHandle(child.hThread) || !CloseHandle(child.hProcess)) return Fail("close child handles");
    if (wait != WAIT_OBJECT_0 || code != 0) return Fail("file-mode child");
    if (!hive.Close()) return Fail("isolated hive cleanup");

    std::cout << "PASS\n";
    return 0;
}
