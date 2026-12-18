# PCSX2 Windows 7 Port

PCSX2 v2.9.241 (nightly) ported to run natively on Windows 7 SP1 x64.
Built December 2026. All tooling is portable inside `tools\`.

---

## Status

Working. Tested on Windows 7 SP1 (7601) with an Intel i7-14700HX and RTX 4060.

- BIOS loads, games boot, save/load states work, pause works
- Renderer: **Vulkan** (recommended) or OpenGL. DX11/DX12 unavailable on Win7.
- Fastmem: automatically disabled on Win7 (64 KB allocation granularity limit)
- RetroAchievements: works (HTTP downloader fixed for Win7 WinHTTP)
- Video capture: lossless (FFV1/AAC/FLAC). H.264 not included.
- Auto-updater: disabled (would replace with a Windows 10-only build)

---

## Project Layout

```
PCSX2 Port Win 7\
  tools\                   Portable toolchain (MSVC, CMake, Ninja, Python, NASM, Git, 7-Zip)
    env.bat                Sets up PATH and compiler environment
    run-native.ps1         Launches a command via WMI outside VxKex
    check-win7-imports.ps1 Checks PE import tables against real Win7 System32 exports
    setup-tools.ps1        Re-creates the tools folder from scratch if needed
  win7-port\
    build-deps.bat         Builds all PCSX2 dependencies (Qt 6.12.1, SDL3, FFmpeg, etc.)
    build-pcsx2.bat        Builds PCSX2 itself. Pass "lto" for a release-optimised build.
    watch-log.ps1          Tails a log file while a detached build runs
    qt6_windows7_patches\  Win7 patches for Qt 6.12.1 (from desktop-app/qt6_windows7_patches)
    0001-Windows-7-port-*.patch  Exported git patch of all PCSX2 source changes
  deps\                    Built dependency libraries (Qt, SDL3, FFmpeg, etc.)
  deps-build\              Downloaded source archives and intermediate build trees (regenerable)
  pcsx2-src\               PCSX2 v2.9.241 source (git clone --depth=1 --branch v2.9.241).
                             Win7 patches applied in working tree (commit when ready).
                             Old nightly untagged source preserved in pcsx2-src-nightly-backup\.
                             Old v2.8.2 source preserved in pcsx2-src-v282-backup\.
  pcsx2-build\             CMake build tree for v2.9.241 (regenerable)
  pcsx2-src-nightly-backup\ Old nightly-based source (untagged, pre v2.9.241 rebase)
  pcsx2-src-v282-backup\   Old v2.8.2 stable source
  pcsx2-build-nightly-backup\ Old nightly build tree
  LATEST PCSX2\            Original pcsx2-master.zip snapshot
  Useful Stuff\            Reference: last wx build, RPCS3 Win7 Qt6 DLLs, old Qt6.8 port
```

The emulator lives in `pcsx2-src\bin\`. It is fully portable -- portable.ini is present so
all settings, saves and logs stay inside that folder.

---

## How to Rebuild

**Prerequisites:** Windows 7 SP1 x64, all tools in `tools\` already present.

> IMPORTANT on a genuine Win7 host: VxKex injects into every child process launched from VS Code
> or Explorer, which breaks MSYS tools. Run long builds via WMI to get a clean Win7 environment:
>
>     $wmi = [wmiclass]'Win32_Process'
>     $wmi.Create("cmd.exe /s /c `"`"C:\path\to\build.bat`" > build.log 2>&1`"", "C:\path\to\project")
>
> Monitor with win7-port\watch-log.ps1.

### Rebuild dependencies (only needed if deps\ is missing or outdated)

    win7-port\build-deps.bat

Takes 2-3 hours. Downloads all source archives, applies Win7 patches, builds everything.
Downloaded archives are cached in deps-build\_downloads\.

### Rebuild PCSX2

    win7-port\build-pcsx2.bat          # fast incremental build
    win7-port\build-pcsx2.bat lto      # release build with link-time optimisation (~35 min)

Output goes to pcsx2-src\bin\.

### Re-apply the Win7 patch to a newer PCSX2 snapshot

1. Replace pcsx2-src\ with the new source (keep .git\).
2. git apply win7-port\0001-Windows-7-port-*.patch
3. Resolve any conflicts, then rebuild.

---

## What Was Changed in PCSX2

Changes are applied (not committed) on top of the v2.9.241 base commit (65c48e4).
Exported patch: win7-port\0001-Windows-7-port-run-time-resolution-of-Win8-10-APIs-w.patch
Note: WinHTTP fix (HTTPDownloaderWinHTTP.cpp) was applied manually — it is not in the patch file.

### New files

  common/Windows/Win7Compat.h    -- Win7Compat namespace: placeholder API struct, PathCch wrappers
  common/Windows/Win7Compat.cpp  -- Loads api-ms-win-core-path-l1-1-0.dll at run time;
                                    fallback PathCchCanonicalizeEx and PathCchSkipRoot for Win7

