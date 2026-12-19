#pragma once

#include "D3D11Engine/Device/D3D11Device.h"

#include <dxgi.h>
#include <wrl/client.h>

namespace HoloLink
{
	[[nodiscard]] HRESULT GetSessionAdapter(Microsoft::WRL::ComPtr<IDXGIAdapter1>& adapter) noexcept;

	// 어댑터를 지정하지 않으면 디스플레이 목록과 같은 첫 번째 GPU를 사용한다.
	[[nodiscard]] HRESULT InitializeSessionDevice(
	    D3D11Engine::D3D11Device& device,
	    IDXGIAdapter* adapter = nullptr) noexcept;

	// 장치와 게이트를 빌린 모듈의 작업과 콜백이 모두 끝난 후 호출한다.
	void ShutdownSessionDevice(D3D11Engine::D3D11Device& device) noexcept;
}
