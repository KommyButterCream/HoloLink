using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace HoloLink.Managed.Interop;

internal static partial class NativeMethods
{
    private const string LibraryName = "HoloLink.Runtime.dll";

    [LibraryImport(
        LibraryName,
        EntryPoint = "HoloLink_GetAbiVersion")]
    [UnmanagedCallConv(
        CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static partial uint GetAbiVersion();
}
