namespace ObserverNative
{
    using Microsoft.Win32.SafeHandles;
    using System;
    using System.Collections;
    using System.Collections.Generic;
    using System.ComponentModel;
    using System.Diagnostics;
    using System.IO;
    using System.Runtime.InteropServices;
    using System.Text;

    internal sealed class OwnedWin32Process : IDisposable
    {
        private const uint KillOnJobClose = 0x2000;
        private const uint NoConsole = 0x08000000;
        private const uint ExtendedStartupInfo = 0x00080000;
        private const uint UnicodeEnvironment = 0x00000400;
        private const uint Suspended = 0x00000004;
        private const int UseStandardHandles = 0x0100;
        private const int HandleListAttribute = 0x20002;
        private const int JobAccountingClass = 1;
        private const int JobProcessIdsClass = 3;
        private const int JobLimitsClass = 9;
        private const uint GenericRead = 0x80000000;
        private const uint GenericWrite = 0x40000000;
        private const uint CreateNew = 1;
        private const uint OpenExisting = 3;
        private const uint ShareReadWriteDelete = 7;
        private const uint NormalFile = 0x80;
        private const uint QueryLimitedInformation = 0x1000;
        private readonly string stdout;
        private readonly string stderr;
        private SafeFileHandle job;

        public Process App { get; private set; }
        public string ReadOutput() { return ReadShared(stdout); }
        public string ReadErrors() { return ReadShared(stderr); }

        public OwnedWin32Process(ProcessStartInfo settings)
        {
            string prefix = Path.Combine(settings.WorkingDirectory, ".pangu-observe-" + Guid.NewGuid().ToString("N"));
            stdout = prefix + ".out";
            stderr = prefix + ".err";
            try
            {
                job = CreateJobObject(IntPtr.Zero, null);
                if (job.IsInvalid) throw NativeError("CreateJobObject");
                var limits = new JobLimits();
                limits.Basic.Flags = KillOnJobClose;
                if (!SetInformationJobObject(job, JobLimitsClass, ref limits, Marshal.SizeOf(typeof(JobLimits))))
                    throw NativeError("SetInformationJobObject");
                StartSuspended(settings);
            }
            catch
            {
                CloseJob();
                DeleteLogs();
                throw;
            }
        }

        public uint ProcessCount
        {
            get
            {
                JobAccounting info;
                if (!QueryInformationJobObject(job, JobAccountingClass, out info, Marshal.SizeOf(typeof(JobAccounting)), IntPtr.Zero))
                    throw NativeError("QueryInformationJobObject");
                return info.TotalProcesses;
            }
        }

        public string Members
        {
            get
            {
                int[] ids = MemberIds();
                var names = new string[ids.Length];
                for (int index = 0; index < ids.Length; ++index)
                {
                    int pid = ids[index];
                    try
                    {
                        using (var process = Process.GetProcessById(pid))
                            names[index] = process.ProcessName + ":" + pid;
                    }
                    catch (ArgumentException) { names[index] = "exited:" + pid; }
                }
                return String.Join(" ", names);
            }
        }

        // 只有正式编辑器预览允许派生工具。按映像绝对路径核实每个 PID，并与 Job 历史总数核对。
        private System.Threading.Thread previewObserver;
        private string previewFailure;
        // 短命工具可能在两次枚举之间启动并退出。只订阅本次 Job，按新增通知逐个核验映像。
        private SafeFileHandle port;
        private uint verified;

