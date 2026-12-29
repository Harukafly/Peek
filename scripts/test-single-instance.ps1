[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$Exe)

$ErrorActionPreference = "Stop"
$exePath = (Resolve-Path $Exe).Path
$started = New-Object System.Collections.Generic.List[System.Diagnostics.Process]
$workDir = Join-Path $env:TEMP ("Peek-single-instance-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $workDir | Out-Null
$heldMutex = [IntPtr]::Zero

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class PeekNative {
    public const uint Synchronize = 0x00100000;
    public const uint WmNull = 0;
    public const uint SmtoAbortIfHung = 0x0002;
    private delegate bool EnumProc(IntPtr hwnd, IntPtr lparam);
    private static readonly EnumProc Callback = OnWindow;
    private static IntPtr found;
    private static int matches;
    private static uint expectedPid;
    [DllImport("user32.dll")] private static extern bool EnumWindows(EnumProc callback, IntPtr lparam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetClassName(IntPtr hwnd, StringBuilder name, int max);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr GetProp(IntPtr hwnd, string name);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hwnd, int command);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint message, IntPtr wparam, IntPtr lparam);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageTimeout(IntPtr hwnd, uint message, IntPtr wparam, IntPtr lparam, uint flags, uint timeout, out IntPtr result);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] public static extern IntPtr CreateMutex(IntPtr attributes, bool initialOwner, string name);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] public static extern IntPtr OpenMutex(uint access, bool inherit, string name);
    [DllImport("kernel32.dll", SetLastError = true)] public static extern bool CloseHandle(IntPtr handle);

    private static bool OnWindow(IntPtr hwnd, IntPtr lparam) {
        var name = new StringBuilder(64);
        GetClassName(hwnd, name, name.Capacity);
        if (name.ToString() != "Peek.MainWindow") return true;
        if (GetProp(hwnd, "Peek.NormalMainWindow") == IntPtr.Zero) return true;
        uint pid;
        GetWindowThreadProcessId(hwnd, out pid);
        if (expectedPid != 0 && pid != expectedPid) return true;
        matches++;
        found = matches == 1 ? hwnd : IntPtr.Zero;
        return true;
    }

    public static IntPtr FindNormalWindow(uint pid) {
        found = IntPtr.Zero;
        matches = 0;
        expectedPid = pid;
        EnumWindows(Callback, IntPtr.Zero);
        if (matches == 1 && IsWindow(found)) return found;
        return IntPtr.Zero;
    }

    public static bool WindowBelongsTo(IntPtr hwnd, uint pid) {
        uint actual;
        GetWindowThreadProcessId(hwnd, out actual);
        return actual == pid;
    }

    public static bool WindowResponds(IntPtr hwnd) {
        IntPtr result;
        return SendMessageTimeout(hwnd, WmNull, IntPtr.Zero, IntPtr.Zero, SmtoAbortIfHung, 1000, out result) != IntPtr.Zero;
    }
}
"@

function ConvertTo-PeekArgumentList {
    param([string[]]$PeekArgs)
    $quoted = foreach ($arg in $PeekArgs) {
        if ($arg.StartsWith("--")) { $arg } else { '"' + ($arg -replace '"','\"') + '"' }
    }
    return @($quoted)
}

function Start-Peek {
    param([string[]]$PeekArgs)
    if ($PeekArgs -and $PeekArgs.Count -gt 0) {
        $process = Start-Process -FilePath $exePath -ArgumentList (ConvertTo-PeekArgumentList $PeekArgs) -PassThru
    } else {
        $process = Start-Process -FilePath $exePath -PassThru
    }
    $started.Add($process)
    return $process
}

function Stop-OwnedProcess {
    param($Process, [string]$Label)
    if (-not $Process) { return }
    try {
        if (-not $Process.HasExited) {
            try { $Process.Kill() } catch { }
            if (-not $Process.WaitForExit(5000)) { throw "$Label did not exit after owned cleanup." }
        }
    } catch {
        if (-not $Process.HasExited) { throw }
    }
}

