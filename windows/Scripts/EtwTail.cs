// Prints MacishType's ETW events as they are logged. Compiled at run time by
// EtwTail.ps1 through Add-Type, so this file needs no project and no SDK.
//
// The events reach a live trace session only, which is the point: info and
// debug lines carry no event log channel and never touch the disk. Notice and
// above do land in the channel, and `make log-history` reads them from there
// without any of this.
//
// The structures ETW takes here embed two large ones (EVENT_TRACE and
// TRACE_LOGFILE_HEADER, 88 and 280 bytes) whose own layouts are irrelevant to
// a consumer, so rather than restate them the buffers are raw and the few
// fields that matter are written at fixed offsets. Those offsets and sizes
// were measured with offsetof against the Windows SDK headers, not derived by
// hand: getting one wrong would have ETW calling a garbage pointer.

using System;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;

public static class EtwTail
{
    // EVENT_TRACE_PROPERTIES, and the fields of it a real-time session needs.
    const int PropertiesSize = 120;
    const int WnodeBufferSize = 0;
    const int WnodeClientContext = 40;
    const int WnodeFlags = 44;
    const int PropertiesBufferKilobytes = 48;
    const int PropertiesLogFileMode = 64;
    const int PropertiesLoggerNameOffset = 116;

    // EVENT_TRACE_LOGFILEW.
    const int LogfileSize = 448;
    const int LogfileLoggerName = 8;
    const int LogfileProcessTraceMode = 28;
    const int LogfileEventRecordCallback = 424;

    // EVENT_RECORD and the EVENT_HEADER it starts with.
    const int RecordProcessId = 12;
    const int RecordTimeStamp = 16;
    const int RecordProviderId = 24;
    const int RecordLevel = 44;
    const int RecordUserDataLength = 86;
    const int RecordUserData = 96;

    // An event that does not fit one buffer is lost, and
    // Common\EtwLogSink.cpp sizes its events for 64 KB ones.
    const int BufferKilobytes = 64;
    const int WnodeFlagTracedGuid = 0x00020000;
    const int ClientContextSystemTime = 2;
    const int RealTimeMode = 0x00000100;
    const int ProcessTraceModeRealTimeRecord = 0x10000100;
    const uint ControlCodeEnableProvider = 1;
    const uint ControlCodeStop = 1;
    const byte LevelVerbose = 5;
    const uint ErrorSuccess = 0;
    const uint ErrorAlreadyExists = 183;
    const uint ErrorAccessDenied = 5;
    const ulong InvalidTraceHandle = 0xFFFFFFFFFFFFFFFFUL;

    [UnmanagedFunctionPointer(CallingConvention.Winapi)]
    delegate void EventRecordCallback(IntPtr eventRecord);

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
    static extern uint StartTraceW(out ulong traceHandle, string instanceName,
                                   IntPtr properties);

    [DllImport("advapi32.dll")]
    static extern uint EnableTraceEx2(ulong traceHandle, ref Guid providerId,
                                      uint controlCode, byte level,
                                      ulong matchAnyKeyword,
                                      ulong matchAllKeyword, uint timeout,
                                      IntPtr enableParameters);

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
    static extern uint ControlTraceW(ulong traceHandle, string instanceName,
                                     IntPtr properties, uint controlCode);

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern ulong OpenTraceW(IntPtr logfile);

    [DllImport("advapi32.dll")]
    static extern uint ProcessTrace(ulong[] handleArray, uint handleCount,
                                    IntPtr startTime, IntPtr endTime);

    [DllImport("advapi32.dll")]
    static extern uint CloseTrace(ulong traceHandle);

    // Held in a static field for as long as ETW can call it: a collected
    // delegate leaves the provider pointing at freed memory.
    static readonly EventRecordCallback s_callback = OnEvent;
    // Named so it can be unsubscribed: PowerShell keeps this assembly for the
    // life of the session, and an anonymous handler would pile up per run.
    static readonly ConsoleCancelEventHandler s_cancelHandler = OnCancel;

    static Guid s_provider;
    static ulong s_session;
    static ulong s_consumer = InvalidTraceHandle;
    static string s_sessionName;
    static IntPtr s_properties = IntPtr.Zero;
    static int s_stopping;

