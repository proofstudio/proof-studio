// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "NativeWindowFacts.h"

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace daw::app::windows
{

#if JUCE_WINDOWS
namespace
{

juce::String processNameOf(HWND window)
{
    DWORD id = 0;
    GetWindowThreadProcessId(window, &id);
    juce::String name;
    if (auto* process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id); process != nullptr)
    {
        wchar_t path[MAX_PATH]{};
        auto size = static_cast<DWORD>(std::size(path));
        if (QueryFullProcessImageNameW(process, 0, path, &size) != 0)
            name = juce::File(juce::String(path)).getFileName();
        CloseHandle(process);
    }
    return name;
}

struct Search
{
    HWND main{};
    DWORD ours{};
    HWND found{};
};

BOOL CALLBACK visit(HWND window, LPARAM data)
{
    auto& search = *reinterpret_cast<Search*>(data);
    DWORD id = 0;
    GetWindowThreadProcessId(window, &id);
    if (id != search.ours && IsWindowVisible(window) != 0 && GetWindow(window, GW_OWNER) == search.main)
    {
        search.found = window;
        return FALSE;
    }
    return TRUE;
}

struct Inside
{
    HWND top{};
    RECT outer{};
    bool found{false};
};

BOOL CALLBACK visitChild(HWND child, LPARAM data)
{
    auto& inside = *reinterpret_cast<Inside*>(data);
    RECT area{};
    if (GetParent(child) != inside.top && IsWindowVisible(child) != 0 && GetWindowRect(child, &area) != 0 &&
        area.right > area.left && area.bottom > area.top && area.top > inside.outer.top)
    {
        inside.found = true;
        return FALSE;
    }
    return TRUE;
}

} // namespace

NativeFacts nativeFacts(void* window, void* main)
{
    NativeFacts facts;
    auto* handle = static_cast<HWND>(window);
    if (handle == nullptr || IsWindow(handle) == 0)
        return facts;
    facts.exists = true;
    const auto extended = static_cast<DWORD>(GetWindowLongPtrW(handle, GWL_EXSTYLE));
    const auto owner = GetWindow(handle, GW_OWNER);
    facts.inTaskbar =
        (extended & WS_EX_APPWINDOW) != 0 || ((extended & WS_EX_TOOLWINDOW) == 0 && owner == nullptr);
    facts.ownedByMain = owner != nullptr && owner == static_cast<HWND>(main);
    RECT outer{};
    RECT inner{};
    GetWindowRect(handle, &outer);
    GetClientRect(handle, &inner);
    facts.systemFrame = inner.right - inner.left < outer.right - outer.left ||
                        inner.bottom - inner.top < outer.bottom - outer.top;
    facts.visible = IsWindowVisible(handle) != 0;
    Inside inside{handle, outer, false};
    EnumChildWindows(handle, visitChild, reinterpret_cast<LPARAM>(&inside));
    facts.holdsPlugin = inside.found;
    facts.process = processNameOf(handle);
    return facts;
}

void* ownedByAnotherProcess(void* main)
{
    Search search{static_cast<HWND>(main), GetCurrentProcessId(), nullptr};
    EnumWindows(visit, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

bool isVisible(void* window)
{
    return window != nullptr && IsWindowVisible(static_cast<HWND>(window)) != 0;
}

void minimise(void* window)
{
    ShowWindow(static_cast<HWND>(window), SW_MINIMIZE);
}

void restore(void* window)
{
    ShowWindow(static_cast<HWND>(window), SW_RESTORE);
}

bool machineHasBattery()
{
    // BatteryFlag: 128 is « no system battery », 255 « unknown ».
    SYSTEM_POWER_STATUS status{};
    return GetSystemPowerStatus(&status) != 0 && status.BatteryFlag != 128 && status.BatteryFlag != 255;
}

#else

bool machineHasBattery()
{
    return false;
}

NativeFacts nativeFacts(void*, void*)
{
    return {};
}
void* ownedByAnotherProcess(void*)
{
    return nullptr;
}
bool isVisible(void*)
{
    return false;
}
void minimise(void*) {}
void restore(void*) {}

#endif

} // namespace daw::app::windows
