// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "OpeningWindow.h"

#include "daw/domain/Tr.h"
#include "daw/ui/Tokens.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <DawBrandData.h>
#include <DawFontsData.h>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// After windows.h, which they need.
#include <dwmapi.h>
#include <objidl.h>
#include <shlwapi.h>
// GDI+ spells min and max as Windows' macros, which NOMINMAX takes away.
namespace Gdiplus
{
using std::max;
using std::min;
} // namespace Gdiplus
#include <gdiplus.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "shlwapi.lib")
#endif

namespace daw::app
{
namespace
{

std::mutex recordLock;
OpeningWindow::Record recorded;

template <typename Change>
void write(Change&& change)
{
    const std::lock_guard lock{recordLock};
    change(recorded);
}

double since(double launchedMs)
{
    return juce::Time::getMillisecondCounterHiRes() - launchedMs;
}

} // namespace

OpeningWindow::Record OpeningWindow::record()
{
    const std::lock_guard lock{recordLock};
    return recorded;
}

#if JUCE_WINDOWS

namespace
{

// What the message thread posts to the window's.
constexpr UINT changedMessage = WM_APP + 1; // what it says, or its button
constexpr UINT closingMessage = WM_APP + 2; // wParam: the working window
constexpr UINT_PTR clockTimer = 1;
constexpr UINT_PTR clickTimer = 2;
// The time gone by is in seconds, looked at four times a second.
constexpr UINT clockMs = 250;
// Shown from 2 s only: a start that takes less
// says nothing of its time.
constexpr double elapsedFromMs = 2000.0;
// --cliquer-sans-le-son: the click comes this long after the button.
constexpr UINT clickAfterMs = 500;
// How long the message thread waits for the window to be on the screen, and
// for it to be gone.
constexpr auto shownWithin = std::chrono::seconds(1);
constexpr auto goneWithin = std::chrono::seconds(2);
constexpr wchar_t className[] = L"ProofOpeningWindow";

std::wstring wide(const juce::String& text)
{
    return text.toWideCharPointer();
}

COLORREF gdi(juce::Colour colour)
{
    return RGB(colour.getRed(), colour.getGreen(), colour.getBlue());
}

Gdiplus::Color gdiplus(juce::Colour colour)
{
    return Gdiplus::Color(colour.getAlpha(), colour.getRed(), colour.getGreen(), colour.getBlue());
}

// The files' own family names, as GDI reads them (their legacy names):
// « Host Grotesk », « Host Grotesk Medium », « Host Grotesk SemiBold ».
std::wstring faceOf(const juce::String& family, int weight)
{
    if (weight >= 600)
        return wide(family + " SemiBold");
    if (weight >= 500)
        return wide(family + " Medium");
    return wide(family);
}

// Everything it draws, from the tokens, in pixels at 96 dpi.
struct Look
{
    juce::Colour base, border, title, step, time, accent, onAccent, hover, pressed;
    int width{}, logo{}, padding{}, gap{}, lineGap{}, timeGap{}, buttonGap{}, buttonHeight{}, buttonPadding{},
        radius{}, hairline{};
    int titleSize{}, stepSize{}, timeSize{}, buttonSize{};
    std::wstring titleFace, stepFace, timeFace, buttonFace;
    int titleWeight{}, stepWeight{}, timeWeight{}, buttonWeight{};
};

Look lookOf(const ui::Tokens& tokens)
{
    Look look;
    look.base = tokens.colour("color.surface.base");
    look.border = tokens.colour("color.border.strong");
    look.title = tokens.colour("color.text.primary");
    look.step = tokens.colour("color.text.secondary");
    look.time = tokens.colour("color.text.tertiary");
    look.accent = tokens.colour("color.accent.primary");
    look.onAccent = tokens.colour("color.accent.onPrimary");
    look.hover = look.accent.overlaidWith(tokens.colour("color.state.hover"));
    look.pressed = look.accent.overlaidWith(tokens.colour("color.state.pressed"));
    look.width = tokens.integer("metric.opening.width");
    look.logo = tokens.integer("metric.opening.logo");
    look.buttonHeight = tokens.integer("metric.opening.buttonHeight");
    look.padding = tokens.integer("space.xl");
    look.gap = tokens.integer("space.lg");
    look.lineGap = tokens.integer("space.xs");
    look.timeGap = tokens.integer("space.xxs");
    look.buttonGap = tokens.integer("space.lg");
    look.buttonPadding = tokens.integer("space.lg");
    look.radius = tokens.integer("radius.sm");
    look.hairline = tokens.integer("stroke.hairline");
    look.titleSize = tokens.integer("font.size.title");
    look.stepSize = tokens.integer("font.size.body");
    look.timeSize = tokens.integer("font.size.caption");
    look.buttonSize = tokens.integer("font.size.body");
    look.titleWeight = tokens.integer("font.weight.semibold");
    look.stepWeight = tokens.integer("font.weight.regular");
    look.timeWeight = tokens.integer("font.weight.regular");
    look.buttonWeight = tokens.integer("font.weight.semibold");
    const auto sans = juce::String{"Host Grotesk"};
    const auto mono = juce::String{"JetBrains Mono"};
    look.titleFace = faceOf(sans, look.titleWeight);
    look.stepFace = faceOf(sans, look.stepWeight);
    look.timeFace = faceOf(mono, look.timeWeight);
    look.buttonFace = faceOf(sans, look.buttonWeight);
    return look;
}

const std::wstring& withoutSoundLabel()
{
    static const std::wstring said = juce::String{tr("Ouvrir sans le son")}.toWideCharPointer();
    return said;
}

} // namespace

struct OpeningWindow::Native
{
    Look look;
    double launchedMs{};
    bool takesForeground{true};
    std::wstring title;
    std::thread thread;

