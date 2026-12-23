// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "VoiceInput.h"

#include "RawKeyboard.h"
#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/live/Router.h"
#include "daw/domain/rights/Rights.h"
#include "daw/domain/serialization/Json.h"
#include "daw/engine/ProjectProjector.h"

#include <algorithm>
#include <utility>

namespace daw::app
{
namespace
{

using domain::Value;
using domain::voice::PushToTalk;

constexpr int tickMs = 33;
constexpr int installPollMs = 250;

juce::String fromUtf8(const std::string& text)
{
    return juce::String::fromUTF8(text.data(), static_cast<int>(text.size()));
}

std::string joined(const std::vector<std::string>& lines)
{
    std::string out;
    for (const auto& line : lines)
        out += (out.empty() ? std::string{} : domain::semicolon()) + line;
    return out;
}

} // namespace

VoiceInput::VoiceInput(Wiring wiring)
    : wiring_(std::move(wiring))
    , service_(wiring_.services, wiring_.replay)
{
    inFront = [] { return RawKeyboard::proofInFront(); };
    stage_ = service_.stage() == VoiceService::Stage::absent ? Stage::absent : Stage::idle;
}

VoiceInput::~VoiceInput()
{
    cancelPendingUpdate();
    stopTimer();
    mic_.discard();
    duck(false);
}

// --- the keys -----------------------------------------------------------------

void VoiceInput::keyEvent(int scanCode, bool extended, bool down, bool front, double seconds)
{
    {
        const std::lock_guard<std::mutex> lock{keysMutex_};
        keys_.push_back(Key{scanCode, extended, down, front, seconds});
    }
    triggerAsyncUpdate();
}

void VoiceInput::keyForTest(int scanCode, bool extended, bool down)
{
    keyEvent(scanCode, extended, down, true, domain::live::now());
}

void VoiceInput::absentForTest(bool absent)
{
    setStage(absent || service_.stage() == VoiceService::Stage::absent ? Stage::absent : Stage::idle);
}

void VoiceInput::handleAsyncUpdate()
{
    std::vector<Key> keys;
    {
        const std::lock_guard<std::mutex> lock{keysMutex_};
        keys.swap(keys_);
    }
    for (const auto& key : keys)
    {
        // A key pressed in another application is not for us: neither the
        // key that opens the microphone, nor another. Its release still
        // comes, and still ends what it began.
        if (key.down && !key.inFront)
            continue;
        apply(talk_.key(key.scanCode, key.extended, key.down, key.seconds), key.seconds);
    }
}

void VoiceInput::press()
{
    const auto now = domain::live::now();
    apply(talk_.button(true, now), now);
}

void VoiceInput::release()
{
    const auto now = domain::live::now();
    apply(talk_.button(false, now), now);
}

void VoiceInput::apply(const PushToTalk::Step& step, double seconds)
{
    if (step.openMicrophone)
    {
        heard_.reset();
        if (!domain::rights::allows(domain::rights::Feature::voice))
        {
            setStage(Stage::failed, domain::rights::refusal(domain::rights::Feature::voice));
            return;
        }
        service_.recheckInstalled();
        if (service_.stage() == VoiceService::Stage::absent ||
            service_.stage() == VoiceService::Stage::installing)
        {
            setStage(service_.stage() == VoiceService::Stage::absent ? Stage::absent : Stage::installing,
                     tr("La reconnaissance vocale n'est pas installée : le bouton l'installe. Le clavier "
                        "marche."));
            return;
        }
        juce::String error;
        if (!mic_.open(chosenMicrophone(), error))
        {
            juce::Logger::writeToLog("voix: " + error);
            setStage(Stage::failed, error.toStdString());
            return;
        }
        juce::Logger::writeToLog(juce::String::fromUTF8("voix: micro ouvert, « ") + mic_.openedName() +
                                 juce::String::fromUTF8(" »"));
        duck(true);
        service_.warmUp();
        levelDb_ = -100.0f;
        setStage(Stage::opening);
        startTimer(tickMs);
        return;
    }

    if (!step.closeMicrophone)
        return;

    duck(false);
    if (!mic_.isOpen())
    {
        // Opened nothing (not installed, no microphone): nothing to hear.
        talk_.transcribed();
        return;
    }
    if (step.ended != PushToTalk::Ended::released)
    {
        mic_.discard();
        juce::Logger::writeToLog("voix: " + describe(step.ended));
        setStage(Stage::idle, domain::voice::describe(step.ended));
        return;
    }

    auto samples = mic_.close();
    releasedAt_ = seconds;
    setStage(Stage::transcribing, tr("Je transcris…"));
    juce::Logger::writeToLog(
        "voix: " + juce::String{static_cast<double>(samples.size()) / app::Microphone::rate16k, 2} +
        juce::String::fromUTF8(" s entendues, envoyées au transcripteur"));
    service_.transcribe(samples,
                        projectNames(),
                        [this](bool ok, VoiceService::Heard result, std::string failure)
                        { heard(ok, std::move(result), std::move(failure)); });
    std::fill(samples.begin(), samples.end(), 0.0f); // the voice is kept nowhere
}

void VoiceInput::heard(bool ok, VoiceService::Heard result, std::string failure)
{
    talk_.transcribed();
    shownAt_ = domain::live::now();
    latency_ = shownAt_ - releasedAt_;
    if (!ok)
    {
        juce::Logger::writeToLog(fromUtf8("voix: " + failure));
        setStage(service_.stage() == VoiceService::Stage::absent ? Stage::absent : Stage::failed, failure);
        return;
    }
    juce::Logger::writeToLog(
        fromUtf8("voix: « " + result.text + " » en " + std::to_string(latency_) + " s (" +
                 (result.doubtful ? "douteuse : " + joined(result.reasons) : "sûre") + ")"));
    // Laid in the field of the person's AI, sure or not: they read it, and press Entrée.
    const auto doubt =
        result.doubtful ? tr("Relis-la avant Entrée : {1}.", joined(result.reasons)) : std::string{};
    const auto phrase = result.text;
    const auto sure = !result.doubtful;
    heard_ = std::move(result);
    setStage(Stage::idle, doubt);
    if (wiring_.lay)
        wiring_.lay(phrase, sure);
}

void VoiceInput::timerCallback()
{
    const auto now = domain::live::now();
    if (stage_ == Stage::opening || stage_ == Stage::listening)
    {
        levelDb_ = mic_.takePeakDb();
        if (stage_ == Stage::opening && mic_.hearing())
            setStage(Stage::listening);
        apply(talk_.tick(now), now);
        if (talk_.state() == PushToTalk::State::listening && inFront && !inFront())
            apply(talk_.focusLost(now), now);
        sendChangeMessage();
        return;
    }
    if (stage_ == Stage::installing)
    {
        if (service_.stage() == VoiceService::Stage::stopped)
            setStage(Stage::idle, tr("La reconnaissance vocale est installée."));
        else if (service_.stage() == VoiceService::Stage::failed)
            setStage(Stage::failed, service_.status());
        sendChangeMessage();
        return;
    }
    stopTimer();
}

// --- what is shown ---------------------------------------------------------------

void VoiceInput::setStage(Stage stage, std::string message)
{
    stage_ = stage;
    message_ = std::move(message);
    sendChangeMessage();
}

double VoiceInput::elapsed() const
{
    return talk_.state() == PushToTalk::State::listening ? domain::live::now() - talk_.heldSince() : 0.0;
}

// --- what leaves ----------------------------------------------------------------

void VoiceInput::install()
{
    service_.install();
    setStage(Stage::installing, tr("Installation de la reconnaissance vocale (environ 641 Mo)…"));
    startTimer(installPollMs);
}

void VoiceInput::duck(bool on)
{
    if (wiring_.projector != nullptr)
        wiring_.projector->setDucking(on ? duckDb : 0.0f);
}

std::vector<std::string> VoiceInput::projectNames() const
{
    std::vector<std::string> names;
    const auto add = [&names](const std::string& name)
    {
        if (!name.empty() && std::find(names.begin(), names.end(), name) == names.end())
            names.push_back(name);
    };
    for (const auto* tracks : {&wiring_.state.tracks(), &wiring_.state.buses()})
        for (const auto& track : *tracks)
        {
            add(track.name);
            for (const auto& plugin : track.plugins)
                add(plugin.ref.name);
        }
    for (const auto& plugin : wiring_.state.master().plugins)
        add(plugin.ref.name);
    for (const auto& pattern : wiring_.state.patterns())
        add(pattern.name);
    return names;
}

// --- the microphone chosen: this machine's ------------------------------------------

juce::File VoiceInput::choiceFile() const
{
    return wiring_.settings.getChildFile("micro.json");
}

juce::String VoiceInput::chosenMicrophone() const
{
    const auto inputs = mic_.inputs();
    const auto kept = juce::JSON::parse(choiceFile()).getProperty("micro", {}).toString();
    for (const auto& input : inputs)
        if (input.name == kept)
            return kept;
    return app::Microphone::defaultFrom(inputs);
}

std::vector<ui::VoiceHost::Microphone> VoiceInput::microphones() const
{
    std::vector<ui::VoiceHost::Microphone> out;
    for (const auto& input : mic_.inputs())
        out.push_back({input.name.toStdString(), input.bluetooth});
    return out;
}

std::string VoiceInput::microphone() const
{
    return chosenMicrophone().toStdString();
}

void VoiceInput::chooseMicrophone(const std::string& name)
{
    auto* object = new juce::DynamicObject();
    object->setProperty("micro", fromUtf8(name));
    static_cast<void>(choiceFile().replaceWithText(juce::JSON::toString(juce::var{object})));
    juce::Logger::writeToLog(fromUtf8("voix: micro choisi, « " + name + " »"));
    sendChangeMessage();
}

} // namespace daw::app
