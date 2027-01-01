param(
    [Parameter(Mandatory = $true)][string]$Executable,
    [Parameter(Mandatory = $true)][string]$Project,
    [Parameter(Mandatory = $true)][string]$Evidence,
    [int]$AssetPid,
    [ValidateSet('Asset','Edit', 'Dock', 'Missing', 'Reopen', 'Game')][string]$Phase = 'Edit'
)

$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/../Renderer/Acceptance/Win32Observation.ps1"
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Text;

public static class InteractiveDesktop
{
    [StructLayout(LayoutKind.Sequential)]
    private struct GuiThreadInfo
    {
        public uint Size, Flags;
        public IntPtr Active, Focus, Capture, MenuOwner, MoveSize, Caret;
        public int Left, Top, Right, Bottom;
    }

    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool PostMessage(IntPtr window, uint message, UIntPtr key, IntPtr state);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetClassName(IntPtr window, StringBuilder name, int size);
    [DllImport("user32.dll")]
    public static extern bool IsIconic(IntPtr window);
    [DllImport("user32.dll")]
    public static extern IntPtr GetDesktopWindow();
    [DllImport("user32.dll")]
    public static extern uint GetDpiForWindow(IntPtr window);
    [DllImport("user32.dll")]
    public static extern bool SetForegroundWindow(IntPtr window);
    [DllImport("user32.dll")]
    public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr window, IntPtr pid);
    [DllImport("user32.dll")]
    private static extern bool GetGUIThreadInfo(uint thread, ref GuiThreadInfo information);
    public static double[] Panels(string path, double left, double top, double right, double bottom)
    {
        using (var bitmap = new Bitmap(path))
        {
            int x0 = (int)(bitmap.Width * left);
            int y0 = (int)(bitmap.Height * top);
            int width = (int)(bitmap.Width * right) - x0;
            int height = (int)(bitmap.Height * bottom) - y0;
            var results = new double[4];
            var background = bitmap.GetPixel(x0 + width / 2, y0 + height / 12);
            for (int side = 0; side != 2; ++side)
            {
                int row = y0 + (side == 0 ? 3 : 5) * height / 8;
                int first = side == 0 ? width / 20 : width / 2;
                int last = side == 0 ? width / 2 : 19 * width / 20;
                int count = 0, edge = -1;
                for (int x = first; x < last; x += 2)
                {
                    var pixel = bitmap.GetPixel(x0 + x, row);
                    int difference = Math.Abs(pixel.R - background.R) + Math.Abs(pixel.G - background.G)
                                     + Math.Abs(pixel.B - background.B);
                    if (difference > 32)
                    {
                        ++count;
                        if (edge == -1)
                            edge = x;
                    }
                }
                results[2 * side] = count * 2.0 / width;
                results[2 * side + 1] = count == 0 ? -1.0 : (double)edge / width;
            }
            return results;
        }
    }

    public static double[] SceneView(string path, int row)
    {
        using (var bitmap = new Bitmap(path))
        {
            int x = bitmap.Width / 2;
            int color = bitmap.GetPixel(x, row).ToArgb();
            int left = x, right = x, top = row, bottom = row;
            while (left > 0 && bitmap.GetPixel(left - 1, row).ToArgb() == color) --left;
            while (right + 1 < bitmap.Width && bitmap.GetPixel(right + 1, row).ToArgb() == color) ++right;
            // 诊断文字覆盖顶部时，沿靠近视口右缘的背景色取上下边界。
            x = right - (right - left) / 200;
            while (top > 0 && bitmap.GetPixel(x, top - 1).ToArgb() == color) --top;
            while (bottom + 1 < bitmap.Height && bitmap.GetPixel(x, bottom + 1).ToArgb() == color) ++bottom;
            if (right - left < bitmap.Width / 3 || bottom - top < bitmap.Height / 2)
                throw new InvalidOperationException("The captured client lacks the central scene viewport");
            return new double[] { left / (double)bitmap.Width, top / (double)bitmap.Height,
                (right + 1) / (double)bitmap.Width, (bottom + 1) / (double)bitmap.Height };
        }
    }

    public static void TextImage(string input, string output, bool toolbar, int scale, int threshold)
    {
        using (var image = new Bitmap(input))
        using (var copy = new Bitmap(image.Width, toolbar ? 36 : image.Height, PixelFormat.Format32bppArgb))
        {
            using (var graphics = Graphics.FromImage(copy))
                graphics.DrawImageUnscaled(image, 0, 0);
            var data = copy.LockBits(new Rectangle(0, 0, copy.Width, copy.Height),
                ImageLockMode.ReadWrite, PixelFormat.Format32bppArgb);
            var pixels = new byte[data.Stride * data.Height];
            try
            {
                Marshal.Copy(data.Scan0, pixels, 0, pixels.Length);
                for (int i = 0; i < pixels.Length; i += 4)
                {
                    byte value = pixels[i] > threshold && pixels[i + 1] > threshold && pixels[i + 2] > threshold ? (byte)0 : (byte)255;
                    pixels[i] = pixels[i + 1] = pixels[i + 2] = value;
                    pixels[i + 3] = 255;
                }
                Marshal.Copy(pixels, 0, data.Scan0, pixels.Length);
            }
            finally { copy.UnlockBits(data); }
            using (var scaled = new Bitmap(copy, copy.Width * scale, copy.Height * scale))
                scaled.Save(output, ImageFormat.Png);
        }
    }

    public static string WindowClass(IntPtr window)
    {
        var name = new StringBuilder(128);
        GetClassName(window, name, name.Capacity);
        return name.ToString();
    }

    public static void Send(IntPtr window, uint message, uint value, int state)
    {
        if (!PostMessage(window, message, new UIntPtr(value), new IntPtr(state)))
            throw new InvalidOperationException("Win32 message delivery failed: " + Marshal.GetLastWin32Error());
    }

    public static void Position(IntPtr window, int x, int y)
    {
        Send(window, 0x0200, 0, (y << 16) | (x & 0xffff));
    }

    private static GuiThreadInfo QueryThread(IntPtr window)
    {
        uint thread = GetWindowThreadProcessId(window, IntPtr.Zero);
        var information = new GuiThreadInfo { Size = (uint)Marshal.SizeOf(typeof(GuiThreadInfo)) };
        if (thread == 0 || !GetGUIThreadInfo(thread, ref information))
            throw new InvalidOperationException("Could not inspect the owned product GUI thread");
        return information;
    }

    public static IntPtr CaptureOwner(IntPtr window) { return QueryThread(window).Capture; }
    public static IntPtr FocusOwner(IntPtr window) { return QueryThread(window).Focus; }
}
'@

function Assert-Observed([bool]$condition, [string]$description) {
    if (!$condition) { throw $description }
    Write-Output "PASS $description"
}

function Assert-Window([IntPtr]$candidate) {
    if ($run.App.HasExited) { throw "Exited early: $($run.App.ExitCode)" }
    if ($candidate -eq [IntPtr]::Zero -or $candidate -ne $window -or
        [RendererDesktop]::Owner($candidate) -ne $run.App.Id) {
        throw "Wrong window for owned PID $($run.App.Id)"
    }
}

function Wait-Observed([scriptblock]$observe, [string]$description, [int]$timeout = 20) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        if ($run.App.HasExited) {
            throw "Exited early while waiting for $description (exit=$($run.App.ExitCode))"
        }
        if (& $observe) { return }
        Start-Sleep -Milliseconds 40
    } while ($timer.Elapsed.TotalSeconds -lt $timeout)
    throw "Timed out waiting for $description"
}

