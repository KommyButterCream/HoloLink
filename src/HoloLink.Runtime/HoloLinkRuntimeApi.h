#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>

#include <cstdint> // for std::int32_t, std::uint32_t

#ifdef HOLOLINK_RUNTIME_EXPORTS
#define HOLOLINK_RUNTIME_API __declspec(dllexport)
#else
#define HOLOLINK_RUNTIME_API __declspec(dllimport)
#endif

namespace HoloLink
{
	class PreviewSession;
}

// 내부 객체의 주소만 전달하며 호출자는 내용을 접근하거나 직접 삭제하지 않는다.
using HoloLinkPreviewHandle = HoloLink::PreviewSession*;

extern "C"
{
	// 아래 미리보기 API는 생성한 UI 스레드에서 호출하며, 해제 후 핸들을 재사용하지 않는다.
	// 호환되지 않는 공개 ABI 변경 시 버전을 올린다.
	HOLOLINK_RUNTIME_API std::uint32_t __cdecl
		HoloLink_GetAbiVersion() noexcept;

	// 부모 HWND의 UI 스레드에서 생성한다. 크기는 1 이상의 물리 픽셀이다.
	// 성공 시 preview는 소유 핸들, window는 빌린 자식 HWND이며 실패 시 둘 다 nullptr이다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_PreviewCreate(
			HWND parent,
			std::int32_t width,
			std::int32_t height,
			HoloLinkPreviewHandle* preview,
			HWND* window) noexcept;

	// 부모 창 파괴 전에 명시적으로 해제한다. 성공 시에만 핸들이 무효이며 nullptr은 허용한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_PreviewDestroy(HoloLinkPreviewHandle preview) noexcept;

	// 최소화 중에는 0 크기를 허용하며 물리 픽셀 단위로 적용한다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_PreviewResize(
			HoloLinkPreviewHandle preview,
			std::int32_t width,
			std::int32_t height) noexcept;

	// 화면 맞춤을 요청한다. 반환은 실제 표시 완료를 뜻하지 않는다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_PreviewFit(HoloLinkPreviewHandle preview) noexcept;

	// 함수 반환값은 조회 성공 여부이고 result는 ImageView의 마지막 처리 결과다.
	HOLOLINK_RUNTIME_API HRESULT __cdecl
		HoloLink_PreviewGetLastResult(HoloLinkPreviewHandle preview, HRESULT* result) noexcept;

}