function Get-NormalPeekWindow {
    param([uint32]$ProcessId = 0)
    return [PeekNative]::FindNormalWindow($ProcessId)
}

function Wait-Until {
    param([scriptblock]$Ready, [int]$TimeoutMs, [string]$Label)
    $deadline = [datetime]::UtcNow.AddMilliseconds($TimeoutMs)
    while ([datetime]::UtcNow -lt $deadline) {
        if (& $Ready) { return }
        Start-Sleep -Milliseconds 50
    }
    throw "$Label was not reached within $TimeoutMs ms."
}

function Wait-ReadyNormalWindow {
    param($Process, [int]$TimeoutMs, [string]$Label)
    $pidValue = [uint32]$Process.Id
    Wait-Until {
        if ($Process.HasExited) { throw "$Label process exited with code $($Process.ExitCode)." }
        $hwnd = Get-NormalPeekWindow -ProcessId $pidValue
        if ($hwnd -eq [IntPtr]::Zero) { return $false }
        if (-not [PeekNative]::WindowBelongsTo($hwnd, $pidValue)) { return $false }
        if ([PeekNative]::GetProp($hwnd, "Peek.NormalMainWindow") -eq [IntPtr]::Zero) { return $false }
        if (-not [PeekNative]::IsWindowVisible($hwnd)) { return $false }
        return [PeekNative]::WindowResponds($hwnd)
    } $TimeoutMs $Label
    $hwnd = Get-NormalPeekWindow -ProcessId $pidValue
    if ($hwnd -eq [IntPtr]::Zero) { throw "$Label lost its normal window after becoming ready." }
    return $hwnd
}

function Send-ExitCommand {
    param($Process, [string]$Label)
    $hwnd = Get-NormalPeekWindow -ProcessId ([uint32]$Process.Id)
    if ($hwnd -eq [IntPtr]::Zero) { throw "$Label has no normal window for exit." }
    if (-not [PeekNative]::WindowBelongsTo($hwnd, [uint32]$Process.Id)) { throw "$Label window PID mismatch before exit." }
    if (-not [PeekNative]::PostMessage($hwnd, 0x0111, [IntPtr]1002, [IntPtr]::Zero)) { throw "$Label PostMessage exit failed." }
}

function Wait-AliveCount {
    param($Processes, [int]$Expected, [int]$TimeoutMs, [string]$Label)
    $deadline = [datetime]::UtcNow.AddMilliseconds($TimeoutMs)
    while ([datetime]::UtcNow -lt $deadline) {
        $alive = @($Processes | Where-Object { -not $_.HasExited })
        if ($alive.Count -eq $Expected) { return $alive }
        Start-Sleep -Milliseconds 50
    }
    $alive = @($Processes | Where-Object { -not $_.HasExited })
    throw "$Label left $($alive.Count) processes alive, expected $Expected."
}

function Assert-Alive($Process, [string]$Label) {
    if ($Process.HasExited) { throw "$Label exited with code $($Process.ExitCode)." }
}

function Assert-Exited($Process, [string]$Label, [int]$TimeoutMs, [int]$Code = 0) {
    if (-not $Process.WaitForExit($TimeoutMs)) { throw "$Label did not exit within $TimeoutMs ms." }
    if ($Process.ExitCode -ne $Code) { throw "$Label exited with code $($Process.ExitCode), expected $Code." }
}

function Assert-LosersExitedZero {
    param($Processes, $Survivor, [string]$Label)
    foreach ($process in $Processes) {
        if ($process.Id -eq $Survivor.Id) { continue }
        Assert-Exited $process "$Label loser $($process.Id)" 10000 0
    }
}

function Assert-StableSingleInstance {
    param($Process, [string]$Label)
    Start-Sleep -Milliseconds 1000
    Assert-Alive $Process "$Label after stable period"
    $null = Wait-ReadyNormalWindow $Process 5000 "$Label window after stable period"
}

