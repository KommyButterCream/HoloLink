using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace HoloLink.Managed.Interop;

internal static partial class NativeMethods
{
    private const string LibraryName = "HoloLink.Runtime.dll";

    // =====================================================================
    // Runtime ABI 버전
    // =====================================================================

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_GetAbiVersion")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial uint GetAbiVersion();

    // =====================================================================
    // 서버 세션 생성 및 소멸
    // =====================================================================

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

    // =====================================================================
    // 서버 오류 조회
    // =====================================================================

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerGetLastResult")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerGetLastResult(nint server, out int result);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerGetErrorInfo")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerGetErrorInfo(nint server, out NativeErrorInfo info);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerGetRenderResult")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerGetRenderResult(nint server, out int result);

    // =====================================================================
    // 서버 화면 캡처 및 공유 제어
    // =====================================================================

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerGetConnectedDevices")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static unsafe partial int ServerGetConnectedDevices(
        nint server, NativeConnectedDevice* devices, uint capacity, out uint count);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerDrainActivities")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static unsafe partial int ServerDrainActivities(
        nint server, NativeServerActivity* items, uint capacity, out uint count, out uint dropped);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerDisconnectDevice")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerDisconnectDevice(nint server, ulong epoch, uint index, ulong generation);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerGetDisplays")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static unsafe partial int ServerGetDisplays(
        nint server,
        NativeDisplayInfo* displays,
        uint capacity,
        out uint count);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerStartSharing")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static unsafe partial int ServerStartSharing(nint server, NativeServerConfig* config);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerGetClientCount")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerGetClientCount(nint server, out uint clientCount);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerStopSharing")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerStopSharing(nint server);

    // =====================================================================
    // 서버 캡처 상태 변경 처리
    // =====================================================================

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ServerProcessCaptureEvent")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ServerProcessCaptureEvent(nint server, out ServerCaptureState state);

    // =====================================================================
    // 클라이언트 세션 생성 및 소멸
    // =====================================================================

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientCreate")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ClientCreate(
        nint parent,
        Microsoft.Win32.SafeHandles.SafeWaitHandle changed,
        int width,
        int height,
        out nint client,
        out nint window);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientDestroy")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ClientDestroy(nint client);

    // =====================================================================
    // 클라이언트 영상 화면 제어
    // =====================================================================

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientFit")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ClientFit(nint client);

	[LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientQueueMouseMove")]
	[UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
	internal static partial int ClientQueueMouseMove(nint client, int x, int y);

	[LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientQueueMouseButton")]
	[UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
	internal static partial int ClientQueueMouseButton(nint client, int x, int y, byte button, byte action);

	[LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientQueueMouseWheel")]
	[UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
	internal static partial int ClientQueueMouseWheel(nint client, int x, int y, byte direction, short delta);

	[LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientQueueKeyboard")]
	[UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
	internal static partial int ClientQueueKeyboard(nint client, ushort scanCode, byte action, byte keyFlags);

	[LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientQueueReleaseAll")]
	[UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
	internal static partial int ClientQueueReleaseAll(nint client);

	// =====================================================================
	// 클라이언트 연결 제어
	// =====================================================================

	[LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientConnect", StringMarshalling = StringMarshalling.Utf8)]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ClientConnect(nint client, string serverAddress, ushort port);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientDisconnect")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ClientDisconnect(nint client);

    // =====================================================================
    // 클라이언트 상태 및 오류 조회
    // =====================================================================

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientProcessConnectionEvent")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ClientProcessConnectionEvent(nint client, out ClientConnectionState state);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientGetStatistics")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ClientGetStatistics(nint client, out NativeClientStatistics statistics);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientGetLastResult")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ClientGetLastResult(nint client, out int result);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientGetErrorInfo")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ClientGetErrorInfo(nint client, out NativeErrorInfo info);

    [LibraryImport(LibraryName, EntryPoint = "HoloLink_ClientGetRenderResult")]
    [UnmanagedCallConv(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial int ClientGetRenderResult(nint client, out int result);
}
