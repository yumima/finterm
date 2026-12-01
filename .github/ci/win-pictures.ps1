# win-pictures.ps1 - what a user sees installing finterm on Windows, as pictures.
#
#   win-pictures.ps1 -Installer <setup.exe> -Out <folder>
#
# The installer is started as a user starts it - by itself, no arguments (the
# checks pass --verbose, which a double-click never does) - and the screen is
# recorded about twice a second while it is taken through: Welcome, Next,
# Installing, Finished, Finish, and finterm's first start. Frames that repeat
# the one before are dropped; each file is named by the seconds since the
# installer was started (welcome-002.4.png), so the strip also says how long
# the wizard took to appear and whether anything came and went.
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
if (Test-Path $exe) { Write-Host "a finterm is already installed in $pu - no pictures taken"; exit 0 }

# -- The wizard, as a double-click starts it ----------------------------------
Write-Host "starting $Installer"
Start-Process -FilePath $Installer
$appeared = Watch "1-welcome" 30 { [bool](WindowOf $setup) }
if ($appeared) {
    Write-Host ("{0,6:0.0} s  the wizard's window is up" -f $clock.Elapsed.TotalSeconds)
} else {
    Write-Host "the wizard's window did not appear in 30 s"
}
[void](Watch "1-welcome" 4)

# Next (Alt+N; Enter where the button has no letter). The Ready page goes on by itself.
[void](Press $setup "%n" "Next")
Start-Sleep -Milliseconds 800
Frame "2-installing"
if (-not (Test-Path (Join-Path $pu "FintermMaintenanceTool.exe")) -and -not (Get-ChildItem $pu -ErrorAction SilentlyContinue)) {
    [void](Press $setup "{ENTER}" "Next, by Enter")
}

# Installing, until its uninstaller is written (the last thing an install does) - five minutes at most.
$installed = Watch "2-installing" 300 { Test-Path (Join-Path $pu "FintermMaintenanceTool.exe") }
Write-Host ("{0,6:0.0} s  installed: {1}" -f $clock.Elapsed.TotalSeconds, $installed)
[void](Watch "3-finished" 6)

# Finish ("Run finterm now" is ticked): finterm's first start.
[void](Press $setup "%f" "Finish")
Start-Sleep -Milliseconds 800
if (WindowOf $setup) { [void](Press $setup "{ENTER}" "Finish, by Enter") }
[void](Watch "4-first-start" 30)

# -- Away again: finterm closed, the install removed (its data question's answer: keep) --
if (Test-Path $exe) {
    $q = Start-Process -FilePath $exe -ArgumentList "--quit" -PassThru -WindowStyle Hidden
    [void]$q.WaitForExit(60000)
    Frame "5-after-quit"
    $tool = Join-Path $pu "FintermMaintenanceTool.exe"
    if (Test-Path $tool) {
        $u = Start-Process -FilePath $tool -ArgumentList "purge", "--default-answer", "--confirm-command" -PassThru
        [void]$u.WaitForExit(300000)
        for ($i = 0; (Test-Path $pu) -and $i -lt 60; $i++) { Start-Sleep -Seconds 1 }
    }
}
Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -like "$setup*" } |
    ForEach-Object { Write-Host "the installer was still open - stopped"; Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue }
if (Test-Path $pu) { Write-Host "::warning::the pictures' install was not removed from $pu" }

Write-Host "$($script:kept) picture(s) in $Out"
exit 0
