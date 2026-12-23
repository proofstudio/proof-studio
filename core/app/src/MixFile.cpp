// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "MixFile.h"

#include "daw/domain/commands/SampleCommands.h"
#include "daw/domain/commands/SetTrackVolume.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/mix/Measurement.h"
#include "daw/domain/serialization/Json.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace daw::app
{
namespace
{

using Stage = ui::MixHost::Stage;
using domain::Value;

constexpr int pollMs = 50;
constexpr double copilotWaitMs = 60000.0;
constexpr double settleMs = 1500.0;
constexpr double mixWaitMs = 900000.0;

juce::String toJuce(const std::string& text)
{
    return juce::String::fromUTF8(text.c_str());
}

std::string textAt(const Value& item, std::string_view key)
{
    const auto read = item.stringAt(key);
    return read ? read.value() : std::string{};
}

double numberAt(const Value& item, std::string_view key)
{
    const auto read = item.doubleAt(key);
    return read ? read.value() : 0.0;
}

const char* stageName(Stage stage)
{
    switch (stage)
    {
    case Stage::idle:
        return "idle";
    case Stage::measuring:
        return "mesure";
    case Stage::deciding:
        return "decision";
    case Stage::verifying:
        return "essai";
    case Stage::ready:
        return "pret";
    case Stage::failed:
        return "echec";
    }
    return "?";
}

// A file the entry gives as the song's original mix, heard as the master is:
// the same analyser, the whole file.
Value measured(const juce::File& file)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader{formats.createReaderFor(file)};
    if (reader == nullptr)
        return Value{};
    domain::mix::StreamAnalyser analyser{reader->sampleRate};
    constexpr int block = 8192;
    juce::AudioBuffer<float> buffer{2, block};
    for (juce::int64 at = 0; at < reader->lengthInSamples; at += block)
    {
        const auto count = static_cast<int>(std::min<juce::int64>(block, reader->lengthInSamples - at));
        static_cast<void>(reader->read(&buffer, 0, count, at, true, true));
        analyser.process(buffer.getReadPointer(0),
                         reader->numChannels > 1 ? buffer.getReadPointer(1) : buffer.getReadPointer(0),
                         static_cast<std::size_t>(count));
    }
    return analyser.finish().toValue();
}

Value measuresOf(const engine::MixRender::Measured* measured)
{
    if (measured == nullptr)
        return Value{};
    Value::Object tracks;
    for (const auto& [id, measure] : measured->tracks)
        tracks.emplace_back(id, measure.toValue());
    return Value::object({{"pistes", Value::object(std::move(tracks))},
                          {"master", measured->master.toValue()},
                          {"rendu", Value{measured->renderSeconds}}});
}

Value refusalsOf(const std::vector<domain::mix::Refusal>& refusals)
{
    Value::Array said;
    for (const auto& refusal : refusals)
        said.push_back(refusal.toValue());
    return Value::array(std::move(said));
}

} // namespace

MixFile::MixFile(MixSession& mix,
                 CopilotBridge* copilot,
                 domain::CommandBus& bus,
                 const domain::ProjectState& state,
                 ui::SampleHost& samples,
                 juce::File entry,
                 juce::File out,
                 std::function<void()> done)
    : mix_(mix)
    , copilot_(copilot)
    , bus_(bus)
    , state_(state)
    , samples_(samples)
    , done_(std::move(done))
    , entry_(std::move(entry))
    , out_(std::move(out))
{
    startedAtMs_ = juce::Time::getMillisecondCounterHiRes();
    startTimer(pollMs);
}

MixFile::~MixFile()
{
    stopTimer();
}