try {
    $existing = @(Get-Process -Name Peek -ErrorAction SilentlyContinue)
    if ($existing.Count -gt 0) {
        throw "An existing Peek process is already running. Use an isolated Windows session with no Peek.exe instance."
    }

    $heldMutex = [PeekNative]::CreateMutex([IntPtr]::Zero, $false, "Local\Peek.NormalLaunch")
    if ($heldMutex -eq [IntPtr]::Zero) { throw "Test could not create Local\Peek.NormalLaunch." }
    $candidate = Start-Peek
    $observeUntil = [datetime]::UtcNow.AddMilliseconds(1500)
    while ([datetime]::UtcNow -lt $observeUntil) {
        Assert-Alive $candidate "Candidate while test holds the normal-launch mutex"
        if ((Get-NormalPeekWindow -ProcessId ([uint32]$candidate.Id)) -ne [IntPtr]::Zero) {
            throw "Candidate created a normal window while the test still held the mutex."
        }
        $probe = [PeekNative]::OpenMutex([PeekNative]::Synchronize, $false, "Local\Peek.NormalLaunch")
        if ($probe -eq [IntPtr]::Zero) { throw "Named mutex disappeared while the test handle was held." }
        [void][PeekNative]::CloseHandle($probe)
        Start-Sleep -Milliseconds 50
    }
    if (-not [PeekNative]::CloseHandle($heldMutex)) { throw "Test could not release the held mutex handle." }
    $heldMutex = [IntPtr]::Zero
    $null = Wait-ReadyNormalWindow $candidate 15000 "Candidate takeover after mutex release"
    Assert-Alive $candidate "Candidate after takeover"
    $first = $candidate

    $second = Start-Peek
    Assert-Exited $second "Second ordinary launch" 10000 0
    Assert-Alive $first "First ordinary launch after duplicate"
    Assert-StableSingleInstance $first "Ordinary instance after duplicate"

    $unlockFile = Join-Path $workDir "unlock.txt"
    Set-Content -Path $unlockFile -Value "unlock" -Encoding ascii
    $unlock = Start-Peek -PeekArgs @('--unlock', $unlockFile)
    Wait-Until {
        $unlock.Refresh()
        $unlock.HasExited -or $unlock.MainWindowHandle -ne [IntPtr]::Zero
    } 10000 "Unlock window beside ordinary instance"
    Assert-Alive $unlock "Unlock launch beside ordinary instance"
    if ($unlock.MainWindowHandle -eq [IntPtr]::Zero) { throw "Unlock launch did not create a window." }
    if (-not [PeekNative]::WindowBelongsTo($unlock.MainWindowHandle, [uint32]$unlock.Id)) { throw "Unlock window PID mismatch." }
    Assert-Alive $first "Ordinary instance beside unlock"
    if ((Get-NormalPeekWindow -ProcessId ([uint32]$first.Id)) -eq [IntPtr]::Zero) { throw "Unlock launch replaced or hid the ordinary window marker." }

    $report = Join-Path $workDir "selftest.txt"
    $selfTest = Start-Peek -PeekArgs @('--self-test', $report)
    Assert-Exited $selfTest "Self-test beside ordinary instance" 45000 0
    if (-not (Test-Path -LiteralPath $report)) { throw "Self-test did not write a report." }
    $reportText = Get-Content -LiteralPath $report -Raw
    if ($reportText -notmatch '(?m)^Result: PASS\r?$') { throw "Self-test report did not contain Result: PASS." }
    Assert-Alive $first "Ordinary instance beside self-test"

    $malformed = Start-Peek -PeekArgs @('--unlock')
    Assert-Exited $malformed "Malformed unlock treated as ordinary duplicate" 10000 0
    Assert-Alive $first "Ordinary instance after malformed unlock"

    $hwnd = Wait-ReadyNormalWindow $first 5000 "Window before hide"
    [void][PeekNative]::ShowWindow($hwnd, 0)
    Wait-Until { -not [PeekNative]::IsWindowVisible($hwnd) } 5000 "Hidden normal window"
    $fromHide = Start-Peek
    Assert-Exited $fromHide "Launch against hidden window" 10000 0
    Assert-Alive $first "Ordinary instance after hidden restore request"
    Wait-Until {
        $current = Get-NormalPeekWindow -ProcessId ([uint32]$first.Id)
        $current -eq $hwnd -and [PeekNative]::IsWindowVisible($hwnd) -and -not [PeekNative]::IsIconic($hwnd) -and [PeekNative]::WindowResponds($hwnd)
    } 5000 "Restored hidden window"

    [void][PeekNative]::ShowWindow($hwnd, 6)
    Wait-Until { [PeekNative]::IsIconic($hwnd) } 5000 "Minimized normal window"
    $fromMin = Start-Peek
    Assert-Exited $fromMin "Launch against minimized window" 10000 0
    Assert-Alive $first "Ordinary instance after minimize restore request"
    Wait-Until {
        -not [PeekNative]::IsIconic($hwnd) -and [PeekNative]::IsWindowVisible($hwnd) -and [PeekNative]::WindowResponds($hwnd)
    } 5000 "Restored minimized window"

    Stop-OwnedProcess $unlock "Unlock process"
    Send-ExitCommand $first "Normal tray exit"
    Assert-Exited $first "Normal tray exit" 15000 0
    Wait-Until { (Get-NormalPeekWindow) -eq [IntPtr]::Zero } 5000 "Normal window gone after exit"

    $relaunch = Start-Peek
    $null = Wait-ReadyNormalWindow $relaunch 15000 "Ordinary launch immediately after normal exit"
    Assert-Alive $relaunch "Ordinary launch immediately after normal exit"

    Send-ExitCommand $relaunch "Normal exit before immediate relaunch"
    Assert-Exited $relaunch "Normal exit before immediate relaunch" 15000 0
    $replacement = Start-Peek
    $null = Wait-ReadyNormalWindow $replacement 15000 "Immediate relaunch after confirmed normal exit"
    Assert-Alive $replacement "Immediate relaunch after confirmed normal exit"
    Stop-OwnedProcess $replacement "Replacement instance"
    Wait-Until { (Get-NormalPeekWindow) -eq [IntPtr]::Zero } 5000 "Normal window gone after replacement cleanup"

    for ($round = 1; $round -le 5; $round++) {
        $racers = @(Start-Peek; Start-Peek; Start-Peek)
        $alive = @(Wait-AliveCount $racers 1 20000 "Cold-start race round $round")
        Assert-LosersExitedZero $racers $alive[0] "Cold-start race round $round"
        $null = Wait-ReadyNormalWindow $alive[0] 10000 "Cold-start race round $round window"
        Assert-StableSingleInstance $alive[0] "Cold-start race round $round"
        Stop-OwnedProcess $alive[0] "Cold-start race round $round survivor"
        Wait-Until { (Get-NormalPeekWindow) -eq [IntPtr]::Zero } 10000 "Cold-start race round $round cleanup"
    }

    Write-Host "Single-instance checks passed."
}
finally {
    if ($heldMutex -ne [IntPtr]::Zero) {
        [void][PeekNative]::CloseHandle($heldMutex)
        $heldMutex = [IntPtr]::Zero
    }
    foreach ($process in $started) {
        try {
            if ($process -and -not $process.HasExited) {
                try { $process.Kill() } catch { }
                try { $process.WaitForExit(5000) | Out-Null } catch { }
            }
        } catch { }
    }
    try {
        if (Test-Path -LiteralPath $workDir) {
            Remove-Item -LiteralPath $workDir -Recurse -Force
        }
    } catch { }
}
