param([int]$GameProcess, [string]$Positions)
$ErrorActionPreference = "Stop"
. "$PSScriptRoot/Win32Observation.ps1"
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class OriginWindow
{
    [StructLayout(LayoutKind.Sequential)]
    private struct Rect { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)]
    private struct Point { public int X, Y; }
    [DllImport("user32.dll")] private static extern bool GetClientRect(IntPtr window, out Rect area);
    [DllImport("user32.dll")] private static extern bool ClientToScreen(IntPtr window, ref Point point);
    [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] private static extern bool IsIconic(IntPtr window);
    [DllImport("user32.dll")] private static extern IntPtr GetWindow(IntPtr window, uint command);
    [DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr window, out Rect area);
    [DllImport("user32.dll")] private static extern IntPtr MonitorFromPoint(Point point, uint flags);
    [DllImport("dwmapi.dll")] private static extern int DwmGetWindowAttribute(IntPtr window, uint attribute, out int value, uint size);

    public static bool Visible(IntPtr window)
    {
        Rect area;
        if (!IsWindowVisible(window) || IsIconic(window) || !GetClientRect(window, out area))
            return false;
        var first = new Point();
        var last = new Point { X = area.Right - 1, Y = area.Bottom - 1 };
        if (!ClientToScreen(window, ref first) || !ClientToScreen(window, ref last) ||
            MonitorFromPoint(first, 0) == IntPtr.Zero || MonitorFromPoint(last, 0) != MonitorFromPoint(first, 0))
            return false;
        const uint GW_HWNDPREV = 3;
        const uint DWMWA_CLOAKED = 14;
        int limit = 512;
        for (var other = GetWindow(window, GW_HWNDPREV); other != IntPtr.Zero; other = GetWindow(other, GW_HWNDPREV))
        {
            if (--limit == 0)
                return false;
            int cloaked;
            if (!IsWindowVisible(other) || IsIconic(other) ||
                (DwmGetWindowAttribute(other, DWMWA_CLOAKED, out cloaked, 4) == 0 && cloaked != 0))
                continue;
            Rect bounds;
            if (!GetWindowRect(other, out bounds) ||
                (first.X < bounds.Right && first.Y < bounds.Bottom && last.X >= bounds.Left && last.Y >= bounds.Top))
                return false;
        }
        return true;
    }
}
'@
[RendererDesktop]::UsePhysicalPixels()
$app = Get-Process -Id $GameProcess -ErrorAction Stop
$points = [int[]]$Positions.Split(',')
$until = [DateTime]::UtcNow.AddSeconds(20)
do {
    $app.Refresh()
    $window = $app.MainWindowHandle
    if ($window -ne [IntPtr]::Zero) { break }
    if ($app.HasExited) { throw "OriginGame process exited" }
    Start-Sleep -Milliseconds 25
} while ([DateTime]::UtcNow -lt $until)
if ($app.HasExited -or $app.MainWindowTitle -ne 'Pangu Application' -or
    [RendererDesktop]::Owner($window) -ne $GameProcess) {
    throw "Unexpected OriginGame HWND $window title $($app.MainWindowTitle)"
}
if (![RendererDesktop]::SetWindowPos($window, [IntPtr](-1), 48, 48, 0, 0, 0x11)) {
    throw "Cannot raise the OriginGame window"
}
Start-Sleep -Milliseconds 150
function Assert-OriginWindow {
    $app.Refresh()
    if ($app.HasExited -or $window -eq [IntPtr]::Zero -or $app.MainWindowHandle -ne $window -or
        [RendererDesktop]::Owner($window) -ne $GameProcess -or ![OriginWindow]::Visible($window)) {
        throw "Invalid or occluded OriginGame window for $GameProcess HWND $window size $([RendererDesktop]::ClientSize($window))"
    }
}
while ([Console]::ReadLine() -eq 'sample') {
    Assert-OriginWindow
    $colors = [RendererDesktop]::Capture($window, $points, 100)
    Assert-OriginWindow
    [Console]::WriteLine("$GameProcess $($colors.Replace('#', ''))")
}
