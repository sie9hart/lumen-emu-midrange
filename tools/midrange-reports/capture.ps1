# SPDX-License-Identifier: GPL-2.0-or-later
# Captures one moment of a game test for reports/<title id>/: a screenshot from the phone plus the
# device, GPU, driver, temperature and runtime lines a report needs.
#
#   powershell -File tools/midrange-reports/capture.ps1 -TitleId CUSA00000 -Label title-screen
#
# Run it while the game is running: the phone's log buffer is small and drops the runtime's
# start-up lines (GPU, driver) within minutes. -LogFile reads them from a saved
# `adb logcat -v time` capture instead. Only the newest run in the log is reported.
# Check every screenshot for notifications, the status bar or account names before committing it.
# Needs adb on PATH with one phone connected (USB or wireless). Windows PowerShell 5.1 or later.
param(
    [Parameter(Mandatory = $true)][string]$TitleId,
    [string]$Label = "shot",
    [string]$ReportsDir = "",
    [string]$LogFile = "",
    [int]$LogLines = 20000,
    # Which phone, when adb lists more than one (e.g. the same phone over USB and Wi-Fi).
    [string]$Serial = ""
)

$ErrorActionPreference = "Stop"

if ($TitleId -cnotmatch '\A[A-Z]{4}[0-9]{5}\z') {
    throw "Title ID must look like CUSA12345 (four capital letters, five digits): $TitleId"
}
if ($Label -cnotmatch '\A[A-Za-z0-9-]+\z') {
    throw "Label may only hold letters, digits and '-': $Label"
}
if ($LogFile -and -not (Test-Path -LiteralPath $LogFile -PathType Leaf)) {
    throw "Log file not found: $LogFile"
}
# $PSScriptRoot is empty while the defaults of an advanced script run under -File (PS 5.1).
if (-not $ReportsDir) {
    $ReportsDir = Join-Path (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)) "reports"
}
if (-not (Get-Command adb -ErrorAction SilentlyContinue)) {
    throw "adb is not on PATH."
}

# adb writes progress and daemon notices to stderr. Under a redirected error stream PS 5.1 turns
# those into terminating errors while "Stop" is set, so judge adb by its exit code only.
function Invoke-Adb {
    $saved = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $output = & adb @args 2>&1 | ForEach-Object { "$_" }
    } finally {
        $ErrorActionPreference = $saved
    }
    if ($LASTEXITCODE -ne 0) {
        throw "adb $($args -join ' ') failed: $($output -join ' ')"
    }
    return $output
}
function Invoke-Phone([string]$command) {
    return ((Invoke-Adb shell $command) -join "`n").Trim()
}

$devices = @(Invoke-Adb devices | Select-Object -Skip 1 | Where-Object { $_ -match "\tdevice$" } |
    ForEach-Object { ($_ -split "\t")[0] })
if ($Serial) {
    if ($devices -notcontains $Serial) { throw "Phone $Serial is not connected (adb lists: $($devices -join ', '))." }
    $env:ANDROID_SERIAL = $Serial  # every later adb call goes to this phone
} elseif ($devices.Count -ne 1) {
    throw "Expected exactly one connected phone, found $($devices.Count): pass -Serial <id> ($($devices -join ', '))."
}

$folder = Join-Path $ReportsDir $TitleId
$stamp = Get-Date -Format "yyyy-MM-dd-HHmmss"
$file = Join-Path $folder "$stamp-$Label.png"

# Pull the PNG instead of redirecting exec-out: PowerShell 5.1 re-encodes redirected binary output.
$remote = "/sdcard/Download/ps4mr-capture.png"
New-Item -ItemType Directory -Force -Path $folder | Out-Null
try {
    Invoke-Phone "screencap -p $remote" | Out-Null
    Invoke-Adb pull $remote $file | Out-Null
} catch {
    if (Test-Path -LiteralPath $file) { Remove-Item -LiteralPath $file -Force }
    throw
} finally {
    try { Invoke-Phone "rm -f $remote" | Out-Null } catch { Write-Warning "Could not remove $remote from the phone." }
}