function Test-Rejection([string]$name, [string]$reason, [scriptblock]$action) {
    try {
        & $action | Out-Null
    }
    catch {
        if ($_.Exception.Message -notlike "*$reason*") { throw }
        Write-Output "RED $name - $($_.Exception.Message)"
        return
    }
    throw "Negative control accepted: $name"
}

# 只核对本轮子进程的 HWND、映像与客户区。
if ($Phase -eq 'Asset') {
    [RendererDesktop]::UsePhysicalPixels()
    $app = Get-Process -Id $AssetPid -ErrorAction Stop
    $run = @{App = $app}
    $window = [IntPtr]::Zero
    Wait-Observed {
        $app.Refresh()
        $script:window = $app.MainWindowHandle
        $window -ne [IntPtr]::Zero
    } 'Asset window' 60
    $expected = if ($Project -eq 'editor') { 'PanguSceneEditor' } else { 'PanguApplication' }
    function Confirm-AssetWindow {
        $app.Refresh()
        Assert-Window $app.MainWindowHandle
        if ($app.Path -ne (Resolve-Path -LiteralPath $Executable).Path -or
            [InteractiveDesktop]::WindowClass($window) -ne $expected -or [InteractiveDesktop]::IsIconic($window)) {
            throw "Asset capture identity mismatch for $AssetPid"
        }
    }
    Confirm-AssetWindow
    [Console]::WriteLine("$AssetPid $window")
    while ($name = [Console]::ReadLine()) {
        if ($name -notmatch '^[a-z0-9-]+$') { throw "Invalid asset checkpoint" }
        Confirm-AssetWindow
        if (![RendererDesktop]::Snapshot($window, (Join-Path $Evidence "$name.png"))) {
            throw "Asset capture failed"
        }
        Confirm-AssetWindow
        [Console]::WriteLine("$AssetPid $window")
    }
    return
}

function Start-Product([string]$arguments, [string]$class) {
    $label = if ($Phase -eq 'Game') { 'origin-scene' } else { 'interactive-editor' }
    $script:run = [ObservedRenderer]::new($Executable, $label, $arguments, $projectRoot, $true)
    if ($Phase -ne 'Game') {
        $engine = Split-Path (Split-Path $Executable)
        $run.ObservePreviewTools((Join-Path $engine 'BuildTools/PanguBuildTool'))
    }
    $script:window = [IntPtr]::Zero
    Wait-Observed {
        $run.App.Refresh()
        $script:window = $run.App.MainWindowHandle
        $window -ne [IntPtr]::Zero
    } 'owned product HWND'
    Assert-Window $window
    $actualClass = [InteractiveDesktop]::WindowClass($window)
    Write-Host "Effective DPI=$([InteractiveDesktop]::GetDpiForWindow($window))"
    if ($actualClass -ne $class) { throw "Wrong window class: '$actualClass', expected '$class'" }
    $script:observedProcesses = if ($Phase -eq 'Game') { $run.ValidateStartupMembers() } else { $run.ProcessCount }
    Assert-Window $window
    $null = [InteractiveDesktop]::SetForegroundWindow($window)
    if ([InteractiveDesktop]::GetForegroundWindow() -ne $window) {
        Assert-Window $window
        $null = [RendererDesktop]::SetWindowPos($window, [IntPtr]::Zero, 0, 0, 0, 0, 3)
        Send-Input 6 1
    }
    Write-Host "Foreground=$([InteractiveDesktop]::GetForegroundWindow() -eq $window)"
    $members = $run.JobMembers
    Write-Output "Owned PID=$($run.App.Id) HWND=$window class=$actualClass client=$([RendererDesktop]::ClientSize($window)) job=$members; total=$observedProcesses"
}

function Send-Input([uint32]$message, [uint32]$value = 0, [int]$state = 0) {
    Assert-Window $window
    [InteractiveDesktop]::Send($window, $message, $value, $state)
}

function Send-Point([uint32]$message, [int]$x, [int]$y, [uint32]$buttons = 0) {
    Send-Input $message $buttons (($y -shl 16) -bor $x)
}

function Set-Pointer([int]$x, [int]$y) {
    Assert-Window $window
    [InteractiveDesktop]::Position($window, $x, $y)
}

function Prepare-EditorClick {
    Assert-Window $window
    $focus = [InteractiveDesktop]::FocusOwner($window)
    if ($focus -eq $window) { return }
    # 仅在新的点击序列开始前沿用启动时的后台激活。不能在拖拽或按下期间重放输入。
    if ($focus -ne [IntPtr]::Zero -or [InteractiveDesktop]::IsIconic($window)) {
        throw 'Editor focus moved to another HWND or the owned window is minimized'
    }
    Write-Host 'Restoring editor thread focus before click'
    Send-Input 6 1
    Wait-Observed {
        Assert-Window $window
        [InteractiveDesktop]::FocusOwner($window) -eq $window
    } 'editor thread focus before click'
}

function Click-At([int]$x, [int]$y, [switch]$Double, [int]$hoverMilliseconds = 110) {
    Prepare-EditorClick
    Set-Pointer $x $y
    Start-Sleep -Milliseconds $hoverMilliseconds
    # 原生捕获切换可插入真实鼠标位置，按下和释放前都定位到本次观察的控件。
    Set-Pointer $x $y
    Send-Point 0x201 $x $y 1
    Start-Sleep -Milliseconds 115
    Send-Point 0x200 $x $y 1
    Send-Point 0x202 $x $y
    if ($Double) {
        Start-Sleep -Milliseconds 75
        Send-Point 0x201 $x $y 1
        Start-Sleep -Milliseconds 115
        Send-Point 0x202 $x $y
    }
    Start-Sleep -Milliseconds 240
}

function Send-Key([uint32]$key, [int]$scan, [uint32]$release = 0x101, [int]$hold = 90) {
    Send-Input 0x100 $key (1 -bor ($scan -shl 16))
    Start-Sleep -Milliseconds $hold
    $context = if ($release -eq 0x105) { 0x20000000 } else { 0 }
    Send-Input $release $key (1 -bor ($scan -shl 16) -bor [int]0xc0000000 -bor $context)
    Start-Sleep -Milliseconds 30
}

function Enter-Text([string]$text) {
    foreach ($character in $text.ToCharArray()) { Send-Input 0x102 ([uint32]$character) 1 }
    Start-Sleep -Milliseconds 120
}

function Save-Picture([string]$name) {
    Assert-Window $window
    $path = Join-Path $Evidence "$name.png"
    # 切换窗口状态或关闭弹窗时 PrintWindow 可能短暂不可用。仅重试取帧，不重发输入。
    Wait-Observed {
        Assert-Window $window
        [RendererDesktop]::Snapshot($window, $path)
    } "client pixels for $name" 1
    return $path
}

function Close-Product {
    Send-Input 0x10
    if (!$run.App.WaitForExit(15000)) { throw 'Owned product did not close normally' }
    $run.App.WaitForExit()
    Assert-Observed ($run.App.ExitCode -eq 0 -and [RendererDesktop]::Owner($window) -eq 0) 'normal exit and destroyed HWND'
    $total = $run.ProcessCount
    $run.VerifyPreviewTools()
    Write-Output "PASS verified all $total processes in the Editor preview job"
}