    // The provider id is the standard ETW hash of the provider name, which is
    // how MacishType.man derives it too. Recomputing it here beats copying the
    // guid and letting the copies drift.
    public static Guid ProviderIdFromName(string name)
    {
        byte[] signature = {
            0x48, 0x2C, 0x2D, 0xB2, 0xC3, 0x90, 0x47, 0xC8,
            0x87, 0xF8, 0x1A, 0x15, 0xBF, 0xC1, 0x30, 0xFB
        };
        byte[] nameBytes =
            Encoding.BigEndianUnicode.GetBytes(name.ToUpperInvariant());
        byte[] input = new byte[signature.Length + nameBytes.Length];
        Buffer.BlockCopy(signature, 0, input, 0, signature.Length);
        Buffer.BlockCopy(nameBytes, 0, input, signature.Length,
                         nameBytes.Length);
        byte[] hash;
        using (SHA1 sha1 = SHA1.Create())
        {
            hash = sha1.ComputeHash(input);
        }
        byte[] guid = new byte[16];
        Buffer.BlockCopy(hash, 0, guid, 0, 16);
        guid[7] = (byte)((guid[7] & 0x0F) | 0x50);
        return new Guid(guid);
    }

    public static int Run(string providerName, string sessionName)
    {
        Console.OutputEncoding = new UTF8Encoding(false);
        s_provider = ProviderIdFromName(providerName);
        s_sessionName = sessionName;
        // Add-Type keeps this assembly for the life of the PowerShell session,
        // so a second run in the same window inherits the statics the first one
        // left behind, Stop's flag among them. A stale flag makes Ctrl+C a
        // no-op and ProcessTrace never return.
        s_stopping = 0;

        s_properties = AllocProperties(sessionName);
        try
        {
            uint status = StartTraceW(out s_session, sessionName, s_properties);
            if (status == ErrorAlreadyExists)
            {
                // A previous run left the session behind; take it over.
                ControlTraceW(0, sessionName, s_properties, ControlCodeStop);
                InitProperties(s_properties, sessionName);
                status = StartTraceW(out s_session, sessionName, s_properties);
            }
            if (status == ErrorAccessDenied)
            {
                return Fail("starting a trace session was denied; " +
                            "EtwTail.ps1 is supposed to have elevated first");
            }
            if (status != ErrorSuccess)
            {
                return Fail("StartTrace failed: " + status);
            }

            status = EnableTraceEx2(s_session, ref s_provider,
                                    ControlCodeEnableProvider, LevelVerbose, 0,
                                    0, 0, IntPtr.Zero);
            if (status != ErrorSuccess)
            {
                return Fail("EnableTraceEx2 failed: " + status);
            }

            Console.Error.WriteLine("following " + providerName +
                                    " (Ctrl+C to stop)");
            Console.CancelKeyPress += s_cancelHandler;

            return Consume();
        }
        finally
        {
            Console.CancelKeyPress -= s_cancelHandler;
            Stop();
            Marshal.FreeHGlobal(s_properties);
            s_properties = IntPtr.Zero;
        }
    }

    static int Fail(string message)
    {
        Console.Error.WriteLine(message);
        return 1;
    }

    static int Consume()
    {
        IntPtr logfile = Marshal.AllocHGlobal(LogfileSize);
        IntPtr namePtr = Marshal.StringToHGlobalUni(s_sessionName);
        try
        {
            Marshal.Copy(new byte[LogfileSize], 0, logfile, LogfileSize);
            Marshal.WriteIntPtr(logfile, LogfileLoggerName, namePtr);
            Marshal.WriteInt32(logfile, LogfileProcessTraceMode,
                               ProcessTraceModeRealTimeRecord);
            Marshal.WriteIntPtr(logfile, LogfileEventRecordCallback,
                                Marshal.GetFunctionPointerForDelegate(
                                    s_callback));

            s_consumer = OpenTraceW(logfile);
            if (s_consumer == InvalidTraceHandle)
            {
                return Fail("OpenTrace failed: " +
                            Marshal.GetLastWin32Error());
            }

            // Blocks until CloseTrace, which the Ctrl+C handler calls.
            uint status = ProcessTrace(new ulong[] { s_consumer }, 1,
                                       IntPtr.Zero, IntPtr.Zero);
            if (status != ErrorSuccess && s_stopping == 0)
            {
                return Fail("ProcessTrace failed: " + status);
            }
            return 0;
        }
        finally
        {
            Marshal.FreeHGlobal(namePtr);
            Marshal.FreeHGlobal(logfile);
        }
    }

    static void OnCancel(object sender, ConsoleCancelEventArgs args)
    {
        args.Cancel = true;
        Stop();
    }

