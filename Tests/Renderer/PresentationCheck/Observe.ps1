param(
    [Parameter(Mandatory)][string]$LogPath,
    [string]$AndroidSdk = $env:ANDROID_HOME,
    [string]$Serial,
    [string]$ProjectPackage,
    [string]$StageRun,
    [string]$Apk,
    [string]$ApkHash,
    [ValidateSet('clear', 'triangle', 'indexed-mesh', 'mesh-transform', 'retained-scene')][string]$Scene,
    [switch]$UseInstalledApk,
    [switch]$ManualTouch
)

$ErrorActionPreference = 'Stop'
$adb = Join-Path $AndroidSdk 'platform-tools/adb.exe'
$device = if ($Serial) { @('-s', $Serial) } else { @() }
$package = if ($ProjectPackage) { $ProjectPackage } else { 'org.panguengine.presentationcheck' }
if ($package -notmatch '^[A-Za-z][A-Za-z0-9_]*(?:\.[A-Za-z][A-Za-z0-9_]*)+$') { throw 'Invalid Android package name.' }
$activity = "$package/android.app.NativeActivity"
if ($Scene -and !$ProjectPackage) { throw 'Use -ProjectPackage with -Scene.' }
. (Join-Path $PSScriptRoot 'SurfaceFlinger.ps1')
. (Join-Path $PSScriptRoot 'PresentationCapture.ps1')

function Invoke-Device {
    $output = @(& $adb @device @args)
    if ($LASTEXITCODE) { throw "ADB 命令失败 $args" }
    return $output
}

function Wait-ActivityLog([string]$pattern, [int]$timeoutSeconds = 20) {
    $deadline = (Get-Date).AddSeconds($timeoutSeconds)
    do {
        $messages = @(Invoke-Device logcat -b main -b crash -d -v threadtime --pid=$activityPid -s 'PanguApplication:V' 'PanguFirstFrame:V' 'The-Forge:V' 'libc:E')
        if ($StageRun) {
            $start = @($messages | Select-String -Pattern "stage-run $StageRun scene=/Game/Scenes/origin[.]scene$")
            if ($start.Count -gt 1) { throw 'Repeated launch marker.' }
            if (!$start.Count) {
                Start-Sleep -Milliseconds 200
                continue
            }
            $messages = $messages[($start[0].LineNumber - 1)..($messages.Count - 1)]
        }
        $messages | Set-Content -LiteralPath $LogPath -Encoding utf8
        if ($messages -match 'host-failed|vulkan-failed|Fatal signal') { throw "宿主失败，见 $LogPath" }
        if ($messages -match $pattern) { return }
        Start-Sleep -Milliseconds 300
    } while ((Get-Date) -lt $deadline)
    throw "等待 $pattern 超时，见 $LogPath"
}

function Wait-ActivityPresentation([int]$generation, $previous = $null, [switch]$SameWindow) {
    $deadline = (Get-Date).AddSeconds(10)
    do {
        $presentation = Get-ActivityPresentation $activity
        if ($SameWindow -and $presentation -and $presentation.Layer -cne $previous.Layer) {
            throw "Unexpected SurfaceFlinger layer change from $($previous.Layer) to $($presentation.Layer)"
        }
        if ($presentation -and $presentation.PresentTimes.Count -gt 0 -and
            (!$previous -or ($presentation.PresentTimes[-1] -gt $previous.PresentTimes[-1] -and
                ($SameWindow -or $previous.Layer -notmatch '#\d+$' -or $presentation.Layer -ne $previous.Layer)))) {
            @($presentation.Layer) + $presentation.Latency |
                Set-Content -LiteralPath "$LogPath.surface-$generation" -Encoding utf8
            $framePath = "$LogPath.window-$generation.png"
            if (!$ProjectPackage -or $StageRun) { return $presentation }
            if (Save-GeometryScreenshot $framePath $generation) {
                if (!$Scene -or $Scene -eq 'mesh-transform') {
                    $before = $script:meshCenter
                    if (($generation -eq 1 -and $before -gt 40) -or ($generation -eq 2 -and $before -lt 60)) { continue }
                    Start-Sleep -Milliseconds 450
                    if (!(Save-GeometryScreenshot "$LogPath.motion-$generation.png" $generation) -or
                        [Math]::Abs($script:meshCenter - $before) -lt 2) { continue }
                }
                return $presentation
            }
        }
        Start-Sleep -Milliseconds 150
    } while ((Get-Date) -lt $deadline)
    throw "未验证第 $generation 代窗口的像素与实际呈现，见 $LogPath"
}