bool MixFile::prepare()
{
    const auto parsed = domain::json::read(entry_.loadFileAsString().toStdString());
    if (!parsed)
        return false;
    const auto& entry = parsed.value();
    if (const auto model = entry.boolAt("modele"); model)
        model_ = model.value();
    if (const auto terminal = entry.boolAt("terminal"); terminal)
        terminal_ = terminal.value();
    if (const auto renders = entry.stringAt("rendus"); renders)
    {
        renders_ = juce::File{toJuce(renders.value())};
        static_cast<void>(renders_.createDirectory());
    }
    const auto* list = entry.find("cas");
    if (list == nullptr || list->asArray() == nullptr)
        return false;
    for (const auto& item : *list->asArray())
    {
        Case song;
        song.id = textAt(item, "id");
        if (const auto* stems = item.find("pistes"); stems != nullptr && stems->asArray() != nullptr)
            for (const auto& stem : *stems->asArray())
                song.stems.push_back({textAt(stem, "nom"),
                                      juce::File{toJuce(textAt(stem, "fichier"))},
                                      numberAt(stem, "volumeDb"),
                                      numberAt(stem, "pan"),
                                      textAt(stem, "role")});
        if (const auto* settings = item.find("reglages");
            settings != nullptr && settings->asArray() != nullptr)
            for (const auto& setting : *settings->asArray())
            {
                song.settings.push_back(
                    {textAt(setting, "piste"), numberAt(setting, "ecartDb"), numberAt(setting, "ecartPan")});
            }
        if (const auto reference = item.stringAt("reference"); reference)
            song.reference = juce::File{toJuce(reference.value())};
        if (const auto part = item.doubleAt("part"); part)
            song.part = part.value();
        if (const auto* origins = item.find("origines"); origins != nullptr && origins->asArray() != nullptr)
            for (const auto& origin : *origins->asArray())
                if (const auto path = origin.asString(); path)
                    song.origins.emplace_back(toJuce(path.value()));
        cases_.push_back(std::move(song));
    }
    return !cases_.empty();
}

// One group of existing commands, the identifiers drawn here. A stem is a
// channel on an insert of its own, as a channel added to the rack is.
bool MixFile::build(const Case& song)
{
    std::vector<std::unique_ptr<domain::Command>> commands;
    Value::Array channels;
    for (const auto& stem : song.stems)
    {
        const auto sample = samples_.import(stem.file);
        if (!sample)
        {
            juce::Logger::writeToLog(toJuce("mix-file: " + song.id + ": " +
                                            stem.file.getFullPathName().toStdString() +
                                            " not imported: " + sample.error().message));
            return false;
        }
        const auto channel = domain::TrackId::generate();
        const auto insert = domain::TrackId::generate();
        commands.push_back(std::make_unique<domain::AddTrack>(channel, stem.name, stem.volumeDb, insert));
        commands.push_back(std::make_unique<domain::PlaceAudio>(
            domain::AudioClipId::generate(), channel, sample.value(), 0.0));
        if (stem.pan != 0.0)
            commands.push_back(std::make_unique<domain::SetTrackPan>(channel, stem.pan));
        if (const auto role = domain::mixRoleFromName(stem.role); role)
            commands.push_back(std::make_unique<domain::SetTrackRole>(channel, role));
        channels.push_back(Value::object({{"nom", Value{stem.name}},
                                          {"canal", Value{channel.toString()}},
                                          {"insert", Value{insert.toString()}}}));
    }
    for (const auto& setting : song.settings)
    {
        const domain::Track* found = nullptr;
        for (const auto* list : {&state_.tracks(), &state_.buses()})
            for (const auto& track : *list)
                if (track.name == setting.strip)
                    found = &track;
        if (found == nullptr)
        {
            juce::Logger::writeToLog(toJuce("mix-file: " + song.id + ": no strip named " + setting.strip));
            return false;
        }
        if (setting.gainDb != 0.0)
            commands.push_back(
                std::make_unique<domain::SetTrackVolume>(found->id, found->volumeDb + setting.gainDb));
        if (setting.panBy != 0.0)
            commands.push_back(std::make_unique<domain::SetTrackPan>(
                found->id, std::clamp(found->pan + setting.panBy, -1.0, 1.0)));
    }
    channels_ = Value::array(std::move(channels));
    if (commands.empty())
        return true;
    domain::GroupOptions group{};
    group.label = "banc du mixage";
    const auto applied = bus_.executeGroup(std::move(commands), group);
    if (!applied)
        juce::Logger::writeToLog(toJuce("mix-file: " + song.id + ": refused: " + applied.error().message));
    return applied.ok();
}

