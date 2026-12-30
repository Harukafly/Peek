#pragma once

#include <windows.h>

#include <string>

namespace peek {

inline constexpr wchar_t kShellMenuKey[] = L"Software\\Classes\\*\\shell\\Peek.Unlock";
inline constexpr wchar_t kShellMenuCommandKey[] = L"Software\\Classes\\*\\shell\\Peek.Unlock\\command";

[[nodiscard]] std::wstring ShellUnlockCommand(const std::wstring& exe_path);
[[nodiscard]] bool ShellMenuRegistered(HKEY root);
LONG ApplyShellMenu(HKEY root, bool enable, const std::wstring& exe_path, bool notify_shell);

} // namespace peek
