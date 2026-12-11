#pragma once

#include <cstdint> // for std::uint32_t

#ifdef HOLOLINK_RUNTIME_EXPORTS
#define HOLOLINK_RUNTIME_API __declspec(dllexport)
#else
#define HOLOLINK_RUNTIME_API __declspec(dllimport)
#endif

// 관리 래퍼와 네이티브 DLL의 호출 규약이 일치하는지 확인한다.
extern "C" HOLOLINK_RUNTIME_API std::uint32_t __cdecl
HoloLink_GetAbiVersion() noexcept;
