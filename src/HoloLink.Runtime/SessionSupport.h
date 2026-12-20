#pragma once

#include "HoloLinkRuntimeApi.h"

#include "IOCPNetwork/IOCPNetwork/NetworkTypes.h"

#include <atomic> // for std::atomic
#include <new> // for std::bad_alloc

namespace HoloLink
{
	inline HRESULT ToStartHResult(IOCPNetwork::StartResult result) noexcept
	{
		// IOCP 시작 실패를 Runtime 공통 HRESULT 형식으로 변환한다.
		if (result.nativeError != 0)
		{
			return HRESULT_FROM_WIN32(result.nativeError);
		}

		switch (result.error)
		{
		case IOCPNetwork::StartError::None:

			return S_OK;

		case IOCPNetwork::StartError::InvalidOptions:

			return E_INVALIDARG;

		case IOCPNetwork::StartError::AlreadyRunning:
		case IOCPNetwork::StartError::Busy:

			return HRESULT_FROM_WIN32(ERROR_BUSY);

		case IOCPNetwork::StartError::NoMemory:

			return E_OUTOFMEMORY;

		case IOCPNetwork::StartError::WinsockInitializationFailed:
		case IOCPNetwork::StartError::ResourceInitializationFailed:
		case IOCPNetwork::StartError::WorkerStartFailed:
		case IOCPNetwork::StartError::TransportStartFailed:

			return E_FAIL;

		default:

			return E_FAIL;
		}
	}

	inline bool StoreFirstError(std::atomic<HoloLinkErrorInfo>& target, HoloLinkErrorInfo error) noexcept
	{
		HoloLinkErrorInfo expected{};

		return FAILED(error.result) && target.compare_exchange_strong(expected, error);
	}

	template <typename Action>
	HRESULT TrySessionAction(Action&& action) noexcept
	{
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

	// 접수된 프레임만 반환 콜백이 책임진다. 거부되면 제출자가 사용권을 회수한다.
	template <typename Submit, typename Reclaim>
	HRESULT SubmitViewerFrame(Submit submit, Reclaim reclaim) noexcept
	{
		const HRESULT result = TrySessionAction(submit);

		if (result == S_OK)
		{
			return S_OK;
		}

		if (!reclaim())
		{
			return E_UNEXPECTED;
		}

		return FAILED(result) ? result : E_UNEXPECTED;
	}
}
