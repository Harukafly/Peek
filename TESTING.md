# Windows acceptance test

## Release staging

On Windows, update CMake and resource versions, build Release, and write bilingual notes in `releases/vX.Y.Z.md`. Preview images remain historical samples unless regenerated. Stage in two steps from a clean checkout with WinGet installed.

Trial, read-only:

```powershell
pwsh -File scripts/prepare-release.ps1 -Exe build/release/bin/Release/Peek.exe
```

The trial checks that the EXE is PE x64, runs smoke and single-instance tests, and prints ProductVersion, SHA-256, byte length, and KiB size. It does not write README, docs, notes, Scoop, dist, or WinGet manifests.

Formal staging requires the actual UTC release date:

```powershell
pwsh -File scripts/prepare-release.ps1 -Exe build/release/bin/Release/Peek.exe -ReleaseDate yyyy-MM-dd
```

Formal staging preflights the text updates, validates the four WinGet manifests in a temporary directory, then writes the release files. The Scoop bucket version is written last. Review the generated diff and binary hash before pushing. Tag the reviewed commit only. The tag workflow builds source, tests both binaries, publishes the tested dist bytes and checks the downloaded package against both manifests. Check Pages and Scoop after deployment. WinGet submission remains a separate authenticated step; Microsoft controls approval.

Run all commands from a normal, unelevated PowerShell window first. Repeat protected-process checks elevated only when intentionally testing access boundaries.

## Automated tests

Automated tests now include `scripts/ci-smoke.ps1` with `Peek.exe --self-test`, `scripts/test-single-instance.ps1`, `PeekUnlockQueryTest`, and `PeekUiCoverageTest`.

```powershell
./scripts/ci-smoke.ps1 -Exe ./build/release/bin/Release/Peek.exe
./scripts/test-single-instance.ps1 -Exe ./build/release/bin/Release/Peek.exe
cmake --build build/release --config Release --target PeekUnlockQueryTest --parallel
./build/release/bin/Release/PeekUnlockQueryTest.exe
cmake --build build/release --config Release --target PeekUiCoverageTest --parallel
./build/release/bin/Release/PeekUiCoverageTest.exe
```

`scripts/test-windows.ps1` still launches Peek, checks that it stays alive, creates a short PowerShell process, and creates a temporary file lock for the manual Unlock step.

```powershell
./scripts/test-windows.ps1 -Exe ./build/release/bin/Release/Peek.exe
```

Real tray visibility, desktop hotkeys, Explorer menu visibility, and the manual checklist still need a person.

## Release checks (1.0.0 and later)

- Build previews in a separate directory: `cmake -S . -B build/preview -A x64 -DPEEK_PREVIEWS=ON`, then `cmake --build build/preview --config Release`. From the repository root run `build/preview/bin/Release/Peek.exe`, then `python scripts/generate-doc-assets.py` and `python scripts/record-demo.py` (Pillow and imageio-ffmpeg). Never distribute the preview build.
- Check all three panels in both languages, GIF and MP4. Verify paths, contrast and divider clearance.
- Test Ghost scroll, pause, resume and clear. Freeze Focus with Space, copy with Ctrl+C, minimize while inspecting and verify the highlight disappears.
- Test both hotkey pairs, Explorer file integration on/off, and scrolling five owners without acting on a hidden selection.
- Compare the downloaded Release hash to SHA256SUMS.txt, Scoop and WinGet. Run `scoop update`, then `scoop install peek` or `scoop update peek` with the project bucket configured. Check `scoop prefix peek` and the installed file version. Check WinGet independently after ingestion.

## Historical Scoop package smoke test (0.1.0)

The self-hosted `bucket/peek.json` manifest was tested on 2026-08-14 in an isolated Scoop environment:

- Added `https://github.com/HaBaDEDE/Peek` as the `peek` bucket.
- Installed `peek` version `0.1.0` from its versioned GitHub Release URL.
- Verified Scoop's SHA-256 check and the installed executable hash.
- Launched the installed executable and confirmed that the process remained alive.
- Uninstalled the package and verified removal of the shortcut and current-version link.

The isolated Scoop environment and test shortcut were removed after the test.

## Manual acceptance checklist

1. **Tray** — launch Peek, close the main window, and verify the tray icon remains. Double-click it and verify the window returns.
2. **Ghost hotkey** — run `powershell -NoProfile -Command "exit"`, press `Ctrl+Shift+G`, and verify the newest card identifies PowerShell with a short lifetime and a parent process.
3. **Window Ghost** — open and close Notepad quickly; verify create/show/hide/destroy records appear without turning the UI into a scrolling log.
4. **Unlock picker** — while the test script holds its temporary file open, choose that file in Unlock and verify `powershell.exe` is reported. Release the lock and refresh; verify it disappears.
5. **Unlock drag/drop** — repeat by dropping the file on the window.
6. **Focus Win32** — inspect Notepad edit area and verify HWND, class, title, rectangle and owning process.
7. **Focus Explorer** — inspect the Explorer address bar and file list; verify UIA Name/ControlType/AutomationId when the provider exposes them.
8. **Focus Chromium** — inspect a Chromium tab, address bar and page control; verify the highlight tracks and UIA failures remain nonfatal.
9. **Exit** — use the tray Exit command and confirm the process and hooks are removed.
10. **Language** — use the top-right `中文 / EN` button to switch both ways, verify the current page repaints immediately, then restart Peek and verify the selected language is remembered. Repeat from the tray Language submenu.

Record working set after 30 seconds idle with:

```powershell
Get-Process Peek | Select-Object Id, WorkingSet64, PrivateMemorySize64, CPU
```

## UI coverage test

This target is excluded from the normal Release build.

```powershell
cmake --build build/release --config Release --target PeekUiCoverageTest --parallel
./build/release/bin/Release/PeekUiCoverageTest.exe
```

The test build replaces only the hotkey register, hotkey unregister, tray notify, and hotkey-failure message box calls. It records the requested hotkey id, key, modifiers, and result, including the alternate combination and a failed bind that rolls back. It does not register real hotkeys or add a real tray icon. Shell menu registration uses a hive inside an exclusive temporary directory and does not notify Explorer. The test process and its file-mode child each redirect `HKEY_CURRENT_USER` to their own hive.

Automated checks cover hotkey mapping and dispatch, tray restore messages, tab clicks, language strings and commands, shell command text, command-key removal, and file-mode path and close. The Focus hotkey check only verifies that the message switches to the Focus tab. It does not start or stop the inspector.

## Manual checks not covered by CI

1. The real tray icon is visible, left-click and double-click restore the window, and right-click opens the tray menu.
2. `Ctrl+Shift+G` / `Ctrl+Shift+F` and `Ctrl+Alt+G` / `Ctrl+Alt+F` work on the desktop, and a conflicting registration reports that the hotkey is unavailable.
3. Explorer shows **Peek · Unlock** after the shell menu is enabled, the command opens file mode, and disabling the menu removes the entry.
4. File-mode **Peek · Unlock** from Explorer does not add a tray icon, and closing that window exits the file-mode process.
