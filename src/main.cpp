#include "app/Application.h"

#include <Windows.h>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    codex::Application app(instance);
    return app.Run(showCommand);
}
