# win-pictures.ps1 - what a user sees installing finterm on Windows, as pictures.
#
#   win-pictures.ps1 -Installer <setup.exe> -Out <folder>
#
# The installer is started as a user starts it - by itself, no arguments (the
# checks pass --verbose, which a double-click never does) - and the screen is
# recorded about twice a second through three passes:
#   1  a first install: Welcome, Next, Installing, Finished, Finish, and
#      finterm's first start;
#   2  the installer again, over that copy, with finterm still open: what an
#      update shows while it closes finterm and removes the installed copy;
#   3  Uninstall as Settings > Apps starts it (the command the Apps entry
#      names), finterm open again: its question, its progress, its last word.
# Frames that repeat the one before are dropped; each file is named by its
# pass and the seconds since the start (1-welcome-002.4.png), so the strip
# also says how long each window took to appear and whether anything came
# and went.
#
# For a person to look at; no check can judge it. Not a check itself: it says
# what it could not do and goes on. Windows PowerShell 5.1, ASCII only.
# Run last in the job: it installs into the runner's own profile and removes
# it again.
param(
    [Parameter(Mandatory = $true)][string]$Installer,
    [Parameter(Mandatory = $true)][string]$Out
)

$ErrorActionPreference = "Continue"
Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type -Namespace Fin -Name Win -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool SetForegroundWindow(System.IntPtr h);
'@

New-Item -ItemType Directory -Force -Path $Out | Out-Null
$clock = [Diagnostics.Stopwatch]::StartNew()
$script:last = ""
$script:kept = 0

# One frame of the whole screen, kept unless it is the same as the one before.
function Frame([string]$phase) {
    try {
        $b = [Windows.Forms.Screen]::PrimaryScreen.Bounds
        $bmp = New-Object Drawing.Bitmap $b.Width, $b.Height
        $g = [Drawing.Graphics]::FromImage($bmp)
        $g.CopyFromScreen($b.Left, $b.Top, 0, 0, $bmp.Size)
        $ms = New-Object IO.MemoryStream
        $bmp.Save($ms, [Drawing.Imaging.ImageFormat]::Png)
        $g.Dispose(); $bmp.Dispose()
        $bytes = $ms.ToArray()
        $hash = [BitConverter]::ToString([Security.Cryptography.MD5]::Create().ComputeHash($bytes))
        if ($hash -ne $script:last) {
            $script:last = $hash
            $name = "{0}-{1:000.0}.png" -f $phase, $clock.Elapsed.TotalSeconds
            [IO.File]::WriteAllBytes((Join-Path $Out $name), $bytes)
            $script:kept++
        }
    } catch {
        Write-Host "no frame ($phase): $($_.Exception.Message)"
    }
}

# Record for $seconds (or until $until says so), a frame every 400 ms.
function Watch([string]$phase, [int]$seconds, [scriptblock]$until = $null) {
    $end = $clock.Elapsed.TotalSeconds + $seconds
    while ($clock.Elapsed.TotalSeconds -lt $end) {
        Frame $phase
        if ($until -and (& $until)) { Frame $phase; return $true }
        Start-Sleep -Milliseconds 400
    }
    return $false
}

# The window of a process whose name starts with $name ("" when it has none yet).
function WindowOf([string]$name) {
    Get-Process -ErrorAction SilentlyContinue |
        Where-Object { $_.ProcessName -like "$name*" -and $_.MainWindowHandle -ne 0 } | Select-Object -First 1
}

# Bring that window to the front and type $keys into it (SendKeys notation).
function Press([string]$name, [string]$keys, [string]$what) {
    $w = WindowOf $name
    if (-not $w) { Write-Host "could not $what`: no window of $name*"; return $false }
    [void][Fin.Win]::SetForegroundWindow($w.MainWindowHandle)
    Start-Sleep -Milliseconds 400
    [Windows.Forms.SendKeys]::SendWait($keys)
    Write-Host ("{0,6:0.0} s  {1} ({2})" -f $clock.Elapsed.TotalSeconds, $what, $keys)
    return $true
}

$setup = [IO.Path]::GetFileNameWithoutExtension($Installer)
$pu = Join-Path $env:LOCALAPPDATA "Programs\finterm"
$exe = Join-Path $pu "finterm.exe"
$tool = Join-Path $pu "FintermMaintenanceTool.exe"
if (Test-Path $exe) { Write-Host "a finterm is already installed in $pu - no pictures taken"; exit 0 }

function Said([string]$what) { Write-Host ("{0,6:0.0} s  {1}" -f $clock.Elapsed.TotalSeconds, $what) }

