#pragma once

#include <windows.h>
#include <shellapi.h>

#include <vector>

namespace peek {

struct UiTestHotkeyEvent {
    bool unregister{};
    int id{};
    UINT modifiers{};
    UINT key{};
    BOOL result{};
};

BOOL UiTestRegisterHotKey(HWND hwnd, int id, UINT modifiers, UINT key);
BOOL UiTestUnregisterHotKey(HWND hwnd, int id);
BOOL UiTestNotifyIcon(DWORD message, NOTIFYICONDATAW* data);
int UiTestMessageBox(HWND hwnd, LPCWSTR text, LPCWSTR caption, UINT type);
void UiTestFailAlternateHotkeys(bool fail);
void UiTestClearOsLog();
[[nodiscard]] const std::vector<UiTestHotkeyEvent>& UiTestHotkeyEvents();
[[nodiscard]] const std::vector<DWORD>& UiTestTrayEvents();
[[nodiscard]] int UiTestMessageBoxCount();

} // namespace peek
