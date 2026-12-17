#include "StreamingServer.h"
#include "HoloLinkRuntimeApi.h"

#include "IOCPNetwork/IOCPNetwork/ClientSession.h"
#include "IOCPNetwork/IOCPNetwork/PacketResult.h"
#include "IOCPNetwork/IOCPNetwork/ServiceCallbacks.h"

#include <algorithm> // for std::ranges::copy, std::min, std::ranges::find, std::ranges::count_if
#include <chrono>    // for std::chrono::system_clock, std::chrono::steady_clock, std::chrono::milliseconds, std::chrono::microseconds, std::chrono::duration_cast
#include <cstddef>   // for std::size_t
#include <cstdint>   // for std::uint8_t, std::uint32_t, std::uint64_t
#include <initializer_list> // for std::initializer_list
#include <exception> // for std::terminate
#include <mutex>     // for std::lock_guard, std::mutex
#include <new>       // for std::bad_alloc
#include <span>      // for std::span
#include <stdexcept> // for std::runtime_error, std::length_error
#include <string_view> // for std::string_view
#include <utility>   // for std::move
#include <functional> // for std::function

namespace HoloLink
{
    StreamingServer::StreamingServer()
    {
        // 등록한 핸들러는 서버를 정지해도 유지되므로 생성 시 한 번만 연결한다.
        IOCPNetwork::ConnectionEvents events{};

        events.connected = [this](IOCPNetwork::ClientSession& session)
            {
                OnConnected(session);
            };

        events.disconnected = [this](
            IOCPNetwork::ClientSession& session,
            IOCPNetwork::DisconnectInfo info)
            {
                OnDisconnected(session, info);
            };

        if (!m_server.SetConnectionEvents(std::move(events)))
        {
            throw std::runtime_error("Failed to register streaming server connection events.");
        }

        // 두 제어 패킷의 세대 검사와 IDR 요청 처리를 공유한다.
        for (const auto id : { Protocol::StreamReadyId, Protocol::RequestKeyFrameId })
        {
            const auto result = m_server.RegisterPacketHandler(id,
                [this, id](IOCPNetwork::ClientSession& session, IOCPNetwork::Packet packet)
                {
                    OnStreamControl(session, std::move(packet), id == Protocol::StreamReadyId);
                });

            if (result == IOCPNetwork::HandlerRegistrationResult::NoMemory)
            {
                throw std::bad_alloc{};
            }

            if (result != IOCPNetwork::HandlerRegistrationResult::Registered)
            {
                throw std::runtime_error("Failed to register stream control packet handler.");
            }
        }
    }

    StreamingServer::~StreamingServer() noexcept
    {
        // 콜백이 참조하는 멤버를 파괴하기 전에 외부 제어 스레드에서 종료해야 한다.
        if (Stop() == IOCPNetwork::StopResult::InvalidCallContext)
        {
            std::terminate();
        }
    }

    IOCPNetwork::StartResult StreamingServer::Start(const IOCPNetwork::ServerOptions& options, const Protocol::StreamInfo& streamInfo)
    {
        // 첫 접속 콜백이 실행되기 전에 스트림 정보와 작업 공간을 준비한다.
        if (m_streamInfo.epoch != Protocol::InvalidEpoch)
        {
            return { IOCPNetwork::StartError::AlreadyRunning };
        }

        if (!Protocol::IsValidStreamInfo(streamInfo) ||
            options.maxConnections == 0 ||
            options.network.maxSendPacketSize < Protocol::MaxWirePacketBytes ||
            options.network.maxRecvPacketSize < IOCPNetwork::PacketHeaderSize + Protocol::MaxStreamReadyBytes)
        {
            return { IOCPNetwork::StartError::InvalidOptions };
        }

        constexpr std::size_t maxChunkCount = (Protocol::MaxFrameBytes - 1) / Protocol::FrameChunkDataBytes + 1;

        try
        {
            {
                std::lock_guard<std::mutex> lock(m_clientsMutex);
                m_clients.reserve(options.maxConnections);
            }

            m_targets.reserve(options.maxConnections);
            m_checkTargets.reserve(options.maxConnections);
            m_packets.reserve(maxChunkCount);
        }
        catch (const std::bad_alloc&)
        {
            return { IOCPNetwork::StartError::NoMemory };
        }
        catch (const std::length_error&)
        {
            return { IOCPNetwork::StartError::InvalidOptions };
        }

        m_streamInfo = streamInfo;
        m_keyFrameRequested.store(false);

        const auto result = m_server.Start(options);

        if (!result)
        {
            m_streamInfo = {};
            m_keyFrameRequested.store(false);
        }

        return result;
    }