function Start-TextObservation {
    Add-Type -AssemblyName System.Runtime.WindowsRuntime
    $null = [Windows.Storage.StorageFile, Windows.Storage, ContentType = WindowsRuntime]
    $null = [Windows.Storage.Streams.IRandomAccessStream, Windows.Storage.Streams, ContentType = WindowsRuntime]
    $null = [Windows.Graphics.Imaging.BitmapDecoder, Windows.Foundation, ContentType = WindowsRuntime]
    $null = [Windows.Graphics.Imaging.SoftwareBitmap, Windows.Foundation, ContentType = WindowsRuntime]
    $null = [Windows.Media.Ocr.OcrEngine, Windows.Foundation, ContentType = WindowsRuntime]
    $null = [Windows.Media.Ocr.OcrResult, Windows.Foundation, ContentType = WindowsRuntime]
    $null = [Windows.Globalization.Language, Windows.Foundation, ContentType = WindowsRuntime]
    $script:asTask = [System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
        $_.Name -eq 'AsTask' -and $_.IsGenericMethod -and $_.GetParameters().Count -eq 1 -and
        $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1'
    } | Select-Object -First 1
    $script:ocr = [Windows.Media.Ocr.OcrEngine]::TryCreateFromLanguage([Windows.Globalization.Language]::new('en-US'))
    if (!$ocr) { throw 'Windows OCR en-US is required to recognize the editor controls' }
}

function Wait-Result($operation, [type]$type) {
    $task = $asTask.MakeGenericMethod($type).Invoke($null, @($operation))
    if (!$task.Wait(10000)) { throw "Windows OCR timed out ($type)" }
    return $task.Result
}

function Read-ClientText([string]$picture, [bool]$toolbar = $false, [int]$scale = 2, [int]$threshold = 110) {
    $capture = if ($picture) { $picture } else { Save-Picture 'current' }
    $path = Join-Path $Evidence 'ocr.png'
    [InteractiveDesktop]::TextImage($capture, $path, $toolbar, $scale, $threshold)
    $file = Wait-Result ([Windows.Storage.StorageFile]::GetFileFromPathAsync($path)) ([Windows.Storage.StorageFile])
    $stream = Wait-Result ($file.OpenAsync([Windows.Storage.FileAccessMode]::Read)) ([Windows.Storage.Streams.IRandomAccessStream])
    try {
        $decoder = Wait-Result ([Windows.Graphics.Imaging.BitmapDecoder]::CreateAsync($stream)) ([Windows.Graphics.Imaging.BitmapDecoder])
        $bitmap = Wait-Result ($decoder.GetSoftwareBitmapAsync()) ([Windows.Graphics.Imaging.SoftwareBitmap])
        try { return Wait-Result ($ocr.RecognizeAsync($bitmap)) ([Windows.Media.Ocr.OcrResult]) }
        finally { $bitmap.Dispose() }
    }
    finally { $stream.Dispose() }
}

function Normalize-Text([string]$text) {
    return ($text.ToLowerInvariant() -replace '[^a-z0-9]', '').Replace('1', 'l').Replace('0', 'o')
}

function Find-Control([string]$label, [int]$minimumY = 0, [int]$maximumY = 9999, [switch]$Word, [string]$picture) {
    if (!$picture) { $picture = Save-Picture 'current' }
    $is96Dpi = [InteractiveDesktop]::GetDpiForWindow($window) -eq 96
    # 对密集的纹理诊断保留原始字距，避免 OCR 把点号连进相邻字母。
    $nativeSize = if ($is96Dpi) { $label -eq 'Textures/tile.png' } else { $label -eq 'InvalidSyntax' }
    $scale = if ($nativeSize) { 1 } else { 2 }
    # 96 DPI 的小字在单次二值化时容易丢失细笔画。复用同一帧，只接受完整的目标文本。
    $thresholds = if ($is96Dpi) { 150, 95, 130, 180 } elseif ($label.StartsWith('/Game/')) { 110, 145, 180 } else { 110 }
    foreach ($threshold in $thresholds) {
        $observed = Read-ClientText $picture ($maximumY -le 30) $scale $threshold
        $point = Find-TextPoint $observed $label $minimumY $maximumY $scale -Word:$Word -FoldSimilarLetters:$is96Dpi
        if ($point) { return $point }
    }
    if ($maximumY -le 30) {
        # 裁切工具栏可能把短标签和相邻路径合并；完整截图再识别时仍限制原坐标范围。
        $observed = Read-ClientText $picture $false $scale 110
        return Find-TextPoint $observed $label $minimumY $maximumY $scale -Word:$Word -FoldSimilarLetters:$is96Dpi
    }
    return $null
}

function Find-TextPoint($observed, [string]$label, [int]$minimumY, [int]$maximumY, [int]$scale, [switch]$Word, [switch]$FoldSimilarLetters) {
    $expected = Normalize-Text $label
    # 小字号下 OCR 将小写 l 和大写 I 混淆，限长文本处理。
    $fold = ($FoldSimilarLetters -or $label.StartsWith('/Game/')) -and $expected.Length -ge 6
    if ($fold) { $expected = $expected.Replace('i', 'l') }
    $tokens = @(foreach ($line in $observed.Lines) {
        foreach ($token in $line.Words) {
            $rect = $token.BoundingRect
            $text = Normalize-Text $token.Text
            if ($fold) { $text = $text.Replace('i', 'l') }
            $x = $rect.X / $scale
            $y = $rect.Y / $scale
            if ($text -and $y -ge $minimumY -and $y -le $maximumY) {
                [pscustomobject]@{left = $x; right = $x + $rect.Width / $scale; y = $y + $rect.Height / (2 * $scale); text = $text}
            }
        }
    })
    foreach ($start in $tokens) {
        $point = @{x = [int](($start.left + $start.right) / 2); y = [int]$start.y}
        if ($start.text -eq $expected -or (!$Word -and $start.text.Contains($expected))) { return $point }
        if (!$expected.StartsWith($start.text) -and
            ($Word -or !$start.text.EndsWith($expected.Substring(0, [Math]::Min(5, $expected.Length))))) { continue }
        $joined = $start.text
        $right = $start.right
        $neighbors = $tokens | Where-Object {
            $_.left -ge $start.right - 2 -and [Math]::Abs($_.y - $start.y) -lt 9
        } | Sort-Object left
        foreach ($next in $neighbors) {
            if ($next.left - $right -gt 45) { break }
            $joined += $next.text
            if ($label -eq 'InvalidSyntax') { $joined = $joined.Replace('sgntax', 'syntax') }
            # 150% 缩放时 OCR 偶尔将路径分隔符识别为独立的 I。
            if ($expected.StartsWith('gamescenes')) { $joined = $joined -replace '^game[il]?scenes[il]?(?=variant|duplicate|companion)', 'gamescenes' }
            $right = $next.right
            if ($joined -eq $expected -or (!$Word -and $joined.Contains($expected))) {
                $point.x = [int](($start.left + $right) / 2)
                return $point
            }
        }
    }
    return $null
}

function Wait-Control([string]$label, [int]$minimumY = 0, [int]$maximumY = 9999, [switch]$Word) {
    $end = [DateTime]::UtcNow.AddSeconds(8)
    do {
        $point = Find-Control $label $minimumY $maximumY -Word:$Word
        if ($point) { return $point }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $end)
    throw "Control '$label' missing in client pixels: $((Read-ClientText).Text)"
}

function Click-Control([string]$label, [int]$minimumY = 0, [int]$maximumY = 9999, [switch]$Word, [switch]$Double) {
    $point = Wait-Control $label $minimumY $maximumY -Word:$Word
    Write-Host "Click $label at $($point.x),$($point.y)"
    Click-At $point.x $point.y -Double:$Double
}

