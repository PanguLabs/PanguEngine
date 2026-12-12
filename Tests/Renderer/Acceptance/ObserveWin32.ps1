param(
    [Parameter(Mandatory = $true)][string]$Executable,
    [Parameter(Mandatory = $true)][ValidateSet('Modular', 'Monolithic')][string]$LinkMode,
    [ValidateSet('FirstFrame', 'FirstTriangle', 'IndexedMesh', 'MeshTransform', 'ScenePresentation')][string]$Target = 'FirstFrame',
    [string]$Project,
    [string]$Scene,
    [string]$WorkingDirectory,
    [ValidateSet('Red', 'Green', 'Blue')][string]$ShaderColor,
    [switch]$ProjectShaderFirstFrameOnly,
    [switch]$VerifyPackage
)

$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class RendererDesktop
{
    [StructLayout(LayoutKind.Sequential)]
    private struct Rect { public int Left, Top, Right, Bottom; }

    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
    [DllImport("user32.dll")]
    private static extern bool GetClientRect(IntPtr window, out Rect bounds);
    [DllImport("user32.dll")]
    private static extern bool GetWindowRect(IntPtr window, out Rect bounds);
    [DllImport("user32.dll")]
    private static extern IntPtr GetDC(IntPtr window);
    [DllImport("user32.dll")]
    private static extern int ReleaseDC(IntPtr window, IntPtr context);
    [DllImport("user32.dll")]
    private static extern bool PrintWindow(IntPtr window, IntPtr context, uint flags);
    [DllImport("user32.dll")]
    public static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int width, int height, uint flags);
    [DllImport("user32.dll")]
    private static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("gdi32.dll")]
    private static extern uint GetPixel(IntPtr context, int x, int y);
    [DllImport("gdi32.dll")]
    private static extern IntPtr CreateCompatibleDC(IntPtr context);
    [DllImport("gdi32.dll")]
    private static extern IntPtr CreateCompatibleBitmap(IntPtr context, int width, int height);
    [DllImport("gdi32.dll")]
    private static extern IntPtr SelectObject(IntPtr context, IntPtr item);
    [DllImport("gdi32.dll")]
    private static extern bool DeleteObject(IntPtr item);
    [DllImport("gdi32.dll")]
    private static extern bool DeleteDC(IntPtr context);

    public static void UsePhysicalPixels()
    {
        // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
        if (SetThreadDpiAwarenessContext(new IntPtr(-4)) == IntPtr.Zero)
            throw new InvalidOperationException("Could not use physical desktop pixels");
    }

    public static string ClientSize(IntPtr window)
    {
        Rect bounds;
        return GetClientRect(window, out bounds) ? String.Format("{0}x{1}", bounds.Right, bounds.Bottom) : "";
    }

    public static int[] WindowSize(IntPtr window)
    {
        Rect bounds;
        if (!GetWindowRect(window, out bounds))
            throw new InvalidOperationException("Could not read window dimensions");
        return new int[] { bounds.Right - bounds.Left, bounds.Bottom - bounds.Top };
    }

    public static uint Owner(IntPtr window)
    {
        uint owner;
        return GetWindowThreadProcessId(window, out owner) != 0 ? owner : 0;
    }

    public static string CaptureCenter(IntPtr window)
    {
        return Capture(window, new int[] { 50, 50 });
    }

    public static string CaptureTriangle(IntPtr window)
    {
        return Capture(window, new int[] { 25, 40, 25, 60, 75, 40, 75, 60 });
    }

    public static string CaptureIndexedMesh(IntPtr window)
    {
        return Capture(window, new int[] { 125, 125, 275, 275, 20, 20 }, 400);
    }

    public static string Capture(IntPtr window, int[] positions, int denominator = 100)
    {
        Rect bounds;
        if (!GetClientRect(window, out bounds) || bounds.Right <= 0 || bounds.Bottom <= 0)
            return "";
        IntPtr context = GetDC(window);
        IntPtr memory = CreateCompatibleDC(context);
        IntPtr bitmap = CreateCompatibleBitmap(context, bounds.Right, bounds.Bottom);
        IntPtr original = SelectObject(memory, bitmap);
        try
        {
            const uint fullClient = 3;
            if (!PrintWindow(window, memory, fullClient))
                return "";
            var colors = new string[positions.Length / 2];
            for (int index = 0; index < colors.Length; ++index)
            {
                int x = bounds.Right * positions[2 * index] / denominator;
                int y = bounds.Bottom * positions[2 * index + 1] / denominator;
                uint bgr = GetPixel(memory, x, y);
                if (bgr == UInt32.MaxValue)
                    return "";
                colors[index] = String.Format("#{0:X2}{1:X2}{2:X2}", bgr & 255, (bgr >> 8) & 255, (bgr >> 16) & 255);
            }
            return String.Join(",", colors);
        }
        finally
        {
            SelectObject(memory, original);
            DeleteObject(bitmap);
            DeleteDC(memory);
            ReleaseDC(window, context);
        }
    }
}

