$win32Observation = @'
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
        return WithClientBitmap(window, "", (memory, bitmap, width, height) =>
        {
            var colors = new string[positions.Length / 2];
            for (int index = 0; index < colors.Length; ++index)
            {
                int x = width * positions[2 * index] / denominator;
                int y = height * positions[2 * index + 1] / denominator;
                uint bgr = GetPixel(memory, x, y);
                if (bgr == UInt32.MaxValue)
                    return "";
                colors[index] = String.Format("#{0:X2}{1:X2}{2:X2}", bgr & 255, (bgr >> 8) & 255, (bgr >> 16) & 255);
            }
            return String.Join(",", colors);
        });
    }

    public static bool Snapshot(IntPtr window, string path)
    {
        return WithClientBitmap(window, false, (memory, bitmap, width, height) =>
        {
            using (var image = System.Drawing.Image.FromHbitmap(bitmap))
                image.Save(path, System.Drawing.Imaging.ImageFormat.Png);
            return true;
        });
    }

    private static T WithClientBitmap<T>(IntPtr window, T unavailable, Func<IntPtr, IntPtr, int, int, T> read)
    {
        Rect bounds;
        if (!GetClientRect(window, out bounds) || bounds.Right <= 0 || bounds.Bottom <= 0)
            return unavailable;
        IntPtr context = GetDC(window);
        IntPtr memory = CreateCompatibleDC(context);
        IntPtr bitmap = CreateCompatibleBitmap(context, bounds.Right, bounds.Bottom);
        IntPtr original = SelectObject(memory, bitmap);
        try
        {
            const uint fullClient = 3;
            if (!PrintWindow(window, memory, fullClient))
                return unavailable;
            return read(memory, bitmap, bounds.Right, bounds.Bottom);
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
    private readonly ObserverNative.OwnedWin32Process owned;
    private int frames;
    private bool disposed;

    public Process App { get; private set; }
    public int Frames { get { RefreshOwnedOutput(); return Volatile.Read(ref frames); } }
    public string Output { get { RefreshOwnedOutput(); lock (output) { return output.ToString(); } } }
    public string Errors { get { RefreshOwnedOutput(); lock (errors) { return errors.ToString(); } } }
    public uint ProcessCount { get { return owned.ProcessCount; } }
    public string JobMembers { get { return owned.Members; } }
    public uint ValidateStartupMembers() { return owned.ValidateStartupMembers(); }
    public void ObservePreviewTools(string directory) { owned.ObservePreviewTools(directory); }
    public void VerifyPreviewTools() { owned.VerifyPreviewTools(); }

    private readonly string framePrefix;

    public ObservedRenderer(string executable, string frameLabel) : this(executable, frameLabel, "", null) {}
    public ObservedRenderer(string executable, string frameLabel, string arguments, string workingDirectory)
        : this(executable, frameLabel, arguments, workingDirectory, false) {}
    public ObservedRenderer(string executable, string frameLabel, string arguments, string workingDirectory, bool ownChildren)
    {
        var settings = new ProcessStartInfo(executable, arguments);
        settings.WorkingDirectory = workingDirectory ?? System.IO.Path.GetDirectoryName(executable);
        settings.UseShellExecute = false;
        settings.CreateNoWindow = true;
        settings.RedirectStandardOutput = true;
        settings.RedirectStandardError = true;
        settings.EnvironmentVariables.Remove("PATH");
        framePrefix = frameLabel + " present-request-progress=";
        if (ownChildren)
        {
            owned = new ObserverNative.OwnedWin32Process(settings);
            App = owned.App;
            return;
        }
        App = new Process { StartInfo = settings };
        App.OutputDataReceived += delegate(object sender, DataReceivedEventArgs data)
        {
            if (data.Data == null)
                return;
            lock (output) { AppendLine(data.Data); }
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

    private void AppendLine(string line)
    {
        int count;
        if (line.StartsWith(framePrefix, StringComparison.Ordinal) &&
            Int32.TryParse(line.Substring(framePrefix.Length), out count))
            Volatile.Write(ref frames, count);
        else
            output.AppendLine(line);
    }

    private void RefreshOwnedOutput()
    {
        if (owned == null || disposed) return;
        lock (output)
        {
            output.Clear();
            using (var reader = new System.IO.StringReader(owned.ReadOutput()))
            {
                string line;
                while ((line = reader.ReadLine()) != null)
                    AppendLine(line);
            }
        }
        lock (errors) { errors.Clear().Append(owned.ReadErrors()); }
    }

    public void Dispose()
    {
        if (disposed) return;
        if (owned != null)
        {
            try
            {
                owned.CloseJob();
                RefreshOwnedOutput();
            }
            finally
            {
                disposed = true;
                owned.Dispose();
            }
            return;
        }
        disposed = true;
        if (!App.HasExited)
        {
            App.Kill();
            App.WaitForExit();
        }
        App.Dispose();
    }
}
'@
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition ($win32Observation + [Environment]::NewLine +
    [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'OwnedWin32Process.cs')))

function Save-Win32Observation($run, [string]$stdout, [string]$stderr) {
    $run.Dispose()
    $run.Output | Set-Content -LiteralPath $stdout
    $run.Errors | Set-Content -LiteralPath $stderr
}
