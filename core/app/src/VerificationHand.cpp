// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "NativeWindow.h"
#include "Verification.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace daw::app
{
namespace
{

// Apart enough that two clicks are two clicks; close enough, within a
// double-click, that they are one.
constexpr juce::int64 betweenClicksMs = 1000;
constexpr juce::int64 withinClickMs = 30;

} // namespace

juce::Component* Verification::underHand(juce::Component& target, juce::Point<int> at) const
{
    auto* peer = target.getPeer();
    if (peer == nullptr)
        return nullptr;
    auto& top = peer->getComponent();
    const auto inTop = top.getLocalPoint(&target, at);
    // A window of Windows over the point takes the click, as it takes a real
    // one (a notification): JUCE asks Windows (contains).
    if (!top.contains(inTop.toFloat()))
        return nullptr;
    return top.getComponentAt(inTop);
}

void Verification::handMove(juce::Component& target, juce::Point<int> at, juce::ModifierKeys mods)
{
    handPlayed_ = true;
    auto* peer = target.getPeer();
    if (peer == nullptr)
        return;
    handTime_ = std::max(handTime_ + withinClickMs, juce::Time::currentTimeMillis());
    const auto inPeer = peer->getComponent().getLocalPoint(&target, at.toFloat());
    peer->handleMouseEvent(juce::MouseInputSource::InputSourceType::mouse,
                           inPeer,
                           mods,
                           juce::MouseInputSource::defaultPressure,
                           juce::MouseInputSource::defaultOrientation,
                           handTime_);
}

void Verification::handClick(juce::Component& target,
                             juce::Point<int> at,
                             juce::ModifierKeys mods,
                             juce::Point<int> shake)
{
    // A click of its own, not the second of a double-click.
    handTime_ = std::max(handTime_ + betweenClicksMs, juce::Time::currentTimeMillis());
    // A menu opened « at the mouse » appears under the real pointer.
    if (mods.isPopupMenu())
        parkPointer();
    const auto button =
        mods.isAnyMouseButtonDown() ? mods : mods.withFlags(juce::ModifierKeys::leftButtonModifier);
    const auto released = button.withoutMouseButtons();
    if (target.getPeer() != nullptr && underHand(target, at) == nullptr)
        note("la main ne touche rien de Proof ; sous elle : " +
             native::atPoint(target.localPointToGlobal(at)).toStdString());
    handMove(target, at, released);
    handMove(target, at, button);
    // A hand that trembles: the pointer moves a few pixels while held, and
    // comes back where it was let go.
    if (shake != juce::Point<int>{})
        handMove(target, at + shake, button);
    handMove(target, at + shake, released);
}

void Verification::handDoubleClick(juce::Component& target, juce::Point<int> at)
{
    handTime_ = std::max(handTime_ + betweenClicksMs, juce::Time::currentTimeMillis());
    const auto pressed = juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier};
    handMove(target, at, {});
    handMove(target, at, pressed);
    handMove(target, at, {});
    handMove(target, at, pressed);
    handMove(target, at, {});
}

void Verification::handHold(juce::Component& target,
                            juce::Point<int> at,
                            const std::function<void()>& whileHeld)
{
    handTime_ = std::max(handTime_ + betweenClicksMs, juce::Time::currentTimeMillis());
    handMove(target, at);
    handMove(target, at, juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier});
    whileHeld();
    handMove(target, at);
}

void Verification::handDrag(juce::Component& target,
                            juce::Point<int> from,
                            juce::Point<int> to,
                            juce::ModifierKeys mods)
{
    handTime_ = std::max(handTime_ + betweenClicksMs, juce::Time::currentTimeMillis());
    const auto button =
        mods.isAnyMouseButtonDown() ? mods : mods.withFlags(juce::ModifierKeys::leftButtonModifier);
    handMove(target, from, button.withoutMouseButtons());
    handMove(target, from, button);
    const auto distance = std::max(std::abs(to.x - from.x), std::abs(to.y - from.y));
    for (int index = 1; index <= distance; ++index)
    {
        const auto point = from.toFloat() +
                           (to - from).toFloat() * (static_cast<float>(index) / static_cast<float>(distance));
        handMove(target, point.roundToInt(), button);
    }
    handMove(target, to, button.withoutMouseButtons());
}

