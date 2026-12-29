#include "ui/main_window.h"
#include <fstream>

namespace peek {
int RenderSamples() {
    EventStore events;
    ProcessResolver resolver;
    UnlockService unlock(resolver);
    IconCache icons;
    MainWindow ui(events, unlock, icons);
    ui.hwnd_ = CreateWindowW(L"STATIC", L"", WS_POPUP, 0,0,630,810,
                             nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    ui.dpi_ = 144;
    ui.UpdateFonts(144);
    ui.HandleMessage(WM_SETTINGCHANGE,0,0);
    GhostEvent event{};
    event.timestamp = std::chrono::system_clock::from_time_t(1700000000);
    event.process = {6124,2000,L"notepad.exe",LR"(C:\Windows\System32\notepad.exe)"};
    event.process.parent_name = L"explorer.exe";
    events.Add(event);
    event.timestamp += std::chrono::seconds(5);
    event.process = {4216, 2000, L"powershell.exe", LR"(C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe)"};
    event.process.parent_name = L"explorer.exe";
    events.Add(event);
    event.process = {5020,4216,L"cmd.exe",LR"(C:\Windows\System32\cmd.exe)"};
    event.process.parent_name = L"powershell.exe";
    event.timestamp += std::chrono::milliseconds(10);
    events.Add(event);
    event.timestamp += std::chrono::milliseconds(370);
    event.kind = GhostKind::ProcessExited;
    events.Add(event);
    ui.unlock_path_ = LR"(C:\Demo\notes.txt)";
    ProcessInfo editor{6124,2000,L"notepad.exe",LR"(C:\Windows\System32\notepad.exe)"};
    ui.lock_owners_.push_back({editor,L"Notepad"});
    ui.selected_owner_ = 0;
    ui.has_focus_snapshot_ = true;
    ui.focus_snapshot_.process = editor;
    ui.focus_snapshot_.window = {reinterpret_cast<HWND>(0x30124),6124,L"Edit",L"notes.txt",{80,120,720,540}};
    ui.focus_snapshot_.automation = {true,L"15",L"Edit",L"Text editor",L"Hello, Peek!",{80,120,720,540}};
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER),630,-810,1,32,BI_RGB};
    auto dc = CreateCompatibleDC(nullptr);
    void* bits{};
    auto bitmap = CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    if (!ui.hwnd_ || !dc || !bitmap) return 1;
    auto old = SelectObject(dc,bitmap);
    for (int i=0; i<6; ++i) {
        ui.language_ = i<3 ? Language::English : Language::ChineseSimplified;
        ui.tab_ = static_cast<MainWindow::Tab>(i%3);
        if (i%3 == 0) {
            ui.history_ = events.Snapshot();
            ui.expanded_event_ = ui.history_.front().sequence;
            ui.history_.erase(ui.history_.begin()+1);
        }
        ui.Paint(dc);
        GdiFlush();
        std::ofstream out("build/sample"+std::to_string(i)+".raw",std::ios::binary);
        if (!out.write(static_cast<char*>(bits),630*810*4)) return 2;
    }
    SelectObject(dc,old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    DestroyWindow(ui.hwnd_);
    return 0;
}
}