function Read-Panels([string]$picture, [switch]$RequireBoth, [switch]$Quiet) {
    $capture = Save-Picture $picture
    $panels = [InteractiveDesktop]::Panels($capture, $view[0], $view[1], $view[2], $view[3])
    if ($RequireBoth -and ($panels[0] -lt .035 -or $panels[2] -lt .035)) {
        throw "Missing target pixels ($picture): $panels"
    }
    if (!$Quiet) { Write-Host "$picture panel coverage and leading edges: $panels" }
    return $panels
}

function Set-SceneView {
    $width, $height = [RendererDesktop]::ClientSize($window) -split 'x'
    $capture = Save-Picture 'viewport'
    $script:view = [InteractiveDesktop]::SceneView($capture, [int](.10 * [int]$height))
}

function Assert-Pose($before, $after, [string]$label, [double]$minimumDelta, [double]$maximumDelta) {
    $delta = $after[3] - $before[3]
    $position = "Left $($before[1]) -> $($after[1]), SlidingDoor $($before[3]) -> $($after[3])"
    Assert-Observed ([Math]::Abs($after[1] - $before[1]) -le .01 -and $delta -ge $minimumDelta -and $delta -le $maximumDelta) "$label ($position)"
}

function Wait-PanelPose($before, [string]$picture, [string]$label, [double]$minimumDelta, [double]$maximumDelta) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        $after = Read-Panels $picture -RequireBoth -Quiet
        $delta = $after[3] - $before[3]
        if ([Math]::Abs($after[1] - $before[1]) -le .01 -and $delta -ge $minimumDelta -and $delta -le $maximumDelta) {
            Assert-Pose $before $after $label $minimumDelta $maximumDelta | Write-Host
            return $after
        }
        Start-Sleep -Milliseconds 150
    } while ($timer.Elapsed.TotalSeconds -lt 12)
    throw "$label timed out (expected delta $minimumDelta to $maximumDelta, observed $delta)"
}

