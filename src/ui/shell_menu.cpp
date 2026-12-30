#include "ui/shell_menu.h"

#include <shlobj.h>

namespace peek {

std::wstring ShellUnlockCommand(const std::wstring& exe_path) {
    return L"\"" + exe_path + L"\" --unlock \"%1\"";
}

bool ShellMenuRegistered(HKEY root) {
    return RegGetValueW(root, kShellMenuKey, L"MUIVerb", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

LONG ApplyShellMenu(HKEY root, bool enable, const std::wstring& exe_path, bool notify_shell) {
    auto set = [&](const wchar_t* sub, const wchar_t* name, const std::wstring& value) {
        return RegSetKeyValueW(root, sub, name, REG_SZ, value.c_str(),
                              static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    };
    LONG result = enable
        ? set(kShellMenuCommandKey, nullptr, ShellUnlockCommand(exe_path))
        : RegDeleteTreeW(root, kShellMenuKey);
    if (!result && enable &&
        RegGetValueW(root, kShellMenuCommandKey, nullptr, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
        result = set(kShellMenuKey, L"MUIVerb", L"Peek · Unlock");
    }
    if (notify_shell) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return result;
}

} // namespace peek
