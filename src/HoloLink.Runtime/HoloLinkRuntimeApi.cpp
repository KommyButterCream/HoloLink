#include "HoloLinkRuntimeApi.h"

extern "C" HOLOLINK_RUNTIME_API std::uint32_t __cdecl
HoloLink_GetAbiVersion() noexcept
{
    // 호환되지 않는 공개 ABI 변경 시 버전을 올린다.
    return 1U;
}