function File-Hash([string]$path) {
    $stream = [IO.File]::OpenRead($path)
    try {
        $sha = [Security.Cryptography.SHA256]::Create()
        try { return [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-', '') }
        finally { $sha.Dispose() }
    }
    finally { $stream.Dispose() }
}

function Compiled-Files {
    $files = @(Get-Item -LiteralPath (Join-Path $deployment 'ProjectRun.json'))
    $files += Get-Item -LiteralPath @((Join-Path $projectRoot 'AssetStage.json'), (Join-Path $projectRoot 'Project.toml'))
    $files += Get-ChildItem -LiteralPath (Join-Path $projectRoot 'Assets/Textures') -File -Recurse
    $files += Get-ChildItem -LiteralPath (Join-Path $deployment 'CompiledShaders') -File -Recurse
    return (($files | Sort-Object FullName | ForEach-Object {
        "$($_.FullName) $($_.LastWriteTimeUtc.Ticks) $(File-Hash $_.FullName)"
    }) -join [Environment]::NewLine)
}

function Assert-CompiledFiles([string]$before, [string]$label) {
    $after = Compiled-Files
    $before | Set-Content (Join-Path $Evidence "$Phase-compiled-before.txt")
    $after | Set-Content (Join-Path $Evidence "$Phase-compiled-after.txt")
    Assert-Observed ($after -ceq $before) $label
}

function Focus-EditorField([int]$x, [int]$y) {
    Click-At $x $y
    Assert-Window $window
    # 若字段点击期间窗口已失焦，只重新定位字段。文本、提交键和保存操作均只发送一次。
    if ([InteractiveDesktop]::FocusOwner($window) -eq [IntPtr]::Zero) {
        Click-At $x $y
        Assert-Window $window
    }
    if ([InteractiveDesktop]::FocusOwner($window) -ne $window) { throw 'Editor lost focus before text entry' }
}

function Search-Assets([string]$query) {
    $refresh = Wait-Control 'Refresh' 400 9999 -Word
    $dpi = [InteractiveDesktop]::GetDpiForWindow($window) / 96.0
    $script:searchY = $refresh.y
    Focus-EditorField ([int](75 * $dpi)) $searchY
    # 用非打印的导航键选择单行文本，避免投递 Ctrl+A 时生成额外字符。
    Send-Key 0x24 0x147
    Send-Input 0x100 0x10 (1 -bor (0x2a -shl 16))
    try {
        Send-Key 0x23 0x14f
    }
    finally {
        Send-Input 0x101 0x10 (1 -bor (0x2a -shl 16) -bor [int]0xc0000000)
    }
    Start-Sleep -Milliseconds 80
    Enter-Text $query
}

function Refresh-Assets {
    $refresh = Wait-Control 'Refresh' 400 9999 -Word
    Click-At $refresh.x $refresh.y
}

function Open-Result([string]$label, [switch]$Single) {
    $dpi = [InteractiveDesktop]::GetDpiForWindow($window) / 96.0
    $point = Wait-Control "/Game/Scenes/$label" ($searchY + 9 * $dpi)
    Write-Host "Asset $label click at $($point.x),$($point.y) (search $searchY)"
    if ($Single) {
        Click-At $point.x $point.y
        return
    }
    for ($attempt = 0; $attempt -lt 3; ++$attempt) {
        Click-At $point.x $point.y -Double
        if ((Find-Control "/Game/Scenes/$label" 0 30) -or (Find-Control 'Save changes before opening' 120)) { return }
        Start-Sleep -Milliseconds 330
    }
    throw "Double click did not open or prompt for Scenes/$label"
}

function Assert-CurrentConflict {
    $null = Wait-Control 'Duplicate asset ID' 28 210
    $null = Wait-Control $variantKey 28 210
    # 当前文档提示只指出操作目标，两条冲突路径由同轮 Registry 面板给出。
    $diagnostics = Wait-Control 'Asset diagnostics' ($searchY + 12)
    if (!(Find-Control '/Game/Scenes/duplicate.scene' ($diagnostics.y + 8))) {
        Click-At $diagnostics.x $diagnostics.y
    }
    $null = Wait-Control '/Game/Scenes/duplicate.scene' ($diagnostics.y + 8)
    $null = Wait-Control $variantKey ($diagnostics.y + 8)
}

function Set-DoorPosition([string]$value, [switch]$Tabbed) {
    if ($Tabbed) { Select-EditorTab 'Hierarchy' 'SlidingDoor' }
    Click-Control 'SlidingDoor' 55 400 -Word
    if ($Tabbed) { Select-EditorTab 'Inspector' 'Local Position' }
    $heading = Wait-Control 'Local Position' 50 350
    $xLabel = Wait-Control 'X' $heading.y ($heading.y + 60) -Word
    Focus-EditorField ($xLabel.x - 32) $xLabel.y
    Enter-Text $value
    $null = Save-Picture 'position-draft'
    Send-Key 0x0d 0x1c -hold 170
    Start-Sleep -Milliseconds 900
}

function Wait-EditorTab([string]$name) {
    return Wait-Control $name 14 90 -Word
}

function Select-EditorTab([string]$name, [string]$content) {
    $tab = Wait-EditorTab $name
    for ($attempt = 0; $attempt -lt 3; ++$attempt) {
        Click-At $tab.x $tab.y -hoverMilliseconds 260
        if (Find-Control $content 50 400) { return }
    }
    throw "Tab '$name' did not display '$content'"
}

function Get-DoorPosition([string]$path) {
    # 保存时会短暂锁定原文件；只重试 Windows 的共享和字节锁冲突，避免阻塞原子替换。
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        try {
            $share = [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete
            $stream = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, $share)
            try {
                $reader = [IO.StreamReader]::new($stream)
                try { $text = $reader.ReadToEnd() }
                finally { $reader.Dispose() }
            }
            finally { $stream.Dispose() }
            break
        }
        catch {
            $code = $_.Exception.GetBaseException().HResult -band 0xffff
            if ($code -notin 32,33 -or $timer.ElapsedMilliseconds -ge 2000) { throw }
            Start-Sleep -Milliseconds 25
        }
    } while ($true)
    $document = $text | ConvertFrom-Json
    $door = $document.nodes | Where-Object { $_.name -eq 'SlidingDoor' }
    $position = $door.components[0].fields[0].value.json | ConvertFrom-Json
    return $position[12]
}

function Get-DirtyMarker([string[]]$readings) {
    # 同一帧中只要一次读到星号，就不能判为已保存。未识别标题时保持未知。
    $dirty = $null
    foreach ($reading in $readings) {
        $text = $reading -replace '[^a-zA-Z0-9*]', ''
        if ($text -match 'variantscene(\*?)') {
            if ($Matches[1] -eq '*') { return $true }
            $dirty = $false
        }
    }
    return $dirty
}

function Assert-Dirty([bool]$expected) {
    Wait-Observed {
        $picture = Save-Picture 'current'
        $thresholds = if ([InteractiveDesktop]::GetDpiForWindow($window) -eq 96) { 150, 180 } else { 110 }
        $readings = foreach ($threshold in $thresholds) {
            (Read-ClientText $picture $true 2 $threshold).Text
        }
        $actual = Get-DirtyMarker $readings
        return $null -ne $actual -and $actual -eq $expected
    } "visible author dirty marker = $expected" 8
    Write-Output "PASS visible author dirty marker = $expected"
}

function Switch-Scene([string]$label) {
    Search-Assets $label
    Open-Result $label -Single
    Click-Control 'Open scene' ($searchY - 20) ($searchY + 18)
}

function Choose-Open([string]$choice) {
    $title = Wait-Control 'Save changes before opening' 150
    Click-Control $choice ($title.y + 8) ($title.y + 100) -Word
    Wait-Observed { !(Find-Control 'Save changes before opening' 150) } "the open decision to close after $choice" 8
}

function Resize-Product([int]$width, [int]$height) {
    Assert-Window $window
    $before = [RendererDesktop]::ClientSize($window)
    $outer = [RendererDesktop]::WindowSize($window)
    $clientWidth, $clientHeight = $before -split 'x'
    if (![RendererDesktop]::SetWindowPos($window, [IntPtr]::Zero, 35, 35,
            ($outer[0] - [int]$clientWidth + $width), ($outer[1] - [int]$clientHeight + $height), 0x0014)) {
        throw "Could not resize owned product from $before"
    }
    Wait-Observed { [RendererDesktop]::ClientSize($window) -eq "${width}x${height}" } 'resized client'
}

function Merge-Panels {
    for ($attempt = 1; $attempt -le 4; ++$attempt) {
        $from = Wait-EditorTab 'Inspector'
        $target = Wait-EditorTab 'Hierarchy'
        Assert-Window $window
        Set-Pointer $from.x $from.y
        Start-Sleep -Milliseconds 220
        Send-Point 0x201 $from.x $from.y 1
        Start-Sleep -Milliseconds 160
        Send-Point 0x202 $from.x $from.y
        Start-Sleep -Milliseconds 450
        Set-Pointer $from.x $from.y
        Start-Sleep -Milliseconds 120
        Send-Point 0x201 $from.x $from.y 1
        Start-Sleep -Milliseconds 140
        Write-Host "Dock attempt $attempt from $($from.x),$($from.y) to $($target.x),$($target.y); capture=$([InteractiveDesktop]::CaptureOwner($window))"
        $dragY = $from.y + 145
        Set-Pointer $from.x $dragY
        Start-Sleep -Milliseconds 520
        Assert-Window $window
        $foreground = [InteractiveDesktop]::GetForegroundWindow()
        $capture = [InteractiveDesktop]::CaptureOwner($window)
        $stable = $foreground -eq [InteractiveDesktop]::GetForegroundWindow()
        $expectedCapture = if ($foreground -eq $window) { $window } else { [IntPtr]::Zero }
        Write-Host "Dock attempt $attempt after undocking; capture=$capture"
        $undockedPicture = Save-Picture "dock-undocked-$attempt"
        Set-Pointer $target.x $target.y
        Start-Sleep -Milliseconds 280
        Write-Host "Dock attempt $attempt over target; capture=$([InteractiveDesktop]::CaptureOwner($window))"
        $null = Save-Picture "dock-preview-$attempt"
        Send-Point 0x202 $target.x $target.y
        Start-Sleep -Milliseconds 500
        $after = Find-Control 'Inspector' 14 90 -Word
        if ($after -and $stable -and $capture -eq $expectedCapture -and [Math]::Abs($after.y - $target.y) -lt 10 -and [Math]::Abs($after.x - $target.x) -lt 220) {
            if (Find-Control 'Inspector' ($dragY - 24) ($dragY + 26) -Word -picture $undockedPicture) {
                Write-Output 'PASS captured the detached Inspector during the drag'
            }
            Write-Output 'PASS dragged Inspector and Hierarchy into adjacent tabs'
            $null = Save-Picture 'docked'
            return
        }
    }
    throw 'Inspector did not detach and dock with Hierarchy'
}

function Assert-SameDock {
    $layout = Get-Content -Raw -LiteralPath "$env:PANGU_EDITOR_LAYOUT_PATH.v2.ini"
    $hierarchy = [regex]::Match($layout, '(?s)\[Window\]\[Hierarchy\][^\[]*?DockId=(0x[0-9A-F]+)')
    $inspector = [regex]::Match($layout, '(?s)\[Window\]\[Inspector\][^\[]*?DockId=(0x[0-9A-F]+)')
    Assert-Observed ($hierarchy.Success -and $inspector.Success -and $hierarchy.Groups[1].Value -eq $inspector.Groups[1].Value) 'persisted Hierarchy and Inspector share one dock node'
}

function Assert-RecoveredWindow {
    $before = Read-Panels 'before-minimize' -RequireBoth
    Send-Input 0x112 0xf020
    Wait-Observed { [InteractiveDesktop]::IsIconic($window) } 'owned Editor minimized'
    Send-Input 0x112 0xf120
    Wait-Observed { ![InteractiveDesktop]::IsIconic($window) } 'owned Editor restored'
    $null = Wait-Control 'Refresh' 400 9999 -Word
    Assert-Pose $before (Read-Panels 'restored' -RequireBoth) 'minimize/restore preserves the rendered author pose' -.01 .01
}

function Assert-GameClicks([string]$expected, [string]$label) {
    Assert-Window $window
    $trace = [regex]::Matches($run.Output, '(?m)^pie-left=(down|up)\r?$')
    $actual = ($trace | ForEach-Object { $_.Groups[1].Value }) -join ','
    Assert-Observed ($actual -eq $expected) "$label (PIE left: '$actual', expected '$expected')"
}

function Request-GameCapture([int]$x, [int]$y) {
    Assert-Window $window
    $foreground = [InteractiveDesktop]::GetForegroundWindow()
    Set-Pointer $x $y
    Send-Point 0x204 $x $y 2
    Send-Point 0x205 $x $y
    Wait-Observed { $run.Output -match 'pie-capture=' } 'PIE capture ticket'
    Assert-Window $window
    $capture = [InteractiveDesktop]::CaptureOwner($window)
    Assert-Observed ($foreground -eq [InteractiveDesktop]::GetForegroundWindow()) 'stable foreground during PIE capture'
    if ($foreground -eq $window) {
        Assert-Observed ($run.Output -match 'pie-capture=1 diagnostic=' -and $capture -eq $window) 'PIE acquired native capture before Stop'
    }
    else {
        Assert-Observed ($run.Output -match 'pie-capture=2 diagnostic=Native window does not have focus' -and
            $capture -eq [IntPtr]::Zero) 'background PIE rejected capture; foreground acquisition and release unverified'
    }
}

function Exercise-Play($saved) {
    $diskHash = File-Hash $scene
    Set-DoorPosition '0.62'
    $authored = Read-Panels 'unsaved-author-pose' -RequireBoth
    Assert-Pose $saved $authored 'unsaved author edit moves the door' .025 .09
    Click-Control 'Play' 0 30 -Word
    $stop = Wait-Control 'Stop' 0 30 -Word
    $playing = Read-Panels 'play-unsaved-start' -RequireBoth
    Assert-Pose $authored $playing 'PIE starts at unsaved author pose' -.01 .01
    Assert-Observed ((File-Hash $scene) -eq $diskHash) 'starting PIE did not write the author document'

    $open = Exercise-DoorMotion $playing 'play' 0x105
    Send-Key 0x1b 1
    Send-Key 0x45 0x12
    Start-Sleep -Milliseconds 900
    Assert-Pose $open (Read-Panels 'play-escape' -RequireBoth) 'Esc returns keys to Editor' -.009 .009

    $width, $height = [RendererDesktop]::ClientSize($window) -split 'x'
    $cx = [int]([int]$width * .5)
    $cy = [int]([int]$height * .53)
    Click-At $cx $cy
    Assert-Pose $open (Read-Panels 'play-focus-click' -RequireBoth) 'first viewport click only reacquires focus' -.009 .009
    Assert-GameClicks '' 'focus click and release stayed out of PIE'
    Click-At $cx $cy
    Wait-Observed { $run.Output -match 'pie-left=up' } 'ordinary game click and release'
    Assert-GameClicks 'down,up' 'focused viewport delivered one complete click'
    $panel = Wait-EditorTab 'Hierarchy'
    Set-Pointer $panel.x ($panel.y + 100)
    Send-Point 0x201 $panel.x ($panel.y + 100) 1
    Start-Sleep -Milliseconds 160
    Set-Pointer $cx $cy
    Start-Sleep -Milliseconds 160
    Send-Point 0x202 $cx $cy
    Send-Key 0x45 0x12
    Start-Sleep -Milliseconds 600
    Assert-Pose $open (Read-Panels 'panel-drag' -RequireBoth) 'panel drag across scene keeps editor focus' -.009 .009
    Click-At $cx $cy
    Assert-GameClicks 'down,up' 'panel drag and refocus pair stayed out of PIE'
    Assert-Observed ([InteractiveDesktop]::CaptureOwner($window) -eq [IntPtr]::Zero) 'focus click release clears capture'
    Send-Key 0x45 0x12
    $beforeClose = Wait-PanelPose $open 'play-before-close' 'E delivered after focus reacquisition' -.045 -.015
    Send-Input 0x10
    $cancel = Wait-Control 'Cancel' 230 750 -Word
    Start-Sleep -Milliseconds 280
    $pausedA = File-Hash (Save-Picture 'close-pause-first')
    Start-Sleep -Milliseconds 3200
    $pausedB = File-Hash (Save-Picture 'close-pause-held')
    Assert-Observed ($pausedA -eq $pausedB) 'close confirmation freezes the actual presented frame'
    Click-At $cancel.x $cancel.y
    $resumed = Read-Panels 'close-cancel-resumed' -RequireBoth
    Assert-Pose $beforeClose $resumed 'Cancel preserves PIE pose and excludes paused time' -.028 .01
    Assert-Observed ((File-Hash $scene) -eq $diskHash) 'close cancellation leaves author bytes unchanged'
    $null = Wait-Control 'Stop' 0 30 -Word
    $locked = [IO.File]::Open($scene, 'Open', 'Read', 'Read')
    try {
        Send-Input 0x10
        # 提示语也以 Save 开头，只在 Cancel 所在的按钮行内定位。
        $cancel = Wait-Control 'Cancel' 230 750 -Word
        Click-Control 'Save' ($cancel.y - 12) ($cancel.y + 4) -Word
        $null = Wait-Control 'Could not save the current scene'
        $null = Wait-Control 'Stop' 0 30 -Word
        Assert-Observed ((File-Hash $scene) -eq $diskHash) 'failed close save preserves disk and PIE'
    }
    finally { $locked.Dispose() }
    Click-At $cx $cy
    Request-GameCapture $cx $cy
    Assert-GameClicks 'down,up' 'close dialog and refocus pair stayed out of PIE'
    Click-At $stop.x $stop.y
    Set-Pointer $cx $cy
    $null = Wait-Control 'Play' 0 30 -Word
    Assert-Pose $authored (Read-Panels 'play-stopped' -RequireBoth) 'Stop restores the unsaved author pose' -.01 .01
    Assert-Observed ([InteractiveDesktop]::CaptureOwner($window) -eq [IntPtr]::Zero) 'Stop leaves no native capture'
    Click-Control 'Play' 0 30 -Word
    $null = Wait-Control 'Stop' 0 30 -Word
    Assert-Pose $playing (Read-Panels 'play-restarted' -RequireBoth) 'second Play starts at the same author pose' -.01 .01
    Assert-Observed ([InteractiveDesktop]::CaptureOwner($window) -eq [IntPtr]::Zero) 'no stale capture on second Play'
    $exitSignal = Join-Path $projectRoot 'exit-pie'
    [IO.File]::WriteAllText($exitSignal, '')
    try {
        Send-Key 0x45 0x12
        $null = Wait-Control 'Play' 0 30 -Word
        Assert-Pose $authored (Read-Panels 'exit-stopped' -RequireBoth) 'ExitGame only stops PIE' -.01 .01
    }
    finally { Remove-Item -LiteralPath $exitSignal }
    @{closed = $playing; open = $open} | ConvertTo-Json | Set-Content (Join-Path $Evidence 'pie-pose.json')
}

function Exercise-DoorMotion($closed, [string]$name, [uint32]$firstRelease = 0x101) {
    Send-Key 0x45 0x12 $firstRelease
    $forward = Wait-PanelPose $closed "$name-midway-opening" "$name E moves the door before its endpoint" .012 .05
    Send-Key 0x45 0x12
    Test-Rejection 'swallowed second E' 'missing reversal' {
        Assert-Pose $forward $forward 'missing reversal' -.055 -.005
    } | Write-Host
    $null = Wait-PanelPose $forward "$name-reversing" "$name second E moves the door backwards" -.055 -.005
    $null = Wait-PanelPose $closed "$name-reversed" "$name reversing returns to the author pose" -.006 .006
    Send-Key 0x45 0x12
    return Wait-PanelPose $closed "$name-open" "$name door reaches its open end" .070 .09
}

$Executable = (Resolve-Path -LiteralPath $Executable).Path
$Project = (Resolve-Path -LiteralPath $Project).Path
$projectRoot = Split-Path -Parent $Project
$Evidence = (New-Item -Path $Evidence -ItemType Directory -Force).FullName
$env:PANGU_EDITOR_LAYOUT_PATH = Join-Path $Evidence 'layout.ini'
[RendererDesktop]::UsePhysicalPixels()
$run = $null
$searchY = 0
$deployment = Join-Path $projectRoot 'Build/Windows/Editor/Modular/Release'
$scene = Join-Path $projectRoot 'Assets/Scenes/variant.scene'
$companion = Join-Path $projectRoot 'Assets/Scenes/companion.scene'
$declared = Join-Path $projectRoot 'Assets/Textures/spare.png'
$duplicate = Join-Path $projectRoot 'Assets/Scenes/duplicate.scene'
$variantKey = '/Game/Scenes/variant.scene'
$projectArgs = '--project "' + $Project + '"'
$view = .212, .028, .776, .715
try {
    if ($Phase -eq 'Edit') {
        Assert-Observed ((Get-DirtyMarker @($variantKey, "$variantKey *")) -eq $true) 'second OCR reading recovers the dirty marker'
        Assert-Observed ($null -eq (Get-DirtyMarker @('', 'Save Undo'))) 'unreadable title cannot prove a clean document'
        Start-TextObservation
        $script:run = [ObservedRenderer]::new($Executable, 'interactive-editor', '--acceptance-invalid-option', $projectRoot, $true)
        try { Test-Rejection 'early exit' 'Exited early' { Wait-Observed { $false } 'frame' } }
        finally { $run.Dispose(); $script:run = $null }
        $artifacts = Compiled-Files
        Start-Product "$projectArgs --edit-scene" 'PanguSceneEditor'
        Test-Rejection 'wrong HWND' 'Wrong window' { Assert-Window ([InteractiveDesktop]::GetDesktopWindow()) }
        $null = Wait-Control 'No scene open'
        Set-SceneView
        Test-Rejection 'missing target pixels' 'Missing target pixels' { Read-Panels 'empty' -RequireBoth }

        Search-Assets 'spare.png'
        Click-Control 'Asset diagnostics' ($searchY + 12)
        $null = Wait-Control 'spare.png.meta' ($searchY + 12)
        Copy-Item -LiteralPath (Join-Path $projectRoot 'Assets/Textures/brick.png') -Destination $declared
        Refresh-Assets
        $null = Wait-Control 'spare.png' ($searchY + 12)
        Assert-Observed (!(Find-Control 'Asset diagnostics' ($searchY + 12))) 'refresh clears orphan sidecar'
        $artifacts = Compiled-Files
        $null = Save-Picture 'declared-source-restored'

        Copy-Item -LiteralPath $scene -Destination $duplicate
        Refresh-Assets
        $diagnostics = Wait-Control 'Asset diagnostics' ($searchY + 12)
        if (!(Find-Control '/Game/Scenes/duplicate.scene' ($diagnostics.y + 8))) {
            Click-At $diagnostics.x $diagnostics.y
        }
        $null = Wait-Control '/Game/Scenes/duplicate.scene' ($searchY + 12)
        $null = Wait-Control $variantKey ($searchY + 12)
        $null = Save-Picture 'duplicate-paths'
        Remove-Item -LiteralPath $duplicate
        Refresh-Assets
        Wait-Observed { !(Find-Control 'Asset diagnostics' ($searchY + 12)) } 'refresh to clear removed duplicate identity'

        Search-Assets 'variant.scene'
        Open-Result 'variant.scene' -Single
        $null = Wait-Control 'No scene open'
        $null = Wait-Control 'Open scene' ($searchY - 20) ($searchY + 20)
        Open-Result 'variant.scene'
        $null = Wait-Control $variantKey 0 30
        Wait-Observed {
            $sample = Read-Panels 'opened-by-browser' -Quiet
            $sample[0] -ge .035 -and $sample[2] -ge .035
        } 'both panels after asynchronous preview' 45
        Resize-Product 1480 950
        $null = Wait-EditorTab 'Hierarchy'
        Set-SceneView
        $closed = Read-Panels 'resized' -RequireBoth
        $initialHash = File-Hash $scene
        $prefab = Join-Path $projectRoot 'Assets/Prefabs/panel.prefab'
        $prefabHash = File-Hash $prefab

        Set-DoorPosition '0.62'
        Assert-Dirty $true
        $moved = Read-Panels 'edited-door' -RequireBoth
        Assert-Pose $closed $moved 'edit changes the SlidingDoor only' .035 .12
        Click-Control 'Undo' 0 30 -Word
        Assert-Dirty $false
        $undone = Read-Panels 'undone' -RequireBoth
        Assert-Pose $closed $undone 'undo restores the author pose' -.01 .01

        Set-DoorPosition '0.62'
        Copy-Item -LiteralPath $scene -Destination $duplicate
        Refresh-Assets
        Search-Assets 'variant.scene'
        $diagnostics = Wait-Control 'Asset diagnostics' ($searchY + 12)
        $dpi = [InteractiveDesktop]::GetDpiForWindow($window) / 96.0
        if (Find-Control '/Game/Scenes/duplicate.scene' ($diagnostics.y + 8 * $dpi)) {
            Click-At $diagnostics.x $diagnostics.y
            Wait-Observed { !(Find-Control '/Game/Scenes/duplicate.scene' ($diagnostics.y + 8 * $dpi)) } 'asset diagnostics to collapse'
        }
        $currentAsset = Wait-Control '/Game/Scenes/variant.scene' ($diagnostics.y + 9 * $dpi)
        Click-At $currentAsset.x $currentAsset.y
        Click-Control 'Open scene' ($searchY - 20) ($searchY + 18)
        Assert-CurrentConflict
        Assert-Dirty $true
        $null = Save-Picture 'current-scene-duplicate-open'
        Remove-Item -LiteralPath $duplicate
        Refresh-Assets
        Switch-Scene 'variant.scene'
        Wait-Observed { !(Find-Control 'Duplicate asset ID' 28 210) } 'opening current path to clear the old conflict'

        Copy-Item -LiteralPath $scene -Destination $duplicate
        Refresh-Assets
        Click-Control 'Play' 0 30 -Word
        Assert-CurrentConflict
        Assert-Observed (!(Find-Control 'Stop' 0 30 -Word)) 'current scene duplicate identity blocks Play'
        Assert-Dirty $true
        $null = Save-Picture 'current-scene-duplicate-play'
        Remove-Item -LiteralPath $duplicate
        Refresh-Assets

        Switch-Scene 'companion.scene'
        Choose-Open 'Cancel'
        $null = Wait-Control $variantKey 0 30
        Assert-Dirty $true
        $locked = [IO.File]::Open($scene, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
        try {
            Switch-Scene 'companion.scene'
            Choose-Open 'Save'
            $null = Wait-Control 'Could not save the current scene'
            Assert-Dirty $true
            Assert-Observed ((File-Hash $scene) -eq $initialHash) 'failed atomic Save leaves author bytes unchanged'
            $null = Save-Picture 'save-failed-dirty'
        }
        finally { $locked.Dispose() }

        $companionBytes = [IO.File]::ReadAllBytes($companion)
        Switch-Scene 'companion.scene'
        $null = Wait-Control 'Save changes before opening' 150
        [IO.File]::WriteAllText($companion, '{')
        try {
            Choose-Open 'Discard'
            $null = Wait-Control $variantKey 0 30
            $null = Wait-Control 'Invalid document' 28 150
            Assert-Dirty $true
            $null = Save-Picture 'damaged-candidate-preserves-author'
            Click-Control 'Undo' 0 30 -Word
            Assert-Dirty $false
            $undone = Read-Panels 'history-after-damaged-candidate' -RequireBoth
            Assert-Pose $closed $undone 'failed open preserves undo history' -.01 .01
        }
        finally { [IO.File]::WriteAllBytes($companion, $companionBytes) }
        Refresh-Assets

        Set-DoorPosition '0.62'
        Switch-Scene 'companion.scene'
        Choose-Open 'Discard'
        $null = Wait-Control '/Game/Scenes/companion.scene' 0 30
        Switch-Scene 'variant.scene'
        $null = Wait-Control $variantKey 0 30
        Assert-Observed ((File-Hash $scene) -eq $initialHash) 'Discard did not write author bytes'

        Set-DoorPosition '0.53'
        Switch-Scene 'companion.scene'
        Choose-Open 'Save'
        $null = Wait-Control '/Game/Scenes/companion.scene' 0 30
        Assert-Observed ((Get-DoorPosition $scene) -eq .53) 'successful save-and-open commits edited X'
        Switch-Scene 'variant.scene'
        $null = Wait-Control $variantKey 0 30
        Assert-Dirty $false
        $saved = Read-Panels 'saved-author' -RequireBoth
        Exercise-Play $saved
        Assert-RecoveredWindow
        Assert-Dirty $true
        Click-Control 'Save' 0 30 -Word
        Wait-Observed { (Get-DoorPosition $scene) -eq .62 } 'author pose to reach disk after PIE' 8
        Assert-Dirty $false
        Assert-CompiledFiles $artifacts 'launch, refresh and open preserved compiled hashes and write times'
        Assert-Observed ((File-Hash $prefab) -eq $prefabHash) 'editing left shared Prefab bytes unchanged'
        Close-Product
    }
    elseif ($Phase -eq 'Dock') {
        Start-TextObservation
        $artifacts = Compiled-Files
        $savedHash = File-Hash $scene
        Start-Product "$projectArgs --edit-scene $variantKey" 'PanguSceneEditor'
        $null = Wait-Control $variantKey 0 30
        Resize-Product 1140 690
        $null = Wait-EditorTab 'Hierarchy'
        Merge-Panels
        Assert-Observed ((File-Hash $scene) -eq $savedHash) 'named launch and docking preserved the saved author bytes'
        Set-DoorPosition '0.60' -Tabbed
        Click-Control 'Save' 0 30 -Word
        Wait-Observed { (Get-DoorPosition $scene) -eq .60 } 'merged Inspector X to reach disk' 8
        Assert-Observed ((Get-DoorPosition $scene) -eq .60) 'editing in merged Inspector saved the author transform'
        (File-Hash $scene) | Set-Content (Join-Path $Evidence 'merged-author.sha256')
        Assert-CompiledFiles $artifacts 'docking and editing preserved compiled hashes and write times'
        Close-Product
        Assert-SameDock
    }
    elseif ($Phase -eq 'Missing') {
        Start-TextObservation
        $artifacts = Compiled-Files
        Start-Product "$projectArgs --edit-scene $variantKey" 'PanguSceneEditor'
        Resize-Product 1480 950
        $null = Wait-Control $variantKey 0 30
        Search-Assets 'tile.png'
        Click-Control 'Asset diagnostics' ($searchY + 12)
        $null = Wait-Control '/Game/textures/tile.png.meta' ($searchY + 12)
        $null = Save-Picture 'missing-source-texture'
        Assert-Observed ((File-Hash $scene) -eq (Get-Content (Join-Path $Evidence 'merged-author.sha256'))) 'named reopen kept saved author bytes'
        Assert-SameDock
        Set-DoorPosition '0.62' -Tabbed
        Click-Control 'Save' 0 30 -Word
        Wait-Observed { (Get-DoorPosition $scene) -eq .62 } 'missing-texture scene X to reach disk' 8
        Assert-Observed ((Get-DoorPosition $scene) -eq .62) 'missing source texture permits editing and saving'
        (File-Hash $scene) | Set-Content (Join-Path $Evidence 'missing-author.sha256')
        Assert-CompiledFiles $artifacts 'Editor did not rewrite manifest, source textures or shaders'
        Close-Product
    }
    elseif ($Phase -eq 'Reopen') {
        Start-TextObservation
        $artifacts = Compiled-Files
        Start-Product "$projectArgs --edit-scene $variantKey" 'PanguSceneEditor'
        Resize-Product 1480 950
        $null = Wait-Control $variantKey 0 30
        $null = Wait-EditorTab 'Hierarchy'
        $null = Wait-EditorTab 'Inspector'
        Assert-SameDock
        Assert-Observed ((File-Hash $scene) -eq (Get-Content (Join-Path $Evidence 'missing-author.sha256'))) 'explicit texture build and named reopen preserved author bytes'
        Set-SceneView
        Wait-Observed {
            $sample = Read-Panels 'reopened-after-explicit-build' -Quiet
            $sample[0] -ge .035 -and $sample[2] -ge .035
        } 'both panels after explicit build and preview' 45
        Assert-Observed (!(Find-Control '/Game/textures/tile.png.meta' 20 420) -and !(Find-Control 'Asset diagnostics' 400)) 'recovered texture diagnostic is absent'
        Assert-CompiledFiles $artifacts 'reopen after explicit build left deployed resources unchanged'
        Close-Product
    }
    else {
        $view = 0, 0, 1, 1
        $observe = Join-Path $projectRoot 'observe-scenes'
        $stop = Join-Path $projectRoot 'stop'
        [IO.File]::WriteAllText($observe, '')
        try {
            Start-Product '--scene /Game/Scenes/origin.scene' 'PanguApplication'
            Wait-Observed { $run.Frames -ge 4 } 'standalone Game presents'
            $closed = Read-Panels 'standalone-closed' -RequireBoth
            $open = Exercise-DoorMotion $closed 'standalone' 0x105
            Send-Input 0x112 0xf020
            Wait-Observed { [InteractiveDesktop]::IsIconic($window) } 'minimized Game'
            $frames = $run.Frames
            Send-Input 0x112 0xf120
            Wait-Observed { $run.Frames -gt $frames + 5 } 'resumed Game'
            Assert-Pose $open (Read-Panels 'restored-game' -RequireBoth) 'restored Game preserves open door' -.01 .01
            $pie = Get-Content -Raw (Join-Path $Evidence 'pie-pose.json') | ConvertFrom-Json
            Assert-Pose $pie.closed $closed 'standalone closed matches PIE author pose' -.03 .03
            Assert-Pose $pie.open $open 'standalone open matches PIE endpoint' -.03 .03
            Wait-Observed { $run.Frames -ge 120 } 'standalone frame smoke'
            [IO.File]::WriteAllText($stop, '')
            if (!$run.App.WaitForExit(15000)) { throw 'Standalone Game did not drain' }
            $run.App.WaitForExit()
            Assert-Observed ($run.App.ExitCode -eq 0 -and [RendererDesktop]::Owner($window) -eq 0 -and
                $run.Output -match 'origin-scene present-requests=\d+ skipped=\d+ failures=0') 'standalone Game presented and closed normally'
            Assert-Observed ($run.ProcessCount -eq $observedProcesses) 'standalone Game started no unexpected process'
        }
        finally {
            Remove-Item -LiteralPath $observe, $stop -ErrorAction SilentlyContinue
        }
    }
}
finally {
    if ($null -ne $run) {
        Save-Win32Observation $run (Join-Path $Evidence "$Phase-stdout.log") (Join-Path $Evidence "$Phase-stderr.log")
    }
}
