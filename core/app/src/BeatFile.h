// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "BaseSession.h"
#include "daw/domain/base/Beat.h"
#include "daw/engine/ExportJob.h"
#include "daw/engine/RenderCopy.h"

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace daw::app
{

// --beat-file <entrée.json> --beat-sortie <dossier>: the songs of « Fais-moi un beat »
// for a blind listening, one plan after the other on the empty project the
// application opened. Each is written as the departure writes it, rendered whole to <dossier>/<id>.wav as
// Fichier > Exporter does, then refused: the next plan starts from the same empty project.
//
// Not a verification, as --mix-file is not: it checks nothing. No model is asked, nothing is paid; the
// voice and the son phare are only there when this machine's settings allow them, and none is waited for.
class BeatFile final : private juce::Timer
{
public:
    using MakeCopy = std::function<std::unique_ptr<engine::RenderCopy>()>;

    BeatFile(BaseSession& door, MakeCopy copy, juce::File entry, juce::File out, std::function<void()> done);
    ~BeatFile() override;

    BeatFile(const BeatFile&) = delete;
    BeatFile& operator=(const BeatFile&) = delete;
    BeatFile(BeatFile&&) = delete;
    BeatFile& operator=(BeatFile&&) = delete;

private:
    void timerCallback() override;
    [[nodiscard]] bool prepare();
    void finish(const juce::String& why);

    BaseSession& door_;
    MakeCopy copy_;
    juce::File entry_;
    juce::File out_;
    std::function<void()> done_;

    std::vector<std::pair<std::string, domain::beat::Plan>> plans_;
    std::size_t next_{0};
    bool prepared_{false};
    double writtenAtMs_{0.0}; // the beat on the card, its projection reconciling; 0: none yet
    std::unique_ptr<engine::ExportJob> job_;
    bool exported_{false};
    juce::String error_;
};

} // namespace daw::app
