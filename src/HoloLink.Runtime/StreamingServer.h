#pragma once

#include "StreamProtocol.h"
#include "ServerActivityQueue.h"

#include "IOCPNetwork/IOCPNetwork/ConnectionId.h"
#include "IOCPNetwork/IOCPNetwork/IOCPServer.h"
#include "IOCPNetwork/IOCPNetwork/NetworkOptions.h"
#include "IOCPNetwork/IOCPNetwork/NetworkTypes.h"
#include "IOCPNetwork/IOCPNetwork/Packet.h"

#include <array>   // for std::array
#include <chrono>  // for std::chrono::steady_clock, std::chrono::seconds
#include <atomic>  // for std::atomic
#include <cstddef> // for std::size_t
#include <cstdint> // for std::uint8_t, std::uint64_t
#include <mutex>   // for std::mutex
#include <span>    // for std::span
#include <vector>  // for std::vector
#include <functional> // for std::function

struct HoloLinkConnectedDevice;

namespace HoloLink
{
    class StreamingServer final
    {
    public:
        // =====================================================================
        // 생성 / 소멸
        // =====================================================================

        StreamingServer();
        ~StreamingServer() noexcept;

        StreamingServer(const StreamingServer&) = delete;
        StreamingServer& operator=(const StreamingServer&) = delete;
        StreamingServer(StreamingServer&&) = delete;
        StreamingServer& operator=(StreamingServer&&) = delete;

        // =====================================================================
        // 서버 시작 / 종료
        // =====================================================================

        // 제어 스레드에서 시작하고 실행 중에는 스트림 정보를 변경하지 않는다.
        [[nodiscard]] IOCPNetwork::StartResult Start(
            const IOCPNetwork::ServerOptions& options,
            const Protocol::StreamInfo& streamInfo);

        // 마지막 브로드캐스트 호출이 끝난 후 제어 스레드에서 종료한다.
        [[nodiscard]] IOCPNetwork::StopResult Stop() noexcept;

        // =====================================================================
        // 영상 송신 / 연결 상태
        // =====================================================================

        // 인코더 완료 스레드에서 순차 호출하며 압축 데이터는 호출 동안만 참조한다.
        [[nodiscard]] bool BroadcastFrame(const Protocol::EncodedFrameView& frame) noexcept;
        // 준비 기한이 지난 연결을 정리하고 다음 점검 시각을 반환한다.
        [[nodiscard]] std::chrono::steady_clock::time_point ExpireUnreadyClients();
        // 제어 스레드에서만 호출한다. 점검할 연결이 없으면 무기한 대기를 허용한다.
        [[nodiscard]] std::chrono::steady_clock::time_point CheckSendBacklog();
        [[nodiscard]] bool ConsumeKeyFrameRequest() noexcept;
        void SetKeyFrameRequestCallback(std::function<void()> callback);
        void SetActivityQueue(ServerActivityQueue& queue) noexcept { m_activities = &queue; }
        void SetClientCountChangedCallback(std::function<void()> callback);
        [[nodiscard]] std::size_t GetClientCount() const;
        bool DisconnectClient(IOCPNetwork::ConnectionId id, HoloLinkActivityKind reason,
            std::uint64_t expectedEpoch = Protocol::InvalidEpoch);
        [[nodiscard]] std::size_t CopyConnectedDevices(std::span<HoloLinkConnectedDevice> devices) const;

    private:
        // =====================================================================
        // 클라이언트 상태
        // =====================================================================

        enum class ClientState : std::uint8_t
        {
            AwaitingReady,
            AwaitingIdr,
            Streaming,
            Closing
        };

        struct Client
        {
            IOCPNetwork::ConnectionId id{};
            ClientState state = ClientState::AwaitingReady;
            IOCPNetwork::NetworkEndpoint endpoint{};
            std::uint64_t epoch = Protocol::InvalidEpoch;
            std::chrono::steady_clock::time_point connectedAt = std::chrono::steady_clock::now();
            std::chrono::steady_clock::time_point readyBy = connectedAt + std::chrono::seconds(5);
            std::chrono::steady_clock::time_point backlogSince{};
            std::size_t backlogBytes = 0;
            // 표시 전용이며 연결 식별에는 id를 사용한다.
            std::array<char, Protocol::MaxDeviceNameBytes + 1> deviceName{};
        };

        // =====================================================================
        // 연결 및 패킷 수신 콜백
        // =====================================================================

        void RecordActivity(const Client& client, HoloLinkActivityKind kind) const noexcept;
        void OnConnected(IOCPNetwork::ClientSession& session);
        void OnDisconnected(IOCPNetwork::ClientSession& session, IOCPNetwork::DisconnectInfo info);
        void OnStreamControl(IOCPNetwork::ClientSession& session, IOCPNetwork::Packet packet, bool ready);

        // =====================================================================
        // 스트림 정보 및 영상 프레임 송신
        // =====================================================================

        [[nodiscard]] bool SendStreamInfo(IOCPNetwork::ConnectionId id);
        void SelectFrameTargets(bool isIdr);
        [[nodiscard]] bool BuildFramePackets(const Protocol::EncodedFrameView& frame);
        [[nodiscard]] IOCPNetwork::SendResult SendFrame(IOCPNetwork::ConnectionId id, std::span<const IOCPNetwork::Packet> packets);

        void MarkClientStreaming(IOCPNetwork::ConnectionId id);

    private:
        // =====================================================================
        // 스트림 설정 / 클라이언트 관리
        // =====================================================================

        Protocol::StreamInfo m_streamInfo{};

        // IOCP 연결 콜백과 인코더 완료 스레드가 공유한다.
        mutable std::mutex m_clientsMutex;
        std::vector<Client> m_clients;

        // 제어 스레드 전용 스냅샷. 송신 대상 배열과 별도로 사용한다.
        std::vector<IOCPNetwork::ConnectionId> m_checkTargets;

        // 여러 클라이언트의 IDR 요청을 하나로 합친다.
        std::atomic<bool> m_keyFrameRequested = false;

        // 실행 중에는 변경하지 않는 Runtime 알림 콜백
        std::function<void()> m_keyFrameRequestCallback;
        std::function<void()> m_clientCountChangedCallback;
        ServerActivityQueue* m_activities = nullptr; // 시작 전에 설정하며 상위 세션이 소유한다.

        // =====================================================================
        // 브로드캐스트 작업 공간 / 네트워크 엔진
        // =====================================================================

        // 인코더 완료 스레드에서 배열 용량을 재사용한다.
        std::vector<IOCPNetwork::ConnectionId> m_targets;
        std::vector<IOCPNetwork::Packet> m_packets;

        // 콜백이 참조하는 멤버보다 먼저 파괴되도록 마지막에 선언한다.
        IOCPNetwork::IOCPServer m_server;
    };
}