    static void Stop()
    {
        if (Interlocked.Exchange(ref s_stopping, 1) != 0)
        {
            return;
        }
        if (s_consumer != InvalidTraceHandle)
        {
            CloseTrace(s_consumer);
            s_consumer = InvalidTraceHandle;
        }
        if (s_session != 0)
        {
            // Sessions outlive the process that started them, so leaving one
            // behind would show up in `logman query -ets` forever.
            ControlTraceW(s_session, s_sessionName, s_properties,
                          ControlCodeStop);
            s_session = 0;
        }
    }

    // The session name is copied in after the struct, which is why the buffer
    // is larger than the struct itself.
    static int PropertiesBufferSize(string sessionName)
    {
        return PropertiesSize + (sessionName.Length + 1) * 2;
    }

    static IntPtr AllocProperties(string sessionName)
    {
        IntPtr properties =
            Marshal.AllocHGlobal(PropertiesBufferSize(sessionName));
        InitProperties(properties, sessionName);
        return properties;
    }

    // StartTrace copies the session name to LoggerNameOffset itself, so only
    // the offset is set here.
    static void InitProperties(IntPtr properties, string sessionName)
    {
        int size = PropertiesBufferSize(sessionName);
        Marshal.Copy(new byte[size], 0, properties, size);
        Marshal.WriteInt32(properties, WnodeBufferSize, size);
        Marshal.WriteInt32(properties, WnodeClientContext,
                           ClientContextSystemTime);
        Marshal.WriteInt32(properties, WnodeFlags, WnodeFlagTracedGuid);
        Marshal.WriteInt32(properties, PropertiesBufferKilobytes,
                           BufferKilobytes);
        Marshal.WriteInt32(properties, PropertiesLogFileMode, RealTimeMode);
        Marshal.WriteInt32(properties, PropertiesLoggerNameOffset,
                           PropertiesSize);
    }

    // Mirrors the level mapping in Common\EtwLogSink.cpp, where MacishType's
    // own vocabulary is translated into the five ETW severities.
    static char LevelLetter(byte level)
    {
        switch (level)
        {
        case 1: return 'F';
        case 2: return 'E';
        case 3: return 'N';
        case 4: return 'I';
        case 5: return 'D';
        default: return '?';
        }
    }

    static void OnEvent(IntPtr record)
    {
        byte[] providerId = new byte[16];
        Marshal.Copy(new IntPtr(record.ToInt64() + RecordProviderId),
                     providerId, 0, 16);
        if (new Guid(providerId) != s_provider)
        {
            // A real-time session also delivers its own header events.
            return;
        }

        uint processId = (uint)Marshal.ReadInt32(record, RecordProcessId);
        long timeStamp = Marshal.ReadInt64(record, RecordTimeStamp);
        byte level = Marshal.ReadByte(record, RecordLevel);
        int userDataLength = (ushort)Marshal.ReadInt16(record,
                                                      RecordUserDataLength);
        IntPtr userData = Marshal.ReadIntPtr(record, RecordUserData);

        // Three counted UTF-16 strings in a fixed order, which is why no TDH
        // decoding is needed here; layout in Common\EtwLogSink.cpp. The
        // process name travels in the payload so a line stays readable after
        // the process it came from is gone.
        int cursor = 0;
        string process = ReadCountedString(userData, userDataLength,
                                           ref cursor);
        string location = ReadCountedString(userData, userDataLength,
                                            ref cursor);
        string message = ReadCountedString(userData, userDataLength,
                                           ref cursor);
        DateTime when = DateTime.FromFileTimeUtc(timeStamp).ToLocalTime();
        if (process == null || location == null || message == null)
        {
            Console.WriteLine("{0:HH:mm:ss.fff} {1} [{2}] <unreadable payload>",
                              when, LevelLetter(level), processId);
            return;
        }
        Console.WriteLine("{0:HH:mm:ss.fff} {1} {2}[{3}] {4} {5}", when,
                          LevelLetter(level), process, processId, location,
                          message);
    }

    static string ReadCountedString(IntPtr data, int length, ref int cursor)
    {
        if (data == IntPtr.Zero || cursor + 2 > length)
        {
            return null;
        }
        int count = (ushort)Marshal.ReadInt16(data, cursor);
        cursor += 2;
        if (cursor + count > length)
        {
            return null;
        }
        string text = Marshal.PtrToStringUni(
            new IntPtr(data.ToInt64() + cursor), count / 2);
        cursor += count;
        return text;
    }
}