Value MixFile::strips(const domain::ProjectState& state)
{
    Value::Array all;
    for (const auto& track : state.tracks())
        all.push_back(track.toValue());
    for (const auto& bus : state.buses())
    {
        auto value = bus.toValue();
        static_cast<void>(value.set("bus", Value{true}));
        all.push_back(std::move(value));
    }
    auto master = state.master().toValue();
    static_cast<void>(master.set("master", Value{true}));
    all.push_back(std::move(master));
    return Value::array(std::move(all));
}

void MixFile::timerCallback()
{
    const auto now = juce::Time::getMillisecondCounterHiRes();
    if (!prepared_)
    {
        prepared_ = true;
        if (!prepare())
        {
            finish("the entry cannot be read, or lists no case");
            return;
        }
        bus_.clearHistory();
        juce::Logger::writeToLog("mix-file: " + juce::String(static_cast<int>(cases_.size())) +
                                 " cases, by " + (model_ ? "the model" : "the rules"));
        return;
    }

    if (step_ == Step::idle)
    {
        // By the model, its process has to be there first.
        if (model_ && (copilot_ == nullptr || !copilot_->canInterpret()))
        {
            if (now - startedAtMs_ > copilotWaitMs)
                finish("no copilot after 60 s: is DAW_IA_ANTHROPIC_API_KEY set?");
            return;
        }
        if (!build(cases_[next_]))
        {
            record(false);
            return;
        }
        step_ = Step::settling;
        stepAtMs_ = now;
        referenceAsked_ = false;
        return;
    }

    if (step_ == Step::settling)
    {
        if (now - stepAtMs_ < settleMs)
            return;
        // « Mixer comme ce morceau »: the reference separated and read into the direction, by the same
        // path as « Référence… », then its part; the mix reads it from there.
        if (const auto& reference = cases_[next_].reference; reference != juce::File{})
        {
            if (!referenceAsked_)
            {
                referenceAsked_ = true;
                mix_.setReference(reference.getFullPathName().toStdString());
                return;
            }
            if (state_.direction().references.empty())
            {
                if (now - stepAtMs_ > mixWaitMs)
                    record(true);
                return;
            }
            if (std::abs(state_.direction().amount - cases_[next_].part) > 1e-6)
            {
                mix_.setReferenceAmount(cases_[next_].part);
                return;
            }
        }
        mix_.setUseModel(model_);
        mix_.setMeasureInserts(true);
        if (terminal_)
            mix_.setAxes({}); // what the AI chose for the song before is not this one's
        stageAtMs_.clear();
        seen_ = Stage::idle;
        step_ = Step::mixing;
        stepAtMs_ = now;
        if (terminal_)
        {
            static_cast<void>(out_.getSiblingFile(out_.getFileName() + ".fini").deleteFile());
            static_cast<void>(out_.getSiblingFile(out_.getFileName() + ".attend")
                                  .replaceWithText(toJuce(cases_[next_].id)));
        }
        else
            mix_.start();
    }

    const auto stage = mix_.stage();
    if (stage != seen_)
    {
        seen_ = stage;
        stageAtMs_.emplace(stageName(stage), now);
    }
    // By the terminal: its last word said, then its proposal tried to the end, since it may still ask how the
    // mix went.
    if (terminal_ ? out_.getSiblingFile(out_.getFileName() + ".fini").existsAsFile() && !mix_.busy()
                  : stage == Stage::ready || stage == Stage::failed)
    {
        record(false);
        return;
    }
    if (now - stepAtMs_ > mixWaitMs)
    {
        mix_.cancel();
        record(true);
    }
}

