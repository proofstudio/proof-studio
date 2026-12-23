// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <functional>
#include <memory>
#include <string>

namespace daw::engine
{

// Whether Windows' audio service answers.
//
// Opening a card asks it, on the message thread, and some days it does not
// answer for seconds or minutes: Proof's start stood still in AUDIOSES.DLL,
// an RPC waiting for its reply, until
// someone killed it. The same question is asked here, on a thread of its
// own, with a deadline: a card is opened only once the service has answered.
//
// One question at a time: one that never comes back keeps its thread, and
// no other is asked until it does.
class AudioService
{
public:
    // Returns once the service has answered. Windows' question by default; a
    // test gives one that waits.
    using Question = std::function<void()>;

    explicit AudioService(Question question = ask);

    // True when the service answered in the last second, or answers within
    // `waitMs`. Asks unless a question is already waiting.
    [[nodiscard]] bool answers(int waitMs);

    // How many questions were asked.
    [[nodiscard]] int asked() const;

    // What opening a card asks first: the shared mix format of the default
    // output, through the calls JUCE makes (an IAudioClient, IsFormatSupported).
    static void ask();

    // The name of Windows' default output, as the last ask() read it (UTF-8);
    // empty before, or when the service did not name it (the opening
    // window says the card it opens).
    [[nodiscard]] static std::string defaultOutput();

private:
    struct State;
    Question question_;
    std::shared_ptr<State> state_;
};

} // namespace daw::engine
