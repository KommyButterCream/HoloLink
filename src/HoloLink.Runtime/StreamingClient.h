#pragma once

#include "FrameAssembler.h"
#include "StreamProtocol.h"

#include "IOCPNetwork/IOCPNetwork/ConnectionId.h"
#include "IOCPNetwork/IOCPNetwork/IOCPClient.h"
#include "IOCPNetwork/IOCPNetwork/NetworkOptions.h"
#include "IOCPNetwork/IOCPNetwork/NetworkTypes.h"
#include "IOCPNetwork/IOCPNetwork/Packet.h"

#include <chrono> // for std::chrono::microseconds
#include <cstdint>    // for std::uint8_t, std::uint64_t
#include <functional> // for std::function

namespace HoloLink
{
    class StreamingClient final
    {
    public:
        // =====================================================================
        // 스트리밍 이벤트
        // =====================================================================

        struct Callbacks
        {
            // 수신 준비를 완료하면 true를 반환한다.
            std::function<bool(const Protocol::StreamInfo&)> streamInfo;

            // 프레임 데이터는 콜백이 실행되는 동안에만 유효하다.
            std::function<bool(const Protocol::EncodedFrameView&)> frame;

            // 접속 실패 또는 연결 종료를 상위 세션에 알린다.
            std::function<void(IOCPNetwork::DisconnectInfo)> disconnected;
        };

    public:
        // =====================================================================
        // 생성 / 소멸
        // =====================================================================

        StreamingClient();
        ~StreamingClient() noexcept;

        StreamingClient(const StreamingClient&) = delete;
        StreamingClient& operator=(const StreamingClient&) = delete;

        StreamingClient(StreamingClient&&) = delete;
        StreamingClient& operator=(StreamingClient&&) = delete;

        // =====================================================================
        // 연결 및 종료
        // =====================================================================

        // Start와 Stop은 외부 제어 스레드에서 직렬 호출한다. 시작 성공은 접속 요청 접수를 뜻한다.
        [[nodiscard]] IOCPNetwork::StartResult Start(const IOCPNetwork::ClientOptions& options, Callbacks callbacks);

        [[nodiscard]] IOCPNetwork::StopResult Stop() noexcept;

        // 스트림 정보를 승인한 후 Stop 전까지 제어 스레드에서 호출한다.
        [[nodiscard]] bool RequestKeyFrame(std::uint64_t epoch) noexcept;

        // 스트림 정보 승인 후에만 조회한다. 연결 ID는 다음 연결 전까지 바뀌지 않는다.
        [[nodiscard]] bool TryGetRoundTripTime(std::chrono::microseconds& elapsed) const noexcept;

    private:
        // =====================================================================
        // 스트리밍 상태
        // =====================================================================

        enum class State : std::uint8_t
        {
            Connecting,
            AwaitingInfo,
            Receiving,
            Closing
        };

        // =====================================================================
        // 연결 이벤트
        // =====================================================================

        void OnConnected(IOCPNetwork::ClientSession& session);

        void OnDisconnected(IOCPNetwork::ClientSession& session, IOCPNetwork::DisconnectInfo info);

        void OnConnectFailed(IOCPNetwork::DisconnectInfo info);

        // =====================================================================
        // 스트림 설정 및 준비 완료
        // =====================================================================

        void OnStreamInfo(IOCPNetwork::ClientSession& session, IOCPNetwork::Packet packet);

        [[nodiscard]] bool SendStreamControl(IOCPNetwork::PacketId id, std::uint64_t epoch) noexcept;

        // =====================================================================
        // 영상 프레임 수신
        // =====================================================================

        void OnFrameChunk(IOCPNetwork::ClientSession& session, IOCPNetwork::Packet packet);

        // =====================================================================
        // 연결 정리
        // =====================================================================

        void Disconnect(IOCPNetwork::ClientSession& session, IOCPNetwork::DisconnectReason reason);

        void NotifyDisconnected(IOCPNetwork::DisconnectInfo info);

    private:
        // =====================================================================
        // 스트리밍 리소스
        // =====================================================================

        IOCPNetwork::IOCPClient m_client;

        // 콜백이 빌려 준 세션 포인터 대신 연결 세대가 포함된 ID만 보관한다.
        IOCPNetwork::ConnectionId m_connectionId{};
        FrameAssembler m_assembler;

        Callbacks m_callbacks;

        // =====================================================================
        // 스트리밍 상태
        // =====================================================================

        State m_state = State::Closing;

        IOCPNetwork::DisconnectReason m_disconnectReason = IOCPNetwork::DisconnectReason::LocalRequest;

        // Start와 Stop을 호출하는 외부 제어 스레드에서만 접근한다.
        bool m_started = false;
    };
}