    IOCPNetwork::StopResult StreamingServer::Stop() noexcept
    {
        // 종료 중 연결 해제 콜백이 실행될 수 있으므로 잠금 없이 기다린다.
        const auto result = m_server.Stop();

        if (result == IOCPNetwork::StopResult::InvalidCallContext)
        {
            return result;
        }

        {
            std::lock_guard<std::mutex> lock(m_clientsMutex);
            m_clients.clear();
        }

        m_targets.clear();
        m_packets.clear();
        m_keyFrameRequested.store(false);
        m_streamInfo = {};

        return result;
    }

    bool StreamingServer::BroadcastFrame(const Protocol::EncodedFrameView& frame) noexcept
    {
        // 송신 대상을 선정하고 한 번 구성한 영상 패킷을 각 연결에 공유한다.
        if (m_streamInfo.epoch == Protocol::InvalidEpoch ||
            frame.epoch != m_streamInfo.epoch ||
            frame.frameId == Protocol::InvalidFrameId ||
            frame.data.empty() ||
            frame.data.size() > Protocol::MaxFrameBytes)
        {
            return false;
        }

        try
        {
            // 첫 IDR을 기다리는 연결에는 일반 프레임을 보내지 않는다.
            SelectFrameTargets(frame.isIdr);

            if (m_targets.empty())
            {
                return true;
            }

            // 패킷 청크 생성
            if (!BuildFramePackets(frame))
            {
                m_packets.clear();

                return false;
            }

            // 한 연결의 송신 실패가 다른 연결을 중단시키지 않도록 한다.
            for (const auto id : m_targets)
            {
                const auto result = SendFrame(id, m_packets);
                if (result == IOCPNetwork::SendResult::InvalidPacket ||
                    result == IOCPNetwork::SendResult::NoMemory)
                {
                    // 공통 패킷 또는 메모리 오류는 세션 제어부로 전달한다.
                    m_packets.clear();
                    return false;
                }

                if (result != IOCPNetwork::SendResult::Queued)
                {
                    DisconnectClient(id, HoloLinkActivityKind::SendFailed);

                    continue;
                }

                if (frame.isIdr)
                {
                    MarkClientStreaming(id);
                }
            }

            // 송신이 접수된 저장소는 IOCPNetwork가 계속 소유한다.
            m_packets.clear();

            return true;
        }
        catch (...)
        {
            // 인코더 출력 콜백으로 예외를 전파하지 않는다.
            m_packets.clear();

            return false;
        }
    }

    std::chrono::steady_clock::time_point StreamingServer::ExpireUnreadyClients()
    {
        // 서버에 접속했지만 정해진 시간 내에 StreamReady를 보내지 않은 클라이언트를 찾아 연결을 종료
        using Clock = std::chrono::steady_clock;

        for (;;)
        {
            IOCPNetwork::ConnectionId expired{};
            {
                std::lock_guard<std::mutex> lock(m_clientsMutex);

                const auto now = Clock::now();
                auto next = (Clock::time_point::max)();

                for (auto& client : m_clients)
                {
                    // AwaitingReady 상태인 클라이언트만 찾는다.
                    if (client.state != ClientState::AwaitingReady)
                    {
                        continue;
                    }

                    // 다음 대기, 클라이언트에게 허락된 StreamReady 수신 Deadline 중 최소 시각
                    next = (std::min)(next, client.readyBy);
                    if (client.readyBy <= now)
                    {
                        // 기한 이후의 Ready는 수신 경로에서도 거부한다.
                        expired = client.id;
                        break;
                    }
                }

                if (next > now)
                {
                    // 만료된 클라이언트가 없는 경우
                    // 다음 검사 시각을 반환
                    return next;
                }
            }

            DisconnectClient(expired, HoloLinkActivityKind::ReadyTimeout);
        }
    }

