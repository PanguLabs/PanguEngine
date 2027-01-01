param([Parameter(Mandatory = $true)][string]$Evidence)

$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/../Renderer/Acceptance/Win32Observation.ps1"
$Evidence = (New-Item -Path $Evidence -ItemType Directory -Force).FullName
$launcher = Join-Path $Evidence ("OwnedLauncher-" + [Guid]::NewGuid().ToString('N') + '.ps1')
$shell = Join-Path $PSHOME 'powershell.exe'
$command = Join-Path ([Environment]::SystemDirectory) 'cmd.exe'
@'
param([string]$Command, [string]$Mode)
$ErrorActionPreference = 'Stop'
if ($Mode -eq 'Immediate') {
    & $Command /d /c exit 0
    [Console]::WriteLine("exited:$LASTEXITCODE")
    $deadline = [DateTime]::UtcNow.AddSeconds(15)
    while (![IO.File]::Exists("$PSCommandPath.done")) {
        if ([DateTime]::UtcNow -ge $deadline) { exit 2 }
        Start-Sleep -Milliseconds 50
    }
}
else {
    $shell = Join-Path $PSHOME 'powershell.exe'
    $child = Start-Process $shell -ArgumentList '-NoProfile -NonInteractive -Command Start-Sleep -Seconds 60' -NoNewWindow -PassThru
    [Console]::WriteLine("owned:$($child.Id)")
    $child.WaitForExit()
}
'@ | Set-Content -LiteralPath $launcher -Encoding ASCII

function Start-Control([string]$mode) {
    $args = '-NoProfile -NonInteractive -ExecutionPolicy Bypass -File "' + $launcher + '" "' + $command + '" ' + $mode
    return [ObservedRenderer]::new($shell, 'ownership', $args, $Evidence, $true)
}

function Wait-ControlOutput($run, [string]$pattern) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        if ($run.App.HasExited) { throw "Launcher exited early: $($run.Output) $($run.Errors)" }
        $match = [regex]::Match($run.Output, $pattern)
        if ($match.Success) { return $match }
        Start-Sleep -Milliseconds 50
    } while ($timer.Elapsed.TotalSeconds -lt 10)
    throw "Launcher did not produce '$pattern': $($run.Output) $($run.Errors)"
}

function Assert-StartupRejected($run) {
    try { $null = $run.ValidateStartupMembers() }
    catch {
        if ($_.Exception.Message -notlike '*Unexpected process*') { throw }
        return
    }
    throw 'Startup accepted an unexpected member of the owned job'
}

$run = Start-Control 'Immediate'
try {
    $run.ObservePreviewTools($Evidence)
    $null = Wait-ControlOutput $run 'exited:0'
    $active = @($run.JobMembers -split ' ' | Where-Object { $_ }).Count
    if ($run.ProcessCount -le $active) { throw 'Job did not observe the already exited startup child' }
    Assert-StartupRejected $run
    Write-Output "PASS startup child retained in job accounting and rejected ($($run.ProcessCount))"
    $rejected = $false
    try { $run.VerifyPreviewTools() }
    catch {
        if ($_.Exception.Message -notlike '*Preview job validation failed*') { throw }
        $rejected = $true
    }
    if (!$rejected) { throw 'Unexpected preview child accepted' }
    Write-Output 'PASS exited child rejected even under the preview policy'
    [IO.File]::WriteAllText("$launcher.done", '')
    if (!$run.App.WaitForExit(10000) -or $run.App.ExitCode -ne 0) { throw 'Launcher did not finish cleanly' }
}
finally { $run.Dispose() }

$run = Start-Control 'Hold'
$child = $null
$launcherProcess = $null
try {
    $match = Wait-ControlOutput $run 'owned:(\d+)'
    $child = [Diagnostics.Process]::GetProcessById([int]$match.Groups[1].Value)
    $null = $child.Handle
    if ($child.HasExited) { throw 'Owned child never stayed alive' }
    if ($child.ProcessName -ne $run.App.ProcessName) { throw 'Expected a child with the same name as the launcher' }
    Assert-StartupRejected $run
    Write-Output 'PASS same-name child rejected by exact root ownership'
    $launcherProcess = [Diagnostics.Process]::GetProcessById($run.App.Id)
    $null = $launcherProcess.Handle
    $failure = $null
    try {
        $invalid = Join-Path $Evidence ([Guid]::NewGuid().ToString('N'))
        Save-Win32Observation $run (Join-Path $invalid 'stdout.log') (Join-Path $invalid 'stderr.log')
    }
    catch { $failure = $_ }
    if (!$failure -or $failure.CategoryInfo.TargetName -notlike '*stdout.log' -or
        !$child.WaitForExit(5000) -or !$launcherProcess.WaitForExit(5000)) {
        throw 'Evidence write failure did not retire the owned job'
    }
    Write-Output 'PASS evidence write failed after the owned launcher and child were reaped'
}
finally {
    $run.Dispose()
    if ($child) { $child.Dispose() }
    if ($launcherProcess) { $launcherProcess.Dispose() }
}
