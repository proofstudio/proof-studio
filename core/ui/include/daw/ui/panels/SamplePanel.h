// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/domain/command/CommandBus.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/model/ProjectObserver.h"
#include "daw/ui/model/SampleHost.h"
#include "daw/ui/model/SampleTuning.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace daw::ui
{

// The page of a sample: a sampler channel's
// sample, or an audio clip's. Its waveform with the part kept and the fades,
// reversed or normalized, its pitch, its stretch, the channel's volume and
// pan, and « Accorder en do ». Every gesture is one sample.edit (or one
// track.set_volume / track.set_pan), one Ctrl+Z: a handle or a value dragged
// is written when it is let go, so the engine renders once per gesture.
class SamplePanel final : public juce::Component, private juce::ChangeListener
{
public:
    SamplePanel(const Tokens& tokens,
                DawLookAndFeel& lookAndFeel,
                domain::CommandBus& bus,
                const domain::ProjectState& state,
                ProjectObserver& project,
                SampleHost& samples,
                SampleHost::Page page);
    ~SamplePanel() override;

    SamplePanel(const SamplePanel&) = delete;
    SamplePanel& operator=(const SamplePanel&) = delete;
    SamplePanel(SamplePanel&&) = delete;
    SamplePanel& operator=(SamplePanel&&) = delete;

    // Escape, or the sample gone from the project (removed, undone).
    std::function<void()> onClose;
    // At each refresh, the name its window's bar says: another sample dropped on the channel renames it.
    std::function<void(const std::string&)> onTitle;

    [[nodiscard]] const SampleHost::Page& page() const noexcept { return page_; }
    // The sample shown, as the project holds it now; nothing once it is gone.
    [[nodiscard]] const domain::SampleRef* sample() const;
    // « 808 », for the window's title.
    [[nodiscard]] std::string title() const;

    // For the verification: a control by its identifier (« reverse »,
    // « semitones », « tune », « keep », …), the waveform, and what the
    // tuning says.
    [[nodiscard]] juce::Component* control(std::string_view id) const;
    [[nodiscard]] juce::Component& wave() const;
    // Where a handle of the waveform is drawn, in the waveform's pixels:
    // « start », « end », « fadeIn », « fadeOut ».
    [[nodiscard]] juce::Point<int> handle(std::string_view which) const;
    [[nodiscard]] const std::optional<SampleTuning>& tuning() const noexcept { return tuning_; }
    // The last refusal or remark, in words; empty when all went well.
    [[nodiscard]] juce::String said() const;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    class Wave;
    class Steps;

    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    void refresh();
    [[nodiscard]] double bpm() const;
    [[nodiscard]] domain::sample::SampleEdit edit() const;
    // Writes the edit, or none when it changes nothing.
    void write(const domain::sample::SampleEdit& edit);
    void writePitch();
    void writeStretchValue();
    void tune(int targetClass);
    void listen(const domain::SampleRef& sample);
    [[nodiscard]] std::optional<int> tonic() const;

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    domain::CommandBus& bus_;
    const domain::ProjectState& state_;
    ProjectObserver& project_;
    SampleHost& samples_;
    SampleHost::Page page_;

    std::unique_ptr<Wave> wave_;
    juce::Label facts_;   // « 2,41 s · 44,1 kHz · stéréo »
    juce::Label summary_; // what the page plays: « joué : 1,20 s · −2 demi-tons · au tempo »
    juce::TextButton reverse_{tr("Inverser")};
    juce::TextButton normalize_{tr("Normaliser")};
    juce::Label pitchLabel_;
    std::unique_ptr<Steps> semitones_;
    std::unique_ptr<Steps> cents_;
    juce::Label stretchLabel_;
    juce::TextButton none_{tr("Aucun")};
    juce::TextButton tempo_{tr("Au tempo")};
    juce::TextButton ratio_{tr("Rapport##étirement")};
    std::unique_ptr<Steps> stretchValue_;
    juce::TextButton resample_{tr("Rééchantillonner")};
    juce::TextButton keepPitch_{tr("Étirer")};
    juce::Label channelLabel_;
    juce::Slider volume_;
    juce::Slider pan_;
    juce::TextButton tuneC_{tr("Accorder en do")};
    juce::TextButton tuneTonic_;
    juce::Label measured_;
    juce::TextButton before_{tr("▶ Avant")};
    juce::TextButton after_{tr("\xE2\x96\xB6 Après")};
    juce::TextButton keep_{tr("Garder")};
    juce::TextButton refuse_{tr("Refuser")};
    juce::TextButton listen_{tr("\xE2\x96\xB6 Écouter")};
    juce::Label said_;

    std::optional<SampleTuning> tuning_;
    domain::SampleRef tunedFrom_;              // the sample the proposal was made for, edit included
    std::optional<domain::GestureId> gesture_; // the channel's volume or pan, dragged
};

} // namespace daw::ui
