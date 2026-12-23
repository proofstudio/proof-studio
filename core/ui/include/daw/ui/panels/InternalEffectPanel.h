// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Ids.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/model/ProjectObserver.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace daw::ui
{

// The panel of one of the DAW's own effects: Tracktion's
// equaliser and compressor have no editor, and a double-click on them in the
// flux opened nothing. A row per parameter of the effect, in its own units
// (hertz, decibels, a ratio, milliseconds), read from domain::internalEffects:
// the panel knows no effect by name. A drag is one plugin.set_parameter
// gesture, one Ctrl+Z; an undo moves the sliders back.
class InternalEffectPanel final : public juce::Component, private juce::ChangeListener
{
public:
    InternalEffectPanel(const Tokens& tokens,
                        DawLookAndFeel& lookAndFeel,
                        domain::CommandBus& bus,
                        const domain::ProjectState& state,
                        ProjectObserver& project,
                        domain::PluginId plugin);
    ~InternalEffectPanel() override;

    InternalEffectPanel(const InternalEffectPanel&) = delete;
    InternalEffectPanel& operator=(const InternalEffectPanel&) = delete;
    InternalEffectPanel(InternalEffectPanel&&) = delete;
    InternalEffectPanel& operator=(InternalEffectPanel&&) = delete;

    // The effect's name, for the window's title; empty when the plugin is not
    // one of the DAW's effects.
    [[nodiscard]] std::string title() const;
    // The slider of one parameter, for the verification.
    [[nodiscard]] juce::Slider* slider(std::string_view parameterId) const;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    struct Row
    {
        std::string id;
        juce::Label label;
        juce::Slider slider;
    };

    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void refresh();
    void endGesture();

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    domain::CommandBus& bus_;
    const domain::ProjectState& state_;
    ProjectObserver& project_;
    domain::PluginId plugin_;
    std::vector<std::unique_ptr<Row>> rows_;
    std::optional<domain::GestureId> gesture_;
};

} // namespace daw::ui