function Save-GeometryScreenshot([string]$path, [int]$generation) {
    $nonce = [guid]::NewGuid().ToString('N')
    Invoke-Device shell am start -W -n $activity -a org.panguengine.presentationcheck.CAPTURE --es capture $nonce | Out-Null
    $deadline = [DateTime]::UtcNow.AddSeconds(4)
    do {
        $messages = @(Invoke-Device logcat -b main -d -v threadtime --pid=$activityPid -s 'PanguPresentationProbe:I')
        $capture = ConvertFrom-PresentationCapture $messages $nonce
        if ($capture) { break }
        Start-Sleep -Milliseconds 50
    } while ([DateTime]::UtcNow -lt $deadline)
    if (!$capture) { throw 'The debug test Activity did not report PixelCopy. Check the probe APK and API level.' }
    if (!(Test-PresentationCapture $capture $activityPid $generation $capture.Width $capture.Height)) {
        "PixelCopy $($capture.Status), pid=$($capture.ProcessId), generation=$($capture.Generation)" |
            Set-Content -LiteralPath "$path.capture" -Encoding utf8
        return $false
    }
    $remote = "files/pangu-frame-$nonce.png"
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $adb
    $info.Arguments = ($device + @('exec-out', 'run-as', $package, 'cat', $remote)) -join ' '
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $process = [Diagnostics.Process]::Start($info)
    try {
        $image = [IO.File]::Create($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($path))
        try { $process.StandardOutput.BaseStream.CopyTo($image) }
        finally { $image.Dispose() }
        $process.WaitForExit()
        if ($process.ExitCode -ne 0) { throw "屏幕截图失败，见 $path" }
    } finally { $process.Dispose() }

    # 使用探针从 Surface 拷贝的图像尺寸计算采样点。
    $bitmap = [System.Drawing.Bitmap]::new($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($path),
                                          $true)
    try {
        if (!(Test-PresentationCapture $capture $activityPid $generation $bitmap.Width $bitmap.Height)) { return $false }
        "PixelCopy pid=$($capture.ProcessId) generation=$generation size=$($bitmap.Width)x$($bitmap.Height) nonce=$nonce" |
            Set-Content -LiteralPath "$path.capture" -Encoding utf8
        switch ($Scene) {
            'retained-scene' {
                $positions = @(@(28.5, 60), @(74, 60), @(46, 60), @(5.5, 10))
                $expected = @('E82D1C', '36D28F', 'FFB433', '000000')
                $tolerances = @(16, 16, 16, 4)
            }
            'clear' {
                $positions = @(@(25, 40), @(75, 60))
                $expected = @('3F99C8', '3F99C8')
                $tolerances = @(24, 24)
            }
            'triangle' {
                $positions = @(@(25, 40), @(25, 60), @(75, 40), @(75, 60))
                $expected = if ($generation -eq 1) { @('6C6CDA', 'A0A095', '000000', '000000') }
                            else { @('000000', '000000', '6CDA6C', 'A095A0') }
                $tolerances = if ($generation -eq 1) { @(36, 20, 4, 4) } else { @(4, 4, 36, 20) }
            }
            'indexed-mesh' {
                $positions = @(@(31.25, 31.25), @(68.75, 68.75), @(5, 50))
                $expected = @('00BC00', 'BC0000', '000000')
                $tolerances = @(32, 32, 4)
            }
            default {
                # 四边形水平移动。采样三条扫描线，验证红绿插值和空白背景。
                $samples = @(foreach ($y in 42, 50, 58) {
                    foreach ($x in 2..98) {
                        $bitmap.GetPixel([int]($bitmap.Width * $x / 100), [int]($bitmap.Height * $y / 100))
                    }
                })
                $red = @($samples | Where-Object { $_.R -gt 80 -and $_.G -lt 20 -and $_.B -lt 20 }).Count
                $green = @($samples | Where-Object { $_.G -gt 80 -and $_.R -lt 20 -and $_.B -lt 20 }).Count
                $black = @($samples | Where-Object { ($_.R + $_.G + $_.B) -lt 12 }).Count
                $columns = @(for ($i = 0; $i -lt $samples.Count; $i++) {
                    if (($samples[$i].R + $samples[$i].G) -gt 80) { 2 + $i % 97 }
                })
                if (!$columns.Count) { return $false }
                $script:meshCenter = ($columns | Measure-Object -Average).Average
                "red=$red green=$green black=$black center=$script:meshCenter" | Set-Content -LiteralPath "$path.pixels"
                return ($red -ge 5 -and $green -ge 5 -and $black -ge 120)
            }
        }
        $colors = @(foreach ($position in $positions) {
            $pixel = $bitmap.GetPixel([Math]::Floor($bitmap.Width * $position[0] / 100),
                                     [Math]::Floor($bitmap.Height * $position[1] / 100))
            '{0:X2}{1:X2}{2:X2}' -f $pixel.R, $pixel.G, $pixel.B
        })
        "$($bitmap.Width)x$($bitmap.Height) $($colors -join ' ')" | Set-Content -LiteralPath "$path.pixels" -Encoding utf8
        return (Test-PresentationPixels $colors $expected $tolerances)
    } finally { $bitmap.Dispose() }
}

