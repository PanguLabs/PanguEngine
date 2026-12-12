param(
    [Parameter(Mandatory)][string]$LogPath,
    [string]$AndroidSdk = $env:ANDROID_HOME,
    [string]$Serial,
    [string]$ProjectPackage,
    [ValidateSet('clear', 'triangle', 'indexed-mesh', 'mesh-transform', 'retained-scene')][string]$Scene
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

function Wait-ActivityLog([string]$pattern) {
    $deadline = (Get-Date).AddSeconds(20)
    do {
        $messages = @(Invoke-Device logcat -b main -b crash -d -v threadtime --pid=$activityPid -s 'PanguApplication:V' 'PanguFirstFrame:V' 'The-Forge:V' 'libc:E')
        $messages | Set-Content -LiteralPath $LogPath -Encoding utf8
        if ($messages -match 'host-failed|vulkan-failed|Fatal signal') { throw "宿主失败，见 $LogPath" }
        if ($messages -match $pattern) { return }
        Start-Sleep -Milliseconds 300
    } while ((Get-Date) -lt $deadline)
    throw "等待 $pattern 超时，见 $LogPath"
}

function Wait-ActivityPresentation([int]$generation, $previous = $null) {
    $deadline = (Get-Date).AddSeconds(10)
    do {
        $presentation = Get-ActivityPresentation $activity
        if ($presentation -and $presentation.PresentTimes.Count -gt 0 -and
            (!$previous -or ($presentation.PresentTimes[-1] -gt $previous.PresentTimes[-1] -and
                ($previous.Layer -notmatch '#\d+$' -or $presentation.Layer -ne $previous.Layer)))) {
            @($presentation.Layer) + $presentation.Latency |
                Set-Content -LiteralPath "$LogPath.surface-$generation" -Encoding utf8
            $framePath = "$LogPath.window-$generation.png"
            if (!$ProjectPackage) { return $presentation }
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
