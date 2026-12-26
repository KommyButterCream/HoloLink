#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>

#include <cstdint> // for std::int16_t, std::int32_t, std::uint8_t, std::uint16_t, std::uint32_t, std::uint64_t

#ifdef HOLOLINK_RUNTIME_EXPORTS
#define HOLOLINK_RUNTIME_API __declspec(dllexport)
#else
#define HOLOLINK_RUNTIME_API __declspec(dllimport)
#endif

// 버튼 Up 대신 ReleaseAll을 등록한 성공 결과. Managed의 ReleaseAllQueued와 일치시킨다.
inline constexpr HRESULT HoloLinkReleaseAllQueued = 0x20040001;

enum class HoloLinkErrorSource : std::uint32_t
{
	Unknown,
	Network,
	Heartbeat,
	StreamInfo,
	KeyFrame,
	SharedFrame,
	EncoderInit,
	Encoder,
	DecoderInit,
	Decoder
};

// operation은 DLL의 정적 문자열이다. 호출자는 DLL을 해제하기 전에 복사한다.
struct HoloLinkErrorInfo
{
	HRESULT result = S_OK;
	HoloLinkErrorSource source = HoloLinkErrorSource::Unknown;
	std::uint32_t codecCode = 0;
	std::uint32_t nvencStatus = 0;
	std::int32_t cudaResult = 0;
	std::int32_t cudaRuntimeResult = 0;
	const char* operation = nullptr;
};

namespace HoloLink
{
	class ServerSession;
	class ClientSession;
}

// 내부 객체의 주소만 전달하며 호출자는 내용을 접근하거나 직접 삭제하지 않는다.
using HoloLinkServerHandle = HoloLink::ServerSession*;
using HoloLinkClientHandle = HoloLink::ClientSession*;

enum class HoloLinkActivityKind : std::uint32_t
{
	Connected = 1,
	Disconnected,
	Removed,
	ReadyTimeout,
	HeartbeatTimeout,
	Backlog,
	ProtocolError,
	NetworkError,
	PreparationEnded,
	SendFailed
};

// 이름과 주소는 연결이 사라진 뒤에도 읽을 수 있도록 값으로 보관한다.
struct HoloLinkServerActivity
{
	std::uint64_t unixMilliseconds = 0;
	HoloLinkActivityKind kind{};
	std::uint8_t address[4]{};
	std::uint16_t port = 0;
	char deviceName[65]{};
};

// 연결 식별자는 공유 세션 내에서만 유효하다. 포트 0은 주소 미확인을 뜻한다.
struct HoloLinkConnectedDevice
{
	std::uint64_t epoch = 0;
	std::uint64_t generation = 0;
	std::uint64_t connectedMilliseconds = 0;
	std::uint64_t roundTripMicroseconds = 0;
	std::uint32_t index = 0;
	std::uint8_t address[4]{};
	std::uint16_t port = 0;
	std::uint8_t state = 0; // 0 준비 대기, 1 첫 IDR 대기, 2 송출 중
	std::uint8_t hasRoundTripTime = 0;
	char deviceName[65]{}; // UTF-8, 종단 문자 포함
};

// 현재 데스크톱 구성에서만 유효한 출력 정보다. 배열 순번과 outputIndex는 다를 수 있다.
// monitor는 비교용으로 빌린 핸들이며 영구 저장하거나 해제하지 않는다.
struct HoloLinkDisplayInfo
{
	std::uint64_t adapterLuid = 0;
	HMONITOR monitor = nullptr;
	std::uint32_t outputIndex = 0;
	std::int32_t left = 0;
	std::int32_t top = 0;
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::uint32_t rotationDegrees = 0;
	std::uint32_t isPrimary = 0;
	wchar_t deviceName[CCHDEVICENAME]{};
};

// display에는 목록에서 선택한 항목을 그대로 전달한다. bindAddress는 호출 중에만 빌린다.
struct HoloLinkServerConfig
{
	HoloLinkDisplayInfo display{};
	std::uint32_t targetFps = 60;
	std::uint32_t bitrateBps = 40'000'000;
	const char* bindAddress = nullptr;
	std::uint16_t port = 0;
};

// UI가 표시할 캡처 작업의 진행 상태
enum class HoloLinkCaptureState : std::uint32_t
{
	Idle,
	Starting,
	Running,
	Stopping,
	Faulted
};

// UI에 표시할 클라이언트 연결 상태
enum class HoloLinkConnectionState : std::uint32_t
{
	Idle,
	Connecting,
	Connected,
	Disconnecting,
	Faulted
};

