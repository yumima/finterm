# remove-program.ps1 - Windows: the installed finterm removed, once it has exited.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File remove-program.ps1
#       -AppPid PID -InstallDir DIR [-Message FILE]
#
# finterm's own uninstall (finterm.exe --uninstall) has closed every finterm
# and removed what it set up outside its folder; a program cannot delete the
# folder it runs from, so this does, after it: DIR, its shortcuts, its entry
# in Settings > Apps, and what the in-place updater kept beside DIR.
#
# All of the program or none: DIR is first renamed, which Windows allows only
# when nothing in it is open. That failing, nothing is changed - finterm can
# be started, and uninstalled again. Only then do the entry and the shortcuts
# go, and the renamed folder is deleted.
#
# -Message FILE (UTF-8): said in a message box once the program is gone; a
# failure is said then too. Without it no window is shown (the command line).
# What was done is appended to %TEMP%\finterm-setup.log. The user's data
# (%LOCALAPPDATA%\finterm) is not touched here.
# Windows PowerShell 5.1, ASCII only (it reads a script without a byte-order
# mark as ANSI).
param(
    [int]$AppPid = 0,
    [Parameter(Mandatory = $true)][string]$InstallDir,
    [string]$Message = ""
)

$ErrorActionPreference = "Stop"
$InstallDir = $InstallDir.TrimEnd('\')
$log = Join-Path $env:TEMP "finterm-setup.log"

function Log([string]$line) {
    try { Add-Content -LiteralPath $log -Value ("{0} uninstall: {1}" -f (Get-Date).ToString("s"), $line) } catch {}
}

# A message box - only when asked for one (-Message). 64: information, 48: warning.
function Tell([string]$text, [int]$icon) {
    if (-not $Message) { return }
    try { (New-Object -ComObject WScript.Shell).Popup($text, 0, "finterm", $icon) | Out-Null } catch { Log "no message box: $($_.Exception.Message)" }
}

# Away with what this run was given: the message's file, and this script.
function Clean-Up {
    if ($Message) { Remove-Item -LiteralPath $Message -Force -ErrorAction SilentlyContinue }
    if ($PSCommandPath) { Remove-Item -LiteralPath $PSCommandPath -Force -ErrorAction SilentlyContinue }
}

function Stop-Here([string]$why) {
    Log "FAILED - $why; the program was not changed"
    Tell ("finterm's program could not be removed: $why.`n`nIt is still installed and can be started. What the " +
          "uninstall had removed before this (its Python tools - and your data, if you asked for that) is not put " +
          "back: finterm sets its tools up again when it is started.`n`nClose what uses its folder, then uninstall " +
          "it again from Settings > Apps.") 48
    Clean-Up
    exit 1
}

function Remove-Tree([string]$dir) {
    for ($i = 0; Test-Path -LiteralPath $dir; $i++) {
        try { Remove-Item -LiteralPath $dir -Recurse -Force }
        catch { if ($i -ge 10) { throw }; Start-Sleep -Milliseconds 500 }
    }
}

Log "removing $InstallDir (after pid $AppPid)"
if (-not (Test-Path -LiteralPath (Join-Path $InstallDir "finterm.exe"))) { Stop-Here "there is no finterm in $InstallDir" }

# -- Wait for finterm to be gone, and anything else running from the folder ---
if ($AppPid -gt 0) {
    $p = Get-Process -Id $AppPid -ErrorAction SilentlyContinue
    if ($p -and -not $p.WaitForExit(120000)) { Stop-Here "finterm (pid $AppPid) did not exit" }
}
$prefix = $InstallDir + '\'
$deadline = (Get-Date).AddSeconds(60)
while ($true) {
    $running = @(Get-Process -ErrorAction SilentlyContinue |
                 Where-Object { $_.Path -and $_.Path.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase) })
    if ($running.Count -eq 0) { break }
    if ((Get-Date) -gt $deadline) { Stop-Here "$($running[0].ProcessName) is still running from $InstallDir" }
    Start-Sleep -Milliseconds 500
}

