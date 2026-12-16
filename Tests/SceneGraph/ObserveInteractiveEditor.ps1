param(
    [Parameter(Mandatory = $true)][string]$Executable,
    [Parameter(Mandatory = $true)][string]$Project,
    [Parameter(Mandatory = $true)][string]$Evidence,
    [ValidateSet('Edit', 'Dock', 'Missing', 'Reopen', 'Game')][string]$Phase = 'Edit'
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
    private struct Point { public int X, Y; }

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
    private static extern bool ClientToScreen(IntPtr window, ref Point point);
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
            x = (left + right) / 2;
            while (top > 0 && bitmap.GetPixel(x, top - 1).ToArgb() == color) --top;
            while (bottom + 1 < bitmap.Height && bitmap.GetPixel(x, bottom + 1).ToArgb() == color) ++bottom;
            if (right - left < bitmap.Width / 3 || bottom - top < bitmap.Height / 2)
                throw new InvalidOperationException("The captured client lacks the central scene viewport");
            return new double[] { left / (double)bitmap.Width, top / (double)bitmap.Height,
                (right + 1) / (double)bitmap.Width, (bottom + 1) / (double)bitmap.Height };
        }
    }

    public static void TextImage(string input, string output)
    {
        using (var image = new Bitmap(input))
        using (var copy = new Bitmap(image.Width, image.Height, PixelFormat.Format32bppArgb))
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
                    byte value = pixels[i] > 110 && pixels[i + 1] > 110 && pixels[i + 2] > 110 ? (byte)0 : (byte)255;
                    pixels[i] = pixels[i + 1] = pixels[i + 2] = value;
                    pixels[i + 3] = 255;
                }
                Marshal.Copy(pixels, 0, data.Scan0, pixels.Length);
            }
            finally { copy.UnlockBits(data); }
            copy.Save(output, ImageFormat.Png);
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
        var point = new Point { X = x, Y = y };
        if (!ClientToScreen(window, ref point))
            throw new InvalidOperationException("Could not translate the owned client point");
        // 零滚动量保留定向坐标，不启动后台窗口的鼠标离开追踪。
        Send(window, 0x020a, 0, (point.Y << 16) | (point.X & 0xffff));
    }

    public static IntPtr CaptureOwner(IntPtr window)
    {
        uint thread = GetWindowThreadProcessId(window, IntPtr.Zero);
        var information = new GuiThreadInfo { Size = (uint)Marshal.SizeOf(typeof(GuiThreadInfo)) };
        if (thread == 0 || !GetGUIThreadInfo(thread, ref information))
            throw new InvalidOperationException("Could not inspect the owned product GUI thread");
        return information.Capture;
    }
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

