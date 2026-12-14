#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>

#include <cstdint> // for std::int32_t, std::uint16_t, std::uint32_t

#ifdef HOLOLINK_RUNTIME_EXPORTS
#define HOLOLINK_RUNTIME_API __declspec(dllexport)
#else
#define HOLOLINK_RUNTIME_API __declspec(dllimport)
#endif

namespace HoloLink
{
	class ServerSession;
	class ClientSession;
}

// 내부 객체의 주소만 전달하며 호출자는 내용을 접근하거나 직접 삭제하지 않는다.
using HoloLinkServerHandle = HoloLink::ServerSession*;
using HoloLinkClientHandle = HoloLink::ClientSession*;

// UI 가 표시할 캡쳐 작업의 진행 상태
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

extern "C"
{
	// =====================================================================
	// Runtime ABI 버전
	// =====================================================================

	// 호환되지 않는 공개 ABI 변경 시 버전을 올린다.
	HOLOLINK_RUNTIME_API std::uint32_t __cdecl
		HoloLink_GetAbiVersion() noexcept;

	// =====================================================================
	// 서버 세션 생성 및 소멸
	// =====================================================================

	// 서버 세션 API는 세션을 생성한 UI 스레드에서 호출하며 해제 후 핸들을 재사용하지 않는다.
	// changed는 호출자가 Destroy 완료까지 유지하는 자동 리셋 이벤트다.
	// 부모 HWND의 UI 스레드에서 생성한다. 크기는 1 이상의 물리 픽셀이다.
	// 성공 시 server는 소유 핸들, window는 빌린 자식 HWND이며 실패 시 둘 다 nullptr이다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ServerCreate(
			HWND parent,
			HANDLE changed,
			std::int32_t width,
			std::int32_t height,
			HoloLinkServerHandle* server,
			HWND* window) noexcept;

	// 부모 창 파괴 전에 명시적으로 해제한다. 성공 시에만 핸들이 무효이며 nullptr은 허용한다.
	// 캡처 작업이 남아 있으면 ERROR_BUSY를 반환하며 객체를 삭제하지 않는다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ServerDestroy(HoloLinkServerHandle server) noexcept;

	// =====================================================================
	// 서버 미리보기 화면 제어
	// =====================================================================

	// 최소화 중에는 0 크기를 허용하며 물리 픽셀 단위로 적용한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ServerResize(
			HoloLinkServerHandle server,
			std::int32_t width,
			std::int32_t height) noexcept;

	// 화면 맞춤을 요청한다. 반환은 실제 표시 완료를 뜻하지 않는다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ServerFit(HoloLinkServerHandle server) noexcept;

	// =====================================================================
	// 서버 오류 조회
	// =====================================================================

	// 함수 반환값은 조회 성공 여부이고 result는 캡처 오류 또는 ImageView의 마지막 처리 결과다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ServerGetLastResult(HoloLinkServerHandle server, HRESULT* result) noexcept;

	// =====================================================================
	// 서버 화면 캡처 및 공유 제어
	// =====================================================================

	// 초기화 요청을 접수한다. 완료 상태는 상태 변경 이벤트로 확인한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ServerStartCapture(
			HoloLinkServerHandle server,
			std::uint32_t outputIndex,
			std::uint32_t targetFps) noexcept;

	// 주소는 UTF-8 형식의 IPv4 문자열이며 호출 중 Runtime이 복사한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ServerStartSharing(
			HoloLinkServerHandle server,
			std::uint32_t outputIndex,
			std::uint32_t targetFps,
			const char* bindAddress,
			std::uint16_t port) noexcept;

	// 접속 준비 중인 연결을 포함한 현재 클라이언트 수를 조회한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ServerGetClientCount(
			HoloLinkServerHandle server,
			std::uint32_t* clientCount) noexcept;

	// 신규 제출을 중단하고 비동기 정지를 요청한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ServerStopCapture(HoloLinkServerHandle server) noexcept;

	// =====================================================================
	// 서버 캡처 상태 변경 처리
	// =====================================================================

	// 자동 리셋 이벤트가 신호되면 UI 스레드에서 최신 상태를 반영한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ServerProcessCaptureEvent(HoloLinkServerHandle server, HoloLinkCaptureState* state) noexcept;

	// =====================================================================
	// 클라이언트 세션 생성 및 소멸
	// =====================================================================

	// 클라이언트 세션 API는 세션을 생성한 UI 스레드에서 호출하며 해제 후 핸들을 재사용하지 않는다.
	// changed는 호출자가 Destroy 완료까지 유지하는 자동 리셋 이벤트다.
	// 부모 HWND의 UI 스레드에서 생성한다. 크기는 1 이상의 물리 픽셀이다.
	// 성공 시 client는 소유 핸들, window는 빌린 자식 HWND이며 실패 시 둘 다 nullptr이다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ClientCreate(
			HWND parent,
			HANDLE changed,
			std::int32_t width,
			std::int32_t height,
			HoloLinkClientHandle* client,
			HWND* window) noexcept;

	// 연결 종료가 완료된 세션을 해제한다. nullptr은 허용한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ClientDestroy(HoloLinkClientHandle client) noexcept;

	// =====================================================================
	// 클라이언트 영상 화면 제어
	// =====================================================================

	// 최소화 중에는 0 크기를 허용하며 물리 픽셀 단위로 적용한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ClientResize(
			HoloLinkClientHandle client,
			std::int32_t width,
			std::int32_t height) noexcept;

	// 화면 맞춤을 요청한다. 반환은 실제 표시 완료를 뜻하지 않는다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ClientFit(HoloLinkClientHandle client) noexcept;

	// =====================================================================
	// 클라이언트 연결 제어
	// =====================================================================

	// UTF-8 IPv4 주소를 사용해 비동기 연결을 요청한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ClientConnect(HoloLinkClientHandle client, const char* serverAddress, std::uint16_t port) noexcept;

	// 종료만 요청하며 실제 네트워크 정리는 제어 스레드가 담당한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ClientDisconnect(HoloLinkClientHandle client) noexcept;

	// =====================================================================
	// 클라이언트 상태 및 오류 조회
	// =====================================================================

	// 상태 변경 이벤트를 수신한 UI 스레드에서 호출한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ClientProcessConnectionEvent(HoloLinkClientHandle client, HoloLinkConnectionState* state) noexcept;

	// 가장 최근 연결 작업의 오류를 반환한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_ClientGetLastResult(HoloLinkClientHandle client, HRESULT* result) noexcept;
}
