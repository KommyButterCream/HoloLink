# Third-party notices

HoloLink 자체 코드에는 [MIT 라이선스](LICENSE.txt)가 적용됩니다. 별도 모듈과 외부 구성 요소에는 각 제공자의 조건이 적용됩니다.
바이너리를 배포할 때는 두 고지 파일을 함께 제공하고, 실제 포함한 SDK 및 런타임 버전의 재배포 조건을 확인하세요.

HoloLink's [MIT license](LICENSE.txt) covers its own code. Separate modules and vendor components retain their respective terms.
Keep both files with binary distributions and review the terms for the versions shipped.

## Native modules

Core, D3D11Engine, D3D11DuplicateEngine, D3D11ImageView, IOCPNetwork and NvCodec are built from separate repositories.
All six share the [MIT license](LICENSE.txt) and the following copyright notice.

```text
Copyright (c) 2026 RYLYNN
```

Vendor files within these modules retain their own terms.

## NVIDIA Video Codec SDK

NvCodec uses `nvEncodeAPI.h`, `nvcuvid.h` and `cuviddec.h`. Each header carries the following notice.

```text
/*
 * This copyright notice applies to this header file only:
 *
 * Copyright (c) 2010-2024 NVIDIA Corporation
 *
 * Permission is hereby granted, free of charge, to any person
 * obtaining a copy of this software and associated documentation
 * files (the "Software"), to deal in the Software without
 * restriction, including without limitation the rights to use,
 * copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the software, and to permit persons to whom the
 * software is furnished to do so, subject to the following
 * conditions:
 *
 * The above copyright notice and this permission notice shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
 * OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
 * HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
 * WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 */
```

For other SDK materials, consult the [NVIDIA Video Codec SDK License Agreement](https://developer.nvidia.com/nvidia-video-codec-sdk-license-agreement).
Review any H.264 patent licensing requirements for the intended use and distribution separately.

## NVIDIA CUDA Runtime

NvCodec links the CUDA runtime statically through `cudart_static.lib`. Distributing NvCodec.dll therefore includes CUDA runtime code.
The [CUDA 12.8.1 EULA](https://docs.nvidia.com/cuda/archive/12.8.1/pdf/EULA.pdf) lists the Windows static runtime in the CUDA supplement.
Follow the SDK distribution requirements in section 1.1.2, including compatible distribution terms and protection of NVIDIA's rights.
If distributing modified CUDA samples or derivative works of those samples, include the sample notice specified there.

## Microsoft components

The standard Windows build uses .NET 10 Desktop Runtime (WPF) installed on the target PC and Windows APIs including Direct3D 11 and DXGI.
The Windows .NET application host and any bundled runtime files are subject to the applicable Microsoft terms.

- [.NET licensing information](https://github.com/dotnet/core/blob/main/license-information.md) and [.NET Library license](https://dotnet.microsoft.com/en-us/dotnet_library_license.htm) — review distribution requirements for the application host and any runtime files shipped. For self-contained packages, retain the matching runtime license and third-party notices.
- [Visual C++ redistribution](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files/) — if bundling runtime files, use redistributable components permitted by the applicable Visual Studio license.

These notices do not replace vendor agreements or any required end-user terms.