    // Shared with the message thread.
    std::mutex mutex;
    std::condition_variable started;
    bool startedFlag{false};
    std::condition_variable ended;
    bool endedFlag{false};
    HWND window{nullptr};
    // Asked to close before the window was made: it closes once made.
    bool closeAsked{false};
    WPARAM closeWork{0};
    std::wstring step;
    bool offered{false};
    std::atomic<bool> asked{false};
    std::atomic<bool> clickWhenOffered{false};
    bool closed{false};

    // The window thread's own.
    UINT dpi{USER_DEFAULT_SCREEN_DPI};
    HFONT titleFont{}, stepFont{}, timeFont{}, buttonFont{};
    std::vector<HANDLE> fonts;
    ULONG_PTR gdiplusToken{};
    Gdiplus::Bitmap* logo{nullptr};
    RECT button{};
    bool hot{false};
    bool down{false};
    bool tracking{false};
    bool clickScheduled{false};
    int shownSecond{-1};

    struct Layout
    {
        int width{}, height{};
        RECT logo{}, title{}, step{}, time{}, button{};
    };

    [[nodiscard]] int scaled(int value) const
    {
        return MulDiv(value, static_cast<int>(dpi), USER_DEFAULT_SCREEN_DPI);
    }

    void addFonts()
    {
        const std::pair<const char*, int> files[] = {
            {DawFontsData::HostGroteskRegular_ttf, DawFontsData::HostGroteskRegular_ttfSize},
            {DawFontsData::HostGroteskSemiBold_ttf, DawFontsData::HostGroteskSemiBold_ttfSize},
            {DawFontsData::JetBrainsMonoRegular_ttf, DawFontsData::JetBrainsMonoRegular_ttfSize}};
        for (const auto& [data, size] : files)
        {
            DWORD count = 0;
            if (auto* added =
                    AddFontMemResourceEx(const_cast<char*>(data), static_cast<DWORD>(size), nullptr, &count);
                added != nullptr)
                fonts.push_back(added);
        }
    }

