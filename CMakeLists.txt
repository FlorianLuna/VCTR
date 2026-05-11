cmake_minimum_required(VERSION 3.24)

project(CodexRenderer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(CodexRenderer WIN32
    src/main.cpp
    src/assets/GltfLoader.cpp
    src/assets/GltfLoader.h
    src/assets/StaticMeshAsset.h
    src/app/Application.cpp
    src/app/Application.h
    src/platform/Win32Window.cpp
    src/platform/Win32Window.h
    src/rhi/RhiDevice.cpp
    src/rhi/RhiDevice.h
    src/rhi/RhiSwapchain.h
    src/rhi/RhiTypes.h
    src/rhi/d3d12/D3D12Device.cpp
    src/rhi/d3d12/D3D12Device.h
    src/rhi/d3d12/D3D12Swapchain.cpp
    src/rhi/d3d12/D3D12Swapchain.h
    third_party/imgui/imgui.cpp
    third_party/imgui/imgui.h
    third_party/imgui/imgui_draw.cpp
    third_party/imgui/imgui_tables.cpp
    third_party/imgui/imgui_widgets.cpp
    third_party/imgui/backends/imgui_impl_dx12.cpp
    third_party/imgui/backends/imgui_impl_dx12.h
    third_party/imgui/backends/imgui_impl_win32.cpp
    third_party/imgui/backends/imgui_impl_win32.h
    shaders/Triangle.hlsl
)

set_source_files_properties(shaders/Triangle.hlsl PROPERTIES
    HEADER_FILE_ONLY ON
)

target_compile_definitions(CodexRenderer PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

target_include_directories(CodexRenderer PRIVATE
    src
    third_party/cgltf
    third_party/imgui
    third_party/imgui/backends
)

target_link_libraries(CodexRenderer PRIVATE
	d3d12
	d3dcompiler
	dxgi
	dxguid
	ole32
	windowscodecs
)

if(MSVC)
    target_compile_options(CodexRenderer PRIVATE
        /W4
        /permissive-
        /Zc:preprocessor
    )
endif()

set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT CodexRenderer)

set_target_properties(CodexRenderer PROPERTIES
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
)
