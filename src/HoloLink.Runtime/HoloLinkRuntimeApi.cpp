#include "HoloLinkRuntimeApi.h"

#include "SessionSupport.h"
#include "ServerSession.h"
#include "ClientSession.h"
#include "StreamProtocol.h"

#include <cstdint> // for std::int16_t, std::int32_t, std::uint8_t, std::uint16_t, std::uint32_t, std::uint64_t
#include <memory> // for std::make_unique

namespace
{
	// x64 P/Invoke 구조체의 필드 크기와 정렬이 달라지면 Managed 선언도 함께 변경한다.
	static_assert(sizeof(HoloLinkErrorInfo) == 32);
	static_assert(sizeof(HoloLinkServerActivity) == 88);
	static_assert(sizeof(HoloLinkConnectedDevice) == 112);
	static_assert(sizeof(HoloLinkDisplayInfo) == 112);
	static_assert(sizeof(HoloLinkServerConfig) == 136);
	static_assert(sizeof(HoloLinkClientStatistics) == 48);
	static_assert(static_cast<std::uint32_t>(HoloLink::Protocol::VideoCodec::H264) == 1U);

	template <typename Session, typename Action>
	HRESULT InvokeSession(Session* session, Action&& action) noexcept
	{
		// 유효한 객체에 대한 UI 스레드 호출만 내부 구현으로 전달
		if (session == nullptr)
		{
			return E_POINTER;
		}

		return HoloLink::TrySessionAction(
			[&]() -> HRESULT
			{
				const HRESULT result = session->CheckAccess();

				if (FAILED(result))
				{
					return result;
				}

				return action(*session);
			});
	}

	template <typename Session>
	HRESULT CreateSession(
		HWND parent,
		HANDLE changed,
		std::int32_t width,
		std::int32_t height,
		Session** handle,
		HWND* window) noexcept
	{
	// 실패 시 호출자에게 부분 생성된 객체나 HWND를 남기지 않는다.
		if (handle != nullptr)
		{
			*handle = nullptr;
		}

		if (window != nullptr)
		{
			*window = nullptr;
		}

		if (handle == nullptr || window == nullptr)
		{
			return E_POINTER;
		}

		return HoloLink::TrySessionAction(
			[&]() -> HRESULT
			{
				if (!changed || changed == INVALID_HANDLE_VALUE || !IsWindow(parent) || width <= 0 || height <= 0)
				{
					return E_INVALIDARG;
				}

				if (GetWindowThreadProcessId(parent, nullptr) != GetCurrentThreadId())
				{
					return RPC_E_WRONG_THREAD;
				}

				auto session = std::make_unique<Session>(changed);

				const HRESULT result = session->Create(parent, width, height);

				if (FAILED(result))
				{
					return result;
				}

				*window = session->GetWindow();
				*handle = session.release();

				return S_OK;
			});
	}

	template <typename Session>
	HRESULT DestroySession(Session* handle) noexcept
	{
	// 빈 핸들은 이미 정리된 상태로 취급한다.
		if (handle == nullptr)
		{
			return S_OK;
		}

		return InvokeSession(
			handle,
			[](Session& session) -> HRESULT
			{
				const HRESULT result = session.Destroy();

				if (FAILED(result))
				{
					return result;
				}

				delete &session;

				return S_OK;
			});
	}

	template <typename Session>
	HRESULT GetLastResult(Session* handle, HRESULT* result) noexcept
	{
	// 조회 자체의 오류와 ImageView가 기록한 오류를 구분한다.
		if (result == nullptr)
		{
			return E_POINTER;
		}

		*result = E_PENDING;

		return InvokeSession(
			handle,
			[&](Session& session) -> HRESULT
			{
				*result = session.GetLastResult();

				return S_OK;
			});
	}

	template <typename Session>
	HRESULT GetErrorInfo(Session* handle, HoloLinkErrorInfo* info) noexcept
	{
		if (!info)
		{
			return E_POINTER;
		}

		return InvokeSession(
			handle,
			[&](Session& session) -> HRESULT
			{
				*info = session.GetErrorInfo();

				return S_OK;
			});
	}

	template <typename Session>
	HRESULT GetRenderResult(Session* handle, HRESULT* result) noexcept
	{
		if (result == nullptr)
		{
			return E_POINTER;
		}

		*result = E_PENDING;

		return InvokeSession(
			handle,
			[&](Session& session) -> HRESULT
			{
				*result = session.GetRenderResult();

				return S_OK;
			});
	}
}