public sealed class ObservedRenderer : IDisposable
{
    private readonly StringBuilder output = new StringBuilder();
    private readonly StringBuilder errors = new StringBuilder();
    private int frames;

    public Process App { get; private set; }
    public int Frames { get { return Volatile.Read(ref frames); } }
    public string Output { get { lock (output) { return output.ToString(); } } }
    public string Errors { get { lock (errors) { return errors.ToString(); } } }

    public ObservedRenderer(string executable, string frameLabel) : this(executable, frameLabel, "", null) {}
    public ObservedRenderer(string executable, string frameLabel, string arguments, string workingDirectory)
    {
        var settings = new ProcessStartInfo(executable, arguments);
        settings.WorkingDirectory = workingDirectory ?? System.IO.Path.GetDirectoryName(executable);
        settings.UseShellExecute = false;
        settings.CreateNoWindow = true;
        settings.RedirectStandardOutput = true;
        settings.RedirectStandardError = true;
        settings.EnvironmentVariables.Remove("PATH");
        App = new Process { StartInfo = settings };
        App.OutputDataReceived += delegate(object sender, DataReceivedEventArgs data)
        {
            if (data.Data == null)
                return;
            string prefix = frameLabel + " present-request-progress=";
            int count;
            if (data.Data.StartsWith(prefix, StringComparison.Ordinal) &&
                Int32.TryParse(data.Data.Substring(prefix.Length), out count))
            {
                Volatile.Write(ref frames, count);
                return;
            }
            lock (output) { output.AppendLine(data.Data); }
        };
        App.ErrorDataReceived += delegate(object sender, DataReceivedEventArgs data)
        {
            if (data.Data != null)
                lock (errors) { errors.AppendLine(data.Data); }
        };
        App.Start();
        App.BeginOutputReadLine();
        App.BeginErrorReadLine();
    }

    public void Dispose()
    {
        if (!App.HasExited)
        {
            App.Kill();
            App.WaitForExit();
        }
        App.Dispose();
    }
}
'@

function Wait-For([scriptblock]$Observation, [string]$Condition) {
    $deadline = [DateTime]::UtcNow.AddSeconds(30)
    do {
        if ($run.App.HasExited) {
            throw "$Target exited before $Condition (exit=$($run.App.ExitCode))"
        }
        if (& $Observation) {
            return
        }
        Start-Sleep -Milliseconds 40
    } while ([DateTime]::UtcNow -lt $deadline)
    $handle = $run.App.MainWindowHandle
    $sample = if ($isIndexed) { [RendererDesktop]::CaptureIndexedMesh($handle) }
              elseif ($Target -eq 'FirstTriangle') { [RendererDesktop]::CaptureTriangle($handle) }
              else { [RendererDesktop]::CaptureCenter($handle) }
    throw "Timed out waiting for $Condition (client=$([RendererDesktop]::ClientSize($handle)), pixels=$sample, present-requests=$($run.Frames))"
}

function Get-WindowSample([IntPtr]$source, [int[]]$positions) {
    $owner = [RendererDesktop]::Owner($source)
    $pixels = if ($positions) { [RendererDesktop]::Capture($source, $positions, 400) }
              elseif ($isIndexed) { [RendererDesktop]::CaptureIndexedMesh($source) }
              else { [RendererDesktop]::CaptureTriangle($source) }
    if (!$pixels -or $owner -eq 0 -or [RendererDesktop]::Owner($source) -ne $owner) { return }
    return [pscustomobject]@{ Window = $source; Owner = $owner; Pixels = $pixels }
}

