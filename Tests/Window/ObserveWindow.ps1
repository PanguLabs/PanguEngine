param([switch]$Controls, [string]$Executable, [string]$Evidence, [string]$LinkMode, [string]$Phase)
$ErrorActionPreference = 'Stop'

function Assert-Client($actualWidth, $actualHeight, $expectedWidth, $expectedHeight) {
    if ($actualWidth -ne $expectedWidth) { throw '客户区尺寸不符' }
    if ($actualHeight -ne $expectedHeight) { throw '客户区尺寸不符' }
}

function Assert-Identity($actual, $expected, $owner, $processId) {
    if (!$actual -or $actual -ne $expected -or $owner -ne $processId) { throw 'Wrong HWND' }
}

function Assert-RequestId($actual, $expected) {
    if ($actual -ne $expected) { throw 'Wrong request ID' }
}

function Assert-Rejected($reason, [scriptblock]$check) {
    try { & $check }
    catch {
        if ($_.Exception.Message -ne $reason) { throw }
        Write-Host "PASS rejected $reason"
        return
    }
    throw "Negative control accepted: $reason"
}

if ($Controls) {
    Assert-Rejected 'Wrong HWND' { Assert-Identity 42 43 1 1 }
    Assert-Rejected 'Wrong HWND' { Assert-Identity 42 42 1 2 }
    # 原生窗口代次由 WindowControl.MatchingTokenWithStaleNativeGeneration 固定请求号验证。
    Assert-Rejected 'Wrong request ID' { Assert-RequestId 1 2 }
    Assert-Rejected '客户区尺寸不符' { Assert-Client 720 600 800 600 }
    return
}

. "$PSScriptRoot/../Renderer/Acceptance/Win32Observation.ps1"
Add-Type -ReferencedAssemblies System.Windows.Forms,System.Drawing -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Windows.Forms;
public static class WindowProbe {
    [StructLayout(LayoutKind.Sequential)]
    struct Rect { public int X, Y, R, B; }
    [StructLayout(LayoutKind.Sequential)]
    struct Gui {
        public uint Size, Flags;
        public IntPtr Active, Focus, Capture, Menu, Move, Caret;
        public Rect Bounds;
    }
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr p);
    [DllImport("user32.dll")] static extern bool GetGUIThreadInfo(uint thread, ref Gui gui);
    [DllImport("user32.dll")] static extern int GetWindowLongW(IntPtr h, int index);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out Rect r);
    [DllImport("user32.dll")] static extern bool GetClipCursor(out Rect r);
    [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr h, out Rect r);
    [DllImport("user32.dll")] static extern bool ClientToScreen(IntPtr h, ref Rect r);
    [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr h, int mode);
    public static IntPtr Capture(IntPtr h) {
        var gui = new Gui { Size = (uint)Marshal.SizeOf(typeof(Gui)) };
        uint thread = GetWindowThreadProcessId(h, IntPtr.Zero);
        if (thread == 0 || !GetGUIThreadInfo(thread, ref gui)) throw new InvalidOperationException();
        return gui.Capture;
    }
    public static bool Clipped(IntPtr h) {
        Rect r, clip;
        if (!GetClipCursor(out clip) || !GetClientRect(h, out r) || !ClientToScreen(h, ref r))
            throw new InvalidOperationException();
        return clip.X == r.X && clip.Y == r.Y && clip.R == r.X + r.R && clip.B == r.Y + r.B;
    }
    public static string Bounds(IntPtr h, bool fullscreen) {
        Rect r;
        if (!GetWindowRect(h, out r)) throw new InvalidOperationException();
        var screen = Screen.FromHandle(h).Bounds;
        int style = GetWindowLongW(h, -16);
        if (fullscreen ? ((style & 0x80CF0000u) != 0x80000000u ||
            r.X != screen.Left || r.Y != screen.Top || r.R != screen.Right || r.B != screen.Bottom)
            : ((style & 0x80CF0000u) != 0x00CF0000u))
            throw new InvalidOperationException("Unexpected window frame or monitor bounds");
        return String.Format("{0},{1},{2},{3}", r.X, r.Y, r.R, r.B);
    }
}
'@
[RendererDesktop]::UsePhysicalPixels()

function Assert-Owned {
    if ($run.App.HasExited) { throw "Early exit: $($run.App.ExitCode) $($run.Errors)" }
    $run.App.Refresh()
    Assert-Identity $run.App.MainWindowHandle $window ([RendererDesktop]::Owner($window)) $run.App.Id
}

function Wait-Window($label, [scriptblock]$condition) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do {
        Assert-Owned
        if (& $condition) { return }
        Start-Sleep -Milliseconds 50
    } while ($timer.Elapsed.TotalSeconds -lt 12)
    throw "Timeout: $label"
}

function Assert-Size([int]$width, [int]$height) {
    Assert-Owned
    $dpi = [WindowProbe]::GetDpiForWindow($window)
    $w, $h = [RendererDesktop]::ClientSize($window) -split 'x'
    Write-Host "$LinkMode $name HWND=$window DPI=$dpi logical=$width,$height actual=$w,$h"
    Assert-Client ([int]$w) ([int]$h) ([int]($width * $dpi / 96)) ([int]($height * $dpi / 96))
}

function Check-Frame($color) {
    Wait-Window "D3D12 pixels $color" {
        [RendererDesktop]::Capture($window, @(2,2,50,50,98,98), 100) -eq "$color,$color,$color"
    }
}