$model = Invoke-Phone "getprop ro.product.model"
$android = Invoke-Phone "getprop ro.build.version.release"
$sdk = Invoke-Phone "getprop ro.build.version.sdk"
$soc = Invoke-Phone "getprop ro.soc.model"
$temperature = Invoke-Phone "dumpsys battery | grep temperature; true"
$celsius = if ($temperature -match '(\d+)') { "{0:N1}" -f ([int]$Matches[1] / 10) } else { "?" }
$package = Invoke-Phone "dumpsys package io.github.sie9hart.ps4midrange | grep -E 'versionName|versionCode' | head -2; true"

# Real RAM of the emulator process now and its peak (what a low-RAM phone has to provide).
$runtimePid = Invoke-Phone "pidof io.github.sie9hart.ps4midrange:ps4; true"
$memory = "(emulator not running)"
if ($runtimePid -match '^\d+$') {
    $status = Invoke-Phone "cat /proc/$runtimePid/status 2>/dev/null | grep -E '^(VmRSS|VmHWM):'; true"
    $pss = Invoke-Phone "dumpsys meminfo $runtimePid | grep -E 'TOTAL PSS|TOTAL:'; true"
    $rss = if ($status -match 'VmRSS:\s*(\d+)') { [math]::Round([int64]$Matches[1] / 1024) } else { "?" }
    $hwm = if ($status -match 'VmHWM:\s*(\d+)') { [math]::Round([int64]$Matches[1] / 1024) } else { "?" }
    $pssMb = if ($pss -match '(\d+)') { [math]::Round([int64]$Matches[1] / 1024) } else { "?" }
    $memory = "PSS $pssMb MB, RSS $rss MB, peak RSS $hwm MB"
}

# Runtime lines come through the LumenGen4 tag, "-v time" form: "I/LumenGen4(31668): ...".
if ($LogFile) {
    $log = @(Get-Content -LiteralPath $LogFile | Where-Object { $_ -match 'LumenGen4\(' })
} else {
    $log = @(Invoke-Adb logcat -d -v time -t $LogLines -s "LumenGen4:*" | Where-Object { $_ -match 'LumenGen4\(' })
}
# Keep only the newest run (the process that logged the last "Run: Game id:").
$start = $log | Where-Object { $_ -match 'Run: Game id:' } | Select-Object -Last 1
if ($start -and $start -match 'LumenGen4\(\s*(\d+)\)') {
    $runPid = $Matches[1]
    $log = @($log | Where-Object { $_ -match "LumenGen4\(\s*$runPid\)" })
}

# The text after "<key>" on the newest line that has it.
function Get-Value([string]$key) {
    $hit = $log | Where-Object { $_ -match [regex]::Escape($key) } | Select-Object -Last 1
    if ($hit -and $hit -match ([regex]::Escape($key) + '\s*(.*)$')) { return $Matches[1].Trim() }
    return "(not in the log; run while the game runs, or pass -LogFile)"
}
$gpu = Get-Value "GPU_Model:"
$driver = Get-Value "GPU_Vulkan_Driver:"
$vulkan = Get-Value "GPU_Vulkan_Version:"
$game = Get-Value "Run: Game id:"

# SUCCI's own lines and errors, without the logcat prefix so repeats group; ordered by their
# newest occurrence, newest last.
$index = 0
$rows = foreach ($line in $log) {
    $index++
    if ($line -cmatch 'SUCCI_|<Critical>|<Error>') {
        [pscustomobject]@{ N = $index; Text = ($line -replace '^.*?LumenGen4\(\s*\d+\):\s*', '') }
    }
}
$interesting = @($rows | Group-Object Text |
    Sort-Object { ($_.Group | Measure-Object N -Maximum).Maximum } |
    Select-Object -Last 25)

Write-Output "Screenshot: $file"
Write-Output ""
Write-Output "| | |"
Write-Output "| --- | --- |"
Write-Output "| Title ID | ``$TitleId`` |"
Write-Output "| Test device | $model ($soc), Android $android (API $sdk) |"
Write-Output "| GPU | $gpu |"
Write-Output "| GPU driver | $driver, Vulkan $vulkan |"
Write-Output "| Host app | $($package -replace '\s+', ' ') |"
Write-Output "| Phone temperature | $celsius C (battery sensor) |"
Write-Output "| Emulator memory | $memory |"
Write-Output "| Runtime | $game |"
Write-Output ""
Write-Output "Runtime lines (SUCCI, errors) of the newest run, repeats counted, newest last:"
foreach ($group in $interesting) {
    $count = if ($group.Count -gt 1) { "x$($group.Count) " } else { "" }
    Write-Output ("    " + $count + $group.Name)
}