    // The height in the tokens is the font's whole height, as JUCE takes it:
    // GDI's cell height, a positive lfHeight.
    [[nodiscard]] HFONT font(const std::wstring& face, int size, int weight) const
    {
        LOGFONTW spec{};
        spec.lfHeight = scaled(size);
        spec.lfWeight = weight;
        spec.lfCharSet = DEFAULT_CHARSET;
        spec.lfQuality = CLEARTYPE_QUALITY;
        face.copy(spec.lfFaceName, LF_FACESIZE - 1);
        return CreateFontIndirectW(&spec);
    }

    void makeFonts()
    {
        for (auto* old : {titleFont, stepFont, timeFont, buttonFont})
            if (old != nullptr)
                DeleteObject(old);
        titleFont = font(look.titleFace, look.titleSize, look.titleWeight);
        stepFont = font(look.stepFace, look.stepSize, look.stepWeight);
        timeFont = font(look.timeFace, look.timeSize, look.timeWeight);
        buttonFont = font(look.buttonFace, look.buttonSize, look.buttonWeight);
    }

    void loadLogo()
    {
        auto* stream = SHCreateMemStream(reinterpret_cast<const BYTE*>(DawBrandData::prooficone256_png),
                                         static_cast<UINT>(DawBrandData::prooficone256_pngSize));
        if (stream == nullptr)
            return;
        logo = Gdiplus::Bitmap::FromStream(stream);
        stream->Release();
        if (logo != nullptr && logo->GetLastStatus() != Gdiplus::Ok)
        {
            delete logo;
            logo = nullptr;
        }
    }

    [[nodiscard]] std::pair<std::wstring, bool> now()
    {
        const std::lock_guard lock{mutex};
        return {step, offered};
    }