function Get-MatchingPixels($sample, [IntPtr]$expectedWindow, [uint32]$expectedProcess, [string[]]$expected) {
    if (!$sample -or $sample.Window -ne $expectedWindow -or $sample.Owner -ne $expectedProcess) { return }
    $actual = $sample.Pixels.Split(',')
    if ($actual.Length -ne $expected.Length) { return }
    for ($pixel = 0; $pixel -lt $expected.Length; ++$pixel) {
        for ($channel = 1; $channel -lt 7; $channel += 2) {
            $value = [Convert]::ToInt32($actual[$pixel].Substring($channel, 2), 16)
            $expectedValue = [Convert]::ToInt32($expected[$pixel].Substring($channel, 2), 16)
            if ([Math]::Abs($value - $expectedValue) -gt 4) { return }
        }
    }
    return $sample.Pixels
}

function Read-TrianglePixels([string]$Phase, [string[]]$Expected, [int[]]$Positions) {
    $captureState = @{ Pixels = '' }
    Wait-For {
        $captureState.Pixels = Get-MatchingPixels (Get-WindowSample $window $Positions) $window $run.App.Id $Expected
        return [bool]$captureState.Pixels
    } "$Phase triangle pixels"
    if ($retained) { return "$Phase = $($captureState.Pixels)" }
    return $captureState.Pixels
}

function Test-CaptureRejections([string[]]$colors, [int[]]$positions) {
    $otherDirectory = Join-Path $WorkingDirectory ('OtherWindow-' + [Guid]::NewGuid().ToString('N'))
    [IO.Directory]::CreateDirectory($otherDirectory) | Out-Null
    [IO.File]::WriteAllText((Join-Path $otherDirectory 'observe-scenes'), '')
    if (Test-Path -LiteralPath (Join-Path $WorkingDirectory 'reverse-order')) {
        [IO.File]::WriteAllText((Join-Path $otherDirectory 'reverse-order'), '')
    }
    $other = [ObservedRenderer]::new($Executable, $frameLabel, ($launchArguments -join ' '), $otherDirectory)
    try {
        $state = @{ Frame = $null }
        Wait-For {
            $other.App.Refresh()
            $handle = $other.App.MainWindowHandle
            $state.Frame = Get-WindowSample $handle $positions
            return [bool](Get-MatchingPixels $state.Frame $handle $other.App.Id $colors)
        } 'same colors captured from a distinct Win32 test window'
        if (Get-MatchingPixels $state.Frame $window $run.App.Id $colors) {
            throw 'Accepted pixels captured from the other Win32 test window'
        }
        Write-Output 'Rejected matching pixels captured from another Win32 test window'
        $retiredHandle = $state.Frame.Window
        [IO.File]::WriteAllText((Join-Path $otherDirectory 'stop'), '')
        if (!$other.App.WaitForExit(10000) -or $other.App.ExitCode -ne 0) {
            throw 'The other Win32 test window did not close normally'
        }
        $missing = Get-WindowSample $retiredHandle $positions
        if ($missing -or (Get-MatchingPixels $missing $window $run.App.Id $colors)) {
            throw 'Expected no capturable image from the retired Win32 test window'
        }
        Write-Output 'Rejected missing pixels after the other Win32 window retired'
    }
    finally { $other.Dispose() }
}

function Get-MeshUploads([string]$Output) {
    $uploads = @{}
    foreach ($entry in [regex]::Matches($Output, 'Scene mesh uploaded: scene=([0-9]+) member=(.+)')) {
        $asset = $entry.Groups[1].Value + ':' + $entry.Groups[2].Value.Trim()
        $uploads[$asset] += 1
    }
    return $uploads
}

