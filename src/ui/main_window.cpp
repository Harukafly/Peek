#include "ui/main_window.h"

#include "core/privilege_helper.h"
#include "ui/hotkey_map.h"
#include "ui/shell_menu.h"
#ifdef PEEK_UI_TEST
#include "ui/ui_test_os.h"
#endif
#include "resource.h"

#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windowsx.h>

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <memory>
#include <sstream>
#include <utility>

namespace peek {
namespace {

COLORREF kBackground, kSurface, kText, kMuted, kAccent, kBorder, soft, tint;
void ApplyTheme(HWND hwnd) {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&size);
    BOOL dark = !light;
    DwmSetWindowAttribute(hwnd,20,&dark,sizeof(dark));
    kBackground = dark ? RGB(24,26,30) : RGB(247,248,250);
    kSurface = dark ? RGB(34,37,43) : RGB(255,255,255);
    kText = dark ? RGB(242,244,248) : RGB(28,31,36);
    kMuted = dark ? RGB(180,188,202) : RGB(89,97,110);
    kAccent = dark ? RGB(111,166,255) : RGB(32,94,203);
    kBorder = dark ? RGB(59,64,72) : RGB(224,227,232);
    soft = dark ? RGB(49,54,62) : RGB(236,239,244);
    tint = dark ? RGB(35,53,81) : RGB(232,240,255);
    InvalidateRect(hwnd,nullptr,FALSE);
}

bool ShellEnabled() {
    return ShellMenuRegistered(HKEY_CURRENT_USER);
}
void ToggleShell(HWND hwnd) {
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, 32768);
    const LONG result = ApplyShellMenu(HKEY_CURRENT_USER, !ShellEnabled(), exe, true);
    if (result) MessageBoxW(hwnd,L"Explorer menu error",L"Peek",MB_ICONERROR);
}
void CopyResult(HWND hwnd, const FocusSnapshot& s) {
    std::wstring info = s.process.name + L" (PID " + std::to_wstring(s.process.pid) + L")\r\n" +
        s.process.exe_path + L"\r\n" + s.window.class_name + L"\r\n" + s.window.title +
        L"\r\n" + s.automation.control_type + L" " + s.automation.automation_id + L" " + s.automation.name;
    if (!OpenClipboard(hwnd)) return;
    auto bytes = (info.size()+1)*sizeof(wchar_t);
    auto h = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (auto p = GlobalLock(h)) {
        memcpy(p,info.c_str(),bytes);
        GlobalUnlock(h);
        if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT,h)) h = nullptr;
    }
    if (h) GlobalFree(h);
    CloseClipboard();
}

constexpr int kMinimizeCloseButton = 2001;
constexpr int kExitCloseButton = 2002;
constexpr int kAskRadio = 2101;
constexpr int kMinimizeRadio = 2102;
constexpr int kExitRadio = 2103;

HRESULT ShowTaskDialog(const TASKDIALOGCONFIG* config, int* button, int* radio, BOOL* verification) {
    using TaskDialogIndirectFunction = HRESULT (WINAPI*)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);
    HMODULE common_controls = LoadLibraryW(L"comctl32.dll");
    if (!common_controls) return HRESULT_FROM_WIN32(GetLastError());
    const auto function = reinterpret_cast<TaskDialogIndirectFunction>(
        GetProcAddress(common_controls, "TaskDialogIndirect"));
    if (!function) {
        const HRESULT error = HRESULT_FROM_WIN32(GetLastError());
        FreeLibrary(common_controls);
        return error;
    }
    const HRESULT result = function(config, button, radio, verification);
    FreeLibrary(common_controls);
    return result;
}

int S(int value, UINT dpi) { return MulDiv(value, static_cast<int>(dpi), 96); }

RECT R(int left, int top, int right, int bottom, UINT dpi) {
    return {S(left, dpi), S(top, dpi), S(right, dpi), S(bottom, dpi)};
}

void Fill(HDC dc, const RECT& rect, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
}

void Frame(HDC dc, const RECT& rect, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FrameRect(dc, &rect, brush);
    DeleteObject(brush);
}

void Line(HDC dc, int x1, int y1, int x2, int y2, COLORREF color) {
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ old = SelectObject(dc, pen);
    MoveToEx(dc, x1, y1, nullptr); LineTo(dc, x2, y2);
    SelectObject(dc, old); DeleteObject(pen);
}

void Text(HDC dc, const std::wstring& text, RECT rect, COLORREF color, UINT format = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS) {
    SetTextColor(dc, color); SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, format);
}

bool Inside(const RECT& rect, POINT point) { return PtInRect(&rect, point) != FALSE; }

std::wstring RectText(const RECT& rect) {
    return std::to_wstring(rect.left) + L", " + std::to_wstring(rect.top) + L"  ·  " +
        std::to_wstring(rect.right - rect.left) + L" × " + std::to_wstring(rect.bottom - rect.top);
}

} // namespace

namespace {
BOOL AppRegisterHotKey(HWND hwnd, int id, UINT modifiers, UINT key) {
#ifdef PEEK_UI_TEST
    return UiTestRegisterHotKey(hwnd, id, modifiers, key);
#else
    return RegisterHotKey(hwnd, id, modifiers, key);
#endif
}
BOOL AppUnregisterHotKey(HWND hwnd, int id) {
#ifdef PEEK_UI_TEST
    return UiTestUnregisterHotKey(hwnd, id);
#else
    return UnregisterHotKey(hwnd, id);
#endif
}
BOOL AppNotifyIcon(DWORD message, NOTIFYICONDATAW* data) {
#ifdef PEEK_UI_TEST
    return UiTestNotifyIcon(message, data);
#else
    return Shell_NotifyIconW(message, data);
#endif
}
int AppMessageBox(HWND hwnd, LPCWSTR text, LPCWSTR caption, UINT type) {
#ifdef PEEK_UI_TEST
    return UiTestMessageBox(hwnd, text, caption, type);
#else
    return MessageBoxW(hwnd, text, caption, type);
#endif
}
} // namespace

