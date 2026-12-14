#pragma once

#include "HoloLinkRuntimeApi.h"
#include "StreamingClient.h"
#include "StreamProtocol.h"

#include "D3D11ImageView/D3D11ImageView/ImageView.h"

#include <atomic>   // for std::atomic
#include <cstdint>  // for std::int32_t, std::uint16_t
#include <thread>   // for std::jthread

namespace HoloLink
{
    class ClientSession final
    {
    public:
        // =====================================================================
        // 생성 / 소멸
        // =====================================================================

        explicit ClientSession(HANDLE changed)
            : m_changed(changed)
        {
        }

        ~ClientSession() noexcept;

        ClientSession(const ClientSession&) = delete;
        ClientSession& operator=(const ClientSession&) = delete;

        ClientSession(ClientSession&&) = delete;
        ClientSession& operator=(ClientSession&&) = delete;

        // =====================================================================
        // 영상 창 / 호출 스레드
        // =====================================================================

        [[nodiscard]] HRESULT CheckAccess() const noexcept;

        [[nodiscard]] HRESULT Create(HWND parent, std::int32_t width, std::int32_t height);

        [[nodiscard]] HRESULT Destroy() noexcept;

        [[nodiscard]] HRESULT Resize(std::int32_t width, std::int32_t height) noexcept;

        [[nodiscard]] HRESULT Fit() noexcept;

        [[nodiscard]] HWND GetWindow() const noexcept;

        [[nodiscard]] HRESULT GetLastResult() const noexcept;

        // =====================================================================
        // 연결 제어
        // =====================================================================

        [[nodiscard]] HRESULT Connect(const char* serverAddress, std::uint16_t port);

        void Disconnect() noexcept;

        [[nodiscard]] HoloLinkConnectionState ProcessConnectionEvent();

    private:
        // =====================================================================
        // 제어 스레드
        // =====================================================================

        void RunConnection(IOCPNetwork::ClientOptions options) noexcept;

        [[nodiscard]] StreamingClient::Callbacks CreateCallbacks();

        void WaitForStopRequest() const noexcept;

        void RequestStop(HRESULT result = S_OK) noexcept;

        // =====================================================================
        // 스트리밍 콜백
        // =====================================================================

        [[nodiscard]] bool OnStreamInfo(const Protocol::StreamInfo& info) noexcept;

        [[nodiscard]] bool OnEncodedFrame(const Protocol::EncodedFrameView& frame) noexcept;

        void OnDisconnected(IOCPNetwork::DisconnectInfo info) noexcept;

        // =====================================================================
        // ImageView 콜백
        // =====================================================================

        static void OnRenderError(void* userData, HRESULT result) noexcept;

        // =====================================================================
        // 오류 변환 및 상태 변경
        // =====================================================================

        [[nodiscard]] static HRESULT ToStartHResult(IOCPNetwork::StartResult result) noexcept;

        [[nodiscard]] static HRESULT ToDisconnectHResult(IOCPNetwork::DisconnectInfo info) noexcept;

        void CompleteConnection() noexcept;

    private:
        // =====================================================================
        // UI 스레드 및 이벤트
        // =====================================================================

        const DWORD m_uiThreadId = GetCurrentThreadId();

        // 관리 코드가 소유하며 세션 소멸까지 유효해야 한다.
        const HANDLE m_changed;

        // =====================================================================
        // 연결 제어 및 실행 상태
        // =====================================================================

        std::atomic<HoloLinkConnectionState> m_state = HoloLinkConnectionState::Idle;

        std::atomic<HRESULT> m_connectionResult = S_OK;

        // 렌더 오류는 재접속 시 유지하고 영상 창을 다시 생성할 때 초기화한다.
        std::atomic<HRESULT> m_renderResult = S_OK;

        // =====================================================================
        // 영상 출력
        // =====================================================================

        D3D11ImageView::ImageView m_viewer;

        // =====================================================================
        // 제어 스레드
        // =====================================================================

        std::jthread m_worker;
    };
}