function Assert-OriginForeground {
    $current = @(Invoke-Device shell pidof $package)
    $focus = @(Invoke-Device shell dumpsys window windows) -match 'mCurrentFocus='
    # 部分 Android 16 设备仅在 displays 子命令中报告当前焦点。
    if (!$focus.Count) {
        # 投屏时无焦点的附加显示也会列出 mCurrentFocus=null。
        $focus = @(Invoke-Device shell dumpsys window displays) -match 'mCurrentFocus=' -notmatch 'mCurrentFocus=null\s*$'
    }
    if ($current.Count -ne 1 -or $current[0] -ne $activityPid -or $focus.Count -ne 1 -or
        $focus[0] -notmatch [regex]::Escape($activity)) {
        throw 'OriginGame Activity lost focus or changed process.'
    }
}

if (($UseInstalledApk -or $ManualTouch) -and !$StageRun) { throw 'OriginGame options require -StageRun.' }
if ($StageRun) {
    if (!$Serial -or $ProjectPackage -cne 'org.panguengine.originassets' -or
        $StageRun -cnotmatch '^[0-9a-f]{24}$' -or $ApkHash -cnotmatch '^[0-9a-f]{64}$' -or
        (Get-FileHash -LiteralPath $Apk -Algorithm SHA256).Hash -ne $ApkHash) {
        throw 'Invalid OriginGame test receipt or device.'
    }
    if ($UseInstalledApk) {
        # 两个链接模式共用包名，手动安装后必须核对实际运行的单 APK。
        $paths = @(Invoke-Device shell pm path $package)
        if ($paths.Count -ne 1 -or $paths[0] -notmatch '^package:(/[-a-zA-Z0-9_./~=+]+/base[.]apk)$') {
            throw 'Expected one installed OriginGame APK.'
        }
        $digest = @(Invoke-Device shell sha256sum $Matches[1])
        if ($digest.Count -ne 1 -or ($digest[0] -split '\s+')[0] -ne $ApkHash) {
            throw 'Installed APK does not match the OriginGame receipt.'
        }
    } else {
        $install = @(Invoke-Device install -r $Apk)
        if (!($install -match '^Success$')) { throw 'Verified APK install failed.' }
    }
    $prior = [string](Invoke-Device shell getprop debug.pangu.origin_assets)
    try {
        Invoke-Device shell am force-stop $package | Out-Null
        Invoke-Device shell setprop debug.pangu.origin_assets run
        Invoke-Device shell am start -W -n $activity --es scene /Game/Scenes/origin.scene --es panguStageRun $StageRun | Out-Null
        $activityPid = [string](Invoke-Device shell pidof $package)
        if ($activityPid -notmatch '^\d+$') { throw 'Missing OriginGame PID.' }
        Wait-ActivityLog 'stage-present window=1 renderer=1 touch=0$'
        $first = Wait-ActivityPresentation 1
        Assert-OriginForeground
        if ($ManualTouch) {
            Write-Host 'Tap the game screen once within 90 seconds.'
        } else {
            Invoke-Device shell input tap 160 200
        }
        Wait-ActivityLog 'stage-touch .* action=1 .* generation=1 renderer=1$' -timeoutSeconds $(if ($ManualTouch) { 90 } else { 20 })
        Wait-ActivityLog 'stage-present window=1 renderer=1 touch=1$'
        $touched = Wait-ActivityPresentation 2 $first -SameWindow
        Assert-OriginForeground
        Invoke-Device shell am start -W -a android.intent.action.MAIN -c android.intent.category.HOME | Out-Null
        Wait-ActivityLog 'window-retired generation=1$'
        Invoke-Device shell am start -W -n $activity | Out-Null
        Wait-ActivityLog 'stage-present window=2 renderer=1 touch=0$'
        $resumed = Wait-ActivityPresentation 3 $touched
        Assert-OriginForeground
        Invoke-Device shell setprop debug.pangu.origin_assets reopen
        Wait-ActivityLog 'stage-present window=2 renderer=2 touch=0$'
        # 重开日志出现后再取基线，排除已排队的旧设备帧。
        $baseline = Wait-ActivityPresentation 4 $resumed -SameWindow
        $null = Wait-ActivityPresentation 5 $baseline -SameWindow
        Assert-OriginForeground
        Invoke-Device shell setprop debug.pangu.origin_assets stop
        Wait-ActivityLog 'host-closed$'
        $log = Get-Content -LiteralPath $LogPath
        $order = @(
            "stage-run $StageRun scene=/Game/Scenes/origin[.]scene$"
            'stage-mapping 00000000000000000000000000003000$'
            'window-ready generation=1$'
            'stage-present window=1 renderer=1 touch=0$'
            'stage-touch .* action=0 .* generation=1 renderer=1$'
            'stage-touch .* action=1 .* generation=1 renderer=1$'
            'stage-present window=1 renderer=1 touch=1$'
            'activity-paused$'
            'window-retired generation=1$'
            'window-ready generation=2$'
            'stage-present window=2 renderer=1 touch=0$'
            'stage-present window=2 renderer=2 touch=0$'
            'stage-provider-released$'
            'activity-destroyed$'
            'host-closed$'
        )
        $index = 0
        foreach ($line in $log) {
            if ($line -match $order[$index]) { $index++ }
            if ($index -eq $order.Count) { break }
        }
        if ($index -ne $order.Count -or @($log -match 'stage-provider-released$').Count -ne 1) {
            throw "Incomplete OriginGame lifecycle at event $index, see $LogPath"
        }
        "verified device=$Serial pid=$activityPid run=$StageRun apk=$ApkHash"
    } finally {
        try { Invoke-Device shell am force-stop $package | Out-Null }
        finally {
            $quoted = "'" + $prior.Replace("'", "'\''") + "'"
            Invoke-Device shell setprop debug.pangu.origin_assets $quoted
        }
    }
    return
}
if ($ProjectPackage) { Add-Type -AssemblyName System.Drawing }
Invoke-Device shell pm path $package | Out-Null
if ($ProjectPackage) {
    $resolved = @(Invoke-Device shell cmd package resolve-activity --brief -a android.intent.action.MAIN -c android.intent.category.LAUNCHER $package)
    $component = $resolved | Where-Object { $_ -like "$package/*" } | Select-Object -Last 1
    if ($component -ne "$package/org.panguengine.presentationcheck.PresentationProbeActivity" -and
        $component -ne "$package/.PresentationProbeActivity") {
        throw 'The installed Project APK requires -PpanguPresentationProbe=true and the agdkDebug variant for pixel observation.'
    }
    $activity = $component
    Invoke-Device shell run-as $package pwd | Out-Null
}
Invoke-Device shell am force-stop $package | Out-Null
$previousTriangle = $null
$previousRetained = $null
$retained = $Scene -eq 'retained-scene'
try {
    if ($retained) {
        $previousRetained = [string](Invoke-Device shell getprop debug.pangu.retained_scene)
        Invoke-Device shell setprop debug.pangu.retained_scene run
    }
    if ($Scene -eq 'triangle') {
        $previousTriangle = [string](Invoke-Device shell getprop debug.pangu.origin_triangle)
        Invoke-Device shell setprop debug.pangu.origin_triangle initial
    }
    $sceneArgs = if ($Scene) { @('--es', 'scene', $Scene) } else { @() }
    Invoke-Device shell am start -W -n $activity @sceneArgs | Out-Null
    $activityPid = (Invoke-Device shell pidof $package | Select-Object -First 1)
    if ($activityPid -notmatch '^\d+$') { throw 'NativeActivity 进程启动失败。' }
    Wait-ActivityLog 'window-ready generation=1$'
    $firstPresentation = Wait-ActivityPresentation 1
    if ($retained) {
        Wait-ActivityLog 'TVB2 GPU mean size=\d+x\d+ quality=TVB2-1x samples=60'
        $firstUploads = @(Get-Content -LiteralPath $LogPath | Select-String 'Scene mesh uploaded: scene=\d+ member=\S+' |
            ForEach-Object { $_.Matches[0].Value } | Sort-Object)
        if ($firstUploads.Count -ne 3 -or @($firstUploads | Select-Object -Unique).Count -ne 3) {
            throw "Unexpected initial mesh uploads: $firstUploads"
        }
    }
    if (!$ProjectPackage) { Wait-ActivityLog 'vulkan-present-requests=120$' }

    Invoke-Device shell am start -W -a android.intent.action.MAIN -c android.intent.category.HOME | Out-Null
    Wait-ActivityLog 'activity-paused$'
    Wait-ActivityLog 'window-retired generation=1$'
    if ($Scene -eq 'triangle') { Invoke-Device shell setprop debug.pangu.origin_triangle updated }
    Invoke-Device shell am start -W -n $activity | Out-Null
    Wait-ActivityLog 'window-ready generation=2$'
    $null = Wait-ActivityPresentation 2 $firstPresentation
    if ($retained) {
        $resumedPid = [string](Invoke-Device shell pidof $package | Select-Object -First 1)
        if ($resumedPid -ne $activityPid) { throw 'Activity did not resume in the original process' }
        Invoke-Device shell setprop debug.pangu.retained_scene stop
        Wait-ActivityLog 'host-closed$'

        $log = Get-Content -LiteralPath $LogPath
        $resumedUploads = @($log | Select-String 'Scene mesh uploaded: scene=\d+ member=\S+' |
            ForEach-Object { $_.Matches[0].Value } | Sort-Object)
        if ($resumedUploads.Count -ne 3 -or (Compare-Object -ReferenceObject $firstUploads -DifferenceObject $resumedUploads)) {
            throw "Mesh resources changed across Surface retirement: $resumedUploads"
        }
        if (($log -join "`n") -notmatch '(?s)window-ready generation=1.*window-retired generation=1.*window-ready generation=2.*window-retired generation=2.*activity-destroyed.*host-closed') {
            throw "Unexpected retained-scene Surface lifecycle; see $LogPath"
        }
        "Retained scene presented on both Surfaces with the original mesh registrations; host closed."
        return
    }
    if ($ProjectPackage) {
        Invoke-Device shell am start -W -a android.intent.action.MAIN -c android.intent.category.HOME | Out-Null
        Wait-ActivityLog 'window-retired generation=2$'
        "已验证 $package 两代窗口的 SurfaceFlinger 呈现与场景像素。"
        return
    }
    Wait-ActivityLog 'host-closed$'

    $firstWindow = Select-String -LiteralPath $LogPath -Pattern "^\S+\s+\S+\s+$activityPid\s+(\d+)\s+I\s+PanguApplication:\s+window-ready generation=1$" |
        Select-Object -First 1
    if ($null -eq $firstWindow) { throw "找不到初始窗口事件，见 $LogPath" }
    $activityThread = $firstWindow.Matches[0].Groups[1].Value
    $lifecycle = (Get-Content -LiteralPath $LogPath | Where-Object { $_ -match "^\S+\s+\S+\s+$activityPid\s+$activityThread\s+" }) -join [char]10
    if ($lifecycle -notmatch '(?s)window-ready generation=1.*vulkan-present-requests=120.*window-retired generation=1.*window-ready generation=2.*vulkan-finished.*window-retired generation=2.*activity-destroyed.*host-closed') {
        throw "NativeActivity 窗口生命周期或呈现顺序不符，见 $LogPath"
    }
    "NativeActivity and Vulkan presentation verified in process $activityPid on thread $activityThread"
} finally {
    try { Invoke-Device shell am force-stop $package | Out-Null }
    finally {
        if ($null -ne $previousRetained) {
            $quoted = "'" + $previousRetained.Replace("'", "'\''") + "'"
            Invoke-Device shell setprop debug.pangu.retained_scene $quoted
        }
        if ($null -ne $previousTriangle) {
            $quoted = "'" + $previousTriangle.Replace("'", "'\''") + "'"
            Invoke-Device shell setprop debug.pangu.origin_triangle $quoted
        }
    }
}
