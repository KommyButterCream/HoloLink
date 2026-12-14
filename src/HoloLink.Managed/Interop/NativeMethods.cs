using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace HoloLink.Managed.Interop;

internal static partial class NativeMethods
{
    private const string LibraryName = "HoloLink.Runtime.dll";

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_GetAbiVersion")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial uint GetAbiVersion();


    [LibraryImport(LibraryName, EntryPoint = "HoloLink_PreviewCreate")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int PreviewCreate(
        nint parent,
        Microsoft.Win32.SafeHandles.SafeWaitHandle changed,
        int width,
        int height,
        out nint preview,
        out nint window);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_PreviewDestroy")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int PreviewDestroy(nint preview);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_PreviewResize")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int PreviewResize(nint preview, int width, int height);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_PreviewFit")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int PreviewFit(nint preview);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_PreviewGetLastResult")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int PreviewGetLastResult(nint preview, out int result);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_PreviewStartCapture")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int PreviewStartCapture(
        nint preview,
        uint outputIndex,
        uint targetFps);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_PreviewStartSharing", StringMarshalling = StringMarshalling.Utf8)]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int PreviewStartSharing(
        nint preview,
        uint outputIndex,
        uint targetFps,
        string bindAddress,
        ushort port);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_PreviewGetClientCount")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int PreviewGetClientCount(nint preview, out uint clientCount);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_PreviewStopCapture")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int PreviewStopCapture(nint preview);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_PreviewProcessCaptureEvent")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int PreviewProcessCaptureEvent(nint preview, out PreviewCaptureState state);
}
