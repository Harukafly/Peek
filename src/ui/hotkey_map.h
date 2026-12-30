#pragma once

#include <windows.h>

namespace peek {

inline UINT HotkeyModifiers(bool alternate) {
    return MOD_CONTROL | MOD_NOREPEAT | (alternate ? MOD_ALT : MOD_SHIFT);
}

} // namespace peek
