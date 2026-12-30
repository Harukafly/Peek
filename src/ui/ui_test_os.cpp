#include "ui/ui_test_os.h"

namespace peek {
namespace {

std::vector<UiTestHotkeyEvent> hotkeys;
std::vector<DWORD> tray;
int message_boxes{};
bool fail_alternate{};

} // namespace

BOOL UiTestRegisterHotKey(HWND, int id, UINT modifiers, UINT key) {
    const BOOL result = fail_alternate && (modifiers & MOD_ALT) ? FALSE : TRUE;
    hotkeys.push_back({false, id, modifiers, key, result});
    return result;
}

BOOL UiTestUnregisterHotKey(HWND, int id) {
    hotkeys.push_back({true, id, 0, 0, TRUE});
    return TRUE;
}

BOOL UiTestNotifyIcon(DWORD message, NOTIFYICONDATAW*) {
    tray.push_back(message);
    return TRUE;
}

int UiTestMessageBox(HWND, LPCWSTR, LPCWSTR, UINT) {
    ++message_boxes;
    return IDOK;
}

void UiTestFailAlternateHotkeys(bool fail) { fail_alternate = fail; }

void UiTestClearOsLog() {
    hotkeys.clear();
    tray.clear();
    message_boxes = 0;
}

const std::vector<UiTestHotkeyEvent>& UiTestHotkeyEvents() { return hotkeys; }
const std::vector<DWORD>& UiTestTrayEvents() { return tray; }
int UiTestMessageBoxCount() { return message_boxes; }

} // namespace peek
