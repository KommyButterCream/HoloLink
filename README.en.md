# HoloLink

[한국어](README.md) · **English**

HoloLink streams one Windows display to **up to eight clients** on the same network. Switch to full screen on a client to **control the server PC with your mouse and keyboard**. The server encodes the display once in H.264 and sends the stream to all clients. Each client decodes the video on an NVIDIA GPU.

> **Use HoloLink only on a trusted LAN.** Connected clients can send input to the server PC. HoloLink has no user authentication or transport encryption. Keep the server port off the public internet.

## Screenshots

### HoloLink Server · Screen sharing

Choose a display, target frame rate and bitrate, then preview the outgoing stream. Here the server shares a QHD display with three clients at a target of 60 fps and 40 Mbps.

![Server preview, stream settings and connection count](assets/screenshots/server.png)

### HoloLink Client · Remote display

Connect using the server address and port. The status bar shows the displayed frame rate, incoming bitrate and network round-trip time (RTT).

![Client showing a QHD stream, fit controls and live statistics](assets/screenshots/client.png)

## Features

| Area | Capabilities |
|---|---|
| Stream settings | Select a display, server IPv4 address, port, target frame rate and bitrate (4–100 Mbps) |
| Connections | View device names, addresses, connection times and RTT, and disconnect individual clients |
| Viewing | Fit the video to the window, toggle full screen (F11) or exit full screen (Esc) |
| Remote control | Forward mouse movement, clicks, drags, scrolling and keyboard input in full screen |
| Video recovery | Request a keyframe (IDR) when a client joins or frames go missing |
| Connection monitoring | Detect lost connections with heartbeats and disconnect individual clients with persistent send backlogs |
| Interface | Mica styling, dark and light themes, timestamped activity history and saved preferences |

## Getting started

1. On the server, open **Stream settings (송출 설정)** and enter the server PC’s IPv4 address and port.
2. Select the display, frame rate and bitrate. Click **Apply (설정 적용)**, then **Start sharing (공유 시작)**.
3. On the client, enter the same address and port under **Server connection (서버 연결)** and click **Connect (연결)**.
4. Once video appears, press **F11** to start remote control. Stay in windowed mode for viewing only.
5. Connect additional clients using the same address. Check **Connected devices (연결된 기기)** on the server.

For a single-PC test, use `127.0.0.1` and port `9000` as shown in the screenshots. When connecting from another PC, enter the server PC’s LAN IPv4 address in both apps.

## Using HoloLink

### Mouse and keyboard control

The connected client forwards input while its window is **active and in full screen**. If **Full screen on connection (연결 성공 시 전체화면)** is enabled, remote control becomes available as soon as video starts.

| Input | Behavior |
|---|---|
| Mouse | Move, click, double-click, drag and scroll vertically or horizontally over the video. Left, right, middle and side buttons (X1 and X2) are supported. |
| Keyboard | The client forwards key presses, releases and repeats when you hold a key. |
| F11 or Esc without modifiers | Exit full screen and keep watching in windowed mode. |
| Windows key and its shortcuts, Alt+Tab, Alt+F4 | The client PC handles these locally. |

When you exit full screen or switch to another window, the client requests release of any keys and mouse buttons it held down. Multiple clients can control the same PC, so take turns to avoid conflicting input.

### Managing connections

| Server · Connected devices | Client · Connection details |
|---|---|
| ![Stream status and RTT for three clients](assets/screenshots/server-details.png) | ![Server address, connection time and live statistics](assets/screenshots/client-details.png) |

- **Server** — Open **Connected devices (연결된 기기)** to see device names, IP addresses, ports, stream status, connection times and RTT. Click **×** at the end of a row to disconnect that client while the others continue streaming.
- **Client** — Open **Connection details (연결 정보)** to check the server address, connection time, resolution and codec. If playback stutters, compare the server’s target frame rate with the client’s displayed frame rate.
- **RTT** measures the time between sending a heartbeat and receiving its reply. It shows **—** until the first measurement. End-to-end video latency also includes capture, processing and display time.

The screenshots show three clients running on one PC. Use the port numbers to distinguish connections with identical device names and IP addresses.

