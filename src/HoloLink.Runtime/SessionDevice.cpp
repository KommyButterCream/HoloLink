#include "SessionDevice.h"

#include "D3D11Engine/Device/D3D11Device.h"

#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

#pragma comment(lib, "dxgi.lib")

namespace HoloLink
{
	HRESULT GetSessionAdapter(Microsoft::WRL::ComPtr<IDXGIAdapter1>& adapter) noexcept
	{
		Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
		const HRESULT result = CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()));

		if (FAILED(result))
		{
			return result;
		}

		return factory->EnumAdapters1(0, adapter.ReleaseAndGetAddressOf());
	}

	HRESULT InitializeSessionDevice(D3D11Engine::D3D11Device& device, IDXGIAdapter* adapter) noexcept
	{
		Microsoft::WRL::ComPtr<IDXGIAdapter1> defaultAdapter;

		if (!adapter)
		{
			const HRESULT result = GetSessionAdapter(defaultAdapter);

			if (FAILED(result))
			{
				return result;
			}

			adapter = defaultAdapter.Get();
		}

		D3D11Engine::D3D11DeviceConfig config{};
		config.m_adapter = adapter;
		config.m_maxFeatureLevel = D3D_FEATURE_LEVEL_11_1;
		config.m_contextAccess = D3D11Engine::ContextAccess::Serialized;

		return device.Initialize(config);
	}

	void ShutdownSessionDevice(D3D11Engine::D3D11Device& device) noexcept
	{
		// 초기화 도중 중단된 세션도 같은 종료 경로를 사용한다.
		if (auto* context = device.GetImmediateContext())
		{
			context->ClearState();
		}

		device.Shutdown();
	}
}