// 연결 중인 스트림의 통계다. 측정 전과 실제 0을 구분하기 위해 유효 여부를 함께 전달한다.
struct HoloLinkClientStatistics
{
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::uint32_t targetFps = 0;
	std::uint32_t codec = 0; // H.264 = 1
	std::uint32_t hasRates = 0; // 표시 FPS와 수신 Mbps의 공통 유효 여부
	std::uint32_t hasRoundTripTime = 0;
	double presentedFps = 0.0;
	double receivedMbps = 0.0; // 조립이 완료된 영상 본문 기준
	std::uint64_t roundTripTimeUs = 0; // 마지막 유효 하트비트 왕복 시간
};

extern "C"
{
	// =====================================================================
	// Runtime ABI 버전
	// =====================================================================

	// 호환되지 않는 공개 ABI 변경 시 버전을 올린다.
	HOLOLINK_RUNTIME_API std::uint32_t __cdecl HoloLink_GetAbiVersion() noexcept;

	// =====================================================================
	// 서버 세션 생성 및 소멸
	// =====================================================================

	// 서버 세션 API는 세션을 생성한 UI 스레드에서 호출하며 해제 후 핸들을 재사용하지 않는다.
	// changed는 호출자가 Destroy 완료까지 유지하는 자동 리셋 이벤트다.
	// 부모 HWND의 UI 스레드에서 생성한다. 크기는 1 이상의 물리 픽셀이다.
	// 성공 시 server는 소유 핸들, window는 빌린 자식 HWND이며 실패 시 둘 다 nullptr이다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ServerCreate(
		HWND parent,
		HANDLE changed,
		std::int32_t width,
		std::int32_t height,
		HoloLinkServerHandle* server,
		HWND* window) noexcept;

	// 부모 창 파괴 전에 명시적으로 해제한다. 성공 시에만 핸들이 무효이며 nullptr은 허용한다.
	// 캡처 작업이 남아 있으면 ERROR_BUSY를 반환하며 객체를 삭제하지 않는다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ServerDestroy(HoloLinkServerHandle server) noexcept;

	// =====================================================================
	// 서버 오류 조회
	// =====================================================================

	// 함수 반환값은 조회 성공 여부이고 result는 캡처 오류 또는 ImageView의 마지막 처리 결과다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ServerGetLastResult(
		HoloLinkServerHandle server,
		HRESULT* result) noexcept;

	// 세션 최초 오류의 상세 정보다. 다음 시작 요청에서 초기화한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ServerGetErrorInfo(
		HoloLinkServerHandle server,
		HoloLinkErrorInfo* info) noexcept;

	// 영상 창을 다시 생성해야 하는 렌더 오류만 조회한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ServerGetRenderResult(
		HoloLinkServerHandle server,
		HRESULT* result) noexcept;

	// =====================================================================
	// 서버 화면 캡처 및 공유 제어
	// =====================================================================

	// displays=nullptr, capacity=0으로 개수를 조회한다. capacity는 바이트가 아닌 항목 수다.
	// 버퍼가 작으면 필요한 count와 HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER)를 반환한다.
	// 화면 구성이 변경되면 목록을 다시 조회한다. 회전된 출력은 현재 공유할 수 없다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ServerGetDisplays(
		HoloLinkServerHandle server,
		HoloLinkDisplayInfo* displays,
		std::uint32_t capacity,
		std::uint32_t* count) noexcept;

	// 주소는 UTF-8 IPv4 문자열이며 호출 중 복사한다. 비트레이트는 4~100 Mbps 범위의 bps 값이다.
	// 선택한 출력이 바뀌면 시작을 중단한다. 초기화 결과는 상태 변경 이벤트에서 확인한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ServerStartSharing(
		HoloLinkServerHandle server,
		const HoloLinkServerConfig* config) noexcept;

	// 접속 준비 중인 연결을 포함한 현재 클라이언트 수를 조회한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ServerGetClientCount(
		HoloLinkServerHandle server,
		std::uint32_t* clientCount) noexcept;

	// 용량이 부족하면 목록을 쓰지 않고 필요한 개수를 반환한다. nullptr과 0은 개수 조회다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ServerGetConnectedDevices(
		HoloLinkServerHandle server,
		HoloLinkConnectedDevice* devices,
		std::uint32_t capacity,
		std::uint32_t* count) noexcept;

	// 오래된 순서로 최대 capacity건을 꺼내며 dropped는 직전 조회 이후 유실된 건수다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ServerDrainActivities(
		HoloLinkServerHandle server,
		HoloLinkServerActivity* items,
		std::uint32_t capacity,
		std::uint32_t* count,
		std::uint32_t* dropped) noexcept;

	// 목록을 조회한 이후 연결이 바뀌었다면 S_FALSE를 반환한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ServerDisconnectDevice(
		HoloLinkServerHandle server,
		std::uint64_t epoch,
		std::uint32_t index,
		std::uint64_t generation) noexcept;

	// 신규 제출을 중단하고 비동기 정지를 요청한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ServerStopSharing(HoloLinkServerHandle server) noexcept;

	// =====================================================================
	// 서버 캡처 상태 변경 처리
	// =====================================================================

	// 자동 리셋 이벤트가 신호되면 UI 스레드에서 최신 상태를 반영한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ServerProcessCaptureEvent(
		HoloLinkServerHandle server,
		HoloLinkCaptureState* state) noexcept;

	// =====================================================================
	// 클라이언트 세션 생성 및 소멸
	// =====================================================================

	// 클라이언트 세션 API는 세션을 생성한 UI 스레드에서 호출하며 해제 후 핸들을 재사용하지 않는다.
	// changed는 호출자가 Destroy 완료까지 유지하는 자동 리셋 이벤트다.
	// 부모 HWND의 UI 스레드에서 생성한다. 크기는 1 이상의 물리 픽셀이다.
	// 성공 시 client는 소유 핸들, window는 빌린 자식 HWND이며 실패 시 둘 다 nullptr이다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientCreate(
		HWND parent,
		HANDLE changed,
		std::int32_t width,
		std::int32_t height,
		HoloLinkClientHandle* client,
		HWND* window) noexcept;

	// 연결 종료가 완료된 세션을 해제한다. nullptr은 허용한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientDestroy(HoloLinkClientHandle client) noexcept;

	// =====================================================================
	// 클라이언트 영상 화면 제어
	// =====================================================================

	// 화면 맞춤을 요청한다. 반환은 실제 표시 완료를 뜻하지 않는다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientFit(HoloLinkClientHandle client) noexcept;

	// 영상 자식 창 기준의 마우스 이동을 등록한다. S_FALSE는 입력 생략을 의미한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientQueueMouseMove(
	    HoloLinkClientHandle client,
	    std::int32_t x,
	    std::int32_t y) noexcept;

	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientQueueMouseButton(
	    HoloLinkClientHandle client,
	    std::int32_t x,
	    std::int32_t y,
	    std::uint8_t button,
	    std::uint8_t action) noexcept;

	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientQueueMouseWheel(
	    HoloLinkClientHandle client,
	    std::int32_t x,
	    std::int32_t y,
	    std::uint8_t direction,
	    std::int16_t delta) noexcept;

	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientQueueKeyboard(
	    HoloLinkClientHandle client,
	    std::uint16_t scanCode,
	    std::uint8_t action,
	    std::uint8_t keyFlags) noexcept;

	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientQueueReleaseAll(HoloLinkClientHandle client) noexcept;

	// =====================================================================
	// 클라이언트 연결 제어
	// =====================================================================

	// UTF-8 IPv4 주소를 사용해 비동기 연결을 요청한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientConnect(
		HoloLinkClientHandle client,
		const char* serverAddress,
		std::uint16_t port) noexcept;

	// 종료만 요청하며 실제 네트워크 정리는 제어 스레드가 담당한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientDisconnect(HoloLinkClientHandle client) noexcept;

	// =====================================================================
	// 클라이언트 상태 및 오류 조회
	// =====================================================================

	// 상태 변경 이벤트를 수신한 UI 스레드에서 호출한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientProcessConnectionEvent(
		HoloLinkClientHandle client,
		HoloLinkConnectionState* state) noexcept;

	// UI 스레드에서 약 1초마다 조회한다. 연결된 스트림이 없으면 출력을 비우고 S_FALSE를 반환한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientGetStatistics(
		HoloLinkClientHandle client,
		HoloLinkClientStatistics* statistics) noexcept;

	// 가장 최근 연결 작업의 오류를 반환한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientGetLastResult(
		HoloLinkClientHandle client,
		HRESULT* result) noexcept;

	// 세션 최초 오류의 상세 정보다. 다음 시작 요청에서 초기화한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientGetErrorInfo(
		HoloLinkClientHandle client,
		HoloLinkErrorInfo* info) noexcept;

	// 영상 창을 다시 생성해야 하는 렌더 오류만 조회한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl HoloLink_ClientGetRenderResult(
		HoloLinkClientHandle client,
		HRESULT* result) noexcept;
}
