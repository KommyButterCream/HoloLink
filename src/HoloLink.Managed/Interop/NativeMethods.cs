using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace HoloLink.Managed.Interop;

internal static partial class NativeMethods
{
    private const string LibraryName = "HoloLink.Runtime.dll";

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_GetAbiVersion")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial uint GetAbiVersion();


    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerCreate")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerCreate(
        nint parent,
        Microsoft.Win32.SafeHandles.SafeWaitHandle changed,
        int width,
        int height,
        out nint server,
        out nint window);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerDestroy")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerDestroy(nint server);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerResize")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerResize(nint server, int width, int height);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerFit")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerFit(nint server);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerGetLastResult")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerGetLastResult(nint server, out int result);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerStartCapture")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerStartCapture(
        nint server,
        uint outputIndex,
        uint targetFps);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerStartSharing", StringMarshalling = StringMarshalling.Utf8)]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerStartSharing(
        nint server,
        uint outputIndex,
        uint targetFps,
        string bindAddress,
        ushort port);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerGetClientCount")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerGetClientCount(nint server, out uint clientCount);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerStopCapture")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerStopCapture(nint server);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerProcessCaptureEvent")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerProcessCaptureEvent(nint server, out ServerCaptureState state);
}
