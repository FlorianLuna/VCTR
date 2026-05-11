#include "app/Application.h"

#include <Windows.h>
#include <shellapi.h>

namespace
{
codex::ApplicationOptions ParseOptions()
{
	codex::ApplicationOptions options{};

	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	if (argv == nullptr)
	{
		return options;
	}

	for (int index = 1; index < argc; ++index)
	{
		if (wcscmp(argv[index], L"--d3d12-debug") == 0)
		{
			options.enableD3D12DebugLayer = true;
		}
		else if (wcscmp(argv[index], L"--vulkan-validation") == 0)
		{
			options.enableVulkanValidationLayer = true;
		}
		else if (wcscmp(argv[index], L"--backend=vulkan") == 0)
		{
			options.initialBackend = codex::rhi::Backend::Vulkan;
		}
		else if (wcscmp(argv[index], L"--backend=d3d12") == 0)
		{
			options.initialBackend = codex::rhi::Backend::D3D12;
		}
	}

	LocalFree(argv);
	return options;
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
	codex::Application app(instance, ParseOptions());
	return app.Run(showCommand);
}
