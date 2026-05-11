# VCTR

Vibe-coded toy renderer.

A small D3D12 renderer experiment with a deliberately thin RHI layer planned for future Vulkan support.

## Current Milestone

Milestone 7: embedded glTF base-color texture loading for the sample mesh.

## Sample Assets

`assets/Duck/Duck.glb` is from the Khronos glTF Sample Models repository.

## Building

Open this folder in Visual Studio 2022 and select the `x64-debug` CMake preset, or build from a Developer PowerShell:

```powershell
cmake --preset x64-debug
cmake --build --preset x64-debug
```

## Roadmap

1. Win32 window and app loop
2. D3D12-backed RHI skeleton
3. Swapchain and clear-screen frame
4. ImGui overlay
5. Basic geometry
6. glTF loading
7. Deferred shading
8. Direct-light PBR