MainWindow::MainWindow(EventStore& events, UnlockService& unlock, IconCache& icons)
    : events_(events), unlock_(unlock), icons_(icons) {}

MainWindow::~MainWindow() {
    query_.Abandon();
    RemoveTrayIcon();
    if (font_) DeleteObject(font_);
    if (font_bold_) DeleteObject(font_bold_);
}

bool MainWindow::Create(HINSTANCE instance, int show_command, std::wstring& error) {
    instance_ = instance;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = WindowProc;
    wc.lpszClassName = L"Peek.MainWindow";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_PEEK));
    wc.hIconSm = wc.hIcon;
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        error = Texts().main_class_error; return false;
    }

    dpi_ = GetDpiForSystem();
    UpdateFonts(dpi_);
    RECT size{0, 0, S(420, dpi_), S(540, dpi_)};
    AdjustWindowRectExForDpi(&size, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                            FALSE, WS_EX_ACCEPTFILES, dpi_);
    hwnd_ = CreateWindowExW(WS_EX_ACCEPTFILES, wc.lpszClassName, L"Peek",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, size.right - size.left, size.bottom - size.top,
        nullptr, nullptr, instance, this);
    if (!hwnd_) { error = Texts().main_window_error; return false; }

    taskbar_created_message_ = RegisterWindowMessageW(L"TaskbarCreated");
    const DWORD preference = 2; // DWMWCP_ROUND, ignored by Windows 10.
    DwmSetWindowAttribute(hwnd_, static_cast<DWORD>(33), &preference, sizeof(preference));
    DragAcceptFiles(hwnd_, TRUE);
    overlay_.Create(instance);
    ApplyTheme(hwnd_);
    int argc{};
    auto args = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (args && argc == 3 && std::wstring(args[1]) == L"--unlock") {
        file_mode_ = true;
        QueryUnlock(args[2]);
        LocalFree(args);
        return true;
    }
    if (args) LocalFree(args);
    AddTrayIcon();
    DWORD alt{}, bytes = sizeof(alt);
    RegGetValueW(HKEY_CURRENT_USER,L"Software\\Peek",L"AltKeys",RRF_RT_REG_DWORD,nullptr,&alt,&bytes);
    BindKeys(alt != 0,error);
    if (start_ghost) std::exchange(start_ghost, nullptr)();
    ShowWindow(hwnd_, show_command == SW_HIDE ? SW_HIDE : SW_SHOW);
    UpdateWindow(hwnd_);
    if (!SetPropW(hwnd_, L"Peek.NormalMainWindow", reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(1)))) {
        error = L"Peek could not mark its normal window as ready.";
        return false;
    }
    return true;
}

void MainWindow::BindKeys(bool alt, std::wstring& error) {
    AppUnregisterHotKey(hwnd_,kGhostHotkey);
    AppUnregisterHotKey(hwnd_,kFocusHotkey);
    UINT mods = HotkeyModifiers(alt);
    alt_keys_ = alt;
    for (auto key : {'G','F'}) {
        if (!AppRegisterHotKey(hwnd_,key=='G'?kGhostHotkey:kFocusHotkey,mods,key)) {
            error += alt ? L"Ctrl+Alt+" : L"Ctrl+Shift+";
            error += key;
            error += language_ == Language::English ? L" unavailable\n" : L" 不可用\n";
        }
    }
}

