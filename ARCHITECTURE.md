# Peek architecture

## Product boundary

Peek is a question-and-answer utility, not a general task manager or log viewer. Data is bounded in memory, primary actions fit in one window, and every module reuses the same process/window models.

## Components

| Component | Responsibility | Windows API |
| --- | --- | --- |
| `ProcessResolver` | Resolve PID to name, image path, command line, parent and icon source | Toolhelp, `OpenProcess`, `QueryFullProcessImageName`, WMI fallback |
| `EventStore` | Thread-safe bounded event history and process start/stop correlation | Standard C++ only |
| `GhostMonitor` | Capture process lifecycle and desktop window events | WMI `Win32_ProcessStartTrace` / `StopTrace`, `SetWinEventHook` |
| `UnlockService` | Find processes registered as users of a selected file | Restart Manager |
| `FocusInspector` | Inspect the pointer target and UIA element | `WindowFromPoint`, UI Automation |
| `IconCache` | Cache small process icons by executable path | Shell image extraction |
| `PrivilegeHelper` | Centralize access checks and safe process actions | process tokens, `TerminateProcess` |
| `MainWindow` | Tray, hotkeys, cards, tabs and shared process details | Win32, GDI, DWM |
| `OverlayWindow` | Non-activating inspection highlight | layered topmost Win32 window |

## Launch

A normal launch takes a named mutex. If another normal instance already holds it, the new process looks for the unique marked normal window and tries to restore it. Restore is best effort: Peek asks Windows to show or restore the window and to activate it, and foreground activation is not guaranteed. `--unlock` and `--self-test` remain separate entry points and do not take the normal-launch mutex.

## Event flow

Ghost owns two capture sources. WMI callbacks enqueue process start/stop records. WinEvent callbacks immediately snapshot title, rectangle and PID because the originating window may already be gone. `EventStore` merges a stop event with a matching start event to compute lifetime and retains the newest 100 records. UI refresh is posted to the main window so capture threads never paint or block on presentation.

## Reliability choices

### Ghost

Ghost prefers WMI trace events without synchronous command-line queries. If WMI cannot start, or if tracing stops after it has started, Ghost falls back to snapshot polling. It probes SystemBasicProcessInformation at runtime (48 ms wait; PID, sequence, parent, name) and falls back to EnumProcesses (85 ms wait) on older systems. Scheduling and enrichment add latency. Very short headless processes can still be missed. Independent WinEvent hooks retain up to 512 top-level window records for late destroy callbacks.

### Unlock

Restart Manager is used because Windows maintains the affected-application relationship and returns stable process identity (`PID` plus process start time). The first version intentionally omits remote handle closure and calls neither `RmShutdown` nor native handle-duplication APIs. Termination is an explicit, confirmed action. Before `TerminateProcess`, Peek checks process identity against the recorded start time. A missing or zero start time refuses termination. A mismatched start time also refuses. This check is identity only.

### Focus

Win32 supplies the HWND/class/title/process boundary. UI Automation supplies framework-neutral control metadata for Win32, Chromium and other accessibility providers. UIA calls run on the inspection worker thread, and unavailable/transient elements fail soft.

## Threading

- UI/tray/hotkeys: primary STA thread.
- WMI process watcher: dedicated MTA worker with a blocking notification enumerator.
- Unlock query: background worker; the UI polls completion.
- Focus sampling/UIA: dedicated MTA worker, activated only during inspect mode.
- WinEvent callbacks: system callback threads; snapshot and enqueue only.

Shared state uses short mutex sections. Shutdown signals the Ghost workers, removes WinEvent hooks and joins the monitoring threads. The WMI worker releases its COM objects after enumeration returns. An unfinished Unlock query is detached, so shutdown does not wait for that query.

## Resource and security posture

- No background timer while idle except active Focus sampling.
- Exactly 100 Ghost records by default.
- Icons are lazily loaded and bounded.
- No automatic elevation and no debug privilege enablement.
- Protected/elevated processes may expose partial information.
- No captured process, file, window or UI Automation data is persisted. Only the selected UI language and close-button behavior are stored for the current Windows user.

## Official references

- [Restart Manager functions](https://learn.microsoft.com/windows/win32/rstmgr/functions)
- [RmGetList](https://learn.microsoft.com/windows/win32/api/restartmanager/nf-restartmanager-rmgetlist)
- [SetWinEventHook](https://learn.microsoft.com/windows/win32/api/winuser/nf-winuser-setwineventhook)
- [Win32_ProcessStartTrace](https://learn.microsoft.com/previous-versions/windows/desktop/krnlprov/win32-processstarttrace)
- [UI Automation ElementFromPoint](https://learn.microsoft.com/windows/win32/api/uiautomationclient/nf-uiautomationclient-iuiautomation-elementfrompoint)