        public void ObservePreviewTools(string directory)
        {
            const int associateCompletionPort = 7;
            const int newProcess = 6;
            var allowed = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (string file in new[] { "PanguBuildTool.exe", "PanguRenderAssetTool.exe", "ForgeAssetPipelineCmd.exe" })
                allowed.Add(Path.GetFullPath(Path.Combine(directory, file)));
            allowed.Add(Path.Combine(Environment.SystemDirectory, "conhost.exe"));
            port = CreateIoCompletionPort(new IntPtr(-1), IntPtr.Zero, IntPtr.Zero, 1);
            if (port.IsInvalid) throw NativeError("CreateIoCompletionPort");
            var link = new JobNotifications { Key = new IntPtr(1), Port = port.DangerousGetHandle() };
            if (!SetInformationJobObject(job, associateCompletionPort, ref link, Marshal.SizeOf(typeof(JobNotifications))))
                throw NativeError("SetInformationJobObject");
            int root = App.Id;
            previewObserver = new System.Threading.Thread(delegate()
            {
                try
                {
                    while (true)
                    {
                        uint message;
                        IntPtr key, data;
                        if (!GetQueuedCompletionStatus(port, out message, out key, out data, UInt32.MaxValue))
                            throw NativeError("GetQueuedCompletionStatus");
                        if (key == IntPtr.Zero) return;
                        if (message != newProcess) continue;
                        int pid = data.ToInt32();
                        if (pid != root)
                        {
                            using (var process = OpenProcess(QueryLimitedInformation, false, pid))
                            {
                                var path = new StringBuilder(1024);
                                int size = path.Capacity;
                                if (process.IsInvalid || !QueryFullProcessImageName(process, 0, path, ref size)
                                    || !allowed.Contains(path.ToString()))
                                    throw new InvalidOperationException("Unexpected preview process: " + pid + " " + path);
                            }
                        }
                        ++verified;
                    }
                }
                catch (Exception error) { previewFailure = error.Message; }
            });
            previewObserver.IsBackground = true;
            previewObserver.Start();
        }

        private void StopObserving()
        {
            if (port == null) return;
            try
            {
                if (previewObserver != null && previewObserver.IsAlive)
                {
                    if (!PostQueuedCompletionStatus(port, 0, IntPtr.Zero, IntPtr.Zero))
                        throw NativeError("PostQueuedCompletionStatus");
                    previewObserver.Join();
                }
            }
            finally
            {
                port.Dispose();
                port = null;
            }
        }

