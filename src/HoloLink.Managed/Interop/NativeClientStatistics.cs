using System.Runtime.InteropServices;

namespace HoloLink.Managed.Interop;

// HoloLinkClientStatistics와 동일한 순서와 크기를 유지한다. 유효 플래그도 32비트다.
[StructLayout(LayoutKind.Sequential)]
internal struct NativeClientStatistics
{
    public uint Width;
    public uint Height;
    public uint TargetFps;
    public uint Codec;
    public uint HasRates;
    public uint HasRoundTripTime;
    public double PresentedFps;
    public double ReceivedMbps;
    public ulong RoundTripTimeUs;
}
