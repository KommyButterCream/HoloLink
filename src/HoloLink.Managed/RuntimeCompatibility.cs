using HoloLink.Managed.Interop;

namespace HoloLink.Managed;

public static class RuntimeCompatibility
{
    public const uint SupportedAbiVersion = 14U;

    public static void EnsureCompatible()
    {
        uint actualVersion = NativeMethods.GetAbiVersion();

        if (actualVersion != SupportedAbiVersion)
        {
            throw new InvalidOperationException(
                $"HoloLink Runtime ABI가 일치하지 않습니다. " +
                $"지원 버전: {SupportedAbiVersion}, " +
                $"로드된 버전: {actualVersion}");
        }
    }
}