function Start-Product([string]$arguments, [string]$class) {
    $label = if ($Phase -eq 'Game') { 'origin-scene' } else { 'interactive-editor' }
    $script:run = [ObservedRenderer]::new($Executable, $label, $arguments, $projectRoot, $true)
    $script:window = [IntPtr]::Zero
    Wait-Observed {
        $run.App.Refresh()
        $script:window = $run.App.MainWindowHandle
        $window -ne [IntPtr]::Zero
    } 'owned product HWND'
    Assert-Window $window
    $actualClass = [InteractiveDesktop]::WindowClass($window)
    if ($actualClass -ne $class) { throw "Wrong window class: '$actualClass', expected '$class'" }
    $script:observedProcesses = $run.ValidateStartupMembers()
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

function Click-At([int]$x, [int]$y, [switch]$Double, [int]$hoverMilliseconds = 110) {
    Set-Pointer $x $y
    Start-Sleep -Milliseconds $hoverMilliseconds
    Send-Point 0x201 $x $y 1
    Start-Sleep -Milliseconds 115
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
    if (![RendererDesktop]::Snapshot($window, $path)) { throw "No client pixels for $name" }
    return $path
}

function Close-Product {
    Send-Input 0x10
    if (!$run.App.WaitForExit(15000)) { throw 'Owned product did not close normally' }
    $run.App.WaitForExit()
    Assert-Observed ($run.App.ExitCode -eq 0 -and [RendererDesktop]::Owner($window) -eq 0) 'normal exit and destroyed HWND'
    $total = $run.ProcessCount
    Assert-Observed ($total -eq $observedProcesses) "product started no child process after the window appeared (job count $observedProcesses -> $total)"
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

function Read-ClientText([string]$picture) {
    $capture = if ($picture) { $picture } else { Save-Picture 'current' }
    $path = Join-Path $Evidence 'ocr.png'
    [InteractiveDesktop]::TextImage($capture, $path)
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
    return ($text.ToLowerInvariant() -replace '[^a-z0-9]', '')
}

function Find-Control([string]$label, [int]$minimumY = 0, [int]$maximumY = 9999, [switch]$Word, [string]$picture) {
    $expected = Normalize-Text $label
    $observed = Read-ClientText $picture
    $tokens = @(foreach ($line in $observed.Lines) {
        foreach ($token in $line.Words) {
            $rect = $token.BoundingRect
            $text = Normalize-Text $token.Text
            if ($text -and $rect.Y -ge $minimumY -and $rect.Y -le $maximumY) {
                [pscustomobject]@{left = $rect.X; right = $rect.X + $rect.Width; y = $rect.Y + $rect.Height / 2; text = $text}
            }
        }
    })
    foreach ($start in $tokens) {
        $point = @{x = [int](($start.left + $start.right) / 2); y = [int]$start.y}
        if ($start.text -eq $expected -or (!$Word -and $start.text.Contains($expected))) { return $point }
        if ($Word -or !$expected.StartsWith($start.text)) { continue }
        $joined = $start.text
        $right = $start.right
        $neighbors = $tokens | Where-Object {
            $_.left -ge $start.right - 2 -and [Math]::Abs($_.y - $start.y) -lt 9
        } | Sort-Object left
        foreach ($next in $neighbors) {
            if ($next.left - $right -gt 45) { break }
            $joined += $next.text
            $right = $next.right
            if ($joined.StartsWith($expected)) { return $point }
            if (!$expected.StartsWith($joined)) { break }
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
    $dpi = [InteractiveDesktop]::GetDpiForWindow($window) / 96.0
    $capture = Save-Picture 'viewport'
    $script:view = [InteractiveDesktop]::SceneView($capture, [int](31 * $dpi))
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
    $files = @(Get-Item -LiteralPath (Join-Path $deployment 'Project.run.json'))
    $files += Get-ChildItem -LiteralPath (Join-Path $deployment 'CompiledAssets') -File -Recurse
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

function Search-Assets([string]$query) {
    $header = Wait-Control 'Assets' 400 9999 -Word
    $dpi = [InteractiveDesktop]::GetDpiForWindow($window) / 96.0
    $script:searchY = $header.y + [int](27 * $dpi)
    Click-At ([int](75 * $dpi)) $searchY
    if ($script:previousQuery.Length -gt 0) {
        Send-Key 0x23 0x4f
        foreach ($character in $script:previousQuery.ToCharArray()) { Send-Key 8 0x0e -hold 35 }
    }
    Enter-Text $query
    $script:previousQuery = $query
}

function Refresh-Assets {
    $header = Wait-Control 'Assets' 400 9999 -Word
    $dpi = [InteractiveDesktop]::GetDpiForWindow($window) / 96.0
    Click-At ([int](279 * $dpi)) ($header.y + [int](27 * $dpi))
}

function Open-Result([string]$label, [switch]$Single) {
    $dpi = [InteractiveDesktop]::GetDpiForWindow($window) / 96.0
    $point = Wait-Control "Scenes/$label" ($searchY + 9 * $dpi) ($searchY + 30 * $dpi)
    Write-Host "Asset $label click at $($point.x),$($point.y) (search $searchY)"
    if ($Single) {
        Click-At $point.x $point.y
        return
    }
    for ($attempt = 0; $attempt -lt 3; ++$attempt) {
        Click-At $point.x $point.y -Double
        if ((Find-Control "Scenes/$label.json" 0 30) -or (Find-Control 'Save changes before opening' 120)) { return }
        Start-Sleep -Milliseconds 330
    }
    throw "Double click did not open or prompt for Scenes/$label.json"
}

function Set-DoorPosition([string]$value, [switch]$Tabbed) {
    if ($Tabbed) { Select-EditorTab 'Hierarchy' 'SlidingDoor' }
    Click-Control 'SlidingDoor' 55 400 -Word
    if ($Tabbed) { Select-EditorTab 'Inspector' 'Local Position' }
    $heading = Wait-Control 'Local Position' 50 350
    $xLabel = Wait-Control 'X' $heading.y ($heading.y + 60) -Word
    Click-At ($xLabel.x - 32) $xLabel.y
    Enter-Text $value
    $null = Save-Picture 'position-draft'
    Send-Key 0x0d 0x1c -hold 170
    Start-Sleep -Milliseconds 900
}

function Select-EditorTab([string]$name, [string]$content) {
    $tab = Wait-Control $name 14 90 -Word
    for ($attempt = 0; $attempt -lt 3; ++$attempt) {
        Click-At $tab.x $tab.y -hoverMilliseconds 260
        if (Find-Control $content 50 400) { return }
    }
    throw "Tab '$name' did not display '$content'"
}

function Get-DoorPosition([string]$path) {
    $document = Get-Content -Raw -LiteralPath $path | ConvertFrom-Json
    $door = $document.nodes | Where-Object { $_.name -eq 'SlidingDoor' }
    $position = $door.components[0].fields[0].value.json | ConvertFrom-Json
    return $position[12]
}

function Assert-Dirty([bool]$expected) {
    Wait-Observed {
        $text = (Read-ClientText).Text
        $dirty = ($text -replace '[^a-zA-Z0-9*]', '') -match '(?i)variantscenejson\*'
        $dirty -eq $expected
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
        $from = Wait-Control 'Inspector' 25 90 -Word
        $target = Wait-Control 'Hierarchy' 25 90 -Word
        Assert-Window $window
        [InteractiveDesktop]::Position($window, $from.x, $from.y)
        Start-Sleep -Milliseconds 220
        Send-Point 0x201 $from.x $from.y 1
        Start-Sleep -Milliseconds 160
        Send-Point 0x202 $from.x $from.y
        Start-Sleep -Milliseconds 450
        [InteractiveDesktop]::Position($window, $from.x, $from.y)
        Start-Sleep -Milliseconds 120
        Send-Point 0x201 $from.x $from.y 1
        Start-Sleep -Milliseconds 140
        Write-Host "Dock attempt $attempt from $($from.x),$($from.y) to $($target.x),$($target.y); capture=$([InteractiveDesktop]::CaptureOwner($window))"
        $dragY = $from.y + 145
        [InteractiveDesktop]::Position($window, $from.x, $dragY)
        Start-Sleep -Milliseconds 520
        $capture = [InteractiveDesktop]::CaptureOwner($window)
        Write-Host "Dock attempt $attempt after undocking; capture=$capture"
        $undockedPicture = Save-Picture "dock-undocked-$attempt"
        [InteractiveDesktop]::Position($window, $target.x, $target.y)
        Start-Sleep -Milliseconds 280
        Write-Host "Dock attempt $attempt over target; capture=$([InteractiveDesktop]::CaptureOwner($window))"
        $null = Save-Picture "dock-preview-$attempt"
        Send-Point 0x202 $target.x $target.y
        Start-Sleep -Milliseconds 500
        $after = Find-Control 'Inspector' 14 90 -Word
        if ($after -and $capture -eq $window -and [Math]::Abs($after.y - $target.y) -lt 10 -and [Math]::Abs($after.x - $target.x) -lt 220) {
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
    $layout = Get-Content -Raw -LiteralPath $env:PANGU_EDITOR_LAYOUT_PATH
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
    $null = Wait-Control 'Assets' 400 9999 -Word
    Assert-Pose $before (Read-Panels 'restored' -RequireBoth) 'minimize/restore preserves the rendered author pose' -.01 .01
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
    Click-At ([int]([int]$width * .5)) ([int]([int]$height * .53))
    Assert-Pose $open (Read-Panels 'play-focus-click' -RequireBoth) 'first viewport click only reacquires focus' -.009 .009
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
    Click-At $stop.x $stop.y
    $null = Wait-Control 'Play' 0 30 -Word
    Assert-Pose $authored (Read-Panels 'play-stopped' -RequireBoth) 'Stop restores the unsaved author pose' -.01 .01
    Click-Control 'Play' 0 30 -Word
    $null = Wait-Control 'Stop' 0 30 -Word
    Assert-Pose $playing (Read-Panels 'play-restarted' -RequireBoth) 'second Play starts at the same author pose' -.01 .01
    Click-Control 'Stop' 0 30 -Word
    $null = Wait-Control 'Play' 0 30 -Word
    @{closed = $playing; open = $open} | ConvertTo-Json | Set-Content (Join-Path $Evidence 'pie-pose.json')
}

function Exercise-DoorMotion($closed, [string]$name, [uint32]$firstRelease = 0x101) {
    Send-Key 0x45 0x12 $firstRelease
    $forward = Wait-PanelPose $closed "$name-midway-opening" "$name E moves the door before its endpoint" .012 .05
    Send-Key 0x45 0x12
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
$previousQuery = ''
$searchY = 0
$deployment = Join-Path $projectRoot 'Build/Windows/Editor/Modular/Release'
$scene = Join-Path $projectRoot 'Assets/Scenes/variant.scene.json'
$companion = Join-Path $projectRoot 'Assets/Scenes/companion.scene.json'
$declared = Join-Path $projectRoot 'Assets/Textures/spare.png'
$duplicate = Join-Path $projectRoot 'Assets/Scenes/duplicate.scene.json'
$variantKey = 'Scenes/variant.scene.json'
$projectArgs = '--project "' + $Project + '"'
$view = .212, .028, .776, .715
try {
    if ($Phase -eq 'Edit') {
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
        $null = Wait-Control 'Missing source file' ($searchY + 12)
        Copy-Item -LiteralPath (Join-Path $projectRoot 'Assets/Textures/brick.png') -Destination $declared
        Refresh-Assets
        $null = Wait-Control 'spare.png' ($searchY + 12)
        Assert-Observed (!(Find-Control 'Missing source file' ($searchY + 12))) 'refresh clears missing declared source marker'
        $null = Save-Picture 'declared-source-restored'

        Copy-Item -LiteralPath $scene -Destination $duplicate
        Refresh-Assets
        Click-Control 'Asset diagnostics' ($searchY + 12)
        $null = Wait-Control 'Duplicate asset ID' ($searchY + 12)
        $null = Wait-Control 'Scenes/duplicate.scene.json' ($searchY + 12)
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
        $null = Read-Panels 'opened-by-browser' -RequireBoth
        Resize-Product 1480 950
        $null = Wait-Control 'Hierarchy' 25 90 -Word
        Set-SceneView
        $closed = Read-Panels 'resized' -RequireBoth
        $initialHash = File-Hash $scene
        $prefab = Join-Path $projectRoot 'Assets/Prefabs/panel.prefab.json'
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
        if (Find-Control 'Duplicate asset ID' ($diagnostics.y + 8 * $dpi)) {
            Click-At $diagnostics.x $diagnostics.y
            Wait-Observed { !(Find-Control 'Duplicate asset ID' ($diagnostics.y + 8 * $dpi)) } 'asset diagnostics to collapse'
        }
        $currentAsset = Wait-Control 'Scenes/variant.scene' ($diagnostics.y + 9 * $dpi) ($diagnostics.y + 30 * $dpi)
        Click-At $currentAsset.x $currentAsset.y
        Click-Control 'Open scene' ($searchY - 20) ($searchY + 18)
        $null = Wait-Control 'Duplicate asset ID' 28 210
        $null = Wait-Control 'Scenes/duplicate.scene.json' 28 210
        $null = Wait-Control $variantKey 28 210
        Assert-Dirty $true
        $null = Save-Picture 'current-scene-duplicate-open'
        Remove-Item -LiteralPath $duplicate
        Refresh-Assets
        Switch-Scene 'variant.scene'
        Wait-Observed { !(Find-Control 'Duplicate asset ID' 28 210) } 'opening current path to clear the old conflict'

        Copy-Item -LiteralPath $scene -Destination $duplicate
        Refresh-Assets
        Click-Control 'Play' 0 30 -Word
        $null = Wait-Control 'Duplicate asset ID' 28 210
        $null = Wait-Control 'Scenes/duplicate.scene.json' 28 210
        $null = Wait-Control $variantKey 28 210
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
            $null = Wait-Control 'InvalidSyntax' 28 150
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
        $null = Wait-Control 'Scenes/companion.scene.json' 0 30
        Switch-Scene 'variant.scene'
        $null = Wait-Control $variantKey 0 30
        Assert-Observed ((File-Hash $scene) -eq $initialHash) 'Discard did not write author bytes'

        Set-DoorPosition '0.53'
        Switch-Scene 'companion.scene'
        Choose-Open 'Save'
        $null = Wait-Control 'Scenes/companion.scene.json' 0 30
        Assert-Observed ((Get-DoorPosition $scene) -eq .53) 'successful save-and-open commits edited X'
        Switch-Scene 'variant.scene'
        $null = Wait-Control $variantKey 0 30
        Assert-Dirty $false
        $saved = Read-Panels 'saved-author' -RequireBoth
        Exercise-Play $saved
        Assert-RecoveredWindow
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
        $null = Wait-Control 'Hierarchy' 25 90 -Word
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
        $null = Wait-Control 'tile.png' 30 420
        $null = Save-Picture 'missing-compiled-texture'
        Assert-Observed ((File-Hash $scene) -eq (Get-Content (Join-Path $Evidence 'merged-author.sha256'))) 'named reopen kept saved author bytes'
        Assert-SameDock
        Set-DoorPosition '0.62' -Tabbed
        Click-Control 'Save' 0 30 -Word
        Wait-Observed { (Get-DoorPosition $scene) -eq .62 } 'missing-texture scene X to reach disk' 8
        Assert-Observed ((Get-DoorPosition $scene) -eq .62) 'missing compiled texture permits editing and saving'
        (File-Hash $scene) | Set-Content (Join-Path $Evidence 'missing-author.sha256')
        Assert-CompiledFiles $artifacts 'Editor did not rewrite manifest or compiled members'
        Close-Product
    }
    elseif ($Phase -eq 'Reopen') {
        Start-TextObservation
        $artifacts = Compiled-Files
        Start-Product "$projectArgs --edit-scene $variantKey" 'PanguSceneEditor'
        Resize-Product 1480 950
        $null = Wait-Control $variantKey 0 30
        $null = Wait-Control 'Hierarchy' 14 90 -Word
        $null = Wait-Control 'Inspector' 14 90 -Word
        Assert-SameDock
        Assert-Observed ((File-Hash $scene) -eq (Get-Content (Join-Path $Evidence 'missing-author.sha256'))) 'explicit texture build and named reopen preserved author bytes'
        Set-SceneView
        $null = Read-Panels 'reopened-after-explicit-build' -RequireBoth
        Assert-Observed (!(Find-Control 'tile.png' 30 420)) 'recovered texture diagnostic is absent'
        Assert-CompiledFiles $artifacts 'reopen after explicit build left deployed resources unchanged'
        Close-Product
    }
    else {
        $view = 0, 0, 1, 1
        $observe = Join-Path $projectRoot 'observe-scenes'
        $stop = Join-Path $projectRoot 'stop'
        [IO.File]::WriteAllText($observe, '')
        try {
            Start-Product '--scene Scenes/origin.scene.json' 'PanguApplication'
            Wait-Observed { $run.Frames -ge 4 } 'standalone Game presents'
            $closed = Read-Panels 'standalone-closed' -RequireBoth
            $open = Exercise-DoorMotion $closed 'standalone' 0x105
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