int MainWindow::Run() {
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

void MainWindow::NotifyGhost() {
    if (hwnd_) PostMessageW(hwnd_, kGhostChanged, 0, 0);
}

void MainWindow::DeliverFocus(FocusSnapshot snapshot) {
    if (!hwnd_) return;
    {
        std::lock_guard lock(pending_focus_mutex_);
        pending_focus_ = std::move(snapshot);
    }
    PostMessageW(hwnd_, kFocusChanged, 0, 0);
}

LRESULT CALLBACK MainWindow::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = static_cast<MainWindow*>(create->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    return self ? self->HandleMessage(message, wparam, lparam) : DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT MainWindow::HandleMessage(UINT message, WPARAM wparam, LPARAM lparam) {
    if (taskbar_created_message_ != 0 && message == taskbar_created_message_) {
        tray_added_ = false;
        if (!file_mode_) AddTrayIcon();
        return 0;
    }
    switch (message) {
        case WM_SIZE:
            if (wparam == SIZE_MINIMIZED && focus_ && focus_->Active()) ToggleFocus();
            break;
        case WM_SHOWWINDOW:
            if (!wparam) {
                icons_.Clear();
                if (!offset_ && !expanded_event_) history_.clear();
            }
            if (!wparam && focus_ && focus_->Active()) ToggleFocus();
            break;
        case WM_SETTINGCHANGE: ApplyTheme(hwnd_); return 0;
        case WM_CONTEXTMENU:
            if (tab_ == Tab::Ghost) {
                auto menu = CreatePopupMenu();
                bool en = language_ == Language::English;
                AppendMenuW(menu, MF_STRING,1,en ? L"Latest" : L"回到最新");
                AppendMenuW(menu, MF_STRING,2,en ? L"Clear history" : L"清空历史");
                POINT pt{};
                GetCursorPos(&pt);
                int cmd = TrackPopupMenu(menu, TPM_RETURNCMD,pt.x,pt.y,0,hwnd_,nullptr);
                DestroyMenu(menu);
                if (cmd == 2) events_.Clear();
                if (cmd) { expanded_event_ = offset_ = 0; InvalidateRect(hwnd_,nullptr,FALSE); }
                return 0;
            }
            break;
        case WM_MOUSEWHEEL:
            if (tab_ == Tab::Unlock && lock_owners_.size() > 4) {
                auto before = owner_offset_;
                if (GET_WHEEL_DELTA_WPARAM(wparam) < 0) {
                    if (owner_offset_ + 4 < lock_owners_.size()) ++owner_offset_;
                } else if (owner_offset_) --owner_offset_;
                if (before != owner_offset_) selected_owner_ = -1;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            if (tab_ == Tab::Ghost && !history_.empty()) {
                expanded_event_ = 0;
                if (GET_WHEEL_DELTA_WPARAM(wparam) < 0) {
                    if (offset_ + 1 < history_.size()) ++offset_;
                } else if (offset_) --offset_;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(hwnd_, &paint);
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            auto buffer = CreateCompatibleDC(dc);
            auto bitmap = CreateCompatibleBitmap(dc,rc.right,rc.bottom);
            auto previous = buffer && bitmap ? SelectObject(buffer,bitmap) : nullptr;
            if (previous) {
                Paint(buffer);
                BitBlt(dc,0,0,rc.right,rc.bottom,buffer,0,0,SRCCOPY);
                SelectObject(buffer,previous);
            } else Paint(dc);
            if (bitmap) DeleteObject(bitmap);
            if (buffer) DeleteDC(buffer);
            EndPaint(hwnd_, &paint);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_LBUTTONUP: OnClick({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)}); return 0;
        case WM_DPICHANGED: {
            dpi_ = HIWORD(wparam); UpdateFonts(dpi_);
            auto* rect = reinterpret_cast<RECT*>(lparam);
            SetWindowPos(hwnd_, nullptr, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_HOTKEY:
            if (wparam == kGhostHotkey) { offset_ = expanded_event_ = 0; ShowMain(Tab::Ghost); }
            else if (wparam == kFocusHotkey) { ShowMain(Tab::Focus); ToggleFocus(); }
            return 0;
        case WM_KEYDOWN:
            if (tab_ == Tab::Focus && has_focus_snapshot_) {
                if (wparam == VK_SPACE && focus_ && focus_->Active()) ToggleFocus();
                if (wparam == 'C' && GetKeyState(VK_CONTROL)<0) CopyResult(hwnd_,focus_snapshot_);
            }
            if (wparam == VK_ESCAPE && focus_ && focus_->Active()) { focus_->Stop(); KillTimer(hwnd_, 7); overlay_.Hide(); InvalidateRect(hwnd_, nullptr, FALSE); }
            return 0;
        case WM_TIMER:
            if (wparam == 8) {
                UnlockQueryResult result;
                if (query_.TryTake(result)) {
                    KillTimer(hwnd_, 8);
                    if (result.path != unlock_path_) BeginQuery();
                    else {
                        lock_owners_ = std::move(result.owners);
                        unlock_error_ = std::move(result.error);
                        InvalidateRect(hwnd_, nullptr, FALSE);
                    }
                }
            }
            if (wparam == 7 && focus_ && focus_->Active() && (GetAsyncKeyState(VK_ESCAPE) & 1)) {
                focus_->Stop(); KillTimer(hwnd_, 7); overlay_.Hide(); InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        case WM_DROPFILES: {
            auto drop = reinterpret_cast<HDROP>(wparam);
            wchar_t path[32768]{};
            if (DragQueryFileW(drop, 0, path, static_cast<UINT>(std::size(path)))) QueryUnlock(path);
            DragFinish(drop); return 0;
        }
        case kGhostChanged:
            if (tab_ == Tab::Ghost && !offset_ && !expanded_event_ && IsWindowVisible(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE); return 0;
        case kFocusChanged: {
            if (!focus_ || !focus_->Active()) return 0;
            {
                std::lock_guard lock(pending_focus_mutex_);
                if (!pending_focus_) return 0;
                focus_snapshot_ = std::move(*pending_focus_);
                pending_focus_.reset();
            }
            has_focus_snapshot_ = true;
            RECT highlight = focus_snapshot_.automation.available ? focus_snapshot_.automation.bounds : focus_snapshot_.window.bounds;
            overlay_.Show(highlight);
            if (tab_ == Tab::Focus) InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }
        case kTrayMessage:
        {
            // NOTIFYICON_VERSION_4 stores the notification in LOWORD(lParam).
            const UINT tray_event = LOWORD(static_cast<DWORD_PTR>(lparam));
            if (tray_event == WM_LBUTTONUP || tray_event == WM_LBUTTONDBLCLK ||
                tray_event == NIN_SELECT || tray_event == NIN_KEYSELECT) {
                ShowMain(tab_);
            } else if (tray_event == WM_RBUTTONUP || tray_event == WM_CONTEXTMENU) {
                POINT p{};
                GetCursorPos(&p);
                ShowTrayMenu(p);
            }
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wparam) == 3101) {
                std::wstring error;
                BindKeys(!alt_keys_,error);
                if (!error.empty()) {
                    std::wstring ignored;
                    BindKeys(!alt_keys_,ignored);
                    AppMessageBox(hwnd_,error.c_str(),L"Peek",MB_ICONWARNING);
                } else {
                    DWORD alt = alt_keys_;
                    RegSetKeyValueW(HKEY_CURRENT_USER,L"Software\\Peek",L"AltKeys",REG_DWORD,&alt,sizeof(alt));
                }
                InvalidateRect(hwnd_,nullptr,FALSE);
            }
            else if (LOWORD(wparam) == 3100) ToggleShell(hwnd_);
            else if (LOWORD(wparam) == kOpenCommand) ShowMain(Tab::Ghost);
            else if (LOWORD(wparam) == kExitCommand) { RemovePropW(hwnd_, L"Peek.NormalMainWindow"); DestroyWindow(hwnd_); }
            else if (LOWORD(wparam) == kSettingsCommand) ShowSettings();
            else if (LOWORD(wparam) == kEnglishCommand) SetLanguage(Language::English);
            else if (LOWORD(wparam) == kChineseCommand) SetLanguage(Language::ChineseSimplified);
            return 0;
        case WM_CLOSE: if (file_mode_) DestroyWindow(hwnd_); else HandleCloseRequest(); return 0;
        case WM_DESTROY:
            RemovePropW(hwnd_, L"Peek.NormalMainWindow");
            if (focus_ && focus_->Active()) focus_->Stop();
            overlay_.Hide(); RemoveTrayIcon();
            AppUnregisterHotKey(hwnd_, kGhostHotkey); AppUnregisterHotKey(hwnd_, kFocusHotkey);
            PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd_, message, wparam, lparam);
}

void MainWindow::Paint(HDC dc) {
    RECT client{}; GetClientRect(hwnd_, &client);
    Fill(dc, client, kBackground);
    PaintHeader(dc, client);
    RECT body{0, S(58, dpi_), client.right, client.bottom};
    if (tab_ == Tab::Ghost) PaintGhost(dc, body);
    else if (tab_ == Tab::Unlock) PaintUnlock(dc, body);
    else PaintFocus(dc, body);
}

void MainWindow::PaintHeader(HDC dc, const RECT& client) {
    RECT header{0, 0, client.right, S(58, dpi_)}; Fill(dc, header, kSurface);
    SelectObject(dc, font_bold_);
    const auto& strings = Texts();
    const wchar_t* labels[] = {strings.ghost_tab, strings.unlock_tab, strings.focus_tab};
    for (int i = 0; i < 3; ++i) {
        RECT tab = R(18 + i * 96, 0, 102 + i * 96, 58, dpi_);
        const bool active = static_cast<int>(tab_) == i;
        Text(dc, labels[i], tab, active ? kAccent : kMuted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        if (active) { RECT bar{tab.left + S(14, dpi_), tab.bottom - S(3, dpi_), tab.right - S(14, dpi_), tab.bottom}; Fill(dc, bar, kAccent); }
    }
    RECT language = R(326, 14, 402, 44, dpi_);
    Fill(dc, language, soft);
    Text(dc, strings.language_switch, language, kAccent, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    Line(dc, 0, header.bottom - 1, client.right, header.bottom - 1, kBorder);
}

void MainWindow::PaintGhost(HDC dc, const RECT& body) {
    SelectObject(dc, font_);
    if (!offset_ && !expanded_event_) {
        history_.clear();
        for (auto& item : events_.Snapshot()) {
            // Fold adjacent signals from the same short burst, keeping visible evidence.
            if (!history_.empty() && item.process.pid) {
                auto& row = history_.back();
                auto age = row.timestamp - item.timestamp;
                if (row.process.pid == item.process.pid && row.kind != GhostKind::ProcessStarted &&
                    item.kind != GhostKind::ProcessExited && age >= std::chrono::seconds(0) &&
                    age < std::chrono::seconds(2) &&
                    (!item.window.hwnd || !row.window.hwnd || item.window.hwnd == row.window.hwnd)) {
                    if (item.kind == GhostKind::WindowShown) {
                        row.window = item.window;
                        // Keep the latest event label paired with its time and duration.
                    }
                    if (row.process.parent_name.empty()) row.process.parent_name = item.process.parent_name;
                    if (row.process.exe_path.empty()) row.process.exe_path = item.process.exe_path;
                    continue;
                }
            }
            history_.push_back(std::move(item));
        }
    }
    const auto& items = history_;
    RECT intro = R(18, 70, 402, 106, dpi_);
    const auto& strings = Texts();
    Text(dc, offset_ || expanded_event_ ? (language_ == Language::English ?
        L"History paused   ·   Right-click for latest" : L"已暂停刷新   ·   右键回到最新") :
        (items.empty() ? strings.ghost_waiting : strings.ghost_question), intro, kMuted);
    int y = 108;
    const std::size_t count = items.size();
    for (std::size_t i = offset_; i < count; ++i) {
        const auto& event = items[i];
        const bool expanded = event.sequence == expanded_event_;
        const int height = expanded ? 138 : 58;
        if (S(y + height + 18, dpi_) > body.bottom) break;
        RECT card = R(18, y, 402, y + height, dpi_); Fill(dc, card, kSurface); Frame(dc, card, kBorder);
        HICON icon = icons_.Get(event.process.exe_path);
        DrawIconEx(dc, card.left + S(10,dpi_), card.top + S(10,dpi_), icon, S(20,dpi_), S(20,dpi_), 0, nullptr, DI_NORMAL);
        const std::wstring name = !event.process.name.empty() ? event.process.name : strings.unknown_process;
        SelectObject(dc, font_bold_);
        RECT name_rect{card.left + S(40, dpi_), card.top + S(5, dpi_), card.right - S(10, dpi_), card.top + S(28, dpi_)};
        Text(dc, name, name_rect, kText);
        SelectObject(dc, font_);
        std::wstring summary = FormatTime(event.timestamp) + L"  ·  " + KindLabel(event.kind);
        if (event.has_lifetime) summary += L"  ·  " + std::to_wstring(event.lifetime.count()) + L" ms";
        if (!event.process.parent_name.empty()) summary += L"  ·  " + std::wstring(strings.from) + L" " + event.process.parent_name;
        RECT detail{card.left + S(12, dpi_), card.top + S(28, dpi_), card.right - S(10, dpi_), card.top + S(51, dpi_)};
        Text(dc, summary, detail, kMuted);
        if (expanded) {
            RECT extra{card.left + S(12, dpi_), card.top + S(53, dpi_), card.right - S(10, dpi_), card.top + S(99, dpi_)};
            std::wstring full = L"PID " + std::to_wstring(event.process.pid) + L"  ·  " + Elide(event.process.exe_path, 52);
            if (!event.process.parent_name.empty())
                full += L"\n" + event.process.parent_name + L" (" + std::to_wstring(event.process.parent_pid) + L") → " + name;
            else if (!event.window.title.empty()) full += L"\n" + event.window.title;
            Text(dc, full, extra, kMuted, DT_LEFT | DT_TOP | DT_END_ELLIPSIS | DT_NOPREFIX);
            RECT reveal{card.left + S(12,dpi_), card.top + S(103,dpi_), card.left + S(178,dpi_), card.bottom - S(7,dpi_)};
            Fill(dc, reveal, soft); Text(dc, strings.open_location, reveal, kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            RECT inspect{card.left + S(188,dpi_), card.top + S(103,dpi_), card.right - S(12,dpi_), card.bottom - S(7,dpi_)};
            Fill(dc, inspect, tint); Text(dc, strings.enter_focus, inspect, kAccent, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        y += height + 8;
    }
}

void MainWindow::PaintUnlock(HDC dc, const RECT&) {
    const auto& strings = Texts();
    SelectObject(dc, font_);
    RECT intro = R(18, 70, 402, 106, dpi_);
    Text(dc, lock_owners_.size() > 4 ? (language_ == Language::English ?
        L"Scroll to see more processes" : L"滚动查看更多占用进程") : strings.unlock_question, intro, kMuted);
    RECT drop = R(18, 108, 402, 168, dpi_); Fill(dc, drop, kSurface); Frame(dc, drop, kBorder);
    Text(dc, unlock_path_.empty() ? strings.drop_file : Elide(unlock_path_, 54), drop, unlock_path_.empty() ? kMuted : kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT choose = R(18, 178, 132, 212, dpi_); Fill(dc, choose, kAccent); SelectObject(dc, font_bold_); Text(dc, strings.choose_file, choose, kBackground, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, font_);
    if (query_.Busy()) {
        RECT busy = R(144, 178, 402, 212, dpi_);
        Text(dc, language_ == Language::English ? L"Checking…" : L"正在查询…", busy, kMuted);
    }
    else if (!unlock_error_.empty()) { RECT err = R(144, 178, 402, 212, dpi_); Text(dc, LocalizeUnlockError(unlock_error_), err, RGB(181, 48, 48)); }
    else if (!unlock_path_.empty()) { RECT ok = R(144, 178, 402, 212, dpi_); Text(dc, lock_owners_.empty() ? strings.no_owner : std::to_wstring(lock_owners_.size()) + L" " + strings.owners_found, ok, kMuted); }

    int y = 224;
    for (auto i = owner_offset_; i < std::min(lock_owners_.size(), owner_offset_ + 4); ++i) {
        const auto& owner = lock_owners_[i];
        RECT row = R(18, y, 402, y + 52, dpi_); Fill(dc, row, selected_owner_ == static_cast<int>(i) ? tint : kSurface); Frame(dc, row, kBorder);
        HICON icon = icons_.Get(owner.process.exe_path);
        DrawIconEx(dc, row.left + S(10,dpi_), row.top + S(14,dpi_), icon, S(22,dpi_), S(22,dpi_), 0, nullptr, DI_NORMAL);
        SelectObject(dc, font_bold_); RECT name{row.left + S(42,dpi_), row.top + S(4,dpi_), row.right - S(8,dpi_), row.top + S(27,dpi_)};
        Text(dc, owner.process.name, name, kText);
        SelectObject(dc, font_); RECT detail{row.left + S(42,dpi_), row.top + S(26,dpi_), row.right - S(8,dpi_), row.bottom - S(3,dpi_)};
        Text(dc, L"PID " + std::to_wstring(owner.process.pid) + L"  ·  " + Elide(owner.process.exe_path, 45), detail, kMuted);
        y += 60;
    }
    if (selected_owner_ >= 0) {
        RECT reveal = R(18, 484, 188, 522, dpi_); Fill(dc, reveal, soft); Text(dc, strings.open_location, reveal, kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        RECT terminate = R(198, 484, 402, 522, dpi_); Fill(dc, terminate, RGB(252,232,232)); Text(dc, strings.end_process, terminate, RGB(166,45,45), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

void MainWindow::PaintFocus(HDC dc, const RECT&) {
    const auto& strings = Texts();
    SelectObject(dc, font_);
    RECT intro = R(18, 70, 402, 106, dpi_);
    Text(dc, has_focus_snapshot_ ? (language_ == Language::English ?
        L"Space  Freeze     Ctrl+C  Copy     Esc  Stop" : L"空格  固定     Ctrl+C  复制     Esc  停止") : strings.focus_question, intro, kMuted);
    const bool active = focus_ && focus_->Active();
    RECT action = R(18, 108, 402, 148, dpi_); Fill(dc, action, active ? tint : kAccent);
    SelectObject(dc, font_bold_); std::wstring label = strings.start_inspect;
    if (alt_keys_ || file_mode_) label = label.substr(0,label.find(L"·")) + (file_mode_ ? L"" : L"·  Ctrl+Alt+F");
    Text(dc, active ? strings.inspecting : label, action, active ? kAccent : kBackground, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, font_);
    if (!has_focus_snapshot_) { RECT empty = R(18, 164, 402, 208, dpi_); Text(dc, strings.move_pointer, empty, kMuted); return; }

    const auto& s = focus_snapshot_;
    int y = 166;
    auto field = [&](const std::wstring& label, const std::wstring& value) {
        RECT label_rect = R(18, y, 128, y + 24, dpi_); Text(dc, label, label_rect, kMuted);
        RECT value_rect = R(128, y, 402, y + 24, dpi_); Text(dc, value.empty() ? L"—" : value, value_rect, kText);
        y += 28;
    };
    field(strings.process, s.process.name + L"  ·  PID " + std::to_wstring(s.process.pid));
    field(strings.exe, Elide(s.process.exe_path, 45));
    field(strings.hwnd, L"0x" + [&]{ std::wstringstream ss; ss << std::hex << reinterpret_cast<std::uintptr_t>(s.window.hwnd); return ss.str(); }());
    field(strings.window_class, s.window.class_name);
    field(strings.title, s.window.title);
    field(strings.rectangle, RectText(s.window.bounds));
    Line(dc, S(18,dpi_), S(y+2,dpi_), S(402,dpi_), S(y+2,dpi_), kBorder); y += 14;
    field(strings.control_type, s.automation.control_type);
    field(strings.name, s.automation.name);
    field(strings.automation_id, s.automation.automation_id);
    field(strings.value, Elide(s.automation.value, 45));
    field(strings.uia_bounds, s.automation.available ? RectText(s.automation.bounds) : strings.unavailable);
    if (!s.process.exe_path.empty()) {
        RECT reveal = R(18, 492, 402, 526, dpi_); Fill(dc, reveal, soft);
        Text(dc, strings.open_process_location, reveal, kText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

void MainWindow::OnClick(POINT point) {
    if (Inside(R(326,14,402,44,dpi_), point)) { ToggleLanguage(); return; }
    for (int i = 0; i < 3; ++i) {
        RECT tab = R(18 + i * 96, 0, 102 + i * 96, 58, dpi_);
        if (Inside(tab, point)) { SwitchTo(static_cast<Tab>(i)); return; }
    }
    if (tab_ == Tab::Ghost) {
        const auto& items = history_; int y = 108; RECT client{}; GetClientRect(hwnd_, &client);
        for (std::size_t i = offset_; i < items.size(); ++i) {
            const bool expanded = items[i].sequence == expanded_event_;
            const int h = expanded ? 138 : 58;
            if (S(y + h + 18, dpi_) > client.bottom) break;
            if (expanded && Inside(R(30,y+103,196,y+131,dpi_), point)) { RevealPath(items[i].process.exe_path); return; }
            if (expanded && Inside(R(206,y+103,390,y+131,dpi_), point)) { ShowMain(Tab::Focus); if (focus_ && !focus_->Active()) ToggleFocus(); return; }
            if (Inside(R(18,y,402,y+h,dpi_), point)) { expanded_event_ = expanded ? 0 : items[i].sequence;
            if (!expanded && S(y+156,dpi_) > client.bottom) offset_ = i; InvalidateRect(hwnd_,nullptr,FALSE); return; }
            y += h + 8;
        }
    } else if (tab_ == Tab::Unlock) {
        if (Inside(R(18,108,402,212,dpi_), point)) { ChooseFile(); return; }
        int y = 224;
        for (auto i = owner_offset_; i < std::min(lock_owners_.size(), owner_offset_ + 4); ++i, y += 60) {
            if (Inside(R(18,y,402,y+52,dpi_), point)) { selected_owner_ = static_cast<int>(i); InvalidateRect(hwnd_,nullptr,FALSE); return; }
        }
        if (selected_owner_ >= 0 && Inside(R(18,484,188,522,dpi_), point)) RevealSelectedProcess();
        else if (selected_owner_ >= 0 && Inside(R(198,484,402,522,dpi_), point)) TerminateSelectedProcess();
    } else if (Inside(R(18,108,402,148,dpi_), point)) ToggleFocus();
    else if (has_focus_snapshot_ && Inside(R(18,492,402,526,dpi_), point)) RevealPath(focus_snapshot_.process.exe_path);
}

void MainWindow::SwitchTo(Tab tab) {
    if (tab == Tab::Ghost && start_ghost) std::exchange(start_ghost, nullptr)();
    if (tab != Tab::Focus && focus_ && focus_->Active()) ToggleFocus();
    tab_ = tab; InvalidateRect(hwnd_, nullptr, FALSE); }

void MainWindow::ShowMain(Tab tab) {
    SwitchTo(tab); ShowWindow(hwnd_, IsIconic(hwnd_) ? SW_RESTORE : SW_SHOW); SetForegroundWindow(hwnd_); InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::AddTrayIcon() {
    if (tray_added_ || !hwnd_) return;
    tray_.cbSize = sizeof(tray_); tray_.hWnd = hwnd_; tray_.uID = 1;
    tray_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    tray_.uCallbackMessage = kTrayMessage;
    tray_.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_PEEK));
    lstrcpynW(tray_.szTip, L"Peek", static_cast<int>(std::size(tray_.szTip)));
    tray_added_ = AppNotifyIcon(NIM_ADD, &tray_) != FALSE;
    if (tray_added_) {
        tray_.uVersion = NOTIFYICON_VERSION_4;
        AppNotifyIcon(NIM_SETVERSION, &tray_);
    }
}

void MainWindow::RemoveTrayIcon() {
    if (tray_added_) AppNotifyIcon(NIM_DELETE, &tray_);
    tray_added_ = false;
    tray_.hWnd = nullptr;
}

void MainWindow::ShowTrayMenu(POINT point) {
    const auto& strings = Texts();
    HMENU menu = CreatePopupMenu();
    HMENU languages = CreatePopupMenu();
    AppendMenuW(languages, MF_STRING | (language_ == Language::English ? MF_CHECKED : 0), kEnglishCommand, L"English");
    AppendMenuW(languages, MF_STRING | (language_ == Language::ChineseSimplified ? MF_CHECKED : 0), kChineseCommand, L"简体中文");
    AppendMenuW(menu, MF_STRING, kOpenCommand, strings.tray_open);
    if (!file_mode_) AppendMenuW(menu, MF_STRING | (alt_keys_?MF_CHECKED:0),3101,L"Ctrl+Alt+G / F");
    AppendMenuW(menu, MF_STRING | (ShellEnabled()?MF_CHECKED:0), 3100,
        language_ == Language::English ? L"Explorer file menu" : L"资源管理器文件右键菜单");
    AppendMenuW(menu, MF_STRING, kSettingsCommand, strings.tray_settings);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(languages), strings.tray_language);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kExitCommand, strings.tray_exit);
    SetForegroundWindow(hwnd_); TrackPopupMenu(menu, TPM_RIGHTBUTTON, point.x, point.y, 0, hwnd_, nullptr); DestroyMenu(menu);
}

void MainWindow::HandleCloseRequest() {
    if (close_behavior_ == CloseBehavior::MinimizeToTray) {
        ShowWindow(hwnd_, SW_HIDE);
        return;
    }
    if (close_behavior_ == CloseBehavior::Exit) {
        RemovePropW(hwnd_, L"Peek.NormalMainWindow");
        DestroyWindow(hwnd_);
        return;
    }

    const auto& strings = Texts();
    const TASKDIALOG_BUTTON buttons[] = {
        {kMinimizeCloseButton, strings.minimize_to_tray},
        {kExitCloseButton, strings.exit_peek},
    };
    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof(config);
    config.hwndParent = hwnd_;
    config.hInstance = instance_;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT;
    config.pszWindowTitle = L"Peek";
    config.pszMainIcon = TD_INFORMATION_ICON;
    config.pszMainInstruction = strings.close_question;
    config.pszContent = strings.close_explanation;
    config.cButtons = static_cast<UINT>(std::size(buttons));
    config.pButtons = buttons;
    config.nDefaultButton = kMinimizeCloseButton;
    config.pszVerificationText = strings.remember_choice;

    int button = IDCANCEL;
    BOOL remember = FALSE;
    if (SUCCEEDED(ShowTaskDialog(&config, &button, nullptr, &remember))) {
        if (button == kMinimizeCloseButton) {
            if (remember) SetCloseBehavior(CloseBehavior::MinimizeToTray);
            ShowWindow(hwnd_, SW_HIDE);
        } else if (button == kExitCloseButton) {
            if (remember) SetCloseBehavior(CloseBehavior::Exit);
            RemovePropW(hwnd_, L"Peek.NormalMainWindow");
            DestroyWindow(hwnd_);
        }
        return;
    }

    const std::wstring fallback = std::wstring(strings.close_question) + L"\n\n" +
        strings.minimize_to_tray + L" = Yes\n" + strings.exit_peek + L" = No";
    const int result = MessageBoxW(hwnd_, fallback.c_str(), L"Peek", MB_ICONQUESTION | MB_YESNOCANCEL);
    if (result == IDYES) ShowWindow(hwnd_, SW_HIDE);
    else if (result == IDNO) { RemovePropW(hwnd_, L"Peek.NormalMainWindow"); DestroyWindow(hwnd_); }
}

void MainWindow::ShowSettings() {
    const auto& strings = Texts();
    const TASKDIALOG_BUTTON radios[] = {
        {kAskRadio, strings.ask_every_time},
        {kMinimizeRadio, strings.minimize_to_tray},
        {kExitRadio, strings.exit_peek},
    };
    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof(config);
    config.hwndParent = hwnd_;
    config.hInstance = instance_;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT;
    config.dwCommonButtons = TDCBF_OK_BUTTON | TDCBF_CANCEL_BUTTON;
    config.pszWindowTitle = strings.settings_title;
    config.pszMainIcon = TD_INFORMATION_ICON;
    config.pszMainInstruction = strings.settings_instruction;
    config.pszContent = strings.settings_explanation;
    config.cRadioButtons = static_cast<UINT>(std::size(radios));
    config.pRadioButtons = radios;
    config.nDefaultRadioButton = close_behavior_ == CloseBehavior::MinimizeToTray ? kMinimizeRadio :
        close_behavior_ == CloseBehavior::Exit ? kExitRadio : kAskRadio;

    int button = IDCANCEL;
    int radio = config.nDefaultRadioButton;
    if (SUCCEEDED(ShowTaskDialog(&config, &button, &radio, nullptr)) && button == IDOK) {
        if (radio == kMinimizeRadio) SetCloseBehavior(CloseBehavior::MinimizeToTray);
        else if (radio == kExitRadio) SetCloseBehavior(CloseBehavior::Exit);
        else SetCloseBehavior(CloseBehavior::Ask);
        return;
    }

    const std::wstring fallback = std::wstring(strings.settings_explanation) + L"\n\n" +
        strings.ask_every_time + L" = Yes\n" + strings.minimize_to_tray + L" / " + strings.exit_peek + L" = No";
    const int first = MessageBoxW(hwnd_, fallback.c_str(), strings.settings_title,
                                  MB_ICONQUESTION | MB_YESNOCANCEL);
    if (first == IDYES) SetCloseBehavior(CloseBehavior::Ask);
    else if (first == IDNO) {
        const std::wstring second = std::wstring(strings.minimize_to_tray) + L" = Yes\n" +
            strings.exit_peek + L" = No";
        const int choice = MessageBoxW(hwnd_, second.c_str(), strings.settings_title,
                                       MB_ICONQUESTION | MB_YESNOCANCEL);
        if (choice == IDYES) SetCloseBehavior(CloseBehavior::MinimizeToTray);
        else if (choice == IDNO) SetCloseBehavior(CloseBehavior::Exit);
    }
}

void MainWindow::SetCloseBehavior(CloseBehavior behavior) {
    close_behavior_ = behavior;
    SaveCloseBehavior(behavior);
}

void MainWindow::SetLanguage(Language language) {
    if (language_ == language) return;
    language_ = language;
    SaveLanguage(language_);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::ToggleLanguage() {
    SetLanguage(language_ == Language::English ? Language::ChineseSimplified : Language::English);
}

void MainWindow::ChooseFile() {
    wchar_t path[32768]{};
    OPENFILENAMEW dialog{}; dialog.lStructSize = sizeof(dialog); dialog.hwndOwner = hwnd_; dialog.lpstrFile = path; dialog.nMaxFile = static_cast<DWORD>(std::size(path));
    std::wstring filter = Texts().all_files;
    filter.push_back(L'\0');
    filter += L"*.*";
    filter.push_back(L'\0');
    dialog.lpstrTitle = Texts().picker_title; dialog.lpstrFilter = filter.c_str(); dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    if (GetOpenFileNameW(&dialog)) QueryUnlock(path);
}

void MainWindow::QueryUnlock(const std::wstring& path) {
    SwitchTo(Tab::Unlock);
    owner_offset_ = 0; unlock_path_ = path; unlock_error_.clear(); selected_owner_ = -1;
    lock_owners_.clear();
    if (!query_.Busy()) BeginQuery();
    ShowMain(Tab::Unlock);
}

void MainWindow::SetQueryOwners(std::shared_ptr<UnlockService> unlock, std::shared_ptr<ProcessResolver> resolver) {
    unlock_owner_ = std::move(unlock);
    resolver_owner_ = std::move(resolver);
}

#ifdef PEEK_QUERY_TEST
void MainWindow::SetUnlockQueryFunction(UnlockQuery::Function function) {
    query_function_ = std::move(function);
}
#endif

void MainWindow::BeginQuery() {
    UnlockQuery::Function function;
#ifdef PEEK_QUERY_TEST
    function = query_function_;
#endif
    if (!function) {
        auto unlock = unlock_owner_;
        auto resolver = resolver_owner_;
        function = [unlock, resolver](const std::wstring& path) {
            UnlockQueryResult result;
            result.path = path;
            if (!unlock || !resolver) {
                result.error = L"Lock query failed.";
                return result;
            }
            (void)resolver;
            result.owners = unlock->Query(path, result.error);
            return result;
        };
    }
    if (!query_.Start(unlock_path_, std::move(function))) {
        unlock_error_ = L"Lock query failed.";
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    SetTimer(hwnd_, 8, 50, nullptr);
}

void MainWindow::RevealPath(const std::wstring& path) {
    if (!path.empty()) ShellExecuteW(hwnd_, L"open", L"explorer.exe", (L"/select,\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

void MainWindow::RevealSelectedProcess() {
    if (selected_owner_ < 0 || selected_owner_ >= static_cast<int>(lock_owners_.size())) return;
    const auto& path = lock_owners_[selected_owner_].process.exe_path;
    RevealPath(path);
}

void MainWindow::TerminateSelectedProcess() {
    if (selected_owner_ < 0 || selected_owner_ >= static_cast<int>(lock_owners_.size())) return;
    const auto owner = lock_owners_[selected_owner_];
    const auto& strings = Texts();
    const std::wstring prompt = std::wstring(strings.terminate_question) + L" " + owner.process.name + L" (PID " + std::to_wstring(owner.process.pid) + L")?\n\n" + strings.unsaved_warning;
    if (MessageBoxW(hwnd_, prompt.c_str(), strings.terminate_title, MB_ICONWARNING | MB_OKCANCEL | MB_DEFBUTTON2) != IDOK) return;
    std::wstring error;
    if (!PrivilegeHelper::Terminate(owner.process.pid, &owner.process.start_time, error)) MessageBoxW(hwnd_, error.c_str(), L"Peek", MB_ICONERROR);
    QueryUnlock(unlock_path_);
}

void MainWindow::ToggleFocus() {
    if (!focus_) return;
    if (focus_->Active()) { focus_->Stop(); KillTimer(hwnd_, 7); overlay_.Hide(); }
    else { has_focus_snapshot_ = false;
        { std::lock_guard lock(pending_focus_mutex_); pending_focus_.reset(); }
        focus_->Start(); SetTimer(hwnd_, 7, 50, nullptr); }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::UpdateFonts(UINT dpi) {
    if (font_) DeleteObject(font_); if (font_bold_) DeleteObject(font_bold_);
    LOGFONTW log{}; log.lfHeight = -S(14, dpi); log.lfQuality = CLEARTYPE_QUALITY; lstrcpyW(log.lfFaceName, L"Segoe UI");
    font_ = CreateFontIndirectW(&log); log.lfWeight = FW_SEMIBOLD; font_bold_ = CreateFontIndirectW(&log);
}

std::wstring MainWindow::FormatTime(const std::chrono::system_clock::time_point& time) {
    const std::time_t raw = std::chrono::system_clock::to_time_t(time); std::tm local{}; localtime_s(&local, &raw);
    wchar_t text[16]{}; wcsftime(text, std::size(text), L"%H:%M:%S", &local); return text;
}

std::wstring MainWindow::KindLabel(GhostKind kind) const {
    const auto& strings = Texts();
    switch (kind) {
        case GhostKind::ProcessStarted: return strings.started; case GhostKind::ProcessExited: return strings.exited;
        case GhostKind::WindowCreated: return strings.window_created; case GhostKind::WindowShown: return strings.shown;
        case GhostKind::WindowHidden: return strings.hidden; case GhostKind::WindowDestroyed: return strings.destroyed;
    }
    return {};
}

std::wstring MainWindow::LocalizeUnlockError(const std::wstring& error) const {
    if (language_ == Language::English || error.empty()) return error;
    const auto suffix = [&](const wchar_t* prefix) {
        const std::size_t length = wcslen(prefix);
        return error.size() > length ? error.substr(length) : std::wstring{};
    };
    if (error.starts_with(L"Restart Manager session failed:")) return L"无法启动重启管理器会话：" + suffix(L"Restart Manager session failed:");
    if (error.starts_with(L"The file could not be registered:")) return L"无法登记该文件：" + suffix(L"The file could not be registered:");
    if (error.starts_with(L"Lock query failed:")) return L"查询占用进程失败：" + suffix(L"Lock query failed:");
    if (error == L"Choose or drop a file first.") return L"请先选择或拖入文件。";
    if (error == L"Lock query failed.") return L"查询占用进程失败。";
    return error;
}

std::wstring MainWindow::Elide(const std::wstring& text, std::size_t max) {
    if (text.size() <= max) return text; if (max < 2) return text.substr(0, max); return text.substr(0, max - 1) + L"…";
}

} // namespace peek