# The wizard from its start to finterm's first window. $pass: "1" or "2".
# $over: an installed copy is there (pass 2) - the install is done when its
# uninstaller has gone and come back, not when one merely exists.
function Wizard([string]$pass, [bool]$over) {
    Said "pass $pass`: starting $Installer"
    Start-Process -FilePath $Installer
    if (Watch "$pass-welcome" 30 { [bool](WindowOf $setup) }) { Said "the wizard's window is up" }
    else { Said "the wizard's window did not appear in 30 s" }
    [void](Watch "$pass-welcome" 4)

    # Next (Alt+N; Enter where that did nothing). The Ready page goes on by itself.
    [void](Press $setup "%n" "Next")
    Start-Sleep -Milliseconds 800
    Frame "$pass-installing"
    $script:gone = -not $over
    $done = {
        if (-not (Test-Path $tool)) { $script:gone = $true }
        $script:gone -and (Test-Path $tool)
    }
    if (-not (Watch "$pass-installing" 6 $done)) {
        if (-not $over -and -not (Get-ChildItem $pu -ErrorAction SilentlyContinue)) {
            [void](Press $setup "{ENTER}" "Next, by Enter")
        }
        # Until the new uninstaller is written (the last thing an install does): eight minutes at most.
        $ok = Watch "$pass-installing" 480 $done
        Said "installed: $ok"
    } else { Said "installed: True" }
    [void](Watch "$pass-finished" 6)

    # Finish ("Run finterm now" is ticked): finterm's first start.
    [void](Press $setup "%f" "Finish")
    Start-Sleep -Milliseconds 800
    if (WindowOf $setup) { [void](Press $setup "{ENTER}" "Finish, by Enter") }
    [void](Watch "$pass-first-start" 20)
}

# -- 1: a first install -------------------------------------------------------
Wizard "1" $false

# -- 2: the installer again, over it, finterm still open ----------------------
if ((Test-Path $exe) -and (Get-Process -Name finterm -ErrorAction SilentlyContinue)) {
    Wizard "2" $true
} else {
    Said "pass 2 skipped: finterm is not installed and open after pass 1"
}

# -- 3: Uninstall, as Settings > Apps starts it, finterm open ------------------
# What the Apps entry names: finterm itself (--uninstall --ask) once the
# installed finterm has started - its question (Alt+U: Uninstall, the data
# kept), a window while it works, and what it says at the end.
$entry = Get-ChildItem "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall" -ErrorAction SilentlyContinue |
    Get-ItemProperty | Where-Object { $_.InstallLocation -and $_.InstallLocation.Replace('/', '\').TrimEnd('\') -ieq $pu } |
    Select-Object -First 1
if ($entry -and $entry.UninstallString) {
    # ("program" arguments, or a bare path - the wizard's tool.)
    $program = [string]$entry.UninstallString; $rest = ""
    if ($program -match '^"([^"]+)"\s*(.*)$') { $program = $Matches[1]; $rest = $Matches[2] }
    Said "pass 3: Settings > Apps starts: $($entry.UninstallString)"
    $u = if ($rest) { Start-Process -FilePath $program -ArgumentList $rest -PassThru } else { Start-Process -FilePath $program -PassThru }
    $mine = { Get-Process -Id $u.Id -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } }
    if (Watch "3-uninstall" 30 { [bool](& $mine) }) { Said "the uninstall's window is up" }
    [void](Watch "3-uninstall" 4)
    $w = & $mine
    if ($w) {
        [void][Fin.Win]::SetForegroundWindow($w.MainWindowHandle)
        Start-Sleep -Milliseconds 400
        [Windows.Forms.SendKeys]::SendWait("%u")
        Said "Uninstall (%u)"
    } else { Said "no window to press Uninstall in" }
    # While it works, to the end: the program folder gone (four minutes at most).
    $removed = Watch "3-uninstall" 240 { -not (Test-Path $pu) -and -not (Test-Path "$pu.removing") }
    Said "the program folder is gone: $removed"
    [void](Watch "3-uninstall" 6)
    # What it says at the end is a message box: seen, then closed.
    try {
        if ((New-Object -ComObject WScript.Shell).AppActivate("finterm")) {
            Start-Sleep -Milliseconds 400
            [Windows.Forms.SendKeys]::SendWait("{ENTER}")
            Said "the last message closed ({ENTER})"
        }
    } catch {}
    [void](Watch "3-uninstall" 3)
} else {
    Said "pass 3 skipped: no entry for $pu in Settings > Apps"
}

# -- Away, whatever happened above --------------------------------------------
if (Test-Path $exe) {
    Said "still installed: closing finterm and removing it unattended"
    $q = Start-Process -FilePath $exe -ArgumentList "--quit" -PassThru -WindowStyle Hidden
    [void]$q.WaitForExit(60000)
    if (Test-Path $tool) {
        $u = Start-Process -FilePath $tool -ArgumentList "purge", "--default-answer", "--confirm-command" -PassThru
        [void]$u.WaitForExit(300000)
    }
}
for ($i = 0; (Test-Path $pu) -and $i -lt 90; $i++) { Start-Sleep -Seconds 1 }
Get-Process -ErrorAction SilentlyContinue |
    Where-Object { $_.ProcessName -like "$setup*" -or $_.ProcessName -like "FintermMaintenanceTool*" -or $_.ProcessName -eq "finterm" } |
    ForEach-Object { Write-Host "$($_.ProcessName) was still open - stopped"; Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue }
if (Test-Path $pu) { Write-Host "::warning::the pictures' install was not removed from $pu" }

Write-Host "$($script:kept) picture(s) in $Out"
exit 0