extern "C" HOLOLINK_RUNTIME_API
std::uint32_t __cdecl HoloLink_GetAbiVersion() noexcept
{
	// 호환되지 않는 공개 ABI 변경 시 버전을 올린다.
	return 18U;
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ServerCreate(
	HWND parent,
	HANDLE changed,
	std::int32_t width,
	std::int32_t height,
	HoloLinkServerHandle* server,
	HWND* window) noexcept
{
	return CreateSession(parent, changed, width, height, server, window);
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ServerDestroy(HoloLinkServerHandle server) noexcept
{
	return DestroySession(server);
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ServerGetLastResult(
	HoloLinkServerHandle server,
	HRESULT* result) noexcept
{
	return GetLastResult(server, result);
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ServerGetErrorInfo(
	HoloLinkServerHandle server,
	HoloLinkErrorInfo* info) noexcept
{
	return GetErrorInfo(server, info);
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ServerGetRenderResult(
	HoloLinkServerHandle server,
	HRESULT* result) noexcept
{
	return GetRenderResult(server, result);
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ServerGetDisplays(
	HoloLinkServerHandle server,
	HoloLinkDisplayInfo* displays,
	std::uint32_t capacity,
	std::uint32_t* count) noexcept
{
	if (!count)
	{
		return E_POINTER;
	}

	*count = 0;
	if (!displays && capacity != 0)
	{
		return E_INVALIDARG;
	}

	return InvokeSession(
		server,
		[&](HoloLink::ServerSession& session) -> HRESULT
		{
			return session.GetDisplays(displays, capacity, *count);
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ServerStartSharing(
	HoloLinkServerHandle server,
	const HoloLinkServerConfig* config) noexcept
{
	if (!config)
	{
		return E_POINTER;
	}

	return InvokeSession(
		server,
		[&](HoloLink::ServerSession& session) -> HRESULT
		{
			return session.StartSharing(*config);
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ServerGetClientCount(
	HoloLinkServerHandle server,
	std::uint32_t* clientCount) noexcept
{
	// 조회 실패 시에도 출력값을 초기화한다.
	if (clientCount == nullptr)
	{
		return E_POINTER;
	}

	*clientCount = 0;

	return InvokeSession(
		server,
		[&](HoloLink::ServerSession& session) -> HRESULT
		{
			*clientCount = session.GetClientCount();

			return S_OK;
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ServerGetConnectedDevices(
	HoloLinkServerHandle server,
	HoloLinkConnectedDevice* devices,
	std::uint32_t capacity,
	std::uint32_t* count) noexcept
{
	if (!count)
	{
		return E_POINTER;
	}

	*count = 0;
	if (!devices && capacity != 0)
	{
		return E_INVALIDARG;
	}

	return InvokeSession(
		server,
		[&](HoloLink::ServerSession& session) -> HRESULT
		{
			return session.GetConnectedDevices(devices, capacity, *count);
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ServerDrainActivities(
	HoloLinkServerHandle server,
	HoloLinkServerActivity* items,
	std::uint32_t capacity,
	std::uint32_t* count,
	std::uint32_t* dropped) noexcept
{
	if (!items || !count || !dropped)
	{
		return E_POINTER;
	}

	*count = 0;
	*dropped = 0;
	if (capacity == 0)
	{
		return E_INVALIDARG;
	}

	return InvokeSession(
		server,
		[&](HoloLink::ServerSession& session) -> HRESULT
		{
			*count = session.DrainActivities({ items, capacity }, *dropped);

			return S_OK;
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ServerDisconnectDevice(
	HoloLinkServerHandle server,
	std::uint64_t epoch,
	std::uint32_t index,
	std::uint64_t generation) noexcept
{
	if (!epoch || !generation)
	{
		return E_INVALIDARG;
	}

	return InvokeSession(
		server,
		[&](HoloLink::ServerSession& session) -> HRESULT
		{
			return session.DisconnectDevice(epoch, { index, generation }) ? S_OK : S_FALSE;
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ServerStopSharing(HoloLinkServerHandle server) noexcept
{
	// UI 스레드를 기다리게 하지 않고 정지만 요청한다.
	return InvokeSession(
		server,
		[](HoloLink::ServerSession& session) -> HRESULT
		{
			session.StopSharing();

			return S_OK;
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ServerProcessCaptureEvent(
	HoloLinkServerHandle server,
	HoloLinkCaptureState* state) noexcept
{
	// C++에서 이벤트가 발생하면 현재 공유 상태를 확인하고 종료에 필요한 후처리를 수행
	// 처리 결과와 UI에 표시할 상태를 분리해 반환한다.
	if (state == nullptr)
	{
		return E_POINTER;
	}

	*state = HoloLinkCaptureState::Idle;

	return InvokeSession(
		server,
		[&](HoloLink::ServerSession& session) -> HRESULT
		{
			*state = session.ProcessCaptureEvent();

			return S_OK;
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientCreate(
	HWND parent,
	HANDLE changed,
	std::int32_t width,
	std::int32_t height,
	HoloLinkClientHandle* client,
	HWND* window) noexcept
{
	return CreateSession(parent, changed, width, height, client, window);
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientDestroy(HoloLinkClientHandle client) noexcept
{
	return DestroySession(client);
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientFit(HoloLinkClientHandle client) noexcept
{
	// UI 스레드에서 화면 맞춤 요청을 전달한다.
	return InvokeSession(
		client,
		[](HoloLink::ClientSession& session) -> HRESULT
		{
			return session.Fit();
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientQueueMouseMove(
	HoloLinkClientHandle client,
	std::int32_t x,
	std::int32_t y) noexcept
{
	return InvokeSession(
		client,
		[x, y](HoloLink::ClientSession& session) -> HRESULT
		{
			return session.QueueMouseMove(x, y);
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientQueueMouseButton(
    HoloLinkClientHandle client,
    std::int32_t x,
    std::int32_t y,
    std::uint8_t button,
    std::uint8_t action) noexcept
{
	return InvokeSession(
	    client,
	    [x, y, button, action](HoloLink::ClientSession& session) -> HRESULT
	    {
		    return session.QueueMouseButton(
		        x,
		        y,
		        static_cast<HoloLink::Protocol::MouseButton>(button),
		        static_cast<HoloLink::Protocol::ButtonAction>(action));
	    });
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientQueueMouseWheel(
    HoloLinkClientHandle client,
    std::int32_t x,
    std::int32_t y,
    std::uint8_t direction,
    std::int16_t delta) noexcept
{
	return InvokeSession(
	    client,
	    [x, y, direction, delta](HoloLink::ClientSession& session) -> HRESULT
	    {
		    return session.QueueMouseWheel(x, y, static_cast<HoloLink::Protocol::WheelDirection>(direction), delta);
	    });
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientQueueKeyboard(
    HoloLinkClientHandle client,
    std::uint16_t scanCode,
    std::uint8_t action,
    std::uint8_t keyFlags) noexcept
{
	return InvokeSession(
	    client,
	    [scanCode, action, keyFlags](HoloLink::ClientSession& session) -> HRESULT
	    {
		    return session.QueueKeyboard(scanCode, static_cast<HoloLink::Protocol::ButtonAction>(action), keyFlags);
	    });
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientQueueReleaseAll(HoloLinkClientHandle client) noexcept
{
	return InvokeSession(
	    client,
	    [](HoloLink::ClientSession& session) -> HRESULT
	    {
		    return session.QueueReleaseAll();
	    });
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientConnect(
	HoloLinkClientHandle client,
	const char* serverAddress,
	std::uint16_t port) noexcept
{
	// 연결 설정을 복사하고 비동기 접속을 시작한다.
	return InvokeSession(
		client,
		[&](HoloLink::ClientSession& session) -> HRESULT
		{
			return session.Connect(serverAddress, port);
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientDisconnect(HoloLinkClientHandle client) noexcept
{
	// 제어 스레드에 종료 요청을 전달한다.
	return InvokeSession(
		client,
		[](HoloLink::ClientSession& session) -> HRESULT
		{
			session.Disconnect();

			return S_OK;
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientProcessConnectionEvent(
	HoloLinkClientHandle client,
	HoloLinkConnectionState* state) noexcept
{
	// C++에서 발생한 연결 상태 변경 이벤트를 C# UI에서 확인하고 처리
	// 현재 연결 상태를 조회하고 종료된 제어 스레드를 정리한다.
	if (state == nullptr)
	{
		return E_POINTER;
	}

	return InvokeSession(
		client,
		[&](HoloLink::ClientSession& session) -> HRESULT
		{
			*state = session.ProcessConnectionEvent();

			return S_OK;
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientGetStatistics(
	HoloLinkClientHandle client,
	HoloLinkClientStatistics* statistics) noexcept
{
	// 내부 optional과 chrono 타입은 DLL 경계에서 고정 크기의 값으로 변환한다.
	if (statistics == nullptr)
	{
		return E_POINTER;
	}

	*statistics = {};

	return InvokeSession(
		client,
		[&](HoloLink::ClientSession& session) -> HRESULT
		{
			const auto snapshot = session.GetStatistics();
			if (!snapshot)
			{
				return S_FALSE;
			}

			statistics->width = snapshot->m_stream.m_width;
			statistics->height = snapshot->m_stream.m_height;
			statistics->targetFps = snapshot->m_stream.m_fps;
			statistics->codec = static_cast<std::uint32_t>(snapshot->m_stream.m_codec);

			if (snapshot->m_hasRates)
			{
				statistics->hasRates = 1;
				statistics->presentedFps = snapshot->m_presentedFps;
				statistics->receivedMbps = snapshot->m_receivedMbps;
			}

			if (snapshot->m_roundTripTime)
			{
				statistics->hasRoundTripTime = 1;
				statistics->roundTripTimeUs = static_cast<std::uint64_t>(snapshot->m_roundTripTime->count());
			}

			return S_OK;
		});
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientGetLastResult(
	HoloLinkClientHandle client,
	HRESULT* result) noexcept
{
	return GetLastResult(client, result);
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientGetErrorInfo(
	HoloLinkClientHandle client,
	HoloLinkErrorInfo* info) noexcept
{
	return GetErrorInfo(client, info);
}

extern "C" HOLOLINK_RUNTIME_API
HRESULT __cdecl HoloLink_ClientGetRenderResult(
	HoloLinkClientHandle client,
	HRESULT* result) noexcept
{
	return GetRenderResult(client, result);
}
