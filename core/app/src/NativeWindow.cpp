// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "NativeWindow.h"

#include <cstdint>
#include <string_view>
#include <vector>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// After windows.h, which it needs.
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#endif

namespace daw::app::native
{

#if JUCE_WINDOWS

namespace
{

// The pointer's place as Windows hands it over: physical pixels, packed.
[[nodiscard]] LPARAM packed(juce::Point<int> screen)
{
    const auto physical =
        juce::Desktop::getInstance().getDisplays().logicalToPhysical(screen.toFloat()).roundToInt();
    return MAKELPARAM(static_cast<WORD>(static_cast<short>(physical.x)),
                      static_cast<WORD>(static_cast<short>(physical.y)));
}

} // namespace

void lowerThisThread()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
}

juce::String hitTest(juce::ComponentPeer& peer, juce::Point<int> screen)
{
    const auto hwnd = static_cast<HWND>(peer.getNativeHandle());
    switch (SendMessageW(hwnd, WM_NCHITTEST, 0, packed(screen)))
    {
    case HTCAPTION:
        return "caption";
    case HTMINBUTTON:
        return "minimise";
    case HTMAXBUTTON:
        return "maximise";
    case HTCLOSE:
        return "close";
    case HTCLIENT:
        return "client";
    case HTLEFT:
    case HTRIGHT:
    case HTTOP:
    case HTBOTTOM:
    case HTTOPLEFT:
    case HTTOPRIGHT:
    case HTBOTTOMLEFT:
    case HTBOTTOMRIGHT:
        return "edge";
    default:
        return "other";
    }
}

bool doubleClickCaption(juce::ComponentPeer& peer, juce::Point<int> screen)
{
    const auto hwnd = static_cast<HWND>(peer.getNativeHandle());
    SendMessageW(hwnd, WM_NCLBUTTONDBLCLK, HTCAPTION, packed(screen));
    return true;
}

juce::String windowState(juce::ComponentPeer& peer)
{
    const auto hwnd = static_cast<HWND>(peer.getNativeHandle());
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    GetWindowPlacement(hwnd, &placement);
    const auto shown = IsWindowVisible(hwnd) != 0;
    if (placement.showCmd == SW_SHOWMINIMIZED || IsIconic(hwnd) != 0)
        return juce::String::fromUTF8("réduite");
    return shown ? juce::String::fromUTF8("affichée") : juce::String::fromUTF8("cachée");
}

namespace
{

[[nodiscard]] juce::String named(HWND hwnd)
{
    wchar_t title[256]{};
    GetWindowTextW(hwnd, title, 256);
    DWORD process = 0;
    GetWindowThreadProcessId(hwnd, &process);
    const auto ours = process == GetCurrentProcessId();
    return juce::String::fromUTF8("« ") + juce::String{title} + juce::String::fromUTF8(" »") +
           (ours ? juce::String::fromUTF8(", de ce processus")
                 : juce::String::fromUTF8(", d'un autre processus (") +
                       juce::String{static_cast<int>(process)} + ")");
}

} // namespace

juce::String foreground()
{
    const auto hwnd = GetForegroundWindow();
    if (hwnd == nullptr)
        return juce::String::fromUTF8(
            "aucune fenêtre au premier plan (écran verrouillé ou bureau sécurisé ?)");
    return named(hwnd);
}

juce::String atPoint(juce::Point<int> screen)
{
    const auto physical =
        juce::Desktop::getInstance().getDisplays().logicalToPhysical(screen.toFloat()).roundToInt();
    const auto hwnd = WindowFromPoint(POINT{physical.x, physical.y});
    if (hwnd == nullptr)
        return juce::String::fromUTF8("aucune fenêtre");
    const auto root = GetAncestor(hwnd, GA_ROOT);
    wchar_t kind[128]{};
    GetClassNameW(root != nullptr ? root : hwnd, kind, 128);
    return named(root != nullptr ? root : hwnd) + juce::String::fromUTF8(", de classe « ") +
           juce::String{kind} + juce::String::fromUTF8(" »");
}

int touchMouse()
{
    INPUT moves[2]{};
    for (auto& move : moves)
    {
        move.type = INPUT_MOUSE;
        move.mi.dwFlags = MOUSEEVENTF_MOVE;
    }
    moves[0].mi.dx = 1;
    moves[1].mi.dx = -1;
    if (SendInput(2, moves, sizeof(INPUT)) != 2)
        return -1;
    LASTINPUTINFO last{};
    last.cbSize = sizeof(last);
    if (GetLastInputInfo(&last) == FALSE)
        return -1;
    return static_cast<int>(GetTickCount() - last.dwTime);
}

juce::String shellOver(juce::ComponentPeer& peer)
{
    RECT proof{};
    GetWindowRect(static_cast<HWND>(peer.getNativeHandle()), &proof);
    // FindWindowEx, not EnumWindows: since Windows 8, EnumWindows leaves out the shell's immersive windows, a
    // notification among them. The shell keeps the others of this class (the start menu, the action centre)
    // cloaked when they are not shown.
    for (HWND hwnd = FindWindowExW(nullptr, nullptr, L"Windows.UI.Core.CoreWindow", nullptr); hwnd != nullptr;
         hwnd = FindWindowExW(nullptr, hwnd, L"Windows.UI.Core.CoreWindow", nullptr))
    {
        BOOL cloaked = FALSE;
        DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
        RECT rect{};
        RECT common{};
        if (IsWindowVisible(hwnd) != 0 && cloaked == FALSE && GetWindowRect(hwnd, &rect) != 0 &&
            IntersectRect(&common, &rect, &proof) != 0)
            return named(hwnd);
    }
    return {};
}

