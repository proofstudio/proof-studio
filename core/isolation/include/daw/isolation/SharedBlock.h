// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/isolation/Block.h"

#include <juce_core/juce_core.h>

#include <memory>

namespace daw::isolation
{

// One Block in memory both processes see, and the two events that wake each
// side: Proof creates it, the host opens it by name. Windows only, like the
// product; elsewhere `create` and `open` give nothing.
class SharedBlock
{
public:
    [[nodiscard]] static std::unique_ptr<SharedBlock> create(const juce::String& name);
    [[nodiscard]] static std::unique_ptr<SharedBlock> open(const juce::String& name);
    ~SharedBlock();

    SharedBlock(const SharedBlock&) = delete;
    SharedBlock& operator=(const SharedBlock&) = delete;

    [[nodiscard]] Block& block() noexcept { return *block_; }
    [[nodiscard]] const juce::String& name() const noexcept { return name_; }

    // Proof's side.
    void wakeHost() noexcept;
    [[nodiscard]] void* answerEvent() const noexcept { return answer_; }

    // The host's side: true when woken, false after `milliseconds`.
    [[nodiscard]] bool waitForRequest(int milliseconds) noexcept;
    void wakeProof() noexcept;

private:
    SharedBlock(juce::String name, void* mapping, Block* block, void* request, void* answer);

    juce::String name_;
    void* mapping_{nullptr};
    Block* block_{nullptr};
    void* request_{nullptr};
    void* answer_{nullptr};
};

} // namespace daw::isolation
