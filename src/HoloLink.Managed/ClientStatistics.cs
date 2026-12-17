namespace HoloLink.Managed;

public enum VideoCodec : uint
{
    Unknown = 0,
    H264 = 1
}

// 한 번의 조회 결과다. 측정이 완료되지 않은 항목만 null로 유지한다.
public readonly record struct ClientStatistics(
    uint Width,
    uint Height,
    uint TargetFps,
    VideoCodec Codec,
    double? PresentedFps,
    double? ReceivedMbps,
    double? RoundTripTimeMs);