### Activity history

| Server · Sharing and device events | Client · Connection and video events |
|---|---|
| ![Sharing start time and device connections](assets/screenshots/server-history.png) | ![Connection attempts and video reception](assets/screenshots/client-history.png) |

Open **Activity history (활동 기록)** in the sidebar to see the latest 200 events from the current session, newest first. Each entry shows its timestamp on the right.

- The **server** records when sharing starts and stops and when each device connects or disconnects.
- The **client** records connection attempts, the start of video reception, disconnections and errors. Compare timestamps with the server history to investigate a dropped connection.
- **Clear history (기록 지우기)** clears the current app’s history without interrupting sharing or disconnecting clients.

### Preferences

| Server · Sharing preferences | Client · Connection preferences |
|---|---|
| ![Server theme and saved stream settings](assets/screenshots/server-settings.png) | ![Saved server address and automatic full screen](assets/screenshots/client-settings.png) |

Open **Preferences (환경 설정)** at the bottom left to choose a dark or light theme, remember window size and position, or ask for confirmation when closing the app during a session.

- **Server** — Enable **Remember stream settings (마지막 송출 설정 기억)** to restore your last configuration at launch.
- **Client** — Enable **Remember server address (마지막 서버 주소 기억)** to reuse the last address. **Full screen on connection (연결 성공 시 전체화면)** switches to full screen when video starts. Press **Esc** to return to windowed mode.
- **Reset settings (설정 초기화)** restores defaults for the current app.

## Video and remote input flow

```text
Server
  DXGI Desktop Duplication → D3D11 shared texture
                              ├─ ImageView → Server preview
                              └─ Video Processor (BGRA → NV12)
                                   → NVENC (H.264) → IOCP broadcast

Client
  IOCP receive → Frame assembly → NVDEC → CUDA (NV12 → BGRA) → ImageView

Remote input
  Full-screen client → FullScreenInputRouter → Network → Server RemoteInputController → Win32 SendInput
```

WPF handles the interface and user input. The C++20 runtime manages device and session lifetimes. Video frames pass between native modules.

## Projects

| Project | Responsibilities |
|---|---|
| [HoloLink.Server](src/HoloLink.Server) | Screen sharing, stream configuration and connected devices |
| [HoloLink.Client](src/HoloLink.Client) | Server connection, video display, reception statistics and full-screen input |
| [HoloLink.Presentation](src/HoloLink.Presentation) | Shared WPF controls, themes, video host and preferences |
| [HoloLink.Managed](src/HoloLink.Managed) | Runtime calls via P/Invoke and native session management |
| [HoloLink.Runtime](src/HoloLink.Runtime) | Capture, encoding, networking, decoding, rendering and remote input delivery |

## Development environment and build

- Windows x64, Visual Studio 2026 and .NET 10 SDK
- .NET desktop development and Desktop development with C++ workloads
- C++20, MSVC v145, MSVC v143 for NVCodec and CUDA Toolkit 12.8
- NVIDIA GPU and driver supporting H.264 hardware encoding (NVENC) on the server or decoding (NVDEC) on the client

The solution references separate module projects under `../../Module`. Arrange the repository and modules as follows.

```text
Workspace/
├─ Applications/
│  └─ HoloLink/
│     └─ HoloLink.slnx
└─ Module/
   ├─ Core/
   ├─ D3D11Engine/
   ├─ D3D11DuplicateEngine/
   ├─ D3D11ImageView/
   ├─ IOCPNetwork/
   └─ NVCodec/
```

1. Open [HoloLink.slnx](HoloLink.slnx) in Visual Studio.
2. Select **x64** and build the solution in **Debug** or **Release**. The build copies the required native DLLs and PDBs to the app output folders.
3. Set `HoloLink.Server` or `HoloLink.Client` as the startup project and press **F5**.

## License

HoloLink’s own source code is distributed under the [MIT License](LICENSE.txt).
See [Third-party notices](THIRD_PARTY_NOTICES.md) for separate module licenses and binary redistribution terms.

Copyright (c) 2026 RYLYNN
