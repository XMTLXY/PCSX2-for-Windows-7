# PCSX2 for Windows 7

**PCSX2 v2.9.241** patched to run natively on **Windows 7 SP1 x64**. No VxKex needed.

The official PCSX2 builds require Windows 10 or later. This fork patches the memory management, graphics factory and path APIs that block it from running on Windows 7.

**[Join the Discord](https://discord.gg/6FQtHUmU57)** for help, testing and discussion.

> **Unofficial.** This is a personal fork and is not affiliated with or endorsed by the PCSX2 team. See the original project at [PCSX2/pcsx2](https://github.com/PCSX2/pcsx2).

---

## Download

Grab the latest release from the **[Releases](../../releases)** page.

| File | What it is |
|---|---|
| `pcsx2-v2.9.241-windows-x64-Qt-win7.zip` | Portable build — extract anywhere and run `pcsx2-qt.exe` |

Drop your PS2 BIOS into the `bios\` folder inside the extracted zip before launching.

> The files are not code-signed, so Windows SmartScreen or your antivirus may flag them. This is normal for unsigned open-source builds.

---

## Tested

| Hardware | Result |
|---|---|
| Intel i7-14700HX, RTX 4060 Laptop, Windows 7 SP1 x64 | BIOS loads, games boot, save states work |

Vulkan is the recommended renderer. DX11 should work on Windows 7. DX12 requires [WDDM2Win7](https://github.com/nalexandru/api-ms-win-core-path-HACK) or similar. OpenGL works as a fallback.

---

## Setup

1. Extract `pcsx2-v2.9.241-windows-x64-Qt-win7.zip` to any folder.
2. Drop your PS2 BIOS file into the `bios\` folder.
3. Run `pcsx2-qt.exe`.
4. In Settings → Graphics, set the renderer to **Vulkan** (or OpenGL if Vulkan doesn't work with your GPU).
5. Add your games folder in the game list.

The build is fully portable — all settings, saves and logs stay inside the folder.

---

## What works

- BIOS, game boot, in-game — tested
- Save states (F1 save, F3 load) — tested
- Pause — tested
- Vulkan and OpenGL renderers
- SDL3 controller input (DInput does not initialise on Windows 7, use SDL3)
- RetroAchievements
- Video capture (lossless FFV1 / AAC / FLAC)

## Known limitations

- **DX11** — should work (DX11 is natively supported on Windows 7). Not heavily tested; use Vulkan if you run into issues.
- **DX12** — requires WDDM2Win7 installed. On a stock Win7 install with no `d3d12.dll` present, DX12 will not appear as an option (detected automatically at runtime).
- **Fastmem is off** — Windows 7 can only map memory at 64 KB granularity; PCSX2 needs 4 KB. Fastmem is automatically disabled. Games still run but CPU-heavy titles may be slower than on Windows 10.
- **No H.264 video capture** — FFmpeg was built without x264. Lossless FFV1 works fine.
- **No auto-updater / updater.exe removed** — the official updater would download and install a Windows 10-only build straight over this one, breaking it on Windows 7. The UI check that triggers updates is disabled, and `updater.exe` is not included in the release zip.

---

## Requirements

- Windows 7 SP1, 64-bit
- A BIOS dump from a legitimately-owned PS2 console ([how to get one](https://pcsx2.net/docs/setup/bios/))
- A Vulkan-capable GPU with a driver that works on Windows 7 (most AMD and NVIDIA cards with older drivers)

No Visual C++ redistributable or other runtime is needed — everything is bundled in the zip.

---

## How it works

The official PCSX2 build uses three Windows APIs that do not exist on Windows 7:

- **`VirtualAlloc2` / `MapViewOfFile3` / `UnmapViewOfFile2`** (placeholder memory, Windows 10 1803+) — used for the PS2's main memory and GS wrapped memory. This fork probes for the real API at startup, then falls back to `MapViewOfFileEx` with 64 KB-aligned free-range tracking on Windows 7.
- **`IDXGIFactory5`** (Windows 10 DirectX factory) — used for renderer selection. This fork resolves `CreateDXGIFactory2` at run time and falls back to `CreateDXGIFactory1`, then returns Vulkan or OpenGL as the preferred renderer when D3D12 is not available.
- **`PathCchCanonicalizeEx` / `PathCchSkipRoot`** (Windows 8+ path API) — this fork loads them from `api-ms-win-core-path-l1-1-0.dll` at run time and provides fallback implementations for Windows 7.

Additionally, `WinHttpOpen` is called with `WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY`, which is Windows 8.1+ only. This fork falls back to `WINHTTP_ACCESS_TYPE_DEFAULT_PROXY` so RetroAchievements works.

---

## Building from source

See [`CLAUDE.md`](CLAUDE.md) in this repo for the full build guide, toolchain setup and a description of every changed file.

The short version: portable MSVC 14.44, CMake, Ninja and Python are all in `tools\`. Run `win7-port\build-deps.bat` once to build the dependencies, then `win7-port\build-pcsx2.bat` to build PCSX2. Everything runs on Windows 7 without any system-wide installs.

---

## Credits

- **Windows 7 port:** vibecoded by [XMTLXY](https://github.com/XMTLXY)
- **AI used:** [Claude Code](https://claude.com/claude-code)
- **PCSX2:** the [PCSX2 team](https://github.com/PCSX2/pcsx2) and contributors (GPL-3.0)
- **Qt 6.12.1 Win7 patches:** [desktop-app/qt6_windows7_patches](https://github.com/desktop-app/qt6_windows7_patches)
- **Portable MSVC script:** [mmozeiko/portable-msvc](https://github.com/mmozeiko/portable-msvc)
