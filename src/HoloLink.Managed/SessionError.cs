using System.Runtime.InteropServices;

namespace HoloLink.Managed;

public enum SessionErrorSource : uint
{
    Unknown, 
    Network,
    Heartbeat, 
    StreamInfo, 
    KeyFrame, 
    SharedFrame, 
    EncoderInit, 
    Encoder, 
    DecoderInit,
    Decoder
}

[StructLayout(LayoutKind.Sequential)]
internal struct NativeErrorInfo
{
    internal int Result;
    internal SessionErrorSource Source;
    internal uint CodecCode;
    internal uint NvencStatus;
    internal int CudaResult;
    internal int RuntimeResult;
    internal nint Operation;

    internal readonly SessionError Copy() =>
        new(Source, CodecCode, NvencStatus, CudaResult, RuntimeResult, Marshal.PtrToStringUTF8(Operation));
}

public readonly record struct SessionError(
    SessionErrorSource Source, 
    uint CodecCode, 
    uint NvencStatus,
    int CudaResult,
    int RuntimeResult, 
    string? Operation)
{
    public string Describe(int result, int renderResult)
    {
        // 렌더링 오류 우선 처리
        if (renderResult < 0)
        {
            return $"ImageView · HRESULT 0x{renderResult:X8}";
        }

        var parts = new List<string>();

        if (Source != SessionErrorSource.Unknown) parts.Add(Source.ToString());
        if (!string.IsNullOrEmpty(Operation)) parts.Add(Operation);
        if (CodecCode != 0) parts.Add($"Codec {CodecCode}");
        if (NvencStatus != 0) parts.Add($"NVENC {NvencStatus}");
        if (CudaResult != 0) parts.Add($"CUDA {CudaResult}");
        if (RuntimeResult != 0) parts.Add($"CUDA Runtime {RuntimeResult}");

        parts.Add($"HRESULT 0x{result:X8}");

        return string.Join(" · ", parts);
    }
}
