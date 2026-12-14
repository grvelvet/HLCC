/**
 * @file main.cpp
 * @brief Thin DLL entry point for version.dll proxy.
 */

#include <windows.h>

#include "goldsrc/engine_hooks.hpp"

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID lpvReserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        goldsrc::InitMod();
    } else if (reason == DLL_PROCESS_DETACH) {
        goldsrc::ShutdownMod(lpvReserved != nullptr);
    }
    return TRUE;
}