void Verification::parkPointer()
{
    const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
    if (display == nullptr)
        return;
    const auto corner = display->logicalBounds.toNearestInt().getBottomRight() - juce::Point<int>{1, 1};
    juce::Desktop::getInstance().getMainMouseSource().setScreenPosition(corner.toFloat());
}

bool Verification::pressReal(const std::vector<RealKey>& keys)
{
#if JUCE_WINDOWS
    DWORD process = 0;
    if (const auto front = GetForegroundWindow(); front != nullptr)
        GetWindowThreadProcessId(front, &process);
    if (process != GetCurrentProcessId())
        return false;
    std::vector<INPUT> inputs;
    for (const auto& key : keys)
    {
        INPUT input{};
        input.type = INPUT_KEYBOARD;
        input.ki.wScan = static_cast<WORD>(key.scanCode);
        input.ki.dwFlags = static_cast<DWORD>(KEYEVENTF_SCANCODE) |
                           (key.extended ? static_cast<DWORD>(KEYEVENTF_EXTENDEDKEY) : 0u) |
                           (key.down ? 0u : static_cast<DWORD>(KEYEVENTF_KEYUP));
        inputs.push_back(input);
    }
    return !inputs.empty() &&
           SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT)) == inputs.size();
#else
    juce::ignoreUnused(keys);
    return false;
#endif
}

bool Verification::windowInFront(const juce::Component& component)
{
#if JUCE_WINDOWS
    const auto* peer = component.getPeer();
    return peer != nullptr && GetForegroundWindow() == static_cast<HWND>(peer->getNativeHandle());
#else
    juce::ignoreUnused(component);
    return false;
#endif
}

bool Verification::bringToFront(juce::Component& window)
{
#if JUCE_WINDOWS
    auto* peer = window.getPeer();
    if (peer == nullptr)
        return false;
    const auto hwnd = static_cast<HWND>(peer->getNativeHandle());
    if (IsIconic(hwnd) != FALSE)
        ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
    if (GetForegroundWindow() == hwnd)
        return true;
    // Asked again from inside the input of the window in front: refused across
    // a window that does not answer, or a process with more rights.
    const auto front = GetForegroundWindow();
    const auto frontThread = front != nullptr ? GetWindowThreadProcessId(front, nullptr) : DWORD{0};
    const auto ownThread = GetCurrentThreadId();
    if (frontThread == 0 || frontThread == ownThread || IsHungAppWindow(front) != FALSE ||
        AttachThreadInput(ownThread, frontThread, TRUE) == FALSE)
        return false;
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    AttachThreadInput(ownThread, frontThread, FALSE);
    return GetForegroundWindow() == hwnd;
#else
    juce::ignoreUnused(window);
    return false;
#endif
}

bool Verification::handKey(const juce::KeyPress& press, juce::Component* in)
{
    handPlayed_ = true;
    // Where Windows sends a key: to the window that has the focus, which
    // hands it to its focused component and up through its parents. `in`: a
    // window of Proof's own in front whose content takes no focus (the big roll's).
    auto* focused = juce::Component::getCurrentlyFocusedComponent();
    auto* peer = in != nullptr ? in->getPeer() : focused != nullptr ? focused->getPeer() : window_.getPeer();
    if (peer == nullptr)
        return false;
    const auto before = juce::ModifierKeys::currentModifiers;
    juce::ModifierKeys::currentModifiers = press.getModifiers();
    const auto used = peer->handleKeyPress(press);
    juce::ModifierKeys::currentModifiers = before;
    return used;
}

} // namespace daw::app