    std::chrono::steady_clock::time_point StreamingServer::CheckSendBacklog()
    {
        // 세션 조회 중에는 클라이언트 목록 잠금을 보유하지 않는다.
        using Clock = std::chrono::steady_clock;
        constexpr auto interval = std::chrono::milliseconds(100);

        // 2초 수신 정지 후에도 다음 점검에서 회복할 기회를 준다.
        constexpr auto grace = std::chrono::milliseconds(2100);
        constexpr std::size_t high = 1024 * 1024; // 1MiB
        constexpr std::size_t low = high / 2; // 512KiB

        // 검사할 클라이언트 ID 목록 구성
        m_checkTargets.clear();
        {
            std::lock_guard<std::mutex> lock(m_clientsMutex);

            for (const auto& client : m_clients)
            {
                if (client.state == ClientState::Streaming || client.state == ClientState::AwaitingIdr)
                {
                    // IDR 대기 상태거나 스트리밍 상태인 클라이언트가 검수 타겟이다.
                    m_checkTargets.push_back(client.id);
                }
            }
        }

        const auto now = Clock::now();
        for (const auto id : m_checkTargets)
        {
            // 송신 대기량 조회
            std::size_t bytes = 0;
            if (!m_server.TryGetPendingSendBytes(id, bytes))
            {
                continue;
            }

            {
                std::lock_guard<std::mutex> lock(m_clientsMutex);
                const auto client = std::ranges::find(m_clients, id, &Client::id);
                if (client == m_clients.end() || client->state == ClientState::Closing)
                {
                    // 연결 상태 재확인
                    continue;
                }

                if (bytes <= low)
                {
                    // 512kiB 이하라면 감시 해제
                    client->backlogBytes = 0;

                    continue;
                }

                if (client->backlogBytes == 0)
                {
                    // 1MiB 이상이면 감시 시작
                    if (bytes >= high)
                    {
                        client->backlogBytes = bytes;
                        client->backlogSince = now;
                    }

                    continue;
                }

                if (now - client->backlogSince < grace)
                {
                    // 2.1s 동안의 유예 기간 이내면 대기
                    continue;
                }

                // 큰 IDR을 전송하는 동안 대기량이 줄고 있으면 한 구간 더 기다린다.
                if (bytes < client->backlogBytes)
                {
                    // 대기량이 감소했다면 추가 유예 시간 설정
                    client->backlogBytes = bytes;
                    client->backlogSince = now;

                    continue;
                }
            }

            // 여기까지 도달했다는 것은 적체 감시가 시작되고
            // 송신 대기량이 512KiB 초과, 2.1s 유예 시간 초과된 경우이므로
            // 연결 종료
            DisconnectClient(id, HoloLinkActivityKind::Backlog);
        }

        // 다음 타이밍에 검사할 대상이 있다면 다음 검사 시각 반환
        return m_checkTargets.empty() ? (Clock::time_point::max)() : now + interval;
    }

    bool StreamingServer::ConsumeKeyFrameRequest() noexcept
    {
        // 동시에 들어온 여러 요청을 한 번의 IDR 요청으로 합친다.
        return m_keyFrameRequested.exchange(false);
    }

    void StreamingServer::SetKeyFrameRequestCallback(std::function<void()> callback)
    {
        // 서버 시작 전 Runtime의 제어 스레드 알림 함수를 등록한다.
        m_keyFrameRequestCallback = std::move(callback);
    }

    void StreamingServer::SetClientCountChangedCallback(std::function<void()> callback)
    {
        // 서버 시작 전에 접속자 수 변경 알림을 등록한다.
        m_clientCountChangedCallback = std::move(callback);
    }

    std::size_t StreamingServer::GetClientCount() const
    {
        // 영상 수신 준비 중인 연결도 포함한다.
        std::lock_guard<std::mutex> lock(m_clientsMutex);

        return static_cast<std::size_t>(std::ranges::count_if(m_clients, [](const Client& client)
        {
            return client.state != ClientState::Closing;
        }));
    }