### Memory mapping  (common/Windows/WinHostSys.cpp, common/HostSys.h)

- ProbePlaceholderAPI() -- probes VirtualAlloc2/MapViewOfFile3/UnmapViewOfFile2; caches result.
- SharedMemoryMappingArea::SupportsPageGranularMapping() -- true only if probe succeeded.
- Create -- placeholder API when available; plain VirtualAlloc reserve with m_legacy=true on Win7.
- Map/Unmap -- API pointers on Win10, MapLegacy/UnmapLegacy on Win7.
- MapLegacy -- releases free-range reservation, maps with MapViewOfFileEx/VirtualAlloc at fixed
  address, re-reserves the remainders. Requires 64 KB alignment.
- UnmapLegacy -- merges neighbouring free ranges back into one reservation.

### GS wrapped memory  (pcsx2/GS/GS.cpp)

- GSAllocateWrappedMemoryLegacy -- allocates the GS mirrored region using MapViewOfFileEx,
  retrying up to 8 times on failure.
- GSFreeWrappedMemory -- legacy branch using UnmapViewOfFile.

### Fastmem  (pcsx2/Config.h, pcsx2/Pcsx2Config.cpp, pcsx2/VMManager.cpp)

- HostSupportsFastmem() returns SharedMemoryMappingArea::SupportsPageGranularMapping().
- CHECK_FASTMEM macro calls HostSupportsFastmem(), so fastmem is automatically off on Win7.

### DirectX  (pcsx2/GS/Renderers/DX11/D3D.cpp/.h, pcsx2/GS/Renderers/DX12/GSDevice12.cpp)

- D3D::CreateFactory -- resolves CreateDXGIFactory2 at run time; falls back to
  CreateDXGIFactory1 + QueryInterface(IDXGIFactory5).
- D3D::IsD3D12Available() -- checks for d3d12.dll and D3D12CreateDevice at run time.
- D3D::GetPreferredRenderer -- returns Vulkan or OpenGL when D3D12 unavailable.
- d3d12.dll is delay-loaded (/DELAYLOAD) so its absence is not fatal.

### Path functions  (common/FileSystem.cpp, pcsx2/DEV9/ATA/ATA_State.cpp)

- PathCchCanonicalizeEx / PathCchSkipRoot replaced with Win7Compat:: wrappers.

### Build  (common/CMakeLists.txt, pcsx2/CMakeLists.txt)

- Removed pathcch.lib, OneCore.lib. Added delayimp.lib.
- Added /DELAYLOAD:d3d12.dll link option.
- Win7Compat.cpp added to the common target.

### Other

- common/Windows/WinMisc.cpp -- GetOSVersionString identifies Win7/Win8/Win8.1 correctly.
- pcsx2-qt/AutoUpdaterDialog.cpp -- isSupported() returns false on Win32.
- common/HTTPDownloaderWinHTTP.cpp -- WinHttpOpen falls back to DEFAULT_PROXY on Win7
  (AUTOMATIC_PROXY is Win8.1+ and causes error 87 / crash on RetroAchievements open).

---

## Dependency Versions

  Qt            6.12.1    All 22 desktop-app/qt6_windows7_patches applied
  SDL3          3.2.14
  FFmpeg        9.0.1     Reduced: FFV1, QTrle, AAC, FLAC, AVI, MKV, MOV, MP3, MP4, WAV
  freetype      2.13.3
  harfbuzz      10.4.0
  libpng        1.6.47
  libjpeg       9f
  libwebp       1.5.0
  zlib          1.3.1
  zstd          1.5.7
  lz4           1.10.0
  kddockwidgets 2.3.0
  rapidyaml     0.12.1
  shaderc       2024.4

---

## Known Limitations

- No DX11/DX12 -- both require IDXGIFactory5 (Windows 10 only). Use Vulkan or OpenGL.
- Fastmem off -- Win7 maps at 64 KB granularity; PCSX2 needs 4 KB. Auto-disabled.
- No H.264 capture -- FFmpeg built without x264. Lossless FFV1 works.
- No auto-updater -- disabled to prevent replacing the Win7 build with an official Win10 build.
- NVIDIA driver instability -- modern drivers (560+) not officially Win7-compatible.
  The kernel component can crash win32k.sys. This is a driver issue, not a PCSX2 issue.

---

## Host Quirks (Win7 build machine)

- PowerShell 2.0: no -in, no -Directory, no Out-File -NoNewline. Harness emits
  -NoNewline errors constantly; they are noise, not real errors.
- VxKex injects kxbase.dll into every child process, faking Win10 APIs. Use
  run-native.ps1 (WMI launch) for MSYS tools and honest Win7 tests.
- Batch files must have CRLF line endings -- LF causes call :label / goto to misfire.