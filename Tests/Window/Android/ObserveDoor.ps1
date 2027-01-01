[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Monolithic', 'Modular')][string]$Mode,
    [Parameter(Mandatory)][string]$Serial,
    [Parameter(Mandatory)][string]$Output,
    [switch]$Observe,
    [switch]$Automatic,
    [switch]$AdbLifecycle,
    [switch]$FileGate,
    [string]$ArtifactDirectory
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ($Automatic -and $AdbLifecycle) { throw 'Choose either Automatic or AdbLifecycle.' }
$engine = (Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
$renderer = Join-Path $engine 'Tests/Renderer/PresentationCheck'
. (Join-Path $renderer 'SurfaceFlinger.ps1')
. (Join-Path $renderer 'PresentationCapture.ps1')
$adb = if ($env:ANDROID_HOME) { Join-Path $env:ANDROID_HOME 'platform-tools/adb.exe' } else { (Get-Command adb).Source }
$device = @('-s', $Serial)
$run = [guid]::NewGuid().ToString('N')
$gradle = Join-Path $engine "Projects/OriginGame/Build/Android/Gradle/$Mode"
$source = if ($ArtifactDirectory) { (Resolve-Path -LiteralPath $ArtifactDirectory).Path }
          else { Join-Path $gradle 'app/outputs/apk/agdk/debug' }
$root = (New-Item -ItemType Directory -Force -Path $Output).FullName
$expectedApk = "OriginGame-$Mode-Debug.apk"
$allowedEntries = if ($root -eq $source) { @($expectedApk, 'output-metadata.json', 'package-check.log') }
$existing = @(Get-ChildItem -LiteralPath $root -Force | Where-Object { $_.PSIsContainer -or $_.Name -notin $allowedEntries })
if ($existing.Count) { throw "Choose a new output directory for a new run: $root" }
$metadata = Get-Content -Raw -LiteralPath (Join-Path $source 'output-metadata.json') | ConvertFrom-Json
$package = $metadata.applicationId
if ($package -cne 'org.panguengine.origingame' -or $metadata.variantName -cne 'agdkDebug' -or
    @($metadata.elements).Count -ne 1 -or $metadata.elements[0].outputFile -cne $expectedApk) {
    throw "Invalid OriginGame APK metadata for $Mode"
}
$apk = Join-Path $source $expectedApk
$hash = (Get-FileHash -LiteralPath $apk -Algorithm SHA256).Hash
# 先独占轮次目录。即使采集未开始也保留标记，避免重用半成品。
$reservation = [IO.File]::Open((Join-Path $root '.capture-run'), [IO.FileMode]::CreateNew)
$reservation.Dispose()
if ($source -ne $root) {
    [IO.File]::Copy($apk, (Join-Path $root $expectedApk))
    [IO.File]::Copy((Join-Path $source 'output-metadata.json'), (Join-Path $root 'output-metadata.json'))
}
$rawLog = Join-Path $root 'device-raw.log'
$log = Join-Path $root 'device.log'

function Invoke-Device {
    $result = @(& $adb @device @args)
    if ($LASTEXITCODE) { throw "ADB command failed $args" }
    return $result
}

function Save-Binary([string]$Path, [string[]]$Arguments) {
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.FileName = $adb
    $info.Arguments = ($device + $Arguments) -join ' '
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $process = [Diagnostics.Process]::Start($info)
    try {
        $file = [IO.File]::Create($Path)
        try { $process.StandardOutput.BaseStream.CopyTo($file) }
        finally { $file.Dispose() }
        $process.WaitForExit()
        if ($process.ExitCode -ne 0) { throw "Screenshot command failed: $path" }
    } finally { $process.Dispose() }
}

function Read-RunLog {
    $lines = @(Get-Content -Encoding utf8 -LiteralPath $rawLog)
    $marker = $lines | Select-String -SimpleMatch "PanguDoorRun: run=$run" | Select-Object -First 1
    if ($marker) {
        $lines | Select-Object -Skip $marker.LineNumber
    }
}

function Wait-RunLog([string]$Pattern, [int]$Seconds = 30) {
    $deadline = [DateTime]::UtcNow.AddSeconds($Seconds)
    do {
        $lines = @(Read-RunLog)
        if ($lines -match 'host-failed|FATAL EXCEPTION|Fatal signal|vulkan-failed') {
            throw "Native application failed, see $rawLog"
        }
        if ($lines -match $Pattern) { return }
        Start-Sleep -Milliseconds 200
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Timed out waiting for $Pattern, see $rawLog"
}

function Save-Foreground([string]$Name) {
    $windows = @(Invoke-Device shell dumpsys window)
    $activityState = @(Invoke-Device shell dumpsys activity activities)
    $focus = @($windows | Select-String "mCurrentFocus=.*$([regex]::Escape($package))/")
    $task = $activityState | Select-String "(?:topResumedActivity|mResumedActivity)[=:]\s*ActivityRecord\{(\w+).* $([regex]::Escape($package))/" | Select-Object -First 1
    if (!$focus -or !$task -or [string](Invoke-Device shell pidof $package) -ne $activityPid) {
        $activityState | Set-Content -LiteralPath (Join-Path $root "$Name.activities.txt") -Encoding utf8
        throw "Foreground Activity or process changed while capturing $Name"
    }
    $token = $task.Matches[0].Groups[1].Value
    if ($script:activityToken -and $script:activityToken -ne $token) { throw 'Activity identity changed' }
    $script:activityToken = $token
    @($focus.Line) + @($task.Line) | Set-Content -LiteralPath (Join-Path $root "$Name.activity.txt") -Encoding utf8
}

function Get-WindowGeneration {
    $pattern = 'PanguApplication:.*window-ready generation=(\d+)$'
    $ready = @(Read-RunLog | Select-String -Pattern $pattern | Select-Object -Last 1)
    if (!$ready.Count) { throw "Missing native window generation, see $rawLog" }
    return [int]$ready[0].Matches[0].Groups[1].Value
}

function Save-Frame([string]$Name, [int]$Generation, $Previous = $null) {
    if ((Get-WindowGeneration) -ne $Generation) {
        throw "Window generation changed before capture $Name"
    }
    $deadline = [DateTime]::UtcNow.AddSeconds(20)
    do {
        $presentation = Get-ActivityPresentation $activity
        if ($presentation -and $presentation.PresentTimes.Count -gt 0 -and
            (!$Previous -or ($presentation.PresentTimes[-1] -gt $Previous.PresentTimes[-1] -and
                ($Previous.Layer -notmatch '#\d+$' -or $Previous.Layer -ne $presentation.Layer)))) { break }
        Start-Sleep -Milliseconds 200
    } while ([DateTime]::UtcNow -lt $deadline)
    if (!$presentation -or $presentation.PresentTimes.Count -eq 0 -or
        ($Previous -and ($presentation.PresentTimes[-1] -le $Previous.PresentTimes[-1] -or
            ($Previous.Layer -match '#\d+$' -and $Previous.Layer -eq $presentation.Layer)))) {
        throw "No SurfaceFlinger presentation for $Name, generation $Generation"
    }
    @($presentation.Layer) + $presentation.Latency |
        Set-Content -LiteralPath (Join-Path $root "$Name.surface.txt") -Encoding utf8
    Save-Foreground $Name
    $path = Join-Path $root "$Name.png"
    if ($Observe) {
        $deadline = [DateTime]::UtcNow.AddSeconds(10)
        do {
            $nonce = [guid]::NewGuid().ToString('N')
            Invoke-Device shell am start -W -n $activity -a org.panguengine.presentationcheck.CAPTURE --es capture $nonce | Out-Null
            Wait-RunLog "capture=$nonce" 4
            $copy = ConvertFrom-PresentationCapture @(Read-RunLog) $nonce
            if (!$copy -or $copy.ProcessId -ne $activityPid -or $copy.Generation -ne $Generation) {
                throw "PixelCopy owner or generation invalid for $Name"
            }
            if (Test-PresentationCapture $copy $activityPid $Generation $copy.Width $copy.Height) { break }
            if ($copy.Status -notin 'retired', 'no-surface', 'copy-3') {
                throw "PixelCopy status $($copy.Status) invalid for $Name"
            }
            Start-Sleep -Milliseconds 150
        } while ([DateTime]::UtcNow -lt $deadline)
        if (!(Test-PresentationCapture $copy $activityPid $Generation $copy.Width $copy.Height)) {
            throw "PixelCopy did not capture $Name, last status $($copy.Status)"
        }
        Save-Binary $path @('exec-out', 'run-as', $package, 'cat', "files/pangu-frame-$nonce.png")
        Add-Type -AssemblyName System.Drawing
        $bitmap = [System.Drawing.Bitmap]::new($path)
        try {
            if (!(Test-PresentationCapture $copy $activityPid $Generation $bitmap.Width $bitmap.Height)) {
                throw "PixelCopy PNG dimensions do not match capture $nonce"
            }
        } finally { $bitmap.Dispose() }
        "PixelCopy nonce=$nonce pid=$activityPid generation=$Generation size=$($copy.Width)x$($copy.Height)" |
            Set-Content -LiteralPath "$path.source" -Encoding utf8
    } else {
        Save-Binary $path @('exec-out', 'screencap', '-p')
        "Foreground screen capture pid=$activityPid generation=$Generation" | Set-Content -LiteralPath "$path.source"
        Save-Foreground $Name
    }
    if ((Get-WindowGeneration) -ne $Generation) {
        throw "Window generation changed during capture $Name"
    }
    return $presentation
}

function Wait-Operator([string]$Stage, [string]$Prompt) {
    Write-Host "[$Stage] $Prompt"
    if (!$FileGate) {
        $null = Read-Host '完成后按 Enter'
        return
    }
    $ready = Join-Path $root "$run.$Stage.ready"
    $go = Join-Path $root "$run.$Stage.continue"
    $Prompt | Set-Content -Encoding utf8 -LiteralPath $ready
    $deadline = [DateTime]::UtcNow.AddMinutes(15)
    do {
        if (Test-Path -LiteralPath $go) { return }
        $lines = @(Read-RunLog)
        if ($lines -match 'host-failed|FATAL EXCEPTION|Fatal signal|vulkan-failed') {
            throw "Native application failed during $Stage, see $rawLog"
        }
        Start-Sleep -Milliseconds 500
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Operator stage $Stage timed out"
}

if ($Serial -notmatch '^[A-Za-z0-9._:\-]+$' -or [string](Invoke-Device get-state) -ne 'device') {
    throw 'Specify an online authorized Android device'
}
$paths = @(Invoke-Device shell pm path $package)
if ($paths.Count -ne 1 -or $paths[0] -notmatch '^package:(/[^\s]+\.apk)$') { throw 'Installed package must be one APK' }
$installedPath = $Matches[1]
$installedHash = ([string](Invoke-Device shell sha256sum $installedPath) -split '\s+')[0]
if ($installedHash -ne $hash) { throw "Installed APK differs from $apk" }
$class = if ($Observe) { 'org.panguengine.presentationcheck.PresentationProbeActivity' } else { 'android.app.NativeActivity' }
$activity = "$package/$class"
$component = @(Invoke-Device shell cmd package resolve-activity --brief -a android.intent.action.MAIN -c android.intent.category.LAUNCHER $package)
if ($component[-1] -ne $activity) { throw "Wrong active APK Activity, expected $activity" }
$initialFocus = @(Invoke-Device shell dumpsys window | Select-String 'mCurrentFocus=')
$initialPower = @(Invoke-Device shell dumpsys power | Select-String 'mWakefulness=')
$info = [ordered]@{
    Run = $run
    Mode = $Mode
    Observe = [bool]$Observe
    InputSource = if ($Automatic) { 'ADB lifecycle only' } else { 'Physical device operator' }
    WindowTransitionSource = if ($Automatic -or $AdbLifecycle) { 'ADB HOME and foreground resume' } else { 'Physical device operator' }
    InternalFields = if ($Observe) { 'PanguDoor log' } else { 'Not observable' }
    Serial = $Serial
    Model = [string](Invoke-Device shell getprop ro.product.model)
    Android = [string](Invoke-Device shell getprop ro.build.version.release)
    ApiLevel = [string](Invoke-Device shell getprop ro.build.version.sdk)
    BuildFingerprint = [string](Invoke-Device shell getprop ro.build.fingerprint)
    ApkSHA256 = $hash
    InstalledSHA256 = $installedHash
    Activity = $activity
    Scene = '/Game/Scenes/origin.scene'
    InitialFocus = ($initialFocus -join ' ')
    InitialPower = ($initialPower -join ' ')
}
$info | ConvertTo-Json | Set-Content -Encoding utf8 -LiteralPath (Join-Path $root 'run.json')
$activityToken = ''
$logArgs = $device + @('logcat', '-b', 'main', '-b', 'crash', '-v', 'threadtime', '-T', '1', '-s',
    'PanguDoorRun:I', 'PanguDoor:I', 'PanguApplication:V', 'PanguPresentationProbe:I', 'The-Forge:V', 'AndroidRuntime:E', 'libc:E')
$logOptions = @{
    FilePath = $adb
    ArgumentList = $logArgs
    PassThru = $true
    RedirectStandardOutput = $rawLog
    RedirectStandardError = (Join-Path $root 'logcat-error.txt')
    WindowStyle = 'Hidden'
}
Invoke-Device shell am force-stop $package | Out-Null
$logProcess = Start-Process @logOptions
try {
    $deadline = [DateTime]::UtcNow.AddSeconds(10)
    do {
        if ($logProcess.HasExited) { throw "logcat exited before launch, see $rawLog" }
        Invoke-Device shell log -t PanguDoorRun "run=$run" | Out-Null
        Start-Sleep -Milliseconds 150
        $marked = Select-String -LiteralPath $rawLog -SimpleMatch "PanguDoorRun: run=$run" -Quiet
    } while (!$marked -and [DateTime]::UtcNow -lt $deadline)
    if (!$marked) { throw "logcat did not record the run marker, see $rawLog" }
    $launch = @(Invoke-Device shell am start -W -n $activity --es scene /Game/Scenes/origin.scene)
    $launch | Set-Content -LiteralPath (Join-Path $root 'launch.txt') -Encoding utf8
    if (!($launch -match '^Status: ok$')) { throw 'Activity launch failed' }
    $activityPid = [string](Invoke-Device shell pidof $package)
    if ($activityPid -notmatch '^\d+$') { throw 'Missing Activity PID' }
    $info['Pid'] = [int]$activityPid
    $info | ConvertTo-Json | Set-Content -Encoding utf8 -LiteralPath (Join-Path $root 'run.json')
    Wait-RunLog 'window-ready generation=1$'
    if ($Observe) { Wait-RunLog 'loaded world=\S+ x=0\.45$' }
    $initial = Save-Frame 'window-1' 1
    $info['ActivityToken'] = $activityToken
    $info | ConvertTo-Json | Set-Content -Encoding utf8 -LiteralPath (Join-Path $root 'run.json')

    if ($Automatic -or $AdbLifecycle) {
        if ($AdbLifecycle) {
            Wait-Operator 'touch' '完成实体多指、系统手势及全新按下后确认。收到确认后才会用 ADB 切后台并恢复。'
            if ($Observe) {
                $info['NativeCancelBeforeTransition'] = [bool](@(Read-RunLog) -match 'touch .*phase=3 action=3 ')
                $info | ConvertTo-Json | Set-Content -Encoding utf8 -LiteralPath (Join-Path $root 'run.json')
            }
            $null = Save-Frame 'after-touch' 1
        }
        Invoke-Device shell am start -W -a android.intent.action.MAIN -c android.intent.category.HOME | Out-Null
        Wait-RunLog 'activity-paused$'
        Wait-RunLog 'window-retired generation=1$'
        Start-Sleep -Seconds 2
        Invoke-Device shell am start -W -n $activity | Out-Null
    } else {
        Wait-Operator 'drag' '在门外按住第一指并拖动，确认抬指前门已开始运动。保持第一指，再落第二指、抬第一指、落第三指，然后全部抬起。确认只开一次。'
        if ($Observe) {
            Wait-RunLog 'touch .*phase=1 action=2 '
            Wait-RunLog 'touch .*phase=0 action=5 '
            Wait-RunLog 'touch .*phase=2 action=6 '
        }
        $null = Save-Frame 'after-drag' 1
        Wait-Operator 'cancel' '在屏幕边缘按住一指，触发系统手势拦截，随后从全新按下验证下一组。观察包需要收到 ACTION_CANCEL。'
        if ($Observe) { Wait-RunLog 'touch .*phase=3 action=3 ' }
        Wait-Operator 'background' '按下改变门方向后，趁门仍运动时立刻按 Home。停留两秒，再从最近任务回同一 Activity。'
        Wait-RunLog 'activity-paused$'
        Wait-RunLog 'window-retired generation=1$'
    }
    Wait-RunLog 'window-ready generation=2$'
    $null = Save-Frame 'window-2' 2 $initial
    if (!$Automatic) {
        Wait-Operator 'restored' '确认恢复后可见原场景并可再次触摸改变门方向。'
        $null = Save-Frame 'after-recovery' (Get-WindowGeneration)
    }
    $finalGeneration = Get-WindowGeneration
    Invoke-Device shell am start -W -a android.intent.action.MAIN -c android.intent.category.HOME | Out-Null
    Wait-RunLog "window-retired generation=$finalGeneration$"
} finally {
    if (!$logProcess.HasExited) { $logProcess.Kill() }
    $logProcess.WaitForExit()
    $logProcess.Dispose()
    $lines = @(Read-RunLog)
    $lines | Set-Content -LiteralPath $log -Encoding utf8
    $lines | Select-String 'PanguApplication:.*(window-|activity-)|PanguDoor:.* (command |retired |clock )' |
        ForEach-Object Line | Set-Content -LiteralPath (Join-Path $root 'windows.log') -Encoding utf8
}