    std::size_t StreamingServer::CopyConnectedDevices(std::span<HoloLinkConnectedDevice> devices) const
    {
        // 연결 목록과 경과 시간은 한 시점에 복사하고 IOCP 조회는 잠금을 해제한 뒤 수행한다.
        static_assert(sizeof(HoloLinkConnectedDevice::deviceName) == Protocol::MaxDeviceNameBytes + 1);
        std::size_t count = 0;
        {
            std::lock_guard<std::mutex> lock(m_clientsMutex);
            const auto active = std::ranges::count_if(m_clients, [](const Client& client)
            {
                return client.state != ClientState::Closing;
            });
            if (static_cast<std::size_t>(active) > devices.size())
            {
                return static_cast<std::size_t>(active);
            }

            const auto now = std::chrono::steady_clock::now();
            for (const auto& client : m_clients)
            {
                if (client.state == ClientState::Closing)
                {
                    continue;
                }

                auto& item = devices[count++];
                item = {};
                item.epoch = client.epoch;
                item.index = client.id.index;
                item.generation = client.id.generation;
                item.state = static_cast<std::uint8_t>(client.state);
                item.connectedMilliseconds = static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - client.connectedAt).count());
                item.port = client.endpoint.port;
                std::ranges::copy(client.endpoint.address, item.address);
                std::ranges::copy(client.deviceName, item.deviceName);
            }
        }

        // 복사 직후 연결이 종료되거나 아직 응답이 없으면 RTT를 미측정으로 둔다.
        for (auto& item : devices.first(count))
        {
            std::chrono::microseconds elapsed{};
            if (m_server.TryGetRoundTripTime({ item.index, item.generation }, elapsed))
            {
                item.roundTripMicroseconds = static_cast<std::uint64_t>(elapsed.count());
                item.hasRoundTripTime = 1;
            }
        }

        return count;
    }

    void StreamingServer::RecordActivity(const Client& client, HoloLinkActivityKind kind) const noexcept
    {
        // 호출자는 연결 잠금을 소유한다. UI 호출 없이 고정 크기 데이터만 큐에 복사한다.
        if (!m_activities)
        {
            return;
        }

        HoloLinkServerActivity item{};
        static_assert(sizeof(item.deviceName) == Protocol::MaxDeviceNameBytes + 1);
        item.unixMilliseconds = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
        item.kind = kind;
        item.port = client.endpoint.port;
        std::ranges::copy(client.endpoint.address, item.address);
        std::ranges::copy(client.deviceName, item.deviceName);
        m_activities->Push(item);
    }

    void StreamingServer::OnConnected(IOCPNetwork::ClientSession& session)
    {
        // 연결 중 바뀌지 않는 상대 주소는 최초 한 번만 조회한다.
        const auto id = session.GetConnectionId();
        IOCPNetwork::NetworkEndpoint endpoint{};
        if (!m_server.TryGetRemoteEndpoint(id, endpoint))
        {
            endpoint = {};
        }

        {
            std::lock_guard<std::mutex> lock(m_clientsMutex);

            if (std::ranges::find(m_clients, id, &Client::id) != m_clients.end())
            {
                return;
            }

            m_clients.push_back(Client{ id, ClientState::AwaitingReady, endpoint, m_streamInfo.epoch });
        }

        if (m_clientCountChangedCallback)
        {
            m_clientCountChangedCallback();
        }

        if (!SendStreamInfo(id))
        {
            DisconnectClient(id, HoloLinkActivityKind::SendFailed);
        }
    }

    void StreamingServer::OnDisconnected(IOCPNetwork::ClientSession& session, IOCPNetwork::DisconnectInfo info)
    {
        // 연결 슬롯이 재사용되어도 종료된 세대의 항목만 제거한다.
        const auto id = session.GetConnectionId();

        bool countChanged = false;
        {
            std::lock_guard<std::mutex> lock(m_clientsMutex);

            const auto found = std::ranges::find(m_clients, id, &Client::id);
            if (found == m_clients.end())
            {
                return;
            }

            countChanged = found->state != ClientState::Closing;

            // 직접 종료를 요청한 경우에는 Closing 전환 시점에 이미 사유를 기록했다.
            if (countChanged)
            {
                using Reason = IOCPNetwork::DisconnectReason;
                auto kind = found->state == ClientState::AwaitingReady
                    ? HoloLinkActivityKind::PreparationEnded : HoloLinkActivityKind::Disconnected;
                switch (info.reason)
                {
                case Reason::HeartbeatTimeout:
                    kind = HoloLinkActivityKind::HeartbeatTimeout;
                    break;
                case Reason::ProtocolError:
                    kind = HoloLinkActivityKind::ProtocolError;
                    break;
                case Reason::TransportError:
                case Reason::ReceiveTimeout:
                case Reason::BackpressureTimeout:
                    kind = HoloLinkActivityKind::NetworkError;
                    break;
                default:
                    break;
                }
                RecordActivity(*found, kind);
            }

            m_clients.erase(found);
        }

        if (countChanged && m_clientCountChangedCallback)
        {
            m_clientCountChangedCallback();
        }
    }

    void StreamingServer::OnStreamControl(
        IOCPNetwork::ClientSession& session,
        IOCPNetwork::Packet packet,
        bool ready)
    {
        // 최초 준비 응답은 한 번만 받고 이후에는 같은 세대의 복구 요청만 허용한다.
        const auto id = session.GetConnectionId();

        std::uint64_t epoch = Protocol::InvalidEpoch;

        std::string_view deviceName;
        const auto payload = packet.View().payload;
        const bool valid = ready
            ? Protocol::ReadStreamReady(payload, epoch, deviceName)
            : Protocol::ReadStreamEpoch(payload, epoch);

        if (!valid || epoch != m_streamInfo.epoch)
        {
            DisconnectClient(id, HoloLinkActivityKind::ProtocolError);

            return;
        }

        bool accepted = false;

        {
            std::lock_guard<std::mutex> lock(m_clientsMutex);

            const auto found = std::ranges::find(m_clients, id, &Client::id);

            if (found != m_clients.end() && found->state != ClientState::Closing)
            {
                if (ready && found->state == ClientState::AwaitingReady &&
                    std::chrono::steady_clock::now() < found->readyBy)
                {
                    // 패킷 반납 전에 최초 준비 응답의 이름을 연결별 버퍼에 복사한다.
                    std::ranges::copy(deviceName, found->deviceName.begin());
                    found->state = ClientState::AwaitingIdr;
                    RecordActivity(*found, HoloLinkActivityKind::Connected);
                    accepted = true;
                }
                else if (!ready && found->state != ClientState::AwaitingReady)
                {
                    // StreamKeyframe 패킷에 대한 처리
                    accepted = true;
                }
            }
        }

        if (!accepted)
        {
            // 최초 접속된 클라이언트도 아니고 Request IDR 도 아니면
            // 잘못 보낸 패킷이므로 연결을 해제한다.
            DisconnectClient(id, HoloLinkActivityKind::ProtocolError);

            return;
        }

        // 키프레임 요청 플래그 활성화
        // ServerSession 제어 스레드에서 인코더 쪽에 키프레임을 요청한다.
        if (!m_keyFrameRequested.exchange(true) && m_keyFrameRequestCallback)
        {
            m_keyFrameRequestCallback();
        }
    }

    bool StreamingServer::SendStreamInfo(IOCPNetwork::ConnectionId id)
    {
        // 송신 풀에 영상 설정을 직접 기록하고 완성된 패킷을 전달한다.
        auto writerResult = m_server.CreatePacketWriter(Protocol::StreamInfoId, Protocol::StreamInfoBytes);

        if (!writerResult || !Protocol::WriteStreamInfo(writerResult.writer.GetWritablePayload(), m_streamInfo))
        {
            return false;
        }

        auto packetResult = writerResult.writer.Finish(Protocol::StreamInfoBytes);

        if (!packetResult)
        {
            return false;
        }

        return m_server.Send(id, std::move(packetResult.packet)) == IOCPNetwork::SendResult::Queued;
    }

    void StreamingServer::SelectFrameTargets(bool isIdr)
    {
        // 현재 프레임을 수신할 수 있는 연결 ID만 작업 공간에 복사한다.
        m_targets.clear();

        std::lock_guard<std::mutex> lock(m_clientsMutex);

        for (const auto& client : m_clients)
        {
            if (client.state == ClientState::Streaming ||
                (client.state == ClientState::AwaitingIdr && isIdr))
            {
                m_targets.push_back(client.id);
            }
        }
    }

    bool StreamingServer::BuildFramePackets(const Protocol::EncodedFrameView& frame)
    {
        // 압축 프레임을 분할하여 IOCPNetwork의 송신 저장소에 직접 기록한다.
        m_packets.clear();

        Protocol::FrameChunkLayout layout{};

        // 첫 청크의 배치 정보에서 전체 청크 수를 얻는다.
        if (!Protocol::TryGetFrameChunkLayout(
            frame.data.size(),
            0,
            layout))
        {
            return false;
        }

        const std::uint32_t chunkCount = layout.chunkCount;

        for (std::uint32_t index = 0; index < chunkCount; ++index)
        {
            if (index != 0 &&
                !Protocol::TryGetFrameChunkLayout(
                    frame.data.size(),
                    index,
                    layout))
            {
                return false;
            }

            const std::size_t payloadSize = Protocol::FrameChunkHeaderBytes + layout.dataBytes;

            auto writerResult = m_server.CreatePacketWriter(Protocol::FrameChunkId, payloadSize);

            if (!writerResult)
            {
                return false;
            }

            if (!Protocol::WriteFrameChunk(
                writerResult.writer.GetWritablePayload(),
                frame,
                index))
            {
                return false;
            }

            auto packetResult = writerResult.writer.Finish(payloadSize);

            if (!packetResult)
            {
                return false;
            }

            m_packets.push_back(std::move(packetResult.packet));
        }

        return true;
    }

    IOCPNetwork::SendResult StreamingServer::SendFrame(IOCPNetwork::ConnectionId id, std::span<const IOCPNetwork::Packet> packets)
    {
        // 완성된 패킷 저장소를 공유하여 한 클라이언트에 순서대로 송신한다.
        for (const auto& packet : packets)
        {
            // 패킷 전체를 복사하는 것이 아닌 원본 패킷의 참조를 증가
            IOCPNetwork::Packet sendingPacket = packet;

            const auto result = m_server.Send(id, std::move(sendingPacket));

            if (result != IOCPNetwork::SendResult::Queued)
            {
                return result;
            }
        }

        return IOCPNetwork::SendResult::Queued;
    }

    void StreamingServer::MarkClientStreaming(IOCPNetwork::ConnectionId id)
    {
        // 첫 IDR 프레임의 모든 청크가 송신 접수된 연결만 일반 송신으로 전환한다.
        std::lock_guard<std::mutex> lock(m_clientsMutex);

        const auto found = std::ranges::find(m_clients, id, &Client::id);

        if (found != m_clients.end() && found->state == ClientState::AwaitingIdr)
        {
            found->state = ClientState::Streaming;
        }
    }

    bool StreamingServer::DisconnectClient(
        IOCPNetwork::ConnectionId id, HoloLinkActivityKind reason, std::uint64_t expectedEpoch)
    {
        // 연결 해제 콜백을 기다리는 동안 추가 송신 대상에서 제외한다.
        {
            std::lock_guard<std::mutex> lock(m_clientsMutex);

            const auto found = std::ranges::find(m_clients, id, &Client::id);

            // 확인창이 열린 사이 공유가 재시작되면 이전 목록의 요청을 무시한다.
            if (found == m_clients.end() || found->state == ClientState::Closing ||
                (expectedEpoch != Protocol::InvalidEpoch && found->epoch != expectedEpoch))
            {
                return false;
            }

            RecordActivity(*found, reason);
            found->state = ClientState::Closing;
        }

        // 강제 종료 수행
        static_cast<void>(m_server.Abort(id));

        if (m_clientCountChangedCallback)
        {
            m_clientCountChangedCallback();
        }

        return true;
    }
}
