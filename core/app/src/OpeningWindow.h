// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_core/juce_core.h>

#include <memory>

namespace daw::ui
{
class Tokens;
}

namespace daw::app
{

// The window of Proof's opening: shown in the first
// milliseconds of the start, before the sound card is opened, and closed once
// the working window is there, behind it. It says the step in words (« La
// carte son : Haut-parleur (Realtek) », « Le projet », « Les plugins : 3 sur
// 20 ») and, from 2 s, the time gone by. When Windows' audio service does not
// answer, it says so and, after 10 s, offers « Ouvrir sans le son ».
//
// Win32 on a thread of its own, with its message loop and its drawing in GDI:
// the message thread is the one that stands still while the card opens. Its
// colours, sizes and typefaces are the tokens', read under the machine's
// theme. Windows only; elsewhere nothing is shown and nothing is waited for.
class OpeningWindow final
{
public:
    // What was seen, for --verify-ouverture: the times since initialise().
    struct Record
    {
        double shownMs{-1.0};
        double cardBeginMs{-1.0};
        double cardEndMs{-1.0};
        double elapsedFirstMs{-1.0}; // the time gone by, first shown
        double buttonMs{-1.0};
        double workShownMs{-1.0};
        double closedMs{-1.0};
        bool clicked{false};
        // When it closed: the working window above it, and in the foreground.
        bool workAbove{false};
        bool workInFront{false};
        juce::StringArray said;
    };

    // Message thread, once the theme is chosen: returns once the window is
    // on the screen, or could not be. A run nobody watches passes false: the
    // window is shown without taking the foreground, nor gives it.
    OpeningWindow(const ui::Tokens& tokens, double launchedMs, bool takesForeground);
    // Closes it, if close() did not.
    ~OpeningWindow();

    OpeningWindow(const OpeningWindow&) = delete;
    OpeningWindow& operator=(const OpeningWindow&) = delete;
    OpeningWindow(OpeningWindow&&) = delete;
    OpeningWindow& operator=(OpeningWindow&&) = delete;

    // False when Windows refused it: nothing then waits on a button nobody sees.
    [[nodiscard]] bool shown() const;

    // The step, in words; the same step said twice is said once.
    void say(const juce::String& step);

    // The card's opening, begun and done.
    void cardBegins();
    void cardEnds();

    // « Ouvrir sans le son », shown; true once clicked.
    void offerWithoutSound();
    [[nodiscard]] bool withoutSoundAsked() const;

    // --cliquer-sans-le-son: the button clicked half a second after it shows,
    // the click sent to the window's own procedure as a mouse would send it.
    void clickWhenOffered();

    // The working window shown and painted (its native handle): this one goes,
    // behind it.
    void close(void* workWindow);

    [[nodiscard]] static Record record();

private:
    struct Native;
    std::shared_ptr<Native> native_;
};

} // namespace daw::app
