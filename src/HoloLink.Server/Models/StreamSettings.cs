namespace HoloLink.Server.Models;

// 입력 중인 문자열과 구분해 공유 시작에 사용할 값만 보관한다.
public sealed record StreamSettings(string BindAddress, ushort Port, uint TargetFps)
{
    public static StreamSettings Default { get; } = new("127.0.0.1", 9000, 60);
}
