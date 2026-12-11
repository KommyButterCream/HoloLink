#pragma once

#include "HoloLinkRuntimeApi.h"

#include "D3D11ImageView/D3D11ImageView/ImageView.h"

#include <cstdint> // for std::int32_t

namespace HoloLink
{
	class PreviewSession final
	{
    public:
        // =====================================================================
        // 생성 / 소멸
        // =====================================================================
        PreviewSession() = default;
        ~PreviewSession() noexcept = default;

        PreviewSession(const PreviewSession&) = delete;
        PreviewSession& operator=(const PreviewSession&) = delete;

        PreviewSession(PreviewSession&&) = delete;
        PreviewSession& operator=(PreviewSession&&) = delete;

        // =====================================================================
        // 호출 스레드 확인
        // =====================================================================
        [[nodiscard]] HRESULT CheckAccess() const noexcept;

        // =====================================================================
        // 영상 창 수명
        // =====================================================================
        [[nodiscard]] HRESULT Create(
            HWND parent,
            std::int32_t width,
            std::int32_t height);

        [[nodiscard]] HRESULT Destroy() noexcept;

        // =====================================================================
        // 크기 / 표시
        // =====================================================================
        [[nodiscard]] HRESULT Resize(
            std::int32_t width,
            std::int32_t height) noexcept;

        [[nodiscard]] HRESULT Fit() noexcept;

        // =====================================================================
        // 상태 조회
        // =====================================================================
        [[nodiscard]] HWND GetWindow() const noexcept;
        [[nodiscard]] HRESULT GetLastResult() const noexcept;

    private:
        // =====================================================================
        // 소유 자원
        // =====================================================================

        const DWORD m_uiThreadId = GetCurrentThreadId();    // 객체를 생성한 UI 스레드인지 검사
        D3D11ImageView::ImageView m_viewer;                 // 실제 이미지 뷰어
	};
}