# CPU 按列主序独立计算投影。采样使用 1/400 客户区网格，避开 UV 分界和三角形边缘。
function Get-SceneSample([double[]]$World, [double[]]$View, [double]$X, [double]$Y) {
    $v = @($X, $Y, 0.0, 1.0)
    foreach ($matrix in @(@{ M = $World }, @{ M = $View })) {
        $next = @(0.0, 0.0, 0.0, 0.0)
        for ($row = 0; $row -lt 4; ++$row) {
            for ($column = 0; $column -lt 4; ++$column) {
                $next[$row] += $matrix.M[$column * 4 + $row] * $v[$column]
            }
        }
        $v = $next
    }
    return @{
        Screen = @([int][Math]::Round(200 * (1 + $v[0] / $v[3])), [int][Math]::Round(200 * (1 - $v[1] / $v[3])))
        Depth = $v[2] / $v[3]
    }
}

function Get-MovedScenePoints([double[]]$Moved, [double[]]$Front, [double[]]$Back, [double[]]$View) {
    # 依次采集移动后的前景独占区、新重叠区、后景独占区，以及移动前的前景独占区和重叠区。
    return (Get-SceneSample $Moved $View 0.2 0.4).Screen +
           (Get-SceneSample $Moved $View 0.8 -0.7).Screen +
           (Get-SceneSample $Back $View (0.28/0.45) (-0.2/0.45)).Screen +
           (Get-SceneSample $Front $View -0.575 (-0.2/0.45)).Screen +
           (Get-SceneSample $Front $View 0.3 (-0.2/0.45)).Screen
}

function Test-ShaderRejection([string]$Case, [string]$Shader, [scriptblock]$Change) {
    $directory = [IO.Path]::GetDirectoryName($Executable)
    $copy = Join-Path ([IO.Path]::GetDirectoryName($directory)) $Case
    Copy-Item -LiteralPath $directory -Destination $copy -Recurse
    $shaderPath = Join-Path $copy "CompiledShaders/DIRECT3D12/$Shader"
    & $Change $shaderPath
    $app = [ObservedRenderer]::new((Join-Path $copy ([IO.Path]::GetFileName($Executable))), $frameLabel)
    try {
        if (-not $app.App.WaitForExit(15000)) { throw "$Case did not exit after shader rejection" }
        $app.App.WaitForExit()
        if ($app.App.ExitCode -ne 1 -or $app.Frames -ne 0 -or
            $app.Errors -notmatch 'first-triangle failure stage=4 cause=11' -or
            $app.Errors -notmatch 'Pangu Application: error domain=70672e72656e64 code=1035' -or
            $app.Output -notmatch 'Shutting down log system[.]' -or
            ($app.Output + $app.Errors) -match 'Failed to open shader binary|Assertion failed') {
            throw "$Case did not report kSubmit/kShaderUnavailable (exit=$($app.App.ExitCode))`n$($app.Output)$($app.Errors)"
        }
        Write-Output "$Case kSubmit/kShaderUnavailable, present-requests=0, exit=1"
    }
    finally {
        [IO.File]::WriteAllText((Join-Path $copy 'deployment.log'), $app.Output + $app.Errors)
        $app.Dispose()
    }
}

$Executable = (Resolve-Path -LiteralPath $Executable).Path
$isTriangle = $Target -eq 'FirstTriangle'
$transform = $Target -eq 'MeshTransform'
$isIndexed = $Target -eq 'IndexedMesh' -or $transform
$retained = $Target -eq 'ScenePresentation'
$frameLabel = if ($retained) { 'scene' } elseif ($isTriangle) { 'first-triangle' } elseif ($isIndexed) { 'indexed-mesh' } else { 'first-frame' }
[RendererDesktop]::UsePhysicalPixels()
if ($isTriangle -and !$Project -and !$Scene) {
    Test-ShaderRejection 'MissingFragment' 'Graph.frag' { param($path) Remove-Item -LiteralPath $path }
    Test-ShaderRejection 'MissingRootSignature' 'default.rootsig' { param($path) Remove-Item -LiteralPath $path }
    Test-ShaderRejection 'EmptyFragment' 'Graph.frag' { param($path) [IO.File]::WriteAllBytes($path, [byte[]]@()) }
    Test-ShaderRejection 'TruncatedFragment' 'Graph.frag' {
        param($path)
        $stream = [IO.File]::OpenWrite($path)
        try {
            # FSL v1.63 的 36 字节头和一条 24 字节变体记录之后只留一个载荷字节。
            $stream.SetLength(61)
        }
        finally { $stream.Dispose() }
    }
}