        public void VerifyPreviewTools()
        {
            StopObserving();
            if (previewFailure != null || verified != ProcessCount)
                throw new InvalidOperationException("Preview job validation failed: " + previewFailure
                    + " verified=" + verified + " total=" + ProcessCount);
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct JobNotifications { public IntPtr Key, Port; }

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool SetInformationJobObject(SafeFileHandle job, int type, ref JobNotifications link, int length);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern SafeFileHandle CreateIoCompletionPort(IntPtr file, IntPtr existing, IntPtr key, uint threads);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool GetQueuedCompletionStatus(SafeFileHandle port, out uint message, out IntPtr key, out IntPtr data, uint timeout);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool PostQueuedCompletionStatus(SafeFileHandle port, uint message, IntPtr key, IntPtr data);

        public uint ValidateStartupMembers()
        {
            int[] ids = MemberIds();
            uint total = ProcessCount;
            int root = App.Id;
            if (Array.IndexOf(ids, root) < 0 || ids.Length != total)
                throw new InvalidOperationException("Unexpected process appeared during launch (active="
                    + ids.Length + ", total=" + total + ")");
            foreach (int pid in ids)
            {
                if (pid != root && !IsSystemConsoleHost(pid))
                    throw new InvalidOperationException("Unexpected process in the owned job: " + pid);
            }
            return total;
        }

        private int[] MemberIds()
        {
            const int header = 8;
            int size = header + 16 * IntPtr.Size;
            IntPtr data = Marshal.AllocHGlobal(size);
            try
            {
                if (!QueryInformationJobObject(job, JobProcessIdsClass, data, size, IntPtr.Zero))
                    throw NativeError("QueryInformationJobObject");
                var ids = new int[Marshal.ReadInt32(data, 4)];
                for (int index = 0; index < ids.Length; ++index)
                    ids[index] = Marshal.ReadIntPtr(data, header + index * IntPtr.Size).ToInt32();
                return ids;
            }
            finally { Marshal.FreeHGlobal(data); }
        }

        private static bool IsSystemConsoleHost(int pid)
        {
            using (var process = OpenProcess(QueryLimitedInformation, false, pid))
            {
                var path = new StringBuilder(1024);
                int size = path.Capacity;
                return !process.IsInvalid && QueryFullProcessImageName(process, 0, path, ref size)
                    && String.Equals(path.ToString(), Path.Combine(Environment.SystemDirectory, "conhost.exe"),
                        StringComparison.OrdinalIgnoreCase);
            }
        }

        private void StartSuspended(ProcessStartInfo settings)
        {
            var inheritable = new SecurityAttributes { Size = Marshal.SizeOf(typeof(SecurityAttributes)), Inherit = true };
            using (var input = Open("NUL", GenericRead, OpenExisting, ref inheritable))
            using (var output = Open(stdout, GenericWrite, CreateNew, ref inheritable))
            using (var error = Open(stderr, GenericWrite, CreateNew, ref inheritable))
            {
                IntPtr size = IntPtr.Zero;
                InitializeProcThreadAttributeList(IntPtr.Zero, 1, 0, ref size);
                if (size == IntPtr.Zero) throw NativeError("InitializeProcThreadAttributeList");
                IntPtr attributes = Marshal.AllocHGlobal(size);
                try
                {
                    if (!InitializeProcThreadAttributeList(attributes, 1, 0, ref size))
                        throw NativeError("InitializeProcThreadAttributeList");
                    try { CreateSuspended(settings, attributes, input, output, error); }
                    finally { DeleteProcThreadAttributeList(attributes); }
                }
                finally { Marshal.FreeHGlobal(attributes); }
            }
        }

        private void CreateSuspended(ProcessStartInfo settings, IntPtr attributes, SafeFileHandle input,
            SafeFileHandle output, SafeFileHandle error)
        {
            var info = new StartupInfoEx { Attributes = attributes };
            info.Basic.Size = Marshal.SizeOf(typeof(StartupInfoEx));
            info.Basic.Flags = UseStandardHandles;
            info.Basic.Input = input.DangerousGetHandle();
            info.Basic.Output = output.DangerousGetHandle();
            info.Basic.Error = error.DangerousGetHandle();
            IntPtr handles = Marshal.AllocHGlobal(3 * IntPtr.Size);
            IntPtr environment = IntPtr.Zero;
            try
            {
                Marshal.WriteIntPtr(handles, 0, info.Basic.Input);
                Marshal.WriteIntPtr(handles, IntPtr.Size, info.Basic.Output);
                Marshal.WriteIntPtr(handles, 2 * IntPtr.Size, info.Basic.Error);
                // 只允许本次启动的三个标准句柄被继承。
                if (!UpdateProcThreadAttribute(attributes, 0, new IntPtr(HandleListAttribute), handles,
                        new IntPtr(3 * IntPtr.Size), IntPtr.Zero, IntPtr.Zero))
                    throw NativeError("UpdateProcThreadAttribute");

                environment = Marshal.StringToHGlobalUni(EnvironmentBlock(settings));
                var command = new StringBuilder("\"" + settings.FileName + "\" " + settings.Arguments);
                const uint options = NoConsole | ExtendedStartupInfo | UnicodeEnvironment | Suspended;
                ProcessInfo process;
                if (!CreateProcess(settings.FileName, command, IntPtr.Zero, IntPtr.Zero, true, options,
                        environment, settings.WorkingDirectory, ref info, out process))
                    throw NativeError("CreateProcessW");
                using (var child = new SafeFileHandle(process.Process, true))
                using (var thread = new SafeFileHandle(process.Thread, true))
                {
                    try
                    {
                        if (!AssignProcessToJobObject(job, child))
                            throw NativeError("AssignProcessToJobObject");
                        App = Process.GetProcessById(process.Id);
                        App.StartInfo = settings;
                        // 在恢复线程前打开并保留已验证的进程句柄。
                        var processHandle = App.Handle;
                        if (ResumeThread(thread) == UInt32.MaxValue)
                            throw NativeError("ResumeThread");
                    }
                    catch
                    {
                        TerminateProcess(child, 1);
                        WaitForSingleObject(child, 15000);
                        if (App != null)
                        {
                            App.Dispose();
                            App = null;
                        }
                        throw;
                    }
                }
            }
            finally
            {
                Marshal.FreeHGlobal(environment);
                Marshal.FreeHGlobal(handles);
            }
        }

        private static string EnvironmentBlock(ProcessStartInfo settings)
        {
            var ordered = new SortedDictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (DictionaryEntry entry in settings.EnvironmentVariables)
                ordered.Add((string)entry.Key, (string)entry.Value);
            var block = new StringBuilder();
            foreach (var entry in ordered)
                block.Append(entry.Key).Append('=').Append(entry.Value).Append('\0');
            return block.Append('\0').ToString();
        }

        private static SafeFileHandle Open(string path, uint access, uint action, ref SecurityAttributes attributes)
        {
            var handle = CreateFile(path, access, ShareReadWriteDelete, ref attributes, action, NormalFile, IntPtr.Zero);
            if (!handle.IsInvalid) return handle;
            var error = NativeError("CreateFileW " + path);
            handle.Dispose();
            throw error;
        }

        private static string ReadShared(string path)
        {
            using (var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            using (var reader = new StreamReader(file))
                return reader.ReadToEnd();
        }

        public void CloseJob()
        {
            try { StopObserving(); }
            finally { if (job != null) job.Dispose(); }
            if (App != null && !App.WaitForExit(15000))
                throw new TimeoutException("Owned product did not exit after closing its job");
        }

        private void DeleteLogs()
        {
            File.Delete(stdout);
            File.Delete(stderr);
        }

        public void Dispose()
        {
            try { CloseJob(); }
            finally
            {
                App.Dispose();
                DeleteLogs();
            }
        }

        private static Exception NativeError(string name)
        {
            int code = Marshal.GetLastWin32Error();
            return new Win32Exception(code, name + " failed with Win32 error " + code);
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct SecurityAttributes
        {
            public int Size;
            public IntPtr Descriptor;
            [MarshalAs(UnmanagedType.Bool)] public bool Inherit;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct StartupInfo
        {
            public int Size;
            public IntPtr Reserved, Desktop, Title;
            public int X, Y, Width, Height, Columns, Rows, Fill, Flags;
            public short Show, ReservedSize;
            public IntPtr ReservedBytes, Input, Output, Error;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct StartupInfoEx { public StartupInfo Basic; public IntPtr Attributes; }

        [StructLayout(LayoutKind.Sequential)]
        private struct ProcessInfo { public IntPtr Process, Thread; public int Id, ThreadId; }

        [StructLayout(LayoutKind.Sequential)]
        private struct BasicLimits
        {
            public long ProcessTime, JobTime;
            public uint Flags;
            public UIntPtr WorkingMin, WorkingMax;
            public uint ActiveLimit;
            public UIntPtr Affinity;
            public uint Priority, Scheduling;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct JobLimits
        {
            public BasicLimits Basic;
            public ulong ReadOperations, WriteOperations, OtherOperations, ReadBytes, WriteBytes, OtherBytes;
            public UIntPtr ProcessMemory, JobMemory, PeakProcessMemory, PeakJobMemory;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct JobAccounting
        {
            public long User, Kernel, PeriodUser, PeriodKernel;
            public uint PageFaults, TotalProcesses, ActiveProcesses, TerminatedProcesses;
        }

        [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
        private static extern SafeFileHandle CreateJobObject(IntPtr attributes, string name);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool SetInformationJobObject(SafeFileHandle job, int type, ref JobLimits limits, int length);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool AssignProcessToJobObject(SafeFileHandle job, SafeFileHandle process);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool QueryInformationJobObject(SafeFileHandle job, int type, out JobAccounting info, int length, IntPtr returned);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool QueryInformationJobObject(SafeFileHandle job, int type, IntPtr data, int length, IntPtr returned);
        [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
        private static extern SafeFileHandle CreateFile(string path, uint access, uint share, ref SecurityAttributes attributes,
            uint action, uint flags, IntPtr template);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool InitializeProcThreadAttributeList(IntPtr attributes, int count, uint flags, ref IntPtr size);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool UpdateProcThreadAttribute(IntPtr attributes, uint flags, IntPtr type, IntPtr data,
            IntPtr size, IntPtr previous, IntPtr returned);
        [DllImport("kernel32.dll")]
        private static extern void DeleteProcThreadAttributeList(IntPtr attributes);
        [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
        private static extern bool CreateProcess(string application, StringBuilder command, IntPtr processSecurity,
            IntPtr threadSecurity, bool inherit, uint options, IntPtr environment, string directory,
            ref StartupInfoEx info, out ProcessInfo process);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern uint ResumeThread(SafeFileHandle thread);
        [DllImport("kernel32.dll")]
        private static extern bool TerminateProcess(SafeFileHandle process, uint exitCode);
        [DllImport("kernel32.dll")]
        private static extern uint WaitForSingleObject(SafeFileHandle handle, uint milliseconds);
        [DllImport("kernel32.dll")]
        private static extern SafeFileHandle OpenProcess(uint access, bool inherit, int pid);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
        private static extern bool QueryFullProcessImageName(SafeFileHandle process, uint flags,
            StringBuilder name, ref int size);
    }
}
