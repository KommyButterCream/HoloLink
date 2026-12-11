#include "PreviewSession.h"

#pragma comment(lib, "User32.lib")

namespace HoloLink
{
	HRESULT PreviewSession::CheckAccess() const noexcept
	{
		// ImageView의 수명과 공개 호출을 생성한 UI 스레드에 한정한다.
		return GetCurrentThreadId() == m_uiThreadId ? S_OK : RPC_E_WRONG_THREAD;
	}

    HRESULT PreviewSession::Create(
        HWND parent,
        std::int32_t width,
        std::int32_t height)
    {
        // 부모의 클라이언트 영역을 채우는 영상 창을 생성한다.
        if (width <= 0 || height <= 0)
        {
            return E_INVALIDARG;
        }

        const RECT bounds
        {
            0,
            0,
            static_cast<LONG>(width),
            static_cast<LONG>(height)
        };

        return m_viewer.Create(parent, bounds);
    }

    HRESULT PreviewSession::Destroy() noexcept
    {
        // 렌더 스레드와 GPU 자원 정리를 마친 뒤 영상 창을 해제한다.
        return m_viewer.Destroy();
    }

    HRESULT PreviewSession::Resize(
        std::int32_t width,
        std::int32_t height) noexcept
    {
        // 최소화 시 전달될 수 있는 빈 영역은 허용한다.
        if (width < 0 || height < 0)
        {
            return E_INVALIDARG;
        }

        const RECT bounds
        {
            0,
            0,
            static_cast<LONG>(width),
            static_cast<LONG>(height)
        };

        return m_viewer.SetBounds(bounds);
    }

    HRESULT PreviewSession::Fit() noexcept
    {
        // 현재 이미지가 영상 영역에 맞도록 카메라 조정을 요청한다.
        return m_viewer.FitImage();
    }

    HWND PreviewSession::GetWindow() const noexcept
    {
        // 영상 창의 소유권은 ImageView에 유지한다.
        return m_viewer.GetWindow();
    }

    HRESULT PreviewSession::GetLastResult() const noexcept
    {
        // 렌더 스레드에서 발생한 비동기 오류도 포함해 조회한다.
        return m_viewer.GetLastResult();
    }
}