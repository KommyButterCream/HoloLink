#include "HoloLinkRuntimeApi.h"
#include "PreviewSession.h"

#include <cstdint> // for std::int32_t, std::uint16_t, std::uint32_t
#include <memory> // for std::make_unique
#include <new>    // for std::bad_alloc

namespace
{
	template <typename Action>
	HRESULT InvokeApi(Action&& action) noexcept
	{
		// C++ 예외가 관리 코드와의 호출 경계를 넘어가지 않도록 변환한다.
		try
		{
			return action();
		}
		catch (const std::bad_alloc&)
		{
			return E_OUTOFMEMORY;
		}
		catch (...)
		{
			return E_FAIL;
		}
	}

	template <typename Action>
	HRESULT InvokePreview(HoloLinkPreviewHandle preview, Action&& action) noexcept
	{
		// 유효한 객체에 대한 UI 스레드 호출만 내부 구현으로 전달
		if (preview == nullptr)
		{
			return E_POINTER;
		}

		return InvokeApi([&]() -> HRESULT
			{
				// PreviewSession 을 생성한 UI 스레드에서만 해당 객체의 API 호출 확인
				const HRESULT result = preview->CheckAccess();

				if (FAILED(result))
				{
					return result;
				}

				return action(*preview);
			});
	}
}

extern "C" HOLOLINK_RUNTIME_API std::uint32_t __cdecl
HoloLink_GetAbiVersion() noexcept
{
	// 호환되지 않는 공개 ABI 변경 시 버전을 올린다.
	return 3U;
}

extern "C" HOLOLINK_RUNTIME_API HRESULT __cdecl
HoloLink_PreviewCreate(
	HWND parent,
	HANDLE changed,
	std::int32_t width,
	std::int32_t height,
	HoloLinkPreviewHandle* preview,
	HWND* window) noexcept
{
	// 실패 시 호출자에게 부분 생성된 객체나 HWND를 남기지 않는다.
	if (preview != nullptr)
	{
		*preview = nullptr;
	}

	if (window != nullptr)
	{
		*window = nullptr;
	}

	if (preview == nullptr || window == nullptr)
	{
		return E_POINTER;
	}

	return InvokeApi([&]() -> HRESULT
		{
			if (!changed || changed == INVALID_HANDLE_VALUE || !IsWindow(parent) || width <= 0 || height <= 0)
			{
				return E_INVALIDARG;
			}

			if (GetWindowThreadProcessId(parent, nullptr) != GetCurrentThreadId())
			{
				return RPC_E_WRONG_THREAD;
			}

			auto session = std::make_unique<HoloLink::PreviewSession>(changed);

			const HRESULT result = session->Create(
				parent,
				width,
				height);

			if (FAILED(result))
			{
				return result;
			}

			*window = session->GetWindow();
			*preview = session.release();

			return S_OK;
		});
}

extern "C" HOLOLINK_RUNTIME_API HRESULT __cdecl
HoloLink_PreviewDestroy(HoloLinkPreviewHandle preview) noexcept
{
	// 빈 핸들은 이미 정리된 상태로 취급한다.
	if (preview == nullptr)
	{
		return S_OK;
	}

	return InvokePreview(preview, [](HoloLink::PreviewSession& session) -> HRESULT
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

extern "C" HOLOLINK_RUNTIME_API HRESULT __cdecl
HoloLink_PreviewResize(
	HoloLinkPreviewHandle preview,
	std::int32_t width,
	std::int32_t height) noexcept
{
	// 물리 픽셀 기준의 새 영상 영역 크기를 전달한다.
	return InvokePreview(preview, [&](HoloLink::PreviewSession& session) -> HRESULT
		{
			return session.Resize(width, height);
		});
}

extern "C" HOLOLINK_RUNTIME_API HRESULT __cdecl
HoloLink_PreviewFit(
	HoloLinkPreviewHandle preview) noexcept
{
	// UI 스레드에서 화면 맞춤 요청을 전달한다.
	return InvokePreview(preview, [](HoloLink::PreviewSession& session) -> HRESULT
		{
			return session.Fit();
		});
}

extern "C" HOLOLINK_RUNTIME_API HRESULT __cdecl
HoloLink_PreviewGetLastResult(
	HoloLinkPreviewHandle preview,
	HRESULT* result) noexcept
{
	// 조회 자체의 오류와 ImageView가 기록한 오류를 구분한다.
	if (result == nullptr)
	{
		return E_POINTER;
	}

	*result = E_PENDING;

	return InvokePreview(preview, [&](HoloLink::PreviewSession& session) -> HRESULT
		{
			*result = session.GetLastResult();

			return S_OK;
		});
}

extern "C" HOLOLINK_RUNTIME_API HRESULT __cdecl
HoloLink_PreviewStartCapture(
	HoloLinkPreviewHandle preview,
	std::uint32_t outputIndex,
	std::uint32_t targetFps) noexcept
{
	// 초기화 완료가 아닌 시작 요청 접수 결과를 반환한다.
	return InvokePreview(preview, [&](HoloLink::PreviewSession& session) -> HRESULT
		{
			return session.StartCapture(outputIndex, targetFps);
		});
}

extern "C" HOLOLINK_RUNTIME_API HRESULT __cdecl
HoloLink_PreviewStartSharing(
	HoloLinkPreviewHandle preview,
	std::uint32_t outputIndex,
	std::uint32_t targetFps,
	const char* bindAddress,
	std::uint16_t port) noexcept
{
	// 화면 공유 요청에는 유효한 주소와 포트가 필요하다.
	if (bindAddress == nullptr ||
		*bindAddress == '\0' ||
		port == 0)
	{
		return E_INVALIDARG;
	}

	return InvokePreview(
		preview,
		[&](HoloLink::PreviewSession& session) -> HRESULT
		{
			return session.StartCapture(
				outputIndex,
				targetFps,
				bindAddress,
				port);
		});
}

extern "C" HOLOLINK_RUNTIME_API HRESULT __cdecl
HoloLink_PreviewGetClientCount(
	HoloLinkPreviewHandle preview,
	std::uint32_t* clientCount) noexcept
{
	// 조회 실패 시에도 출력값을 초기화한다.
	if (clientCount == nullptr)
	{
		return E_POINTER;
	}

	*clientCount = 0;

	return InvokePreview(
		preview,
		[&](HoloLink::PreviewSession& session) -> HRESULT
		{
			*clientCount = session.GetClientCount();

			return S_OK;
		});
}

extern "C" HOLOLINK_RUNTIME_API HRESULT __cdecl
HoloLink_PreviewStopCapture(
	HoloLinkPreviewHandle preview) noexcept
{
	// UI 스레드를 기다리게 하지 않고 정지만 요청한다.
	return InvokePreview(preview, [](HoloLink::PreviewSession& session) -> HRESULT
		{
			session.StopCapture();
			return S_OK;
		});
}

extern "C" HOLOLINK_RUNTIME_API HRESULT __cdecl
HoloLink_PreviewProcessCaptureEvent(
	HoloLinkPreviewHandle preview,
	HoloLinkCaptureState* state) noexcept
{
	// 처리 결과와 UI에 표시할 상태를 분리해 반환한다.
	if (state == nullptr)
	{
		return E_POINTER;
	}

	*state = HoloLinkCaptureState::Idle;

	return InvokePreview(preview, [&](HoloLink::PreviewSession& session) -> HRESULT
		{
			*state = session.ProcessCaptureEvent();
			return S_OK;
		});
}