    [[nodiscard]] Layout layout(HDC dc, const std::wstring& text, bool withButton) const
    {
        const auto lineHeight = [dc](HFONT face)
        {
            SelectObject(dc, face);
            TEXTMETRICW metrics{};
            GetTextMetricsW(dc, &metrics);
            return static_cast<int>(metrics.tmHeight);
        };
        Layout result;
        const auto padding = scaled(look.padding);
        const auto logoSize = scaled(look.logo);
        result.width = scaled(look.width);
        result.logo = {padding, padding, padding + logoSize, padding + logoSize};
        const auto left = padding + logoSize + scaled(look.gap);
        const auto right = result.width - padding;
        auto top = padding;
        result.title = {left, top, right, top + lineHeight(titleFont)};
        top = result.title.bottom + scaled(look.lineGap);
        RECT measured{left, top, right, top};
        SelectObject(dc, stepFont);
        DrawTextW(dc, text.c_str(), -1, &measured, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        result.step = {
            left, top, right, std::max(static_cast<int>(measured.bottom), top + lineHeight(stepFont))};
        top = result.step.bottom + scaled(look.timeGap);
        result.time = {left, top, right, top + lineHeight(timeFont)};
        auto bottom = std::max(static_cast<int>(result.time.bottom), static_cast<int>(result.logo.bottom));
        if (withButton)
        {
            SelectObject(dc, buttonFont);
            SIZE label{};
            GetTextExtentPoint32W(
                dc, withoutSoundLabel().c_str(), static_cast<int>(withoutSoundLabel().size()), &label);
            const auto buttonTop = bottom + scaled(look.buttonGap);
            result.button = {left,
                             buttonTop,
                             left + label.cx + 2 * scaled(look.buttonPadding),
                             buttonTop + scaled(look.buttonHeight)};
            bottom = result.button.bottom;
        }
        result.height = bottom + padding;
        return result;
    }

    // The height follows what it says (a long card name takes two lines) and
    // the button; the top stays where it was.
    void fit(HWND hwnd)
    {
        const auto [text, withButton] = now();
        auto* dc = GetDC(hwnd);
        const auto wanted = layout(dc, text, withButton);
        ReleaseDC(hwnd, dc);
        button = wanted.button;
        RECT client{};
        GetClientRect(hwnd, &client);
        if (client.right != wanted.width || client.bottom != wanted.height)
            SetWindowPos(
                hwnd, nullptr, 0, 0, wanted.width, wanted.height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void paint(HWND hwnd)
    {
        PAINTSTRUCT paintStruct{};
        auto* screen = BeginPaint(hwnd, &paintStruct);
        RECT client{};
        GetClientRect(hwnd, &client);
        auto* dc = CreateCompatibleDC(screen);
        auto* image = CreateCompatibleBitmap(screen, client.right, client.bottom);
        auto* previous = SelectObject(dc, image);
        const auto [text, withButton] = now();
        const auto at = layout(dc, text, withButton);

        auto* base = CreateSolidBrush(gdi(look.base));
        FillRect(dc, &client, base);
        DeleteObject(base);
        auto* border = CreateSolidBrush(gdi(look.border));
        const auto line = std::max(1, scaled(look.hairline));
        for (int edge = 0; edge < line; ++edge)
        {
            const RECT ring{edge, edge, client.right - edge, client.bottom - edge};
            FrameRect(dc, &ring, border);
        }
        DeleteObject(border);

        {
            Gdiplus::Graphics graphics{dc};
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
            if (logo != nullptr)
                graphics.DrawImage(logo,
                                   static_cast<INT>(at.logo.left),
                                   static_cast<INT>(at.logo.top),
                                   static_cast<INT>(at.logo.right - at.logo.left),
                                   static_cast<INT>(at.logo.bottom - at.logo.top));
            if (withButton)
            {
                const auto radius = static_cast<Gdiplus::REAL>(scaled(look.radius));
                const auto diameter = 2.0f * radius;
                const Gdiplus::RectF box{static_cast<Gdiplus::REAL>(at.button.left),
                                         static_cast<Gdiplus::REAL>(at.button.top),
                                         static_cast<Gdiplus::REAL>(at.button.right - at.button.left),
                                         static_cast<Gdiplus::REAL>(at.button.bottom - at.button.top)};
                Gdiplus::GraphicsPath shape;
                if (diameter > 0.0f)
                {
                    shape.AddArc(box.X, box.Y, diameter, diameter, 180.0f, 90.0f);
                    shape.AddArc(box.GetRight() - diameter, box.Y, diameter, diameter, 270.0f, 90.0f);
                    shape.AddArc(box.GetRight() - diameter,
                                 box.GetBottom() - diameter,
                                 diameter,
                                 diameter,
                                 0.0f,
                                 90.0f);
                    shape.AddArc(box.X, box.GetBottom() - diameter, diameter, diameter, 90.0f, 90.0f);
                    shape.CloseFigure();
                }
                else
                {
                    shape.AddRectangle(box);
                }
                const Gdiplus::SolidBrush fill{gdiplus(down ? look.pressed : hot ? look.hover : look.accent)};
                graphics.FillPath(&fill, &shape);
            }
        }

        SetBkMode(dc, TRANSPARENT);
        const auto draw =
            [dc](HFONT face, juce::Colour colour, const std::wstring& words, RECT box, UINT format)
        {
            SelectObject(dc, face);
            SetTextColor(dc, gdi(colour));
            DrawTextW(dc, words.c_str(), -1, &box, format | DT_NOPREFIX);
        };
        draw(titleFont, look.title, title, at.title, DT_SINGLELINE | DT_END_ELLIPSIS);
        draw(stepFont, look.step, text, at.step, DT_WORDBREAK);
        if (const auto gone = since(launchedMs); gone >= elapsedFromMs)
        {
            draw(timeFont,
                 look.time,
                 std::to_wstring(static_cast<int>(gone / 1000.0)) + L" s",
                 at.time,
                 DT_SINGLELINE);
            write(
                [gone](Record& seen)
                {
                    if (seen.elapsedFirstMs < 0.0)
                        seen.elapsedFirstMs = gone;
                });
        }
        if (withButton)
            draw(buttonFont,
                 look.onAccent,
                 withoutSoundLabel().c_str(),
                 at.button,
                 DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        BitBlt(screen, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, previous);
        DeleteObject(image);
        DeleteDC(dc);
        EndPaint(hwnd, &paintStruct);
    }

    void click()
    {
        {
            const std::lock_guard lock{mutex};
            if (!offered || asked.load())
                return;
            asked = true;
            offered = false;
        }
        write([](Record& seen) { seen.clicked = true; });
    }

    [[nodiscard]] bool onButton(LPARAM where) const
    {
        const POINT point{static_cast<short>(LOWORD(where)), static_cast<short>(HIWORD(where))};
        return button.right > button.left && PtInRect(&button, point) != FALSE;
    }

    void closing(HWND hwnd, HWND work)
    {
        // As it goes: the working window above this one, and in front.
        bool above = false;
        if (work != nullptr)
            for (auto* below = GetWindow(work, GW_HWNDNEXT); below != nullptr && !above;
                 below = GetWindow(below, GW_HWNDNEXT))
                above = below == hwnd;
        const auto front = work != nullptr && GetForegroundWindow() == work;
        write(
            [this, above, front](Record& seen)
            {
                seen.workAbove = above;
                seen.workInFront = front;
                seen.closedMs = since(launchedMs);
            });
        DestroyWindow(hwnd);
    }

    LRESULT handle(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            paint(hwnd);
            return 0;
        case changedMessage:
            fit(hwnd);
            if (clickWhenOffered.load() && !clickScheduled && button.right > button.left)
            {
                clickScheduled = true;
                SetTimer(hwnd, clickTimer, clickAfterMs, nullptr);
            }
            return 0;
        case WM_TIMER:
            if (wParam == clockTimer)
            {
                const auto gone = since(launchedMs);
                const auto second = gone >= elapsedFromMs ? static_cast<int>(gone / 1000.0) : -1;
                if (second != shownSecond)
                {
                    shownSecond = second;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            else if (wParam == clickTimer)
            {
                KillTimer(hwnd, clickTimer);
                const auto x = (button.left + button.right) / 2;
                const auto y = (button.top + button.bottom) / 2;
                PostMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
                PostMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
            }
            return 0;
        case WM_NCHITTEST:
        {
            // Dragged by anything but its button.
            POINT point{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            ScreenToClient(hwnd, &point);
            return button.right > button.left && PtInRect(&button, point) != FALSE ? HTCLIENT : HTCAPTION;
        }
        case WM_MOUSEMOVE:
        {
            if (!tracking)
            {
                TRACKMOUSEEVENT leave{sizeof leave, TME_LEAVE, hwnd, 0};
                tracking = TrackMouseEvent(&leave) != FALSE;
            }
            const auto over = onButton(lParam);
            if (over != hot)
            {
                hot = over;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            tracking = false;
            if (hot)
            {
                hot = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (onButton(lParam))
            {
                down = true;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP:
            if (down)
            {
                down = false;
                ReleaseCapture();
                if (onButton(lParam))
                    click();
                fit(hwnd);
            }
            return 0;
        case WM_KEYDOWN:
            if (wParam == VK_RETURN || wParam == VK_SPACE)
            {
                click();
                fit(hwnd);
            }
            return 0;
        case WM_DPICHANGED:
        {
            dpi = HIWORD(wParam);
            makeFonts();
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(hwnd,
                         nullptr,
                         suggested->left,
                         suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            fit(hwnd);
            return 0;
        }
        case WM_CLOSE:
            // Alt+F4 does not stop the opening: it waits, or opens without the
            // sound, by the button.
            return 0;
        case closingMessage:
            closing(hwnd, reinterpret_cast<HWND>(wParam));
            return 0;
        case WM_DESTROY:
        {
            const std::lock_guard lock{mutex};
            window = nullptr;
            PostQuitMessage(0);
        }
            return 0;
        default:
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_NCCREATE)
            SetWindowLongPtrW(
                hwnd,
                GWLP_USERDATA,
                reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        if (auto* self = reinterpret_cast<Native*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)); self != nullptr)
            return self->handle(hwnd, message, wParam, lParam);
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    void tell(HWND made)
    {
        {
            const std::lock_guard lock{mutex};
            window = made;
            startedFlag = true;
            if (closeAsked && made != nullptr)
                PostMessageW(made, closingMessage, closeWork, 0);
        }
        started.notify_all();
    }

    void run()
    {
        // Its own scale on each display, as JUCE asks for the process.
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const Gdiplus::GdiplusStartupInput input;
        const auto drawing = Gdiplus::GdiplusStartup(&gdiplusToken, &input, nullptr) == Gdiplus::Ok;
        addFonts();
        if (drawing)
            loadLogo();

        auto* instance = GetModuleHandleW(nullptr);
        WNDCLASSEXW type{};
        type.cbSize = sizeof type;
        type.style = CS_DROPSHADOW;
        type.lpfnWndProc = procedure;
        type.hInstance = instance;
        type.hIcon = LoadIconW(instance, L"IDI_PROOF_ICON");
        type.hCursor =
            LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW)); // IDC_ARROW is spelled narrow
        type.lpszClassName = className;
        RegisterClassExW(&type);

        // On the main display, where the working window opens, hidden until
        // it has its size at that display's scale.
        MONITORINFO display{};
        display.cbSize = sizeof display;
        GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &display);
        auto* hwnd = drawing ? CreateWindowExW(WS_EX_APPWINDOW,
                                               className,
                                               title.c_str(),
                                               WS_POPUP,
                                               display.rcWork.left,
                                               display.rcWork.top,
                                               1,
                                               1,
                                               nullptr,
                                               nullptr,
                                               instance,
                                               this)
                             : nullptr;
        if (hwnd == nullptr)
        {
            tell(nullptr);
            finish(instance);
            return;
        }

        dpi = GetDpiForWindow(hwnd);
        makeFonts();
        const auto [text, withButton] = now();
        auto* dc = GetDC(hwnd);
        const auto at = layout(dc, text, withButton);
        ReleaseDC(hwnd, dc);
        const auto x = (display.rcWork.left + display.rcWork.right - at.width) / 2;
        const auto y = (display.rcWork.top + display.rcWork.bottom - at.height) / 2;
        SetWindowPos(hwnd, nullptr, x, y, at.width, at.height, SWP_NOZORDER | SWP_NOACTIVATE);
        // Rounded as Windows 11 rounds its windows (DWMWA_WINDOW_CORNER_PREFERENCE,
        // DWMWCP_ROUND); Windows 10 says no and keeps its corners.
        const DWORD corners = 2;
        DwmSetWindowAttribute(hwnd, 33, &corners, sizeof corners);
        ShowWindow(hwnd, takesForeground ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
        UpdateWindow(hwnd);
        write([this](Record& seen) { seen.shownMs = since(launchedMs); });
        SetTimer(hwnd, clockTimer, clockMs, nullptr);
        tell(hwnd);

        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        finish(instance);
    }

    void finish(HINSTANCE instance)
    {
        for (auto* face : {titleFont, stepFont, timeFont, buttonFont})
            if (face != nullptr)
                DeleteObject(face);
        for (auto* added : fonts)
            RemoveFontMemResourceEx(added);
        delete logo;
        logo = nullptr;
        if (gdiplusToken != 0)
            Gdiplus::GdiplusShutdown(gdiplusToken);
        UnregisterClassW(className, instance);
        {
            const std::lock_guard lock{mutex};
            endedFlag = true;
        }
        ended.notify_all();
    }

    void post(UINT message, WPARAM wParam = 0)
    {
        const std::lock_guard lock{mutex};
        if (window != nullptr)
            PostMessageW(window, message, wParam, 0);
        else if (message == closingMessage)
        {
            closeAsked = true;
            closeWork = wParam;
        }
    }
};

OpeningWindow::OpeningWindow(const ui::Tokens& tokens, double launchedMs, bool takesForeground)
    : native_{std::make_shared<Native>()}
{
    native_->look = lookOf(tokens);
    native_->launchedMs = launchedMs;
    native_->takesForeground = takesForeground;
    native_->title = wide(JUCE_APPLICATION_NAME_STRING);
    // The thread keeps what it draws alive: a window that would not go in time
    // is left to it (close()).
    native_->thread = std::thread{[native = native_] { native->run(); }};
    std::unique_lock lock{native_->mutex};
    native_->started.wait_for(lock, shownWithin, [this] { return native_->startedFlag; });
}

OpeningWindow::~OpeningWindow()
{
    close(nullptr);
}

bool OpeningWindow::shown() const
{
    const std::lock_guard lock{native_->mutex};
    return native_->window != nullptr;
}

void OpeningWindow::say(const juce::String& step)
{
    {
        const std::lock_guard lock{native_->mutex};
        if (native_->step == wide(step))
            return;
        native_->step = wide(step);
    }
    write([&step](Record& seen) { seen.said.add(step); });
    juce::Logger::writeToLog(juce::String::fromUTF8("ouverture : « ") + step + juce::String::fromUTF8(" »"));
    native_->post(changedMessage);
}

void OpeningWindow::cardBegins()
{
    write([this](Record& seen) { seen.cardBeginMs = since(native_->launchedMs); });
}

void OpeningWindow::cardEnds()
{
    write([this](Record& seen) { seen.cardEndMs = since(native_->launchedMs); });
    // The service answered: the button is withdrawn, a late click opens nothing.
    {
        const std::lock_guard lock{native_->mutex};
        if (!std::exchange(native_->offered, false))
            return;
    }
    native_->post(changedMessage);
}

void OpeningWindow::offerWithoutSound()
{
    {
        const std::lock_guard lock{native_->mutex};
        if (native_->offered || native_->asked.load() || native_->window == nullptr)
            return;
        native_->offered = true;
    }
    write([this](Record& seen) { seen.buttonMs = since(native_->launchedMs); });
    juce::Logger::writeToLog(juce::String::fromUTF8("ouverture : « Ouvrir sans le son » proposé"));
    native_->post(changedMessage);
}

bool OpeningWindow::withoutSoundAsked() const
{
    return native_->asked.load();
}

void OpeningWindow::clickWhenOffered()
{
    native_->clickWhenOffered = true;
}

void OpeningWindow::close(void* workWindow)
{
    {
        const std::lock_guard lock{native_->mutex};
        if (native_->closed)
            return;
        native_->closed = true;
    }
    if (auto* work = static_cast<HWND>(workWindow); work != nullptr)
    {
        write([this](Record& seen) { seen.workShownMs = since(native_->launchedMs); });
        // JUCE brings it to the top from this thread, which does not have the
        // foreground: this one does, and stayed above it. Put above it by its
        // own thread, then given the foreground while this process has it,
        // the working window is in front before this one goes.
        SetWindowPos(work, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (native_->takesForeground)
            SetForegroundWindow(work);
    }
    native_->post(closingMessage, reinterpret_cast<WPARAM>(workWindow));
    if (!native_->thread.joinable())
        return;
    // Never a start held up by the window of its opening.
    bool gone = false;
    {
        std::unique_lock lock{native_->mutex};
        gone = native_->ended.wait_for(lock, goneWithin, [this] { return native_->endedFlag; });
    }
    if (gone)
        native_->thread.join();
    else
    {
        juce::Logger::writeToLog(
            juce::String::fromUTF8("ouverture : la fenêtre pas partie en 2 s, laissée à son fil"));
        native_->thread.detach();
    }
}

#else

struct OpeningWindow::Native
{
};

OpeningWindow::OpeningWindow(const ui::Tokens&, double, bool)
    : native_{std::make_unique<Native>()}
{
}

OpeningWindow::~OpeningWindow() = default;

bool OpeningWindow::shown() const
{
    return false;
}

void OpeningWindow::say(const juce::String&) {}
void OpeningWindow::cardBegins() {}
void OpeningWindow::cardEnds() {}
void OpeningWindow::offerWithoutSound() {}

bool OpeningWindow::withoutSoundAsked() const
{
    return false;
}

void OpeningWindow::clickWhenOffered() {}
void OpeningWindow::close(void*) {}

#endif

} // namespace daw::app