$launchArguments = @()
if ($Project) { $launchArguments += @('--project', ('"' + $Project + '"')) }
if ($Scene) { $launchArguments += @('--scene', $Scene) }
if (!$WorkingDirectory) { $WorkingDirectory = [IO.Path]::GetDirectoryName($Executable) }
$run = [ObservedRenderer]::new($Executable, $frameLabel, ($launchArguments -join ' '), $WorkingDirectory)
try {
    Wait-For { $run.App.Refresh(); $run.App.MainWindowHandle -ne [IntPtr]::Zero } 'the Win32 window'
    $window = $run.App.MainWindowHandle
    $sizeA = [RendererDesktop]::ClientSize($window)
    if ($retained) {
        $identity = @(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1)
        $shifted = @(1,0,0,0, 0,1,0,0, 0,0,1,0, -0.5,0,0,1)
        $front = @(0.4,0,0,0, 0,0.45,0,0, 0,0,1,0, -0.2,0,0.8,1)
        $moved = @(0.4,0,0,0, 0,0.45,0,0, 0,0,1,0, -0.45,0.45,0.8,1)
        $back = @(0.45,0,0,0, 0,0.45,0,0, 0,0,1,0, 0.2,0,0.3,1)
        $panel = @(0.028,0,0,0, 0,0.014,0,0, 0,0,1,0, 0.25,0,0.8,1)
        $frontOnly = Get-SceneSample $front $identity -0.575 (-0.2/0.45)
        $backOnly = Get-SceneSample $back $identity (0.28/0.45) (-0.2/0.45)
        $overlap = Get-SceneSample $front $identity 0.3 (-0.2/0.45)
        $outside = Get-SceneSample $identity $identity -0.89 0.8
        $panelSample = (Get-SceneSample $panel $identity (0.015/0.028) 0).Screen
        $cameraSample = (Get-SceneSample $panel $shifted (0.015/0.028) 0).Screen
        if ($overlap.Depth -le $backOnly.Depth) { throw 'Front sample must win reversed depth' }
        $points = $frontOnly.Screen + $backOnly.Screen + $overlap.Screen + $outside.Screen
        $sceneColors = @('#E82D1C','#36D28F','#FFB433','#000000')
        Read-TrianglePixels 'frontOnly backOnly overlap outside' $sceneColors $points
        Wait-For { (Get-MeshUploads $run.Output).Count -eq 3 } 'three initial mesh registrations'
        $initialUploads = Get-MeshUploads $run.Output
        $timingPattern = 'TVB2 GPU mean size=' + [regex]::Escape($sizeA) + ' quality=TVB2-1x samples=60[^\r\n]+'
        Wait-For { $run.Output -match $timingPattern } '60 stable GPU samples'
        $timing = [regex]::Match($run.Output, $timingPattern).Value
        $adapter = [regex]::Match($timing, 'vendor=([0-9a-f]+) device=([0-9a-f]+)')
        $hardware = 'VEN_' + $adapter.Groups[1].Value + '&DEV_' + $adapter.Groups[2].Value
        $driver = @(Get-CimInstance Win32_VideoController | Where-Object { $_.PNPDeviceID -like "*$hardware*" })
        if ($driver.Count -ne 1 -or !$driver[0].DriverVersion) {
            throw "Could not identify selected adapter driver for $hardware"
        }
        Write-Output "$timing driver=$($driver[0].DriverVersion)"
        Test-CaptureRejections $sceneColors $points
        $dimensions = [RendererDesktop]::WindowSize($window)
        if (![RendererDesktop]::SetWindowPos($window, [IntPtr]::Zero, 0, 0, 540, 360, 0x16)) {
            throw 'Cannot resize retained scene window'
        }
        Wait-For { [RendererDesktop]::ClientSize($window) -ne $sizeA } 'resized retained scene client'
        $resizedClient = [RendererDesktop]::ClientSize($window)
        $beforeResize = $run.Frames
        Wait-For { $run.Frames -ge ($beforeResize + 2) } 'retained scene presents after resize'
        Read-TrianglePixels "resized retained scene $resizedClient" $sceneColors $points
        $resizedUploads = Get-MeshUploads $run.Output
        foreach ($asset in $initialUploads.Keys) {
            if ($initialUploads[$asset] -ne 1 -or $resizedUploads[$asset] -ne 1) {
                throw "Expected one upload through resize for $asset"
            }
        }
        if ($resizedUploads.Count -ne $initialUploads.Count) { throw 'Unexpected mesh upload after resize' }
        if (![RendererDesktop]::SetWindowPos($window, [IntPtr]::Zero, 0, 0, $dimensions[0], $dimensions[1], 0x16)) {
            throw 'Cannot restore retained scene window dimensions'
        }
        Wait-For { [RendererDesktop]::ClientSize($window) -eq $sizeA } 'restored retained scene client'
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'reopen'), '')
        Wait-For { $run.Output.Contains('scene reopened') } 'retained scene device reopening'
        $afterReopen = $run.Frames
        Wait-For { $run.Frames -ge ($afterReopen + 2) } 'retained scene presents on the reopened device'
        Read-TrianglePixels 'reopened original view' $sceneColors $points
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'reopen-camera'), '')
        $shiftedPoints = (Get-SceneSample $front $shifted -0.575 (-0.2/0.45)).Screen +
                         (Get-SceneSample $back $shifted (0.28/0.45) (-0.2/0.45)).Screen +
                         (Get-SceneSample $front $shifted 0.3 (-0.2/0.45)).Screen + $outside.Screen
        Read-TrianglePixels 'reopened shifted view' $sceneColors $shiftedPoints
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'reopen-camera-reset'), '')
        Read-TrianglePixels 'reopened original view restored' $sceneColors $points
        $reopenedUploads = Get-MeshUploads $run.Output
        foreach ($asset in $initialUploads.Keys) {
            if ($reopenedUploads[$asset] -ne 2) { throw "Expected one upload per device for $asset" }
        }
        if ($reopenedUploads.Count -ne $initialUploads.Count) { throw 'Unexpected mesh registration after reopen' }
        Write-Output "Mesh uploads per registration through resize and reopen: 1, 1, 2"
        $movedPoints = Get-MovedScenePoints $moved $front $back $identity
        $shiftedMovedPoints = Get-MovedScenePoints $moved $front $back $shifted
        $movedColors = @('#36D28F','#36D28F','#36D28F','#000000','#1E5BDE')
        $deletedColors = @('#000000','#1E5BDE','#36D28F','#000000','#1E5BDE')
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'move'), '')
        Read-TrianglePixels 'moved tile front in original view' $movedColors $movedPoints
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'camera'), '')
        Read-TrianglePixels 'moved tile front in shifted view' $movedColors $shiftedMovedPoints
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'small'), '')
        Read-TrianglePixels 'small direct raster in shifted view' @('#FFB433','#000000') ($cameraSample + $panelSample)
        Remove-Item -LiteralPath (Join-Path $WorkingDirectory 'camera')
        Read-TrianglePixels 'small direct raster in original view' @('#FFB433','#36D28F','#36D28F','#000000') ($panelSample + @(249,200) + $backOnly.Screen + @(149,200))
        Remove-Item -LiteralPath (Join-Path $WorkingDirectory 'small')
        Read-TrianglePixels 'restored moved tile front' $movedColors $movedPoints
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'delete-front'), '')
        Read-TrianglePixels 'World deletion reveals back in original view' $deletedColors $movedPoints
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'camera'), '')
        Read-TrianglePixels 'World deletion reveals back in shifted view' $deletedColors $shiftedMovedPoints
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'reset-camera'), '')
        Read-TrianglePixels 'original view after deletion' $deletedColors $movedPoints
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'empty'), '')
        Read-TrianglePixels 'empty scene' @('#000000','#000000','#000000') ($panelSample + $backOnly.Screen + $overlap.Screen)
        if (Get-MatchingPixels (Get-WindowSample $window $points) $window $run.App.Id $sceneColors) { throw 'Accepted an empty scene as retained geometry' }
        Write-Output 'Rejected the empty scene as retained geometry'
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'bin-tail'), '')
        Read-TrianglePixels 'bin triangle tail' @('#FFB433','#000000') @(346,215,380,215)
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'direct-scene'), '')
        Read-TrianglePixels 'direct retained scene' @('#000000','#36D28F','#1E5BDE','#000000') $points
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'legacy-triangle'), '')
        Read-TrianglePixels 'legacy triangle in TVB project' @('#FF0000','#000000') @(200,200,360,40)
        if (Get-MatchingPixels (Get-WindowSample $window $points) $window $run.App.Id $sceneColors) { throw 'Accepted the wrong draw as retained geometry' }
        Write-Output 'Rejected the wrong draw as retained geometry'
        [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'legacy-mesh'), '')
        Read-TrianglePixels 'legacy indexed transform in TVB project' @('#00FF00','#000000') @(300,200,200,200)
    }
    elseif ($ShaderColor) {
        $wanted = @{ Red = '#FF0000'; Green = '#00FF00'; Blue = '#0000FF' }[$ShaderColor]
        $updatedColors = @($wanted, $wanted, '#000000', '#000000')
        Read-TrianglePixels 'project shader' $updatedColors
        if (!$VerifyPackage) {
            [IO.File]::WriteAllText((Join-Path $WorkingDirectory 'stop'), '')
            if (!$run.App.WaitForExit(15000) -or $run.App.ExitCode -ne 0) {
                throw "Project shader fixture failed to stop (exit=$($run.App.ExitCode))"
            }
            return
        }
    }
    elseif ($isIndexed) {
        $quadColors = '#00BC00', '#BC0000', '#000000'
        Write-Output (Read-TrianglePixels 'initial quad' $quadColors)
        if ($transform) {
            $dir = $run.App.StartInfo.WorkingDirectory
            [IO.File]::WriteAllText((Join-Path $dir 'rotate'), '')
            Write-Output (Read-TrianglePixels 'rotation after scale' @('#CB0000') @(220,150))
            [IO.File]::WriteAllText((Join-Path $dir 'perspective'), '')
            Write-Output (Read-TrianglePixels 'homogeneous w' @('#000000','#9C0000') @(330,200,280,200))
            [IO.File]::WriteAllText((Join-Path $dir 'left'), '')
            $translationPoints = @(130,230,330,230)
            Write-Output (Read-TrianglePixels 'left' @('#BC0000','#000000') $translationPoints)
        }
    }
    elseif ($isTriangle) {
        $initialColors = '#6C6CDA', '#A0A095', '#000000', '#000000'
        $updatedColors = '#000000', '#000000', '#6CDA6C', '#A095A0'
        $initial = Read-TrianglePixels 'initial' $initialColors
        Write-Output "Initial client=$sizeA hwnd=$window, sRGB pixels=$initial"
        [IO.File]::WriteAllText((Join-Path $run.App.StartInfo.WorkingDirectory 'second-triangle'), '')
        $updated = Read-TrianglePixels 'same-size update' $updatedColors
        $run.App.Refresh()
        if ($run.App.MainWindowHandle -ne $window -or [RendererDesktop]::ClientSize($window) -ne $sizeA) {
            throw 'The triangle update changed the window or client size'
        }
        Write-Output "Updated client=$sizeA hwnd=$window, sRGB pixels=$updated"
    }
    else {
        Wait-For { [RendererDesktop]::CaptureCenter($window) -eq '#3F99C8' } 'sRGB color A'
        Write-Output "A: client $sizeA, center #3F99C8 (sRGB RGB8)"
    }

    if (!$retained -and !$ProjectShaderFirstFrameOnly) {
    # SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE
    if (-not [RendererDesktop]::SetWindowPos($window, [IntPtr]::Zero, 0, 0, 540, 360, 0x16)) {
        throw 'Cannot resize the Win32 window'
    }
    Wait-For { [RendererDesktop]::ClientSize($window) -ne $sizeA } 'the resized client area'
    $sizeB = [RendererDesktop]::ClientSize($window)
    if ($isIndexed) {
        $beforeResizePresent = $run.Frames
        Wait-For { $run.Frames -ge ($beforeResizePresent + 2) } 'indexed presents after resize'
        if ($transform) {
            [IO.File]::WriteAllText((Join-Path $dir 'right'), '')
            $quadColors = '#000000', '#BC0000'
        }
        Write-Output (Read-TrianglePixels 'resized quad' $quadColors $translationPoints)
        [IO.File]::WriteAllText((Join-Path $run.App.StartInfo.WorkingDirectory 'reopen'), '')
        Wait-For { $run.Output.Contains('indexed-mesh reopened') } 'indexed present on the reopened device'
        Write-Output (Read-TrianglePixels 'reopened quad' @('#00BC00','#BC0000','#000000'))
    }
    elseif ($isTriangle) {
        $beforeResizePresent = $run.Frames
        Wait-For { $run.Frames -ge ($beforeResizePresent + 2) } 'present requests after resize'
        $resized = Read-TrianglePixels 'resized' $updatedColors
        Write-Output "Resized client=$sizeB hwnd=$window, sRGB pixels=$resized"
    }
    else {
        [IO.File]::WriteAllText((Join-Path $run.App.StartInfo.WorkingDirectory 'second-color'), '')
        Wait-For { [RendererDesktop]::CaptureCenter($window) -eq '#FF0000' } 'sRGB color B after resize'
        Write-Output "B: client $sizeB, center #FF0000 (sRGB RGB8)"
    }
    }

    $loaded = @{}
    $directory = [IO.Path]::GetDirectoryName($Executable)
    foreach ($module in $run.App.Modules) {
        $packaged = Join-Path $directory $module.ModuleName
        if ($VerifyPackage -and (Test-Path -LiteralPath $packaged -PathType Leaf) -and $packaged -ne $module.FileName) {
            throw "Packaged library resolved elsewhere: $($module.FileName)"
        }
        if ($VerifyPackage -and
            !$module.FileName.StartsWith("$directory\", [StringComparison]::OrdinalIgnoreCase) -and
            !$module.FileName.StartsWith("$env:SystemRoot\", [StringComparison]::OrdinalIgnoreCase)) {
            throw "Loaded outside the package or Windows system directories: $($module.FileName)"
        }
        if ($module.ModuleName -match '^(Pangu.*|D3D12Core|amd_ags_x64)[.]dll$' -or
            ($VerifyPackage -and (Test-Path -LiteralPath $packaged -PathType Leaf))) {
            $loaded[$module.ModuleName] = $module.FileName
            Write-Output "Loaded $($module.FileName)"
        }
    }
    if ($loaded['D3D12Core.dll'] -ne (Join-Path $directory 'D3D12/D3D12Core.dll') -or
        $loaded['amd_ags_x64.dll'] -ne (Join-Path $directory 'amd_ags_x64.dll')) {
        throw "$Target did not load its deployed D3D12 Agility and AMD runtime"
    }
    if ($LinkMode -eq 'Modular' -and $loaded['PanguRenderer.dll'] -ne (Join-Path $directory 'PanguRenderer.dll')) {
        throw "$Target did not load the deployed Renderer module"
    }
    if ($LinkMode -eq 'Monolithic' -and $loaded.ContainsKey('PanguRenderer.dll')) {
        throw "Monolithic $Target loaded a Renderer DLL"
    }
    Wait-For { $run.Frames -ge 120 } '120 present requests'
    [IO.File]::WriteAllText((Join-Path $run.App.StartInfo.WorkingDirectory 'stop'), '')
    if (-not $run.App.WaitForExit(15000)) { throw "$Target did not close normally" }
    $run.App.WaitForExit()
    if ($run.App.ExitCode -ne 0 -or $run.Output -notmatch "$frameLabel present-requests=(\d+) skipped=(\d+) failures=0" -or
        [int]$Matches[1] -lt 120) {
        throw "$Target failed acceptance (exit=$($run.App.ExitCode))"
    }
    $presentCount = $Matches[1]
    $skippedCount = $Matches[2]
    Write-Output "Normal exit 0 with $presentCount present requests and $skippedCount skipped frames"
    if ($isTriangle -and !$ProjectShaderFirstFrameOnly) {
        $swapchains = [regex]::Matches($run.Output, 'Adding D3D12 swapchain @ (\d+x\d+)')
        if ($swapchains.Count -ne 2 -or $swapchains[0].Groups[1].Value -ne $sizeA -or
            $swapchains[1].Groups[1].Value -ne $sizeB) {
            throw 'The triangle run must create a swap chain only for the initial window and the resize'
        }
    }
}
finally {
    Write-Output $run.Output
    if ($run.Errors) { Write-Output $run.Errors }
    $run.Dispose()
}
