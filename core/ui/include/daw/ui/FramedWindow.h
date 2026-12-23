// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <vector>

namespace daw::ui
{

class Tokens;
class Typography;

// What Proof's frame looks like: a bar with the window's name and a cross,
// a hairline around. The caller reads it from the tokens (frameLook); the
// plugin's host, which reads no tokens, gets it from Proof as a tree.
struct FrameLook
{
    juce::Colour background;
    juce::Colour bar;
    juce::Colour line;
    juce::Colour text;
    juce::Colour hover;
    int barHeight{0};
    int buttonWidth{0};
    int padding{0};
    int inset{0};
    int stroke{0};
    juce::Font font{juce::FontOptions{}};

    // A plugin's window: a trait of its track's colour along the top, and where it lives after
    // its name, quieter (« Insert 3 · Lead »). Transparent and empty for the other windows.
    juce::Colour mark; // transparent: no trait
    int markHeight{0};
    juce::Colour quiet;
    juce::String where;
    // Its switch in the bar, the dot of its case: shown when `bypassable`, filled with `on`
    // while it plays, a ring of `off` when bypassed.
    bool bypassable{false};
    bool bypassed{false};
    juce::Colour on;
    juce::Colour off;
    // Where its case is on the screen: the window opens beside it, not over it. Empty: centred.
    juce::Rectangle<int> beside;
    int nearGap{0};

    [[nodiscard]] juce::ValueTree asTree() const;
    // The face is the receiver's own (the host links Host Grotesk); the
    // tree carries its height.
    [[nodiscard]] static FrameLook fromTree(const juce::ValueTree& tree, const juce::Typeface::Ptr& face);
};

// From Proof's tokens: in Proof only, never in the plugin's host.
[[nodiscard]] FrameLook frameLook(const Tokens& tokens, const Typography& typography);

// A window of Proof outside its main window: a
// plugin's, an effect's panel, the big piano roll. No title bar of Windows: a
// bar drawn as Proof draws, which Windows moves, snaps and resizes through
// findControlAtPoint, as it does the main window. Out of the taskbar and of
// Alt+Tab, and owned by Proof's main window, in this process or not: above it,
// hidden with it when it is minimised.
class FramedWindow : public juce::DocumentWindow
{
public:
    FramedWindow(const juce::String& title, FrameLook look);
    ~FramedWindow() override;

    // What the window shows under its bar. The window follows its size when it
    // changes it (a plugin asking for another), and gives it the room left when
    // the window is resized. nullptr lets go of the last one (deleted if owned).
    void hold(juce::Component* held, bool owned);
    [[nodiscard]] juce::Component* held() const;

    // A component of the caller's in the bar, left of the cross: the roll's
    // « Rattacher ».
    void addToBar(juce::Component& component, int width);

    // Owned by that native window (a juce::ComponentPeer's handle), in this
    // process or another. The window has to be on the desktop already.
    void ownedBy(void* nativeOwner);

    std::function<void()> onClose;
    // The switch of a plugin's window (look.bypassable): a click asks; Proof answers with setBypassed.
    std::function<void()> onBypass;
    void setBypassed(bool bypassed);
    // What it paints (its trait, where it lives, its switch): for the verification.
    [[nodiscard]] const FrameLook& look() const noexcept { return look_; }

    void closeButtonPressed() override;
    void setName(const juce::String& name) override;
    void paint(juce::Graphics& g) override;
    [[nodiscard]] WindowControlKind findControlAtPoint(juce::Point<float> point) const override;
    [[nodiscard]] int getDesktopWindowStyleFlags() const override;
    void resized() override;

protected:
    // True while the window lays out its own content (its border dragged, its size set): the content's
    // bounds change then because the window's did, not because the plugin asked for a size. A window
    // placed again on the screen at each change followed the hand back to the centre.
    [[nodiscard]] bool layingOut() const noexcept { return layingOut_; }

    // The first placing of a plugin's window, beside its case: right of it, else left of it,
    // within `available`; once only, a window the hand moved stays where it is. `centred` otherwise.
    [[nodiscard]] juce::Point<int>
    firstPlace(juce::Point<int> centred, int width, int height, juce::Rectangle<int> available);
    // Where its case is on the screen, empty when none: the screen to place it on.
    [[nodiscard]] juce::Rectangle<int> besideArea() const noexcept { return look_.beside; }

private:
    class Frame;
    bool layingOut_{false};
    bool placed_{false}; // firstPlace: placed once, it is not centred again

    Frame* frame_{nullptr};
    FrameLook look_;
    std::unique_ptr<juce::Button> bypass_; // after look_: it reads it

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FramedWindow)
};

} // namespace daw::ui
