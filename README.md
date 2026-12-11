# HoloLink

WPF MVVM과 C++20 기반 GPU 가속·IOCP 네트워킹을 결합한 다중 클라이언트 데스크톱 화면 공유 애플리케이션.

## 개발 상태

- 1단계: 솔루션 및 프로젝트 구성 중
- 빌드 환경과 DLL 연동은 구성 예정
- 실제 화면 공유 기능은 아직 연결하지 않음

## 주요 기능 목표

- 데스크톱 캡처 및 H.264 인코딩
- 여러 클라이언트로 실시간 화면 송출
- 수신 영상 디코딩 및 GPU 렌더링
- Mica UI, 다크·화이트 테마, 화면 맞춤·전체화면

## 프로젝트 구성

| 프로젝트 | 역할 |
|---|---|
| HoloLink.Server | 서버 WPF 앱 |
| HoloLink.Client | 클라이언트 WPF 앱 |
| HoloLink.Presentation | 공통 테마·컨트롤·영상 호스트 |
| HoloLink.Managed | 네이티브 API 연동·서비스 래퍼 |
| HaloLink.Runtime | C++ 서비스 DLL — HoloLink.Runtime으로 이름 정리 예정 |

## 개발 환경

- Windows x64
- Visual Studio 2026
- .NET 10 / WPF / MVVM
- C++20 / MSVC v145
- NVIDIA GPU 및 CUDA 환경: NVCodec 빌드 기준 적용 예정

## 사용하는 모듈

- Core / D3D11Engine 및 관련 인터페이스
- D3D11DuplicateEngine
- NVCodec
- D3D11ImageView
- IOCPNetwork

## 빌드 및 실행

- 솔루션: `HoloLink.slnx`
- 실행 프로젝트: `HoloLink.Server`, `HoloLink.Client`
- x64 구성·모듈 참조·DLL 배포: 1-B 이후 설정 예정

## 로컬 검증

- 테스트 포함 솔루션: `HoloLink.Local.slnx`
- `HoloLink.NativeTests`, `tests/`, 빌드 결과물은 Git 제외
