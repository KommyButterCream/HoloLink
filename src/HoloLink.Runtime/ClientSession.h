#pragma once

#include "HoloLinkRuntimeApi.h"
#include "StreamingClient.h"
#include "StreamProtocol.h"

#include <atomic>   // for std::atomic
#include <cstdint>  // for std::uint16_t
#include <thread>   // for std::jthread

namespace HoloLink
{
    class ClientSession final
    {
    public:
        // =====================================================================
        // 생성 / 소멸
        // =====================================================================

        explicit ClientSession(HANDLE changed) noexcept
            : m_changed(changed)
        {
        }

        ~ClientSession() noexcept;

        ClientSession(const ClientSession&) = delete;
        ClientSession& operator=(const ClientSession&) = delete;

        ClientSession(ClientSession&&) = delete;
        ClientSession& operator=(ClientSession&&) = delete;

        // =====================================================================
        // 호출 스레드 및 상태 조회
        // =====================================================================

        [[nodiscard]] HRESULT CheckAccess() const noexcept;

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

        // =====================================================================
        // 제어 스레드
        // =====================================================================

        std::jthread m_worker;
    };
}