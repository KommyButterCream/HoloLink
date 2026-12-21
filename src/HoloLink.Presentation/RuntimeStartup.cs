using System.Windows;
using HoloLink.Managed;

namespace HoloLink.Presentation;

public static class RuntimeStartup
{
    public static bool TryInitialize()
    {
        try
        {
            // 메인 윈도우를 생성하기 전에 Native DLL을 사용할 수 있는지 먼저 확인
            RuntimeCompatibility.EnsureCompatible();

            return true;
        }
        catch (Exception error) when (
            error is DllNotFoundException or
            EntryPointNotFoundException or
            BadImageFormatException or
            InvalidOperationException)
        {
            // 기본 창을 열기 전에 배포·ABI 오류를 알리고 시작을 중단한다.
            MessageBox.Show(
                $"HoloLink를 시작할 수 없습니다.\n\n{error.Message}\n\n" +
                "현재 구성으로 솔루션을 다시 빌드해 DLL을 배포해 주세요.",
                "HoloLink 시작 오류",
                MessageBoxButton.OK,
                MessageBoxImage.Error);

            return false;
        }
    }
}