void MixFile::record(bool timedOut)
{
    const auto& song = cases_[next_];
    const auto at = [this](const char* stage)
    {
        const auto found = stageAtMs_.find(stage);
        return found != stageAtMs_.end() ? found->second : 0.0;
    };
    const auto span = [&at](const char* from, const char* to)
    { return at(from) > 0.0 && at(to) > 0.0 ? Value{(at(to) - at(from)) / 1000.0} : Value{}; };
    const auto end = at("pret") > 0.0 ? "pret" : "echec";

    Value::Object origins;
    for (const auto& origin : song.origins)
        origins.emplace_back(origin.getFullPathName().toStdString(), measured(origin));

    Value::Object files;
    const auto keep = [this, &song, &files](const juce::File& rendered, const char* which)
    {
        if (renders_ == juce::File{} || !rendered.existsAsFile())
            return;
        const auto copy = renders_.getChildFile(toJuce(song.id + "-" + which + ".wav"));
        if (rendered.copyFileTo(copy))
            files.emplace_back(which, Value{copy.getFullPathName().toStdString()});
    };
    // An AI that broke down before it measured leaves the song before in the session: not this one's.
    const bool measured = !terminal_ || mix_.measuredNow();
    if (measured)
    {
        keep(mix_.beforeFile(), "avant");
        keep(mix_.afterFile(), "apres");
    }

    const auto* proposal = mix_.proposal();
    const auto* brief = measured ? mix_.brief() : nullptr;
    const auto* proposed = mix_.proposedState();
    const auto trim = mix_.masterTrimDb();
    const auto line = Value::object(
        {{"id", Value{song.id}},
         {"modele", Value{model_}},
         {"etape", Value{std::string{stageName(mix_.stage())}}},
         {"etat", Value{mix_.status()}},
         {"delai", Value{timedOut}},
         {"decidePar", proposal != nullptr ? Value{proposal->decidedBy} : Value{}},
         // Who would sign it if kept: the copilot for a model, the generator for the rules.
         {"auteur",
          proposal != nullptr ? Value{std::string{domain::describe(domain::mix::authorOf(*proposal))}}
                              : Value{}},
         {"secondes",
          Value::object({{"mesure", span("mesure", "decision")},
                         {"decision", span("decision", "essai")},
                         {"essai", span("essai", end)},
                         {"total", span("mesure", end)},
                         {"rendu", Value{mix_.measureSeconds()}},
                         {"copieMs", Value{mix_.prepareMs()}}})},
         {"jetons", mix_.usage().toValue()},
         {"refusPremierTour", refusalsOf(mix_.firstRefused())},
         {"refus", refusalsOf(mix_.refused())},
         {"proposition", proposal != nullptr ? proposal->toValue() : Value{}},
         {"brief", brief != nullptr ? brief->toValue() : Value{}},
         {"canaux", channels_},
         {"avant", measuresOf(measured ? mix_.before() : nullptr)},
         {"apres", measuresOf(measured ? mix_.after() : nullptr)},
         {"etatAvant", strips(state_)},
         {"etatApres", proposed != nullptr ? strips(*proposed) : Value{}},
         {"trimMaster", trim.has_value() ? Value{*trim} : Value{}},
         // The limiter of the master: what it was asked, and the loudness of the mix before
         // it, against which the bench reads each strip's balance.
         {"limiteur",
          mix_.mastering().has_value() ? Value::object({{"gainDb", Value{mix_.mastering()->gainDb}},
                                                        {"cibleLufs", Value{mix_.mastering()->targetLufs}},
                                                        {"arrete", Value{mix_.mastering()->held}},
                                                        {"mixLufs", Value{mix_.mixedLufs()}}})
                                       : Value{}},
         {"origines", Value::object(std::move(origins))},
         {"fichiers", Value::object(std::move(files))}});
    static_cast<void>(out_.appendText(toJuce(domain::json::write(line)) + "\n"));
    juce::Logger::writeToLog(
        toJuce("mix-file: " + song.id + " " + stageName(mix_.stage()) + ": " + mix_.status()));

    if (mix_.stage() == Stage::ready || terminal_)
        mix_.reject();
    while (bus_.canUndo() && bus_.undo().ok())
    {
    }
    bus_.clearHistory();

    step_ = Step::idle;
    ++next_;
    if (next_ == cases_.size())
        finish(juce::String(static_cast<int>(next_)) + " cases mixed");
}

void MixFile::finish(const juce::String& why)
{
    stopTimer();
    juce::Logger::writeToLog("mix-file: " + why);
    if (done_)
        done_();
}

} // namespace daw::app
