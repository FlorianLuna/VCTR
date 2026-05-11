cmake_minimum_required(VERSION 3.24)

project(VCTR LANGUAGES CXX)

find_package(Vulkan REQUIRED)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(VCTR_VULKAN_SHADER_SOURCES
	shaders/Triangle.vert
	shaders/Triangle.frag
)

foreach(shader_source IN LISTS VCTR_VULKAN_SHADER_SOURCES)
	get_filename_component(shader_name "${shader_source}" NAME)
	set(shader_output "${CMAKE_CURRENT_BINARY_DIR}/shaders/${shader_name}.spv")
	add_custom_command(
		OUTPUT "${shader_output}"
		COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
		COMMAND Vulkan::glslc "${CMAKE_CURRENT_SOURCE_DIR}/${shader_source}" -o "${shader_output}"
		DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${shader_source}"
		VERBATIM
	)
	list(APPEND VCTR_VULKAN_SHADER_OUTPUTS "${shader_output}")
endforeach()

add_custom_target(VCTRShaders DEPENDS ${VCTR_VULKAN_SHADER_OUTPUTS})

add_executable(VCTR WIN32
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
	src/rhi/vulkan/VulkanDevice.cpp
	src/rhi/vulkan/VulkanDevice.h
	src/rhi/vulkan/VulkanSwapchain.cpp
	src/rhi/vulkan/VulkanSwapchain.h
	third_party/imgui/imgui.cpp
	third_party/imgui/imgui.h
	third_party/imgui/imgui_draw.cpp
	third_party/imgui/imgui_tables.cpp
	third_party/imgui/imgui_widgets.cpp
	third_party/imgui/backends/imgui_impl_dx12.cpp
	third_party/imgui/backends/imgui_impl_dx12.h
	third_party/imgui/backends/imgui_impl_vulkan.cpp
	third_party/imgui/backends/imgui_impl_vulkan.h
	third_party/imgui/backends/imgui_impl_win32.cpp
	third_party/imgui/backends/imgui_impl_win32.h
	shaders/Triangle.hlsl
	shaders/Triangle.vert
	shaders/Triangle.frag
)

add_dependencies(VCTR VCTRShaders)

set_source_files_properties(shaders/Triangle.hlsl shaders/Triangle.vert shaders/Triangle.frag PROPERTIES
	HEADER_FILE_ONLY ON
)

target_compile_definitions(VCTR PRIVATE
	UNICODE
	_UNICODE
	WIN32_LEAN_AND_MEAN
	NOMINMAX
	VK_USE_PLATFORM_WIN32_KHR
	VCTR_SHADER_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders"
)

target_include_directories(VCTR PRIVATE
	src
	third_party/cgltf
	third_party/imgui
	third_party/imgui/backends
)

target_link_libraries(VCTR PRIVATE
	d3d12
	d3dcompiler
	dxgi
	dxguid
	ole32
	shell32
	Vulkan::Vulkan
	windowscodecs
)

if(MSVC)
	target_compile_options(VCTR PRIVATE
		/W4
		/permissive-
		/Zc:preprocessor
	)
endif()

set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT VCTR)

set_target_properties(VCTR PROPERTIES
	VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
)
