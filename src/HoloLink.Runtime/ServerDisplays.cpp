#include "ServerSession.h"

#include <dxgi1_2.h> // for CreateDXGIFactory1, IDXGIFactory1, IDXGIAdapter1, IDXGIOutput
#include <wrl/client.h> // for Microsoft::WRL::ComPtr

#include <algorithm> // for std::copy, std::copy_n
#include <bit>       // for std::bit_cast
#include <cstdint>   // for std::uint32_t, std::uint64_t
#include <cwchar>    // for std::wcsncmp
#include <vector>    // for std::vector

#pragma comment(lib, "Dxgi.lib")

namespace HoloLink
{
    namespace
    {
        HRESULT ReadDisplay(const DXGI_OUTPUT_DESC& output, HoloLinkDisplayInfo& display) noexcept
        {
            // 연결되지 않은 출력은 제외하되 실제 DXGI 인덱스는 유지한다.
            if (!output.AttachedToDesktop || !output.Monitor)
            {
                return S_FALSE;
            }

            MONITORINFO info{};
            info.cbSize = sizeof(info);
            if (!GetMonitorInfoW(output.Monitor, &info))
            {
                return DXGI_ERROR_ACCESS_LOST;
            }

            const auto& rect = output.DesktopCoordinates;
            if (rect.right <= rect.left || rect.bottom <= rect.top)
            {
                return S_FALSE;
            }

            display.monitor = output.Monitor;
            display.left = rect.left;
            display.top = rect.top;
            display.width = static_cast<std::uint32_t>(rect.right - rect.left);
            display.height = static_cast<std::uint32_t>(rect.bottom - rect.top);
            display.isPrimary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0 ? 1U : 0U;
            std::copy_n(output.DeviceName, CCHDEVICENAME, display.deviceName);

            switch (output.Rotation)
            {
            case DXGI_MODE_ROTATION_IDENTITY:
                display.rotationDegrees = 0;
                break;
            case DXGI_MODE_ROTATION_ROTATE90:
                display.rotationDegrees = 90;
                break;
            case DXGI_MODE_ROTATION_ROTATE180:
                display.rotationDegrees = 180;
                break;
            case DXGI_MODE_ROTATION_ROTATE270:
                display.rotationDegrees = 270;
                break;
            default:
                return S_FALSE;
            }

            return S_OK;
        }
    }

    HRESULT ServerSession::GetDisplays(
        HoloLinkDisplayInfo* displays,
        std::uint32_t capacity,
        std::uint32_t& count) const
    {
        // D3D11RenderEngine과 동일한 첫 어댑터를 사용하되 목록 조회용 D3D 장치는 만들지 않는다.
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
        HRESULT result = CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()));
        if (FAILED(result))
        {
            return result;
        }

        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        result = factory->EnumAdapters1(0, adapter.GetAddressOf());
        if (FAILED(result))
        {
            return result;
        }

        DXGI_ADAPTER_DESC description{};
        result = adapter->GetDesc(&description);
        if (FAILED(result))
        {
            return result;
        }

        std::vector<HoloLinkDisplayInfo> items;
        for (std::uint32_t index = 0; ; ++index)
        {
            Microsoft::WRL::ComPtr<IDXGIOutput> output;
            result = adapter->EnumOutputs(index, output.GetAddressOf());
            if (result == DXGI_ERROR_NOT_FOUND)
            {
                break;
            }
            if (FAILED(result))
            {
                return result;
            }

            DXGI_OUTPUT_DESC outputDesc{};
            result = output->GetDesc(&outputDesc);
            if (FAILED(result))
            {
                return result;
            }

            HoloLinkDisplayInfo display{};
            result = ReadDisplay(outputDesc, display);
            if (FAILED(result))
            {
                return result;
            }
            if (result == S_FALSE)
            {
                continue;
            }

            display.adapterLuid = std::bit_cast<std::uint64_t>(description.AdapterLuid);
            display.outputIndex = index;
            items.push_back(display);
        }

        // 두 번의 호출 사이에 모니터가 늘어났다면 부분 목록을 넘기지 않고 재조회를 요청한다.
        count = static_cast<std::uint32_t>(items.size());
        if (!displays)
        {
            return S_OK;
        }
        if (capacity < count)
        {
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        }

        std::copy(items.begin(), items.end(), displays);

        return S_OK;
    }

    HRESULT ServerSession::CheckSelectedDisplay(const CaptureRun& run)
    {
        // 실제 복제 대상과 UI 선택이 달라졌다면 첫 프레임을 발행하기 전에 중단한다.
        DXGI_ADAPTER_DESC adapter{};
        const HRESULT result = GetAdapterDescription(run.captureEngine, adapter);
        if (FAILED(result))
        {
            return result;
        }

        DXGI_OUTPUT_DESC output{};
        const auto& selected = run.display;
        if (!run.capture.GetOutputDescription(output) ||
            !output.AttachedToDesktop || output.Rotation != DXGI_MODE_ROTATION_IDENTITY ||
            std::bit_cast<std::uint64_t>(adapter.AdapterLuid) != selected.adapterLuid ||
            output.Monitor != selected.monitor ||
            std::wcsncmp(output.DeviceName, selected.deviceName, CCHDEVICENAME) != 0 ||
            run.capture.GetOutputWidth() != selected.width ||
            run.capture.GetOutputHeight() != selected.height)
        {
            return DXGI_ERROR_ACCESS_LOST;
        }

        return S_OK;
    }
}