void systemFrame(juce::ComponentPeer& peer, bool shown)
{
    // JUCE's own condition for laying it (HWNDComponentPeer: no title bar of Windows, its shadow).
    using Peer = juce::ComponentPeer;
    const auto flags = peer.getStyleFlags();
    if ((flags & Peer::windowHasTitleBar) != 0 || (flags & Peer::windowHasDropShadow) == 0 ||
        (flags & (Peer::windowIsSemiTransparent | Peer::windowIsTemporary)) != 0)
        return;
    const auto margins = shown ? MARGINS{1, 1, 0, 0} : MARGINS{0, 0, 0, 0};
    DwmExtendFrameIntoClientArea(static_cast<HWND>(peer.getNativeHandle()), &margins);
}

juce::Image onScreen(juce::ComponentPeer& peer, bool layered)
{
    const auto hwnd = static_cast<HWND>(peer.getNativeHandle());
    RECT client{};
    POINT origin{};
    if (GetClientRect(hwnd, &client) == 0 || ClientToScreen(hwnd, &origin) == 0 || client.right <= 0 ||
        client.bottom <= 0)
        return {};
    juce::Image image{juce::Image::RGB, client.right, client.bottom, false, juce::SoftwareImageType{}};
    const auto screen = GetDC(nullptr);
    const auto memory = CreateCompatibleDC(screen);
    const auto bitmap = CreateCompatibleBitmap(screen, client.right, client.bottom);
    const auto old = SelectObject(memory, bitmap);
    const auto copied = BitBlt(memory,
                               0,
                               0,
                               client.right,
                               client.bottom,
                               screen,
                               origin.x,
                               origin.y,
                               layered ? (SRCCOPY | CAPTUREBLT) : SRCCOPY) != 0;
    SelectObject(memory, old);
    if (copied)
    {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = client.right;
        info.bmiHeader.biHeight = -client.bottom; // top row first
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        std::vector<std::uint8_t> bgra(static_cast<std::size_t>(client.right) * client.bottom * 4);
        GetDIBits(memory, bitmap, 0, static_cast<UINT>(client.bottom), bgra.data(), &info, DIB_RGB_COLORS);
        const juce::Image::BitmapData pixels{image, juce::Image::BitmapData::writeOnly};
        for (int y = 0; y < client.bottom; ++y)
            for (int x = 0; x < client.right; ++x)
            {
                const auto* p = &bgra[(static_cast<std::size_t>(y) * client.right + x) * 4];
                pixels.setPixelColour(x, y, juce::Colour{p[2], p[1], p[0]});
            }
    }
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    return copied ? image : juce::Image{};
}

bool keepFullSpeed()
{
    const auto unthrottled = [](ULONG what)
    {
        PROCESS_POWER_THROTTLING_STATE state{};
        state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        state.ControlMask = what;
        state.StateMask = 0; // controlled, and off
        return SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state)) !=
               FALSE;
    };
    // Apart: Windows 10 refuses the timer resolution (Windows 11 only, error
    // 87), and with it the whole call.
    static_cast<void>(unthrottled(PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION));
    return unthrottled(PROCESS_POWER_THROTTLING_EXECUTION_SPEED);
}

bool animationsOff()
{
    BOOL on = TRUE;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0) != 0 && on == FALSE;
}

FileDialog fileDialog(juce::ComponentPeer& peer)
{
    struct Search
    {
        HWND found{nullptr};
    } search;
    EnumWindows(
        [](HWND hwnd, LPARAM data) -> BOOL
        {
            DWORD process = 0;
            GetWindowThreadProcessId(hwnd, &process);
            wchar_t kind[16]{};
            GetClassNameW(hwnd, kind, 16);
            if (process != GetCurrentProcessId() || IsWindowVisible(hwnd) == FALSE ||
                std::wstring_view{kind} != L"#32770")
                return TRUE;
            reinterpret_cast<Search*>(data)->found = hwnd;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&search));
    if (search.found == nullptr)
        return {};

    const auto window = static_cast<HWND>(peer.getNativeHandle());
    wchar_t title[256]{};
    GetWindowTextW(search.found, title, 256);
    return {juce::String{title},
            GetWindow(search.found, GW_OWNER) == window,
            GetForegroundWindow() == search.found,
            search.found};
}

bool enabled(juce::ComponentPeer& peer)
{
    return IsWindowEnabled(static_cast<HWND>(peer.getNativeHandle())) != FALSE;
}

void close(const FileDialog& dialog)
{
    if (dialog.handle != nullptr)
        PostMessageW(static_cast<HWND>(dialog.handle), WM_CLOSE, 0, 0);
}

#else

void lowerThisThread() {}

bool animationsOff()
{
    return false;
}

juce::String hitTest(juce::ComponentPeer&, juce::Point<int>)
{
    return "unsupported";
}

bool doubleClickCaption(juce::ComponentPeer&, juce::Point<int>)
{
    return false;
}

juce::String windowState(juce::ComponentPeer&)
{
    return "unsupported";
}

juce::String foreground()
{
    return "unsupported";
}

juce::String atPoint(juce::Point<int>)
{
    return "unsupported";
}

int touchMouse()
{
    return -1;
}

juce::String shellOver(juce::ComponentPeer&)
{
    return {};
}

void systemFrame(juce::ComponentPeer&, bool) {}

juce::Image onScreen(juce::ComponentPeer&, bool)
{
    return {};
}

bool keepFullSpeed()
{
    return false;
}

FileDialog fileDialog(juce::ComponentPeer&)
{
    return {};
}

bool enabled(juce::ComponentPeer&)
{
    return true;
}

void close(const FileDialog&) {}

#endif

} // namespace daw::app::native