# -- The folder out of the way: whole, or not at all (tried for 15 s) ---------
$gone = "$InstallDir.removing"
if (Test-Path -LiteralPath $gone) {
    try { Remove-Tree $gone } catch { $gone = "$gone-" + (Get-Date).ToString("yyyyMMddHHmmss") }
}
for ($i = 0; ; $i++) {
    try { [System.IO.Directory]::Move($InstallDir, $gone); break }
    catch {
        if ($i -ge 30) { Stop-Here "$InstallDir is in use (a program or a window is open in it)" }
        Start-Sleep -Milliseconds 500
    }
}

# -- From here the program is gone: the rest is tidied, each on its own -------
$left = @()

# Its entry in Settings > Apps (found by its folder, as the updater finds
# it). Each key on its own: another program's entry that cannot be read does
# not keep finterm's.
foreach ($key in @(Get-ChildItem "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall" -ErrorAction SilentlyContinue)) {
    $at = ""
    try { $at = [string](Get-ItemProperty -LiteralPath $key.PSPath -ErrorAction Stop).InstallLocation } catch { continue }
    if (-not $at -or $at.Replace('/', '\').TrimEnd('\') -ine $InstallDir) { continue }
    try { Remove-Item -LiteralPath $key.PSPath -Recurse -Force; Log "removed the Settings > Apps entry $($key.PSChildName)" }
    catch { $left += "its entry in Settings > Apps"; Log "the Apps entry stayed: $($_.Exception.Message)" }
}

# Its shortcuts - the two the installer makes, and only when they start the
# finterm of this folder.
try {
    $shell = New-Object -ComObject WScript.Shell
    $menu = Join-Path ([Environment]::GetFolderPath("Programs")) "finterm"
    foreach ($lnk in @((Join-Path $menu "finterm.lnk"), (Join-Path ([Environment]::GetFolderPath("Desktop")) "finterm.lnk"))) {
        if (-not (Test-Path -LiteralPath $lnk)) { continue }
        $target = [string]$shell.CreateShortcut($lnk).TargetPath
        if ($target.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
            Remove-Item -LiteralPath $lnk -Force
            Log "removed the shortcut $lnk"
        }
    }
    if ((Test-Path -LiteralPath $menu) -and -not (Get-ChildItem -LiteralPath $menu -Force)) { Remove-Item -LiteralPath $menu -Force }
}
catch { $left += "a shortcut on the desktop or in the Start menu"; Log "a shortcut stayed: $($_.Exception.Message)" }

# The updater's recovery at the next sign-in (it would move a previous version back).
Remove-ItemProperty -Path "HKCU:\Software\Microsoft\Windows\CurrentVersion\RunOnce" -Name "finterm-update" -ErrorAction SilentlyContinue

# The folder itself, and what the in-place updater kept or left beside it.
$parent = Split-Path -Parent $InstallDir
$names = "^" + [regex]::Escape((Split-Path -Leaf $InstallDir)) + "\.(previous(\.old)?|new|ready|failed|removing)(-\d{14})?$"
foreach ($dir in @(Get-ChildItem -LiteralPath $parent -Directory -Force -ErrorAction SilentlyContinue | Where-Object { $_.Name -match $names })) {
    try { Remove-Tree $dir.FullName; Log "removed $($dir.FullName)" }
    catch { $left += "the folder $($dir.FullName)"; Log "$($dir.FullName) stayed: $($_.Exception.Message)" }
}

if ($Message) {
    $text = ""
    try { $text = [System.IO.File]::ReadAllText($Message, [System.Text.Encoding]::UTF8) } catch {}
    if (-not $text) { $text = "finterm is uninstalled." }
    if ($left.Count -gt 0) { $text += "`n`nLeft behind, to delete by hand: " + ($left -join "; ") + "." }
}
Log $(if ($left.Count -gt 0) { "done, but left: " + ($left -join "; ") } else { "done" })
if ($Message) { Tell $text $(if ($left.Count -gt 0) { 48 } else { 64 }) }
Clean-Up
if ($left.Count -gt 0) { exit 2 }
exit 0