function Invoke-Step($command, $id, [switch]$Unfocused) {
    Assert-Owned
    [IO.File]::WriteAllText((Join-Path $work $command), '')
    Wait-Window $command { $run.Output -match "request=$command id=(\d+) terminal=(\d+) confirmed=(\w+)" }
    if ($Unfocused) {
        if ($run.Output -notmatch "request=$command id=$id terminal=2 confirmed=false diagnostic=(Game does not own pointer focus|Native window does not have focus)") {
            throw "Expected a focus rejection for $command"
        }
        Write-Host "Background: $command correctly rejected, foreground success unverified"
        return
    }
    if ($run.Output -notmatch "request=$command id=(\d+) terminal=1 confirmed=true") {
        throw "Unconfirmed $command $($run.Output -split '\r?\n' -match '^request=')"
    }
    Assert-RequestId ([int]$Matches[1]) $id
}

function Test-Game($name, $options, $width, $height, $title, [switch]$Exercise) {
    $work = (New-Item -ItemType Directory -Force -Path (Join-Path $Evidence $name)).FullName
    [IO.File]::WriteAllText((Join-Path $work 'observe-window'), '')
    $run = [ObservedRenderer]::new($Executable, 'window', "--scene /Game/Scenes/window.scene $options", $work, $true)
    try {
        $deadline = [DateTime]::UtcNow.AddSeconds(20)
        do {
            if ($run.App.HasExited -or [DateTime]::UtcNow -gt $deadline) { throw "No Game HWND: $($run.Errors)" }
            Start-Sleep -Milliseconds 40
            $run.App.Refresh()
            $window = $run.App.MainWindowHandle
        } while (!$window.ToInt64())
        Assert-Owned
        $processes = $run.ValidateStartupMembers()
        Wait-Window 'first presentation' { $run.Output -match 'window-presented' }
        if ($run.App.MainWindowTitle -cne $title) { throw "Unexpected title: $($run.App.MainWindowTitle)" }
        Assert-Size $width $height
        Check-Frame '#FF0000'
        if ($Exercise) {
            $outer = [RendererDesktop]::WindowSize($window)
            $w, $h = [RendererDesktop]::ClientSize($window) -split 'x'
            Assert-Owned
            if (![RendererDesktop]::SetWindowPos($window, [IntPtr]::Zero, 57, 61,
                    ($outer[0] - [int]$w + 864), ($outer[1] - [int]$h + 512), 0x14)) { throw 'SetWindowPos failed' }
            Wait-Window 'system client resize' { [RendererDesktop]::ClientSize($window) -eq '864x512' }
            $bounds = [WindowProbe]::Bounds($window, $false)
            Invoke-Step title 1
            if ($run.App.MainWindowTitle -cne 'Window Game') { throw 'Title did not change' }
            Invoke-Step borderless 2
            Write-Host "Borderless $([WindowProbe]::Bounds($window, $true))"
            Check-Frame '#00FF00'
            Invoke-Step windowed 4
            foreach ($rejection in 'fullscreen id=3', 'switching id=5') {
                if ($run.Output -notmatch "size-rejected=$rejection diagnostic=Window size requires confirmed windowed mode") {
                    throw "Missing rejection $rejection"
                }
            }
            if ([WindowProbe]::Bounds($window, $false) -ne $bounds) { throw 'Restored bounds changed' }
            Invoke-Step size 6
            Assert-Size 800 600
            Check-Frame '#0000FF'
            Assert-Owned
            $null = [WindowProbe]::SetForegroundWindow($window)
            $focused = [WindowProbe]::GetForegroundWindow() -eq $window
            Invoke-Step capture 7 -Unfocused:(!$focused)
            if (([WindowProbe]::Capture($window) -eq $window) -ne $focused) { throw 'Wrong native capture' }
            Assert-Owned
            $null = [WindowProbe]::ShowWindowAsync($window, 6)
            Wait-Window 'minimize release' { [WindowProbe]::IsIconic($window) -and ![WindowProbe]::Capture($window).ToInt64() }
            Assert-Owned
            $null = [WindowProbe]::ShowWindowAsync($window, 9)
            Wait-Window 'restore' { ![WindowProbe]::IsIconic($window) }
            Invoke-Step release 8
            $focused = [WindowProbe]::GetForegroundWindow() -eq $window
            Invoke-Step relative 9 -Unfocused:(!$focused)
            if ([WindowProbe]::Clipped($window) -ne $focused) { throw 'Wrong relative pointer clip' }
            Invoke-Step absolute 10
            if ([WindowProbe]::Clipped($window) -or [WindowProbe]::Capture($window).ToInt64()) { throw 'Pointer still owned' }
            Check-Frame '#0000FF'
            Assert-Owned
            [IO.File]::WriteAllText((Join-Path $work 'exit'), '')
        }
        else {
            Assert-Owned
            if (!$run.App.CloseMainWindow()) { throw 'Close failed' }
        }
        if (!$run.App.WaitForExit(15000) -or $run.App.ExitCode -ne 0 -or [RendererDesktop]::Owner($window) -ne 0 -or
            $run.ProcessCount -ne $processes) { throw "Game shutdown failed: $($run.Errors)" }
        if ($Exercise -and ($run.Output -notmatch 'request=exit id=11 terminal=1 confirmed=true' -or
            $run.Output -notmatch 'window-session-closed')) { throw 'Exit request incomplete' }
    }
    finally { Save-Win32Observation $run "$work/stdout.log" "$work/stderr.log" }
}

if ($Phase -eq 'Default') { Test-Game default '' 720 480 'Pangu Application' }
else {
    Test-Game configured '' 960 540 'Window Fixture' -Exercise
    Test-Game partial '--width 880' 880 540 'Window Fixture'
    Test-Game repeat '' 960 540 'Window Fixture'
}
