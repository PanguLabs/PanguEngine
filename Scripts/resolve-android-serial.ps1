<#
.SYNOPSIS
选择唯一在线的 ADB 连接，或核对 -Serial 指定的目标。
#>
[CmdletBinding()]
param(
    [string] $Serial,
    [string] $Adb = 'adb.exe'
)

$ErrorActionPreference = 'Stop'
$devices = & $Adb devices
if ($LASTEXITCODE -ne 0) { throw '无法枚举 ADB 设备。' }

# ADB 用制表符分隔标识和状态。重名的 mDNS 服务标识可能包含空格和括号。
$online = @(foreach ($line in $devices) {
    if ($line -cmatch '^([^\t]+)\tdevice\s*$') { $Matches[1] }
})
if ($Serial) {
    if ($online -cnotcontains $Serial) { throw "指定的 ADB 连接未就绪：$Serial" }
} elseif ($online.Count -eq 1) {
    $Serial = $online[0]
} elseif (!$online.Count) {
    throw '没有已授权的在线设备，请检查 adb devices -l。'
} else {
    throw "有多个在线连接，请用 -Serial 指定其中一个：$($online -join '、')"
}
if ($Serial -cnotmatch '^[A-Za-z0-9._:%\[\]-]+( \([0-9]+\)\._adb-tls-connect\._tcp\.?)?$') {
    throw '不支持该 ADB 设备标识。'
}
$Serial
