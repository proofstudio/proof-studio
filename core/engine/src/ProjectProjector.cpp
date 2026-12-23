// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/ProjectProjector.h"

#include "HostedParameters.h"
#include "daw/domain/commands/TransportCommands.h"
#include "daw/domain/midi/Midi.h"
#include "daw/domain/project/InternalEffects.h"
#include "daw/engine/EchoPlugin.h"
#include "daw/engine/FluxTap.h"
#include "daw/engine/Isolation.h"
#include "daw/engine/LimiterPlugin.h"
#include "daw/engine/LiveInput.h"
#include "daw/engine/MeterTap.h"
#include "daw/engine/ReverbPlugin.h"
#include "daw/engine/SampleRender.h"
#include "daw/engine/SampledInstrument.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace daw::engine
{
namespace
{

// The domain identifier, carried inside the Tracktion track state. This is the
// binding between the two worlds, and it is the only thing the Edit knows
// about the domain.
const juce::Identifier domainTrackIdProperty{"dawDomainTrackId"};

// Same idea one level down: a hosted plugin carries the domain identifier of the
// instance it projects, so a chain is bound by identity and never by position.
// Removing a plugin in the middle cannot make the projector write a state into
// the wrong plugin.
const juce::Identifier domainPluginIdProperty{"dawDomainPluginId"};

// Which of the Tracktion plugins an internal effect is made of: "hp" or "eq"
// for the equaliser, "comp" for the compressor.
const juce::Identifier internalPartProperty{"dawInternalPart"};

// And one level further: a clip carries the key of what it lays down, a
// placement and a row, or the auditioned row in pattern mode. Clips are bound
// by it, so moving one placement moves one clip and rebuilds nothing else.
const juce::Identifier domainClipKeyProperty{"dawDomainClipKey"};

// The sampler a sampler channel plays through carries the digest of the sample
// it holds, and the key of its edit: a different one is a different sound, and
// the only reason to touch it.
const juce::Identifier domainSampleProperty{"dawDomainSample"};

// What a sample sounds as at that tempo: its digest, and the key of its edit.
// What a sound or a clip played while its edit renders elsewhere is named by, after its own name.
const juce::String pendingSuffix{":en-attente"};

std::string soundName(const domain::SampleRef& sample, double bpm)
{
    return sample.edit.has_value() ? sample.blob.digest + "-" + sampleEditKey(*sample.edit, bpm)
                                   : sample.blob.digest;
}

// A domain track that plays is up to three Tracktion tracks, all with
// its identifier and told apart by this role:
//   ""       the strip: no clip, the user's inserts after the instrument, the
//            effects of the DAW, the fader, the sends, the route, the meter.
//            It is what the rest of the application finds by identifier.
//   "notes"  plays the patterns through the instrument (the 4OSC fallback, a
//            sampler, the user's VST and whatever comes before it), into the
//            strip;
//   "audio"  plays the recordings, made with the first one, into the strip.
// An instrument replaces whatever audio reaches it, so the recordings cannot
// sit on the notes' track; and a plugin of the user's has a state, so it
// cannot be put on both. Tracktion sums the two into the strip before its
// chain, the way it sums the channels of a bus: every insert of the strip
// treats the notes and the recordings alike, once.
const juce::Identifier domainRoleProperty{"dawDomainRole"};

juce::String roleOf(ProjectProjector::Part part)
{
    switch (part)
    {
    case ProjectProjector::Part::notes:
        return "notes";
    case ProjectProjector::Part::recordings:
        return "audio";
    case ProjectProjector::Part::strip:
        break;
    }
    return {};
}

// A send is bound by the bus it goes to, the way the domain keys it: an
// AuxSend carries that bus's identifier.
const juce::Identifier domainSendBusProperty{"dawDomainSendBus"};

// The master's fader: our own VolumeAndPan in the master chain, in front of
// the master's tap, so that the master meter reads what leaves the Edit.
// Tracktion's master volume stays at unity behind it.
const juce::Identifier masterFaderProperty{"dawMasterFader"};

// The note that plays a sample at its own pitch. A lit cell plays the channel
// pitch, which is middle C unless the user changed it — so a drum sample
// dropped on the rack sounds as it was recorded.
constexpr int samplerRootNote = 60;

juce::String toJuce(const std::string& text)
{
    return juce::String::fromUTF8(text.c_str(), static_cast<int>(text.size()));
}

} // namespace

ProjectProjector::ProjectProjector(tracktion::Edit& edit,
                                   const domain::ProjectState& state,
                                   PluginCatalogue* catalogue,
                                   ContentStore* contentStore)
    : edit_{edit}
    , state_{state}
    , catalogue_{catalogue}
    , contentStore_{contentStore}
    , transport_{edit}
{
}

ProjectProjector::~ProjectProjector()
{
    if (!alone_)
        return;
    isolation::changes().removeChangeListener(this);
    for (const auto& token : starting_)
        isolation::dropAlone(token);
}

void ProjectProjector::startHostsAlone()
{
    if (!alone_)
        isolation::changes().addChangeListener(this);
    alone_ = true;
}

void ProjectProjector::changeListenerCallback(juce::ChangeBroadcaster*)
{
    if (!starting_.empty())
        reconcile();
}

bool ProjectProjector::applyTransport(const domain::Receipt& receipt)
{
    const bool transport = receipt.type == domain::TransportPlay::commandType ||
                           receipt.type == domain::TransportStop::commandType ||
                           receipt.type == domain::TransportSetPosition::commandType ||
                           receipt.type == domain::TransportSetLoop::commandType ||
                           receipt.type == domain::TransportSetMode::commandType;
    if (!transport)
        return false;

    // The person asked for the project: whatever was listened to leaves
    // first, and the command then applies to the project as it is.
    if (listening())
    {
        auditions_.clear();
        listenLoop_.reset();
        listenInPlace_ = false;
        reconcile();
        if (onListeningEnded)
            onListeningEnded();
    }

    // The transport is not project state: it is never serialized, never
    // undone, and the engine moves it on its own. It is therefore driven by
    // the commands themselves and never by a reconciliation, which is also
    // what keeps an edit made while playing from restarting playback.
    if (receipt.type == domain::TransportPlay::commandType)
    {
        // Timed, and the number is written down: starting playback builds the
        // playback graph on this thread, so whatever it costs is time the
        // interface is frozen and the user reads as latency.
        const auto before = juce::Time::getMillisecondCounterHiRes();
        transport_.play();
        const auto cost = juce::Time::getMillisecondCounterHiRes() - before;

        juce::Logger::writeToLog("transport: play() held the message thread for " + juce::String(cost, 1) +
                                 " ms");
        return true;
    }

    if (receipt.type == domain::TransportStop::commandType)
    {
        transport_.stop();

        // The command has already moved the domain's playhead back to the
        // start; the engine follows it rather than deciding on its own.
        transport_.setPosition(state_.transport().positionBeats);
        return true;
    }

    if (receipt.type == domain::TransportSetPosition::commandType)
    {
        transport_.setPosition(state_.transport().positionBeats);
        return true;
    }

    if (receipt.type == domain::TransportSetLoop::commandType)
    {
        reconcileLoop(true);
        return true;
    }

    if (receipt.type == domain::TransportSetMode::commandType)
    {
        // The one transport command that changes what the Edit holds: pattern
        // mode lays the auditioned pattern alone at beat 0, song mode lays the
        // arrangement. Both are what reconcile() already computes from the
        // mode, and the loop comes with it.
        reconcile();
        transport_.setPosition(state_.transport().positionBeats);
        return true;
    }

    return false;
}

void ProjectProjector::onExecuted(const domain::Receipt& receipt)
{
    if (applyTransport(receipt))
        return;

    // The bus applies a whole group before it sends its first receipt (CommandBus::executeGroupEntry):
    // the state the first one finds is the final one, and the others have nothing left to lay down.
    // Two thousand notes written in one group used to be two thousand reconciliations, 2.7 s of the
    // message thread (--verify-qualite).
    if (receipt.group.has_value() && receipt.group->id == reconciledGroup_)
        return;
    reconciledGroup_ = receipt.group.has_value() ? receipt.group->id : domain::GroupId{};

    reconcile();
}

void ProjectProjector::onCoalesced(const domain::Receipt& receipt)
{
    if (applyTransport(receipt))
        return;

    reconciledGroup_ = {};
    reconcile();
}

void ProjectProjector::onUndone(const domain::Receipt& receipt)
{
    static_cast<void>(receipt);
    reconciledGroup_ = {};
    reconcile();
}

void ProjectProjector::onRedone(const domain::Receipt& receipt)
{
    static_cast<void>(receipt);
    reconciledGroup_ = {};
    reconcile();
}

void ProjectProjector::listen(std::vector<Audition> auditions,
                              double loopStartBeats,
                              double loopEndBeats,
                              bool inPlace)
{
    // The person's playback going: heard where it plays, at the playhead's next pass,
    // their loop and playhead untouched. The rows are rewritten here as for any edit while playing; an
    // automatic loop (PAT, the song's end) reaches the end heard (reconcileLoop).
    if (inPlace && (listenInPlace_ || (state_.transport().playing && !listenLoop_.has_value())))
    {
        auditions_ = std::move(auditions);
        listenInPlace_ = true;
        inPlaceEnd_ = loopEndBeats;
        reconcile();
        return;
    }
    listenInPlace_ = false; // another trial, not in place: it takes the loop

    constexpr double epsilon = 1e-9;
    const bool moved = !listenLoop_.has_value() || std::abs(listenLoop_->first - loopStartBeats) > epsilon ||
                       std::abs(listenLoop_->second - loopEndBeats) > epsilon;

    auditions_ = std::move(auditions);
    listenLoop_ = std::make_pair(loopStartBeats, loopEndBeats);
    reconcile(); // only the rows listened to are rewritten
    reconcileLoop(true);

    auto& engineTransport = edit_.getTransport();
    if (moved || !engineTransport.isPlaying())
        transport_.setPosition(loopStartBeats);
    if (!engineTransport.isPlaying())
        transport_.play();
}

void ProjectProjector::stopListening()
{
    if (!listening())
        return;

    auditions_.clear();
    listenLoop_.reset();
    const auto inPlace = std::exchange(listenInPlace_, false);
    reconcile(); // its loop as it was, the automatic one too
    if (inPlace)
        return; // the person's playback goes on as it went
    reconcileLoop(true);

    // Where the domain says the transport is. It plays only if the person had
    // it playing before listening.
    const auto& transport = state_.transport();
    if (!transport.playing)
    {
        transport_.stop();
        transport_.setPosition(transport.positionBeats);
    }
}

const std::vector<domain::Track>& ProjectProjector::heardTracks() const
{
    // No voice, the project's own: nothing copied at each pass.
    if (std::none_of(auditions_.begin(),
                     auditions_.end(),
                     [](const Audition& audition) { return audition.voice.has_value(); }))
        return state_.tracks();
    heard_ = state_.tracks();
    for (const auto& audition : auditions_)
        if (audition.voice.has_value() &&
            std::none_of(heard_.begin(),
                         heard_.end(),
                         [&audition](const domain::Track& track) { return track.id == audition.voice->id; }))
            heard_.push_back(*audition.voice);
    return heard_;
}

bool ProjectProjector::isVoice(domain::TrackId id) const
{
    return state_.findTrack(id) == nullptr &&
           std::any_of(auditions_.begin(),
                       auditions_.end(),
                       [&id](const Audition& audition)
                       { return audition.voice.has_value() && audition.voice->id == id; });
}

tracktion::AudioTrack* ProjectProjector::findTrack(const domain::TrackId& id, Part part) const
{
    const auto wanted = toJuce(id.toString());
    const auto role = roleOf(part);

    // During a pass, the index built once for it: each look walked the 128 tracks of a big
    // project.
    if (index_.has_value())
    {
        const auto found = index_->find({wanted, role});
        return found != index_->end() ? found->second : nullptr;
    }

    for (auto* track : tracktion::getAudioTracks(edit_))
    {
        if (track != nullptr && track->state.getProperty(domainTrackIdProperty).toString() == wanted &&
            track->state.getProperty(domainRoleProperty).toString() == role)
            return track;
    }
    return nullptr;
}

tracktion::AudioTrack* ProjectProjector::createTrackFor(const domain::TrackId& id, Part part)
{
    const auto before = tracktion::getAudioTracks(edit_);
    // A set, not Array::contains: the opening of 64 channels (128 tracks) cost a cube of comparisons.
    const std::set<tracktion::AudioTrack*> known(before.begin(), before.end());
    edit_.ensureNumberOfAudioTracks(before.size() + 1);

    for (auto* track : tracktion::getAudioTracks(edit_))
    {
        if (track != nullptr && known.count(track) == 0)
        {
            track->state.setProperty(domainTrackIdProperty, toJuce(id.toString()), nullptr);
            if (index_.has_value())
                (*index_)[{toJuce(id.toString()), roleOf(part)}] = track;
            if (part != Part::strip)
            {
                track->state.setProperty(domainRoleProperty, roleOf(part), nullptr);

                // A part only plays: unity, centred, at the balance law, so
                // the strip receives exactly what the notes or the recordings
                // make. A constant-power centre would take 3 dB off.
                if (auto* volume = track->getVolumePlugin(); volume != nullptr)
                {
                    volume->setPanLaw(busPanLaw);
                    volume->setVolumeDb(0.0f);
                    volume->setPan(0.0f);
                }
            }
            return track;
        }
    }
    return nullptr;
}

void ProjectProjector::applyMix(tracktion::AudioTrack& target, const domain::Track& source)
{
    target.setName(toJuce(source.name));

    if (auto* volume = target.getVolumePlugin(); volume != nullptr)
    {
        volume->setVolumeDb(static_cast<float>(source.volumeDb));

        // The law is written before the position, and on every projection: an
        // Edit built elsewhere, or a Tracktion default moved by another part of
        // the process, would otherwise decide the stereo image of this project.
        //
        // A channel places a source: constant power, -3 dB at the centre. A bus
        // carries a stereo mix already placed: its pan is a balance, unity at
        // the centre — the constant-power law there would take 3 dB off every
        // signal going through, once per bus, which the render measured.
        volume->setPanLaw(state_.isBus(source.id) ? busPanLaw : panLaw);
        volume->setPan(static_cast<float>(source.pan));
    }
}

int ProjectProjector::busNumber(const domain::TrackId& bus) const
{
    const auto index = state_.busIndex(bus);
    return index ? static_cast<int>(index.value()) : -1;
}

domain::Value ProjectProjector::routeValue(const domain::Track& source) const
{
    domain::Value::Array sends;
    for (const auto& send : source.sends)
    {
        sends.push_back(domain::Value::object(
            {{"bus", domain::Value{send.bus.toString()}},
             {"levelDb", domain::Value{send.levelDb}},
             {"number", domain::Value{static_cast<std::int64_t>(busNumber(send.bus))}}}));
    }

    return domain::Value::object(
        {{"audible", domain::Value{audible(source.id)}},
         {"output", domain::Value{source.output.toString()}},
         {"sends", domain::Value::array(std::move(sends))},
         {"number",
          domain::Value{static_cast<std::int64_t>(state_.isBus(source.id) ? busNumber(source.id) : -1)}}});
}

void ProjectProjector::applyRoute(tracktion::AudioTrack& target, const domain::Track& source)
{
    // Tracktion's own mute, not a volume of -100 dB: it silences the clips and
    // the instrument that plays them, and it leaves the fader alone, so
    // unmuting gives the track back exactly where the user left it. What it
    // is given is whether the strip is heard, mute and solo together.
    target.setMute(!audible(source.id));

    // The output: a bus, or the default device, which is the master.
    auto* destination = source.output.isNil() ? nullptr : findTrack(source.output, Part::strip);
    if (destination != nullptr)
    {
        if (!target.getOutput().outputsToDestTrack(*destination))
            target.getOutput().setOutputToTrack(destination);
    }
    else if (!target.getOutput().usesDefaultAudioOut())
    {
        target.getOutput().setOutputToDefaultDevice(false);
    }

    // The sends: one AuxSend per bus, bound by the bus's identifier, placed
    // right after the fader so that they are post-fader.
    for (auto* aux : target.pluginList.getPluginsOfType<tracktion::AuxSendPlugin>())
    {
        if (aux == nullptr)
            continue;
        const auto bus = aux->state.getProperty(domainSendBusProperty).toString();
        const bool kept =
            std::any_of(source.sends.begin(),
                        source.sends.end(),
                        [&bus](const domain::Send& send) { return toJuce(send.bus.toString()) == bus; });
        if (!kept)
            aux->deleteFromParent();
    }

    for (const auto& send : source.sends)
    {
        const auto number = busNumber(send.bus);
        if (number < 0)
            continue;

        tracktion::AuxSendPlugin* aux = nullptr;
        for (auto* candidate : target.pluginList.getPluginsOfType<tracktion::AuxSendPlugin>())
        {
            if (candidate != nullptr &&
                candidate->state.getProperty(domainSendBusProperty).toString() == toJuce(send.bus.toString()))
                aux = candidate;
        }

        if (aux == nullptr)
        {
            auto created = edit_.getPluginCache().createNewPlugin(tracktion::AuxSendPlugin::create());
            aux = dynamic_cast<tracktion::AuxSendPlugin*>(created.get());
            if (aux == nullptr)
                continue;

            aux->state.setProperty(domainSendBusProperty, toJuce(send.bus.toString()), nullptr);
            const auto plugins = target.pluginList.getPlugins();
            auto* fader = target.getVolumePlugin();
            const auto after = fader != nullptr ? plugins.indexOf(fader) + 1 : plugins.size();
            target.pluginList.insertPlugin(created, after, nullptr);
        }

        if (aux->busNumber.get() != number)
            aux->busNumber = number;
        if (!juce::approximatelyEqual(aux->getGainDb(), static_cast<float>(send.levelDb)))
            aux->setGainDb(static_cast<float>(send.levelDb));
    }
}

void ProjectProjector::ensureAuxReturn(tracktion::AudioTrack& track, int number)
{
    const auto returns = track.pluginList.getPluginsOfType<tracktion::AuxReturnPlugin>();
    if (returns.size() == 1 && returns.getFirst() != nullptr &&
        track.pluginList.getPlugins().getFirst() == returns.getFirst())
    {
        if (returns.getFirst()->busNumber.get() != number)
            returns.getFirst()->busNumber = number;
        return;
    }

    for (auto* existing : returns)
    {
        if (existing != nullptr)
            existing->deleteFromParent();
    }

    auto created = edit_.getPluginCache().createNewPlugin(tracktion::AuxReturnPlugin::xmlTypeName, {});
    if (auto* aux = dynamic_cast<tracktion::AuxReturnPlugin*>(created.get()); aux != nullptr)
    {
        aux->busNumber = number;
        track.pluginList.insertPlugin(created, 0, nullptr);
    }
}

void ProjectProjector::reconcileBus(const domain::Track& bus,
                                    std::vector<std::pair<domain::TrackId, domain::Value>>& projected)
{
    auto* target = findTrack(bus.id, Part::strip);
    if (target == nullptr)
        target = createTrackFor(bus.id, Part::strip);
    if (target == nullptr)
        return;

    const auto snapshot = domain::Value::object({{"track", bus.toValue()}, {"route", routeValue(bus)}});
    const auto previous = std::find_if(
        projected_.begin(), projected_.end(), [&bus](const auto& entry) { return entry.first == bus.id; });
    const bool isNew = previous == projected_.end();
    const auto partChanged = [&](std::string_view part)
    {
        const auto* before = isNew ? nullptr : previous->second.find(part);
        const auto* now = snapshot.find(part);
        return before == nullptr || now == nullptr || !(*before == *now);
    };

    const bool routeChanged = partChanged("route");
    if (partChanged("track") || routeChanged || heldWaiting(bus))
    {
        applyMix(*target, bus);
        ensureAuxReturn(*target, busNumber(bus.id));
        reconcilePlugins(target->pluginList, bus, 1, toJuce(bus.id.toString()), false);
        applyRoute(*target, bus);
    }

    ensureFaderTap(target->pluginList,
                   target->getVolumePlugin(),
                   toJuce(bus.id.toString()),
                   false,
                   state_.isAudible(bus.id));
    ensureMeterTap(target->pluginList, toJuce(bus.id.toString()), state_.isAudible(bus.id));
    projected.emplace_back(bus.id, snapshot);
}

void ProjectProjector::reconcileSidechains()
{
    // After every strip is there (schema 13): the strip an internal compressor listens to is
    // routed by Tracktion into its third channel, the trigger. A strip that is gone: its own again.
    const auto apply = [this](tracktion::PluginList& list, const domain::Track& strip)
    {
        for (const auto& instance : strip.plugins)
        {
            if (instance.ref.format != domain::PluginRef::internalFormat ||
                instance.ref.identifier != domain::internal::compressor)
                continue;
            for (auto* part : partsOf(list, instance.id))
            {
                auto* comp = dynamic_cast<tracktion::CompressorPlugin*>(part);
                if (comp == nullptr)
                    continue;
                tracktion::EditItemID heard;
                if (instance.sidechain.has_value())
                {
                    if (auto* source = findTrack(*instance.sidechain, Part::strip); source != nullptr)
                        heard = source->itemID;
                }
                if (comp->getSidechainSourceID() != heard)
                {
                    comp->setSidechainSourceID(heard);
                    if (heard.isValid() && comp->getNumWires() == 0)
                        comp->guessSidechainRouting();
                }
                if (comp->useSidechainTrigger.get() != heard.isValid())
                    comp->useSidechainTrigger = heard.isValid();
            }
        }
    };
    for (const auto& bus : state_.buses())
    {
        if (auto* target = findTrack(bus.id, Part::strip); target != nullptr)
            apply(target->pluginList, bus);
    }
    for (const auto& track : state_.tracks())
    {
        if (auto* target = findTrack(track.id, Part::strip); target != nullptr)
            apply(target->pluginList, track);
    }
}

void ProjectProjector::removeUnknownTracks()
{
    // Any audio track without a known domain identifier is removed, including
    // the one Tracktion creates with a new Edit. The domain decides what
    // exists; the Edit never keeps a track of its own. A bus is known too.
    const auto& heard = heardTracks(); // once: with a voice, each call copies the channels
    for (auto* track : tracktion::getAudioTracks(edit_))
    {
        if (track == nullptr)
            continue;

        const auto marker = track->state.getProperty(domainTrackIdProperty).toString();
        const auto matches = [&marker](const domain::Track& source)
        { return toJuce(source.id.toString()) == marker; };
        const bool known = std::any_of(heard.begin(), heard.end(), matches) ||
                           std::any_of(state_.buses().begin(), state_.buses().end(), matches);
        if (!known)
        {
            edit_.deleteTrack(track);
            releaseRemovedSoon();
        }
    }
}

void ProjectProjector::reconcileMaster()
{
    const auto& master = state_.master();
    auto& list = edit_.getMasterPluginList();

    // Our fader, created once, kept in front of the tap.
    tracktion::VolumeAndPanPlugin* fader = nullptr;
    for (auto* candidate : list.getPluginsOfType<tracktion::VolumeAndPanPlugin>())
    {
        if (candidate != nullptr && candidate->state.hasProperty(masterFaderProperty))
            fader = candidate;
    }
    if (fader == nullptr)
    {
        auto created = edit_.getPluginCache().createNewPlugin(tracktion::VolumeAndPanPlugin::create());
        fader = dynamic_cast<tracktion::VolumeAndPanPlugin*>(created.get());
        if (fader != nullptr)
        {
            fader->state.setProperty(masterFaderProperty, true, nullptr);
            list.insertPlugin(created, -1, nullptr);
        }
    }

    const auto snapshot = master.toValue();
    if (!(snapshot == projectedMaster_) || heldWaiting(master))
    {
        const auto afterChain = reconcilePlugins(list, master, 0, MeterTapPlugin::masterStrip, false);

        if (fader != nullptr)
        {
            // The fader after the inserts and their taps: a limiter on the
            // master sees the mix, and the fader sets what leaves it.
            const auto plugins = list.getPlugins();
            if (const auto at = plugins.indexOf(fader); at != afterChain)
            {
                const tracktion::Plugin::Ptr keep{fader};
                fader->removeFromParent();
                list.insertPlugin(keep, at < afterChain ? afterChain - 1 : afterChain, nullptr);
            }

            // A master pan is a balance: unity at the centre, the linear law.
            fader->setPanLaw(busPanLaw);
            fader->setPan(static_cast<float>(master.pan));
            fader->setVolumeDb(master.muted ? static_cast<float>(domain::ProjectState::minVolumeDb)
                                            : static_cast<float>(master.volumeDb));
        }
        projectedMaster_ = snapshot;
    }

    if (auto volume = edit_.getMasterVolumePlugin(); volume != nullptr)
    {
        if (volume->getVolumeDb() != duckDb_)
            volume->setVolumeDb(duckDb_);

        // A master pan is a balance, not a placement: unity at the centre,
        // which only the linear law gives. Written, never left to the global.
        if (volume->getPanLaw() != tracktion::PanLawLinear)
            volume->setPanLaw(tracktion::PanLawLinear);
        if (volume->getPan() != 0.0f)
            volume->setPan(0.0f);
    }

    // The master measures what leaves the Edit: after its inserts and its
    // fader, before Tracktion's master volume, which stays at unity.
    ensureFaderTap(list, fader, MeterTapPlugin::masterStrip, false, !master.muted);
    ensureMeterTap(list, MeterTapPlugin::masterStrip, !master.muted);
}

void ProjectProjector::setDucking(float db)
{
    duckDb_ = db;
    if (auto volume = edit_.getMasterVolumePlugin(); volume != nullptr && volume->getVolumeDb() != db)
        volume->setVolumeDb(db);
}

void ProjectProjector::ensureMeterTap(tracktion::PluginList& list, const juce::String& strip, bool audible)
{
    const auto taps = list.getPluginsOfType<MeterTapPlugin>();
    const auto plugins = list.getPlugins();

    // Last, so that it measures what the strip sends out: after the plugins,
    // after the fader and the pan.
    if (taps.size() == 1 && taps.getFirst() != nullptr && taps.getFirst()->strip() == strip &&
        plugins.getLast() == taps.getFirst())
    {
        taps.getFirst()->setAudible(audible);
        return;
    }

    for (auto* tap : taps)
    {
        if (tap != nullptr)
            tap->deleteFromParent();
    }

    if (auto plugin = edit_.getPluginCache().createNewPlugin(MeterTapPlugin::create(strip));
        plugin != nullptr)
    {
        if (auto* tap = dynamic_cast<MeterTapPlugin*>(plugin.get()); tap != nullptr)
            tap->setAudible(audible);
        list.insertPlugin(plugin, -1, nullptr);
    }
}

int ProjectProjector::ensureLiveInput(tracktion::PluginList& list, const domain::TrackId& track)
{
    if (live_ == nullptr)
        return 0;

    const auto wanted = toJuce(track.toString());
    auto* queue = live_->queueFor(track.toString());
    const auto inputs = list.getPluginsOfType<LiveInputPlugin>();
    const auto plugins = list.getPlugins();

    // First, so that what it adds reaches the instrument, whichever it is.
    if (inputs.size() == 1 && inputs.getFirst() != nullptr && inputs.getFirst()->track() == wanted &&
        plugins.getFirst() == inputs.getFirst())
    {
        inputs.getFirst()->bind(queue, live_);
        return 1;
    }

    for (auto* input : inputs)
    {
        if (input != nullptr)
            input->deleteFromParent();
    }

    if (auto plugin = edit_.getPluginCache().createNewPlugin(LiveInputPlugin::create(wanted));
        plugin != nullptr)
    {
        if (auto* input = dynamic_cast<LiveInputPlugin*>(plugin.get()); input != nullptr)
            input->bind(queue, live_);
        list.insertPlugin(plugin, 0, nullptr);
    }
    return 1;
}

void ProjectProjector::ensureInstrument(tracktion::AudioTrack& track, const domain::Track& source)
{
    // Without an instrument a MIDI clip is silent. 4OSC ships with Tracktion, so
    // a project makes a sound with no external plugin at all.
    //
    // It is a fallback, not a fixture: as soon as the track holds a plugin the
    // catalogue calls an instrument, 4OSC leaves. Keeping both would put a
    // second synth under the user's own, playing the same notes.
    const auto existing = track.pluginList.getPluginsOfType<tracktion::FourOscPlugin>();

    ensureSampler(track, source);

    if (hasDomainInstrument(source) || source.sample.has_value())
    {
        for (auto plugin : existing)
        {
            if (plugin != nullptr)
                plugin->deleteFromParent();
        }
        return;
    }

    if (!existing.isEmpty())
        return;

    if (auto plugin = edit_.getPluginCache().createNewPlugin(tracktion::FourOscPlugin::xmlTypeName, {});
        plugin != nullptr)
    {
        track.pluginList.insertPlugin(plugin, 0, nullptr);
    }
}

juce::File ProjectProjector::sampleFile(const domain::SampleRef& sample) const
{
    if (contentStore_ == nullptr)
        return {};

    // The store names its files by digest and nothing else, and an audio
    // reader chooses its format by extension. So the sample is written once
    // more, next to the store, under a name that says what it is. It is a
    // cache: the store stays the truth, and this file can be deleted at will.
    //
    // A compressed sample (FLAC, MP3, Ogg) is decoded here into a WAV, once:
    // given the compressed file, Tracktion plays it from a
    // WAV copy of its own, made in the background and looked for every
    // 100 ms on the message thread — and an offline render, which runs on
    // that thread, waited for it for ever (the demonstration shipped
    // WAV for that reason).
    const auto direct = sample.format == "wav" || sample.format == "aif" || sample.format == "aiff";
    const auto cache = contentStore_->root().getSiblingFile("samples");
    const auto file =
        cache.getChildFile(toJuce(sample.blob.digest) + "." + (direct ? toJuce(sample.format) : "wav"));
    if (file.existsAsFile())
        return file;

    auto bytes = contentStore_->get(sample.blob);
    if (!bytes)
        return {};

    static_cast<void>(cache.createDirectory());
    if (direct)
        return file.replaceWithData(bytes.value().getData(), bytes.value().getSize()) ? file : juce::File{};

    const auto compressed = cache.getChildFile(toJuce(sample.blob.digest) + "." + toJuce(sample.format));
    if (!compressed.replaceWithData(bytes.value().getData(), bytes.value().getSize()))
        return {};
    std::unique_ptr<juce::AudioFormatReader> reader{
        edit_.engine.getAudioFileFormatManager().readFormatManager.createReaderFor(compressed)};
    bool written = false;
    if (reader != nullptr)
    {
        const auto partial = file.getSiblingFile(file.getFileName() + ".partiel");
        // A partial file left by a killed decode: a FileOutputStream would write after it.
        static_cast<void>(partial.deleteFile());
        {
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(partial);
            juce::WavAudioFormat wav;
            auto writer = wav.createWriterFor(stream,
                                              juce::AudioFormatWriterOptions{}
                                                  .withSampleRate(reader->sampleRate)
                                                  .withNumChannels(static_cast<int>(reader->numChannels))
                                                  .withBitsPerSample(24));
            written = writer != nullptr && writer->writeFromAudioReader(*reader, 0, reader->lengthInSamples);
        }
        // Only a whole file takes the name the cache is read by.
        written = written && partial.moveFileTo(file);
        if (!written)
            static_cast<void>(partial.deleteFile());
    }
    reader.reset();
    static_cast<void>(compressed.deleteFile());
    return written ? file : juce::File{};
}

juce::File ProjectProjector::playedFile(const domain::SampleRef& sample, double bpm, bool* pending) const
{
    const auto file = sampleFile(sample);
    if (!sample.edit.has_value() || !file.existsAsFile())
        return file;
    if (renders_ != nullptr)
    {
        bool asked = false;
        const auto rendered = renders_->fileOrAsk(file, *sample.edit, bpm, &asked);
        if (pending != nullptr)
            *pending = asked;
        return rendered;
    }
    return renderedSampleFile(
        edit_.engine.getAudioFileFormatManager().readFormatManager, file, *sample.edit, bpm);
}

void ProjectProjector::renderSamplesElsewhere(bool reconcileWhenReady)
{
    if (renders_ == nullptr)
        renders_ = std::make_unique<SampleRenders>(
            edit_.engine.getAudioFileFormatManager().readFormatManager,
            reconcileWhenReady ? std::function<void()>{[this] { reconcile(); }} : std::function<void()>{});
}

bool ProjectProjector::samplesRendering() const
{
    return renders_ != nullptr && renders_->busy();
}

void ProjectProjector::ensureSampler(tracktion::AudioTrack& track, const domain::Track& source)
{
    const auto samplers = track.pluginList.getPluginsOfType<tracktion::SamplerPlugin>();

    if (!source.sample.has_value())
    {
        for (auto sampler : samplers)
        {
            if (sampler != nullptr && sampler->state.hasProperty(domainSampleProperty))
                sampler->deleteFromParent();
        }
        return;
    }

    // A sampler channel has one tempo for its sound: the one its song starts at.
    const auto bpm = state_.tempoAt(0.0);
    auto wanted = toJuce(soundName(*source.sample, bpm));
    std::vector<tracktion::SamplerPlugin*> before;
    for (auto sampler : samplers)
    {
        if (sampler == nullptr || !sampler->state.hasProperty(domainSampleProperty))
            continue;

        if (sampler->state.getProperty(domainSampleProperty).toString() == wanted)
            return; // already playing this sound

        before.push_back(sampler);
    }

    bool pending = false;
    auto file = playedFile(*source.sample, bpm, &pending);
    if (pending)
    {
        // Its edit renders elsewhere: the sound it played until now plays on; a channel
        // that had none plays the sample as it is, named so that the rendered one replaces it.
        if (!before.empty())
            return;
        file = sampleFile(*source.sample);
        wanted += pendingSuffix;
    }
    for (auto* sampler : before)
        sampler->deleteFromParent();
    if (!file.existsAsFile())
        return; // no store or no bytes: silent rather than wrong

    auto plugin = edit_.getPluginCache().createNewPlugin(tracktion::SamplerPlugin::xmlTypeName, {});
    auto* sampler = dynamic_cast<tracktion::SamplerPlugin*>(plugin.get());
    if (sampler == nullptr)
        return;

    sampler->state.setProperty(domainSampleProperty, wanted, nullptr);

    // The whole file, every key, open-ended: a drum hit rings as long as it
    // was recorded, whatever the length of the step that triggered it.
    if (sampler
            ->addSound(file.getFullPathName(),
                       toJuce(source.sample->name),
                       0.0,
                       source.sample->playedSeconds(bpm),
                       0.0f)
            .isNotEmpty())
        return;

    sampler->setSoundParams(0, samplerRootNote, 0, 127);
    sampler->setSoundOpenEnded(0, true);
    sampler->flushPendingUpdates();

    track.pluginList.insertPlugin(plugin, 0, nullptr);
}

std::pair<domain::Track, domain::Track> ProjectProjector::splitAtInstrument(const domain::Track& source) const
{
    // Up to the first instrument, and the rest. Without one, everything is
    // an insert of the strip, after the fallback synth or the sampler.
    auto played = source;
    auto inserts = source;
    const auto instrument =
        std::find_if(source.plugins.begin(),
                     source.plugins.end(),
                     [this](const domain::PluginInstance& plugin) { return isInstrument(plugin.ref); });
    const auto cut = instrument == source.plugins.end() ? source.plugins.begin() : std::next(instrument);
    played.plugins.assign(source.plugins.begin(), cut);
    inserts.plugins.assign(cut, source.plugins.end());
    return {std::move(played), std::move(inserts)};
}

void ProjectProjector::playInto(tracktion::AudioTrack& part, tracktion::AudioTrack& strip)
{
    if (!part.getOutput().outputsToDestTrack(strip))
        part.getOutput().setOutputToTrack(&strip);
}

bool ProjectProjector::isInstrument(const domain::PluginRef& ref) const
{
    // An instrument of Proof (schema 17) is one whatever the catalogue knows.
    if (ref.format == domain::PluginRef::internalFormat)
        return domain::findInternalInstrument(ref.identifier) != nullptr;
    if (catalogue_ == nullptr)
        return false;

    const auto description = catalogue_->find(ref);
    return description.has_value() && description->isInstrument;
}

bool ProjectProjector::hasDomainInstrument(const domain::Track& source) const
{
    return std::any_of(source.plugins.begin(),
                       source.plugins.end(),
                       [this](const domain::PluginInstance& plugin) { return isInstrument(plugin.ref); });
}

tracktion::Plugin* ProjectProjector::findPlugin(tracktion::PluginList& list, const domain::PluginId& id)
{
    const auto wanted = toJuce(id.toString());

    for (auto plugin : list.getPlugins())
    {
        if (plugin != nullptr && plugin->state.getProperty(domainPluginIdProperty).toString() == wanted)
            return plugin;
    }
    return nullptr;
}

void ProjectProjector::startHostsAhead()
{
    pluginsMade_ = 0;
    pluginsToMake_ = 0;
    if (catalogue_ == nullptr)
        return;

    std::set<juce::String> projected;
    const auto seen = [&projected](tracktion::PluginList& list)
    {
        for (auto plugin : list.getPlugins())
            if (plugin != nullptr)
                projected.insert(plugin->state.getProperty(domainPluginIdProperty).toString());
    };
    for (auto* track : tracktion::getAudioTracks(edit_))
        seen(track->pluginList);
    seen(edit_.getMasterPluginList());

    std::vector<juce::PluginDescription> descriptions;
    const auto wanted = [&](const domain::Track& track)
    {
        for (const auto& plugin : track.plugins)
        {
            if (plugin.ref.format == domain::PluginRef::internalFormat ||
                projected.count(toJuce(plugin.id.toString())) > 0)
                continue;
            if (auto description = catalogue_->find(plugin.ref); description.has_value())
                descriptions.push_back(std::move(*description));
        }
    };
    for (const auto& bus : state_.buses())
        wanted(bus);
    for (const auto& track : state_.tracks())
        wanted(track);
    wanted(state_.master());
    pluginsToMake_ = static_cast<int>(descriptions.size());
    // One alone gains nothing: its creation starts it as fast. Nor do hosts
    // started alone: each plugin starts its own.
    if (descriptions.size() > 1 && isolation::installed() && !alone_)
        isolation::startAhead(descriptions);
}

bool ProjectProjector::waitsForHost(const domain::PluginInstance& instance)
{
    if (!alone_ || catalogue_ == nullptr)
        return false;
    const auto description = catalogue_->find(instance.ref);
    const auto token = toJuce(instance.id.toString());
    if (!description.has_value() || !isolation::startAlone(token, *description))
        return false;
    starting_.insert(token);
    return true;
}

bool ProjectProjector::heldWaiting(const domain::Track& source) const
{
    return !waited_.empty() && std::any_of(source.plugins.begin(),
                                           source.plugins.end(),
                                           [this](const domain::PluginInstance& plugin)
                                           { return waited_.count(toJuce(plugin.id.toString())) > 0; });
}

tracktion::Plugin::Ptr ProjectProjector::createPluginFor(const domain::PluginInstance& source)
{
    if (catalogue_ == nullptr || source.ref.format == domain::PluginRef::internalFormat)
        return {};

    const auto description = catalogue_->find(source.ref);
    if (!description.has_value())
    {
        // Named, not silently replaced. The application shows the list; the
        // project keeps the instance, so reinstalling the plugin is enough to
        // get the sound back.
        const auto missing = source.ref.format + ":" + source.ref.identifier;
        if (std::find(missing_.begin(), missing_.end(), missing) == missing_.end())
            missing_.push_back(missing);
        return {};
    }

    auto plugin =
        edit_.getPluginCache().createNewPlugin(tracktion::ExternalPlugin::xmlTypeName, *description);
    if (plugin == nullptr)
        return {};

    plugin->state.setProperty(domainPluginIdProperty, toJuce(source.id.toString()), nullptr);
    ++pluginsMade_;
    if (onPluginMade)
        onPluginMade(pluginsMade_, std::max(pluginsMade_, pluginsToMake_));
    return plugin;
}

void ProjectProjector::removeUnknownPlugins(tracktion::PluginList& list, const domain::Track& source)
{
    for (auto plugin : list.getPlugins())
    {
        if (plugin == nullptr)
            continue;

        const auto marker = plugin->state.getProperty(domainPluginIdProperty).toString();
        if (marker.isEmpty())
            continue; // volume, pan, the 4OSC fallback: not ours to remove here

        const bool known = std::any_of(source.plugins.begin(),
                                       source.plugins.end(),
                                       [&marker](const domain::PluginInstance& instance)
                                       { return toJuce(instance.id.toString()) == marker; });
        if (!known)
        {
            plugin->deleteFromParent();
            releaseRemovedSoon();
        }
    }
}

void ProjectProjector::releaseRemovedSoon()
{
    if (std::exchange(releasing_, true))
        return;
    // Long enough for the audio thread to take the graph posted without it.
    constexpr int afterMs = 500;
    juce::Timer::callAfterDelay(afterMs,
                                [this, alive = std::weak_ptr<int>(alive_)]
                                {
                                    if (alive.expired())
                                        return;
                                    releasing_ = false;
                                    edit_.restartPlayback();
                                });
}

void ProjectProjector::applyPluginState(tracktion::Plugin& target, const domain::PluginInstance& source)
{
    if (contentStore_ == nullptr)
        return;

    const auto previous = std::find_if(projectedStates_.begin(),
                                       projectedStates_.end(),
                                       [&source](const auto& entry) { return entry.first == source.id; });

    const bool alreadyProjected = previous != projectedStates_.end();
    if (alreadyProjected && previous->second == source.state.digest)
        return; // the digest has not moved: the plugin keeps what it holds

    if (!source.state.isEmpty())
    {
        auto bytes = contentStore_->get(source.state);
        if (!bytes)
            return; // a missing or damaged blob leaves the plugin as it is

        if (auto* external = dynamic_cast<tracktion::ExternalPlugin*>(&target); external != nullptr)
        {
            if (auto* instance = external->getAudioPluginInstance(); instance != nullptr)
                instance->setStateInformation(bytes.value().getData(),
                                              static_cast<int>(bytes.value().getSize()));
        }
    }

    if (alreadyProjected)
        previous->second = source.state.digest;
    else
        projectedStates_.emplace_back(source.id, source.state.digest);
}

void ProjectProjector::applyPluginParameters(tracktion::Plugin& target, const domain::PluginInstance& source)
{
    // The blob first, the sparse parameters over it: that order is the whole
    // point of keeping the two apart, and it is applied here and nowhere else.
    for (const auto& param : source.params)
    {
        // The plugin's own parameters, never Tracktion's dry and wet: see
        // HostedParameters.h for why the difference matters.
        auto* parameter = hostedParameter(target, param.paramId);
        if (parameter == nullptr)
            continue;

        const auto wanted = static_cast<float>(param.value);
        if (juce::approximatelyEqual(parameter->getCurrentNormalisedValue(), wanted))
            continue; // writing an unchanged value would only produce an echo

        // Notified on purpose, and it costs nothing: Tracktion only writes the
        // value into the plugin's ValueTree when it notifies, and rendering
        // builds its own copy of the Edit from that tree. Without the
        // notification the sound would follow the live instance and a render
        // would silently use the old value.
        //
        // The notification reaches the parameter bridge too, which is exactly
        // what the projecting flag is for.
        parameter->setNormalisedParameter(wanted, juce::sendNotificationSync);
    }
}

int ProjectProjector::reconcilePlugins(tracktion::PluginList& list,
                                       const domain::Track& source,
                                       int offset,
                                       const juce::String& strip,
                                       bool companion,
                                       bool taps)
{
    removeUnknownPlugins(list, source);
    removeStaleTaps(list, source);

    // Where the next instance's first plugin goes: right after the previous
    // instance's last one, and its tap. An internal equaliser is two plugins
    // of the list, so a domain index is not a list index.
    auto next = offset;

    // The source's tap comes after the instruments that lead the chain:
    // what a channel plays is what its instrument makes.
    bool leading = true;
    const auto tapSource = [&]
    {
        if (taps)
            next = ensureFluxTap(list, strip, FluxTapPlugin::sourceSlot, companion, next) + 1;
        leading = false;
    };

    for (const auto& instance : source.plugins)
    {
        const bool internal = instance.ref.format == domain::PluginRef::internalFormat;
        const bool instrument = leading && isInstrument(instance.ref);
        if (leading && !instrument)
            tapSource();
        auto parts = partsOf(list, instance.id);
        if (parts.empty())
        {
            std::vector<tracktion::Plugin::Ptr> created;
            if (internal)
                created = createInternal(instance);
            else if (alone_ && madeThisPass_ >= madePerPass)
            {
                // Its host may have answered, but each creation asks it synchronously (about 130 ms): thirty
                // answered together held the opening 3.9 s in one pass. It waits for the next
                // pass, posted at the end of this one, its host kept where the creation will take it.
                starting_.insert(toJuce(instance.id.toString()));
                again_ = true;
                continue;
            }
            else if (waitsForHost(instance))
                continue; // out of the Edit until its host, started alone, answered
            else if (auto plugin = createPluginFor(instance); plugin != nullptr)
            {
                created.push_back(plugin);
                ++madeThisPass_;
            }

            for (std::size_t part = 0; part < created.size(); ++part)
            {
                list.insertPlugin(created[part], next + static_cast<int>(part), nullptr);
                parts.push_back(created[part].get());
            }
        }
        if (parts.empty())
            continue;

        // An instance already here but not where the domain puts it: moved
        // (plugin.move), never made again. The plugin's tree moves among
        // the track's children, and Tracktion's list follows: the same
        // plugin, its state and its tails, at its new place.
        for (std::size_t part = 0; part < parts.size(); ++part)
        {
            const auto wanted = next + static_cast<int>(part);
            const auto at = list.indexOf(parts[part]);
            if (at == wanted || wanted >= list.size())
                continue;
            auto tree = parts[part]->state;
            auto parent = tree.getParent();
            const auto occupant = list[wanted];
            if (parent.isValid() && occupant != nullptr)
                parent.moveChild(parent.indexOf(tree), parent.indexOf(occupant->state), nullptr);
        }

        if (internal)
        {
            applyInternal(parts, instance);
        }
        else
        {
            parts.front()->setEnabled(!instance.bypassed);
            applyPluginState(*parts.front(), instance);
            applyPluginParameters(*parts.front(), instance);
        }
        next = list.indexOf(parts.back()) + 1;
        if (!instrument && taps)
            next = ensureFluxTap(list, strip, toJuce(instance.id.toString()), companion, next) + 1;
    }
    if (leading)
        tapSource();
    return next;
}

int ProjectProjector::ensureFluxTap(tracktion::PluginList& list,
                                    const juce::String& strip,
                                    const juce::String& slot,
                                    bool companion,
                                    int index)
{
    FluxTapPlugin* found = nullptr;
    for (auto* tap : list.getPluginsOfType<FluxTapPlugin>())
    {
        if (tap == nullptr || tap->strip() != strip || tap->slot() != slot || tap->companion() != companion)
            continue;
        if (found == nullptr)
            found = tap;
        else
            tap->deleteFromParent();
    }

    if (found != nullptr)
    {
        const auto at = list.indexOf(found);
        if (at == index)
            return at;
        // Further down: moved up to its place. Above it: made again there,
        // which a tap can be, it holds nothing a person set.
        if (at > index && index < list.size())
        {
            auto tree = found->state;
            auto parent = tree.getParent();
            if (const auto occupant = list[index]; parent.isValid() && occupant != nullptr)
            {
                parent.moveChild(parent.indexOf(tree), parent.indexOf(occupant->state), nullptr);
                return list.indexOf(found);
            }
        }
        found->deleteFromParent();
        if (at < index)
            --index;
    }

    if (auto plugin = edit_.getPluginCache().createNewPlugin(FluxTapPlugin::create(strip, slot, companion));
        plugin != nullptr)
    {
        list.insertPlugin(plugin, index, nullptr);
        return list.indexOf(plugin.get());
    }
    return index;
}

void ProjectProjector::ensureFaderTap(tracktion::PluginList& list,
                                      tracktion::Plugin* fader,
                                      const juce::String& strip,
                                      bool companion,
                                      bool audible)
{
    if (fader == nullptr || list.indexOf(fader) < 0)
        return;
    const auto at = ensureFluxTap(list, strip, FluxTapPlugin::faderSlot, companion, list.indexOf(fader) + 1);
    if (auto* tap = dynamic_cast<FluxTapPlugin*>(list[at]); tap != nullptr)
        tap->setAudible(audible);
}

void ProjectProjector::removeStaleTaps(tracktion::PluginList& list, const domain::Track& source)
{
    for (auto* tap : list.getPluginsOfType<FluxTapPlugin>())
    {
        if (tap == nullptr)
            continue;
        const auto slot = tap->slot();
        if (slot == FluxTapPlugin::sourceSlot || slot == FluxTapPlugin::faderSlot)
            continue;
        const bool known = std::any_of(source.plugins.begin(),
                                       source.plugins.end(),
                                       [&slot](const domain::PluginInstance& instance)
                                       { return toJuce(instance.id.toString()) == slot; });
        if (!known)
            tap->deleteFromParent();
    }
}

std::vector<tracktion::Plugin*> ProjectProjector::partsOf(tracktion::PluginList& list,
                                                          const domain::PluginId& id)
{
    const auto wanted = toJuce(id.toString());
    std::vector<tracktion::Plugin*> parts;
    for (auto plugin : list.getPlugins())
    {
        if (plugin != nullptr && plugin->state.getProperty(domainPluginIdProperty).toString() == wanted)
            parts.push_back(plugin);
    }
    return parts;
}

std::vector<tracktion::Plugin::Ptr> ProjectProjector::createInternal(const domain::PluginInstance& source)
{
    std::vector<tracktion::Plugin::Ptr> parts;
    const auto make = [this, &source, &parts](const char* type, const char* part)
    {
        auto plugin = edit_.getPluginCache().createNewPlugin(type, {});
        if (plugin == nullptr)
            return;
        plugin->state.setProperty(domainPluginIdProperty, toJuce(source.id.toString()), nullptr);
        plugin->state.setProperty(internalPartProperty, part, nullptr);
        parts.push_back(plugin);
    };

    if (source.ref.identifier == domain::internal::equaliser)
    {
        make(tracktion::LowPassPlugin::xmlTypeName, "hp");
        if (!parts.empty())
        {
            if (auto* filter = dynamic_cast<tracktion::LowPassPlugin*>(parts.back().get()); filter != nullptr)
                filter->mode = "highpass";
        }
        make(tracktion::EqualiserPlugin::xmlTypeName, "eq");
    }
    else if (source.ref.identifier == domain::internal::compressor)
    {
        make(tracktion::CompressorPlugin::xmlTypeName, "comp");
    }
    else if (source.ref.identifier == domain::internal::limiter)
    {
        make(LimiterPlugin::xmlTypeName, "limiter");
    }
    else if (source.ref.identifier == domain::internal::reverb)
    {
        make(ReverbPlugin::xmlTypeName, "reverb");
    }
    else if (source.ref.identifier == domain::internal::delay)
    {
        make(EchoPlugin::xmlTypeName, "delay");
    }
    else if (const auto* instrument = domain::findInternalInstrument(source.ref.identifier);
             instrument != nullptr)
    {
        make(SampledInstrumentPlugin::xmlTypeName, "instrument");
        if (!parts.empty())
        {
            if (auto* player = dynamic_cast<SampledInstrumentPlugin*>(parts.back().get()); player != nullptr)
                player->setInstrument(juce::String::fromUTF8(instrument->folder.data(),
                                                             static_cast<int>(instrument->folder.size())));
        }
    }
    return parts;
}

void ProjectProjector::applyInternal(const std::vector<tracktion::Plugin*>& parts,
                                     const domain::PluginInstance& source)
{
    using namespace domain::internal;
    const auto value = [&source](std::string_view id)
    { return static_cast<float>(domain::internalValue(source, id)); };

    // Notified synchronously, like a hosted parameter: Tracktion writes the
    // value into the plugin's tree only then, and a render copies that tree.
    // An unchanged value is not written again.
    const auto write = [](tracktion::AutomatableParameter* parameter, float wanted)
    {
        if (parameter != nullptr && !juce::approximatelyEqual(parameter->getCurrentValue(), wanted))
            parameter->setParameter(wanted, juce::sendNotificationSync);
    };

    for (auto* part : parts)
    {
        const auto which = part->state.getProperty(internalPartProperty).toString();
        if (which == "hp")
        {
            auto* filter = dynamic_cast<tracktion::LowPassPlugin*>(part);
            if (filter == nullptr)
                continue;
            // Off at its floor: a high-pass at 20 Hz still takes 3 dB there,
            // and "no high-pass" means nothing taken.
            filter->setEnabled(!source.bypassed && value(highPassFrequency) > highPassOff);
            write(filter->frequency.get(), value(highPassFrequency));
        }
        else if (which == "eq")
        {
            auto* eq = dynamic_cast<tracktion::EqualiserPlugin*>(part);
            if (eq == nullptr)
                continue;
            eq->setEnabled(!source.bypassed);
            write(eq->loFreq.get(), value(lowFrequency));
            write(eq->loGain.get(), value(lowGain));
            write(eq->loQ.get(), value(lowQ));
            write(eq->midFreq1.get(), value(mid1Frequency));
            write(eq->midGain1.get(), value(mid1Gain));
            write(eq->midQ1.get(), value(mid1Q));
            write(eq->midFreq2.get(), value(mid2Frequency));
            write(eq->midGain2.get(), value(mid2Gain));
            write(eq->midQ2.get(), value(mid2Q));
            write(eq->hiFreq.get(), value(highFrequency));
            write(eq->hiGain.get(), value(highGain));
            write(eq->hiQ.get(), value(highQ));
        }
        else if (which == "reverb")
        {
            auto* space = dynamic_cast<ReverbPlugin*>(part);
            if (space == nullptr)
                continue;
            space->setEnabled(!source.bypassed);
            space->setValues(value(reverbDecay), value(reverbDamping), value(reverbPreDelay));
        }
        else if (which == "delay")
        {
            auto* echo = dynamic_cast<EchoPlugin*>(part);
            if (echo == nullptr)
                continue;
            echo->setEnabled(!source.bypassed);
            echo->setValues(value(delayTime), value(delayFeedback));
        }
        else if (which == "instrument")
        {
            // Switched off, it is no longer processed and its voices would wait where they were.
            if (part->isEnabled() == source.bypassed)
                part->reset();
            part->setEnabled(!source.bypassed);
        }
        else if (which == "limiter")
        {
            auto* ceiling = dynamic_cast<LimiterPlugin*>(part);
            if (ceiling == nullptr)
                continue;
            ceiling->setEnabled(!source.bypassed);
            ceiling->setValues(value(limiterGain), value(limiterCeiling), value(release));
        }
        else if (which == "comp")
        {
            auto* comp = dynamic_cast<tracktion::CompressorPlugin*>(part);
            if (comp == nullptr)
                continue;
            comp->setEnabled(!source.bypassed);
            // Tracktion holds the threshold as a gain and the ratio as its
            // inverse, which cannot go under 0.05 nor over 0.95: 1:1 is
            // played as 1.05:1, the gentlest it has.
            write(&comp->thresholdGain.getParameter(), juce::Decibels::decibelsToGain(value(threshold)));
            write(&comp->ratio.getParameter(), juce::jlimit(0.05f, 0.95f, 1.0f / value(ratio)));
            write(&comp->attackMs.getParameter(), value(attack));
            write(&comp->releaseMs.getParameter(), value(release));
            write(&comp->outputDb.getParameter(), value(makeup));
        }
    }
}

namespace
{

// One clip the Edit has to hold: which row, where, and for how long.
struct LaidOutRow
{
    std::string key;
    double startBeats{0.0};
    double lengthBeats{0.0};
    domain::PatternId pattern;

    // The row's notes, or, while it is listened to, what Tab would leave in
    // it. A copy: a listened row has no Clip in the state to point at.
    std::vector<domain::Note> notes;

    // A block cut to part of its pattern: where it starts
    // in its pattern. Its notes stay in the pattern's beats until the end of
    // the layout, so a listened range lands where it does in the pattern.
    double offsetBeats{0.0};
    bool cut{false};

    // The pattern's length: a block longer than it plays it again.
    // 0: no repeat.
    double patternBeats{0.0};

    // (schema 10), only when the block says so.
    bool repeats{true};
};

// What a cut block plays of its row: the notes that start inside it, moved to
// the block's own beats, none sounding past its end. A note that starts before
// the cut is not played, like a note before the start of a pattern. A block
// longer than its pattern plays it again from its start, as many times as it
// holds. The rule lives in the domain: the
// MIDI export plays it too.
void keepPart(LaidOutRow& laid)
{
    laid.notes = domain::midi::playedNotes(
        laid.notes, laid.offsetBeats, laid.lengthBeats, laid.patternBeats, laid.repeats);
}

// Every clip a track plays, in a fixed order, and what depends on the mode.
//
// A pattern says what a track plays and how long the material is; a placement
// says where. Neither alone is a clip on a timeline, and walking them together
// is the only way to get one.
//
//   song     one clip per (placement, row), keyed by both identifiers: the
//            same row laid twice is two clips, and two clips of the same key
//            would be two things nothing could tell apart.
//   pattern  the auditioned pattern alone, at beat 0, keyed apart from every
//            placement so that switching mode never mistakes one for the other.
//
// The order is the patterns' own, then the placements' by beat, so two runs on
// the same state lay the same thing down.
// The notes Tab would leave in a row: those outside the range, and the
// proposed ones, in time order.
void replaceRange(std::vector<domain::Note>& notes, const ProjectProjector::Audition& audition)
{
    constexpr double epsilon = 1e-9;
    notes.erase(std::remove_if(notes.begin(),
                               notes.end(),
                               [&audition](const domain::Note& note) {
                                   return note.startBeats >= audition.fromBeats - epsilon &&
                                          note.startBeats < audition.toBeats - epsilon;
                               }),
                notes.end());
    notes.insert(notes.end(), audition.notes.begin(), audition.notes.end());
    std::stable_sort(notes.begin(),
                     notes.end(),
                     [](const domain::Note& lhs, const domain::Note& rhs)
                     { return lhs.startBeats < rhs.startBeats; });
}

[[nodiscard]] std::vector<LaidOutRow> laidOutRows(const domain::ProjectState& state,
                                                  domain::TrackId trackId,
                                                  const std::vector<ProjectProjector::Audition>& auditions)
{
    std::vector<LaidOutRow> rows;
    const auto& transport = state.transport();

    if (transport.mode == domain::PlayMode::pattern)
    {
        const auto* pattern = state.findPattern(transport.auditionedPattern);
        if (pattern == nullptr)
            return rows;

        if (const auto* row = pattern->findClipForTrack(trackId); row != nullptr)
            rows.push_back(LaidOutRow{
                "audition:" + row->id.toString(), 0.0, pattern->lengthBeats, pattern->id, row->notes});
    }
    else
    {
        for (const auto& pattern : state.patterns())
        {
            const auto* row = pattern.findClipForTrack(trackId);
            if (row == nullptr)
                continue;

            for (const auto* placement : state.placementsOf(pattern.id))
            {
                if (!state.lanePlays(placement->laneId))
                    continue; // a silenced line (schema 18)
                rows.push_back(LaidOutRow{placement->id.toString() + ":" + row->id.toString(),
                                          placement->startBeats,
                                          state.playedLength(*placement),
                                          pattern.id,
                                          row->notes,
                                          placement->offsetBeats,
                                          placement->offsetBeats != 0.0 || placement->lengthBeats.has_value(),
                                          pattern.lengthBeats,
                                          placement->repeats});
            }
        }
    }

    // What is listened to. A row that exists keeps its key, so only its notes
    // are rewritten; a row the proposal would open gets clips of its own,
    // keyed apart, that leave with the listening.
    for (const auto& audition : auditions)
    {
        if (audition.track != trackId)
            continue;

        bool found = false;
        for (auto& laid : rows)
        {
            if (laid.pattern != audition.pattern)
                continue;
            found = true;
            replaceRange(laid.notes, audition);
            // A suite lies past the pattern's end: a block without a
            // length of its own plays it, as Tab would lengthen the pattern.
            if (!laid.cut)
                laid.lengthBeats = std::max(laid.lengthBeats, audition.toBeats);
        }
        if (found)
            continue;

        const auto key = "listen:" + trackId.toString() + ":";
        const auto* pattern = state.findPattern(audition.pattern);
        if (pattern == nullptr)
        {
            // A pattern the proposal would create: laid where it would be,
            // in song mode only, since pattern mode plays one that exists.
            if (!audition.newAtBeats.has_value() || transport.mode != domain::PlayMode::song)
                continue;
            LaidOutRow fresh{key + "new:" + audition.pattern.toString(),
                             *audition.newAtBeats,
                             audition.newLengthBeats,
                             audition.pattern,
                             {}};
            replaceRange(fresh.notes, audition);
            rows.push_back(std::move(fresh));
            continue;
        }

        if (transport.mode == domain::PlayMode::pattern)
        {
            if (transport.auditionedPattern == audition.pattern)
                rows.push_back(
                    LaidOutRow{key + pattern->id.toString(), 0.0, pattern->lengthBeats, pattern->id, {}});
        }
        else
        {
            for (const auto* placement : state.placementsOf(pattern->id))
                if (state.lanePlays(placement->laneId))
                    rows.push_back(
                        LaidOutRow{key + placement->id.toString(),
                                   placement->startBeats,
                                   state.playedLength(*placement),
                                   pattern->id,
                                   {},
                                   placement->offsetBeats,
                                   placement->offsetBeats != 0.0 || placement->lengthBeats.has_value(),
                                   pattern->lengthBeats,
                                   placement->repeats});
        }
        for (auto& laid : rows)
        {
            if (laid.pattern == audition.pattern && laid.notes.empty() && laid.key.rfind(key, 0) == 0)
                replaceRange(laid.notes, audition);
        }
    }

    for (auto& laid : rows)
    {
        if (laid.cut)
            keepPart(laid);
    }
    return rows;
}

// The audio clips a track plays: in song mode only — pattern mode plays the
// auditioned pattern and nothing else of the arrangement.
[[nodiscard]] std::vector<const domain::AudioClip*> laidOutAudio(const domain::ProjectState& state,
                                                                 domain::TrackId trackId)
{
    std::vector<const domain::AudioClip*> clips;
    if (state.transport().mode == domain::PlayMode::pattern)
        return clips;

    for (const auto& clip : state.audioClips())
    {
        if (clip.trackId == trackId && state.lanePlays(clip.laneId))
            clips.push_back(&clip);
    }
    return clips;
}

// An edited clip is another sound: its key says the edit, at the tempo where it starts.
[[nodiscard]] std::string audioKey(const domain::ProjectState& state, const domain::AudioClip& clip)
{
    const auto key = "audio:" + clip.id.toString();
    return clip.sample.edit.has_value() ? key + ":" + soundName(clip.sample, state.tempoAt(clip.startBeats))
                                        : key;
}

[[nodiscard]] double playedSeconds(const domain::ProjectState& state, const domain::AudioClip& clip)
{
    return clip.sample.playedSeconds(state.tempoAt(clip.startBeats));
}

// What a row plays, in one number: the snapshot of every
// track is rebuilt at each command, and writing each note as a Value cost
// about five milliseconds at each step of a drag. The clips themselves are
// still compared note by note (reconcileClips).
[[nodiscard]] domain::Value notesFingerprint(const std::vector<domain::Note>& row)
{
    std::uint64_t hash = 14695981039346656037ULL; // FNV-1a
    const auto mix = [&hash](std::uint64_t value)
    {
        for (int byte = 0; byte < 8; ++byte)
        {
            hash ^= (value >> (byte * 8)) & 0xFFU;
            hash *= 1099511628211ULL;
        }
    };
    const auto bits = [](double value)
    {
        std::uint64_t out = 0;
        std::memcpy(&out, &value, sizeof out);
        return out;
    };
    mix(row.size());
    for (const auto& note : row)
    {
        mix(static_cast<std::uint64_t>(note.pitch));
        mix(static_cast<std::uint64_t>(note.velocity));
        mix(bits(note.startBeats));
        mix(bits(note.lengthBeats));
        mix(note.glide ? 1U : 0U);
    }
    return domain::Value{static_cast<std::int64_t>(hash)};
}

// A gliding note is told as MIDI tells it, at its start: Portamento Time (CC 5) its length in
// steps of 20 ms, Portamento Control (CC 84) the note it glides from. Proof's sampler glides on them
// (docs/correctifs/tracktion-sampler-glide.patch); a plugin reads them as it can.
constexpr int portamentoTime = 5;
constexpr int portamentoControl = 84;
constexpr double portamentoStepSeconds = 0.02;

bool glides(const std::vector<domain::Note>& row)
{
    return std::any_of(row.begin(), row.end(), [](const domain::Note& note) { return note.glide; });
}

void writeNotes(tracktion::MidiClip& clip, const std::vector<domain::Note>& row, double secondsPerBeat)
{
    auto& sequence = clip.getSequence();
    sequence.clear(nullptr);

    // Note positions are relative to the clip, the way Tracktion stores them
    // and the way the domain defines them: a note is written once in the
    // pattern and lands at every placement of it.
    for (const auto& note : row)
    {
        sequence.addNote(note.pitch,
                         tracktion::BeatPosition::fromBeats(note.startBeats),
                         tracktion::BeatDuration::fromBeats(note.lengthBeats),
                         note.velocity,
                         0,
                         nullptr);

        if (!note.glide)
            continue;
        // It glides from the last note to start before it, or from what still rings.
        const domain::Note* from = nullptr;
        for (const auto& other : row)
            if (other.startBeats < note.startBeats &&
                (from == nullptr || other.startBeats >= from->startBeats))
                from = &other;
        const auto steps = std::clamp(
            static_cast<int>(std::lround(note.lengthBeats * secondsPerBeat / portamentoStepSeconds)), 0, 127);
        const auto at = tracktion::BeatPosition::fromBeats(note.startBeats);
        // Tracktion keeps a controller's value on 14 bits.
        sequence.addControllerEvent(at, portamentoTime, steps << 7, nullptr);
        sequence.addControllerEvent(
            at, portamentoControl, (from != nullptr ? from->pitch : note.pitch) << 7, nullptr);
    }
}

// Only what changed: a note dragged in a pattern of 200
// notes laid eight times cleared and wrote 1 600 notes at each step of the
// hand, about ten milliseconds an image. The notes that left the row are taken
// out of the sequence, those that came are added, and the others are not
// touched. A note is matched by what Tracktion holds of it, not by its
// identifier; when a note to take out is not found, or when most of the row
// changed, the row is written again whole.
void rewriteNotes(tracktion::MidiClip& clip,
                  const std::vector<domain::Note>& before,
                  const std::vector<domain::Note>& after,
                  double secondsPerBeat)
{
    // A glide is told by controllers that follow its neighbours: a row that glides is written whole.
    if (glides(before) || glides(after))
    {
        writeNotes(clip, after, secondsPerBeat);
        return;
    }

    const auto same = [](const domain::Note& a, const domain::Note& b)
    {
        return a.pitch == b.pitch && a.startBeats == b.startBeats && a.lengthBeats == b.lengthBeats &&
               a.velocity == b.velocity;
    };

    // Most notes keep their place in the row: those are paired first, and
    // only the rest are looked for one against the other.
    std::vector<bool> kept(after.size(), false);
    std::vector<bool> stayed(before.size(), false);
    for (std::size_t index = 0; index < std::min(before.size(), after.size()); ++index)
    {
        if (same(before[index], after[index]))
            kept[index] = stayed[index] = true;
    }

    std::vector<const domain::Note*> gone;
    std::vector<const domain::Note*> came;
    for (std::size_t old = 0; old < before.size(); ++old)
    {
        if (stayed[old])
            continue;
        bool matched = false;
        for (std::size_t index = 0; index < after.size(); ++index)
        {
            if (!kept[index] && same(before[old], after[index]))
            {
                kept[index] = true;
                matched = true;
                break;
            }
        }
        if (!matched)
            gone.push_back(&before[old]);
    }
    for (std::size_t index = 0; index < after.size(); ++index)
    {
        if (!kept[index])
            came.push_back(&after[index]);
    }

    if (gone.size() + came.size() > std::max<std::size_t>(8, after.size() / 2))
    {
        writeNotes(clip, after, secondsPerBeat);
        return;
    }

    auto& sequence = clip.getSequence();
    for (const auto* note : gone)
    {
        tracktion::MidiNote* found = nullptr;
        for (auto* candidate : sequence.getNotes())
        {
            if (candidate != nullptr && candidate->getNoteNumber() == note->pitch &&
                candidate->getVelocity() == note->velocity &&
                std::abs(candidate->getStartBeat().inBeats() - note->startBeats) < 1e-9 &&
                std::abs(candidate->getLengthBeats().inBeats() - note->lengthBeats) < 1e-9)
            {
                found = candidate;
                break;
            }
        }
        if (found == nullptr)
        {
            writeNotes(clip, after, secondsPerBeat);
            return;
        }
        sequence.removeNote(*found, nullptr);
    }
    for (const auto* note : came)
    {
        sequence.addNote(note->pitch,
                         tracktion::BeatPosition::fromBeats(note->startBeats),
                         tracktion::BeatDuration::fromBeats(note->lengthBeats),
                         note->velocity,
                         0,
                         nullptr);
    }
}

} // namespace

domain::Value ProjectProjector::playedValue(domain::TrackId trackId) const
{
    domain::Value::Array entries;

    for (const auto& laid : laidOutRows(state_, trackId, auditions_))
    {
        entries.push_back(domain::Value::object({{"key", domain::Value{laid.key}},
                                                 {"startBeats", domain::Value{laid.startBeats}},
                                                 {"lengthBeats", domain::Value{laid.lengthBeats}},
                                                 {"notes", notesFingerprint(laid.notes)}}));
    }

    for (const auto* clip : laidOutAudio(state_, trackId))
    {
        entries.push_back(domain::Value::object({{"key", domain::Value{audioKey(state_, *clip)}},
                                                 {"startBeats", domain::Value{clip->startBeats}},
                                                 {"seconds", domain::Value{playedSeconds(state_, *clip)}},
                                                 {"sample", domain::Value{clip->sample.blob.digest}}}));
    }

    return domain::Value::array(std::move(entries));
}

void ProjectProjector::reconcileClips(tracktion::AudioTrack& target, domain::TrackId trackId, bool retimed)
{
    const auto wanted = laidOutRows(state_, trackId, auditions_);

    const auto isWanted = [&wanted](const juce::String& key)
    {
        return std::any_of(
            wanted.begin(), wanted.end(), [&key](const LaidOutRow& laid) { return toJuce(laid.key) == key; });
    };

    // What the Edit already holds, bound by key and never by position. A clip
    // with no key, or with a key the state no longer lays down, leaves.
    std::vector<std::pair<juce::String, tracktion::MidiClip*>> existing;
    const auto clips = target.getClips();
    for (auto* clip : clips)
    {
        if (clip == nullptr)
            continue;

        const auto key = clip->state.getProperty(domainClipKeyProperty).toString();

        if (auto* midi = dynamic_cast<tracktion::MidiClip*>(clip); midi != nullptr && isWanted(key))
        {
            existing.emplace_back(key, midi);
            continue;
        }

        clip->removeFromParent();
    }

    for (const auto& laid : wanted)
    {
        const auto key = toJuce(laid.key);
        const tracktion::BeatRange beats{tracktion::BeatPosition::fromBeats(laid.startBeats),
                                         tracktion::BeatDuration::fromBeats(laid.lengthBeats)};
        const auto time = edit_.tempoSequence.toTime(beats);

        const auto found = std::find_if(
            existing.begin(), existing.end(), [&key](const auto& entry) { return entry.first == key; });

        auto remembered = std::find_if(projectedClips_.begin(),
                                       projectedClips_.end(),
                                       [&laid](const ProjectedClip& clip) { return clip.key == laid.key; });

        if (found == existing.end() || remembered == projectedClips_.end())
        {
            if (found != existing.end())
                found->second->removeFromParent();

            auto created = target.insertMIDIClip(key, time, nullptr);
            if (created == nullptr)
                continue;

            created->state.setProperty(domainClipKeyProperty, key, nullptr);
            writeNotes(*created, laid.notes, 60.0 / state_.tempoAt(laid.startBeats));
            ++stats_.clipsInserted;

            if (remembered == projectedClips_.end())
                projectedClips_.push_back(
                    ProjectedClip{laid.key, laid.startBeats, laid.lengthBeats, laid.notes});
            else
                *remembered = ProjectedClip{laid.key, laid.startBeats, laid.lengthBeats, laid.notes};
            continue;
        }

        auto& clip = *found->second;

        // Where the clip sits is set again whenever its beats moved, and also
        // whenever the tempo did: the Edit holds seconds, and a tempo change
        // moves every second while moving no beat. This is the trap,
        // and repositioning is enough to get out of it — the notes are in
        // beats, relative to the clip, and nothing in them has to change.
        if (retimed || remembered->startBeats != laid.startBeats ||
            remembered->lengthBeats != laid.lengthBeats)
        {
            clip.setPosition(tracktion::ClipPosition{time, {}});
            remembered->startBeats = laid.startBeats;
            remembered->lengthBeats = laid.lengthBeats;
            ++stats_.clipsMoved;
        }

        // A glide's length is said in seconds: a tempo change says it again.
        if (remembered->notes != laid.notes || (retimed && glides(laid.notes)))
        {
            rewriteNotes(clip, remembered->notes, laid.notes, 60.0 / state_.tempoAt(laid.startBeats));
            remembered->notes = laid.notes;
            ++stats_.clipsRewritten;
        }
    }
}

void ProjectProjector::reconcileAudioTrack(tracktion::AudioTrack& recordings,
                                           domain::TrackId trackId,
                                           bool retimed)
{
    const auto audio = laidOutAudio(state_, trackId);

    std::vector<std::pair<juce::String, tracktion::WaveAudioClip*>> existing;
    const auto clips = recordings.getClips();
    for (auto* clip : clips)
    {
        if (clip == nullptr)
            continue;

        const auto key = clip->state.getProperty(domainClipKeyProperty).toString();
        // A stand-in played while its clip's edit renders elsewhere is kept as long as that clip is laid.
        const auto laidKey =
            key.endsWith(pendingSuffix) ? key.dropLastCharacters(pendingSuffix.length()) : key;
        const auto wanted = std::any_of(audio.begin(),
                                        audio.end(),
                                        [this, &laidKey](const domain::AudioClip* laid)
                                        { return toJuce(audioKey(state_, *laid)) == laidKey; });

        if (auto* wave = dynamic_cast<tracktion::WaveAudioClip*>(clip); wave != nullptr && wanted)
        {
            existing.emplace_back(key, wave);
            continue;
        }

        clip->removeFromParent();
    }

    reconcileAudio(recordings, audio, existing, retimed);
}

void ProjectProjector::reconcileAudio(
    tracktion::AudioTrack& target,
    const std::vector<const domain::AudioClip*>& wanted,
    std::vector<std::pair<juce::String, tracktion::WaveAudioClip*>>& existing,
    bool retimed)
{
    for (const auto* clip : wanted)
    {
        const auto key = toJuce(audioKey(state_, *clip));
        const auto seconds = playedSeconds(state_, *clip);

        // In beats where it starts, in seconds how long it lasts: a recording
        // is not stretched by a tempo change, it is only moved (one stretched
        // to the tempo on its page is rendered again, under another key).
        const auto start = edit_.tempoSequence.toTime(tracktion::BeatPosition::fromBeats(clip->startBeats));
        const tracktion::TimeRange time{start, tracktion::TimeDuration::fromSeconds(seconds)};

        const auto found = std::find_if(
            existing.begin(), existing.end(), [&key](const auto& entry) { return entry.first == key; });

        auto remembered = std::find_if(projectedClips_.begin(),
                                       projectedClips_.end(),
                                       [this, clip](const ProjectedClip& projected)
                                       { return projected.key == audioKey(state_, *clip); });

        if (found == existing.end())
        {
            const auto standIn =
                std::find_if(existing.begin(),
                             existing.end(),
                             [&key](const auto& entry) { return entry.first == key + pendingSuffix; });
            bool pending = false;
            auto file = playedFile(clip->sample, state_.tempoAt(clip->startBeats), &pending);
            if (pending)
            {
                // Its edit renders elsewhere: the sample as it is plays meanwhile, once.
                if (standIn != existing.end())
                    continue;
                file = sampleFile(clip->sample);
            }
            else if (standIn != existing.end())
            {
                standIn->second->removeFromParent();
                existing.erase(standIn);
            }
            if (!file.existsAsFile())
                continue;

            auto created = target.insertWaveClip(
                toJuce(clip->sample.name), file, tracktion::ClipPosition{time, {}}, false);
            if (created == nullptr)
                continue;

            created->state.setProperty(domainClipKeyProperty, pending ? key + pendingSuffix : key, nullptr);
            if (pending)
                continue;
            ++stats_.clipsInserted;

            ProjectedClip projected{audioKey(state_, *clip), clip->startBeats, seconds, {}};
            if (remembered == projectedClips_.end())
                projectedClips_.push_back(std::move(projected));
            else
                *remembered = std::move(projected);
            continue;
        }

        if (remembered == projectedClips_.end() || retimed || remembered->startBeats != clip->startBeats)
        {
            found->second->setPosition(tracktion::ClipPosition{time, {}});
            ++stats_.clipsMoved;

            if (remembered == projectedClips_.end())
                projectedClips_.push_back(
                    ProjectedClip{audioKey(state_, *clip), clip->startBeats, seconds, {}});
            else
                remembered->startBeats = clip->startBeats;
        }
    }
}

void ProjectProjector::forgetClipsNotLaidOut()
{
    std::vector<std::string> keys;
    for (const auto& source : heardTracks())
    {
        for (const auto& laid : laidOutRows(state_, source.id, auditions_))
            keys.push_back(laid.key);
        for (const auto* clip : laidOutAudio(state_, source.id))
            keys.push_back(audioKey(state_, *clip));
    }

    projectedClips_.erase(
        std::remove_if(projectedClips_.begin(),
                       projectedClips_.end(),
                       [&keys](const ProjectedClip& clip)
                       { return std::find(keys.begin(), keys.end(), clip.key) == keys.end(); }),
        projectedClips_.end());
}

void ProjectProjector::reconcileLoop(bool force)
{
    const auto& transport = state_.transport();

    bool looping = transport.looping;
    double start = transport.loopStartBeats;
    double end = transport.loopEndBeats;
    bool automatic = false; // PAT's loop, or the song's end

    // Pattern mode loops over the auditioned pattern, and over nothing else:
    // its length is read here, at every projection, so lengthening the pattern
    // lengthens the loop without a transport command of its own.
    if (transport.mode == domain::PlayMode::pattern)
    {
        const auto* pattern = state_.findPattern(transport.auditionedPattern);
        looping = pattern != nullptr;
        automatic = true;
        start = 0.0;
        end = pattern != nullptr ? pattern->lengthBeats : 0.0;
    }

    // The song comes back to its start after its last sound.
    if (transport.mode == domain::PlayMode::song && !looping && !taking_)
    {
        if (const auto last = songEndBeats(); last > 0.0)
        {
            looping = true;
            automatic = true;
            start = 0.0;
            end = last;
        }
    }

    // Heard in place past an automatic loop (a suite after the pattern's or the song's end): the loop
    // reaches it while it is heard. A loop of the person's stays theirs.
    if (listenInPlace_ && automatic)
        end = std::max(end, inPlaceEnd_);

    // A proposal listened to loops over its own range, whatever the mode.
    if (listenLoop_.has_value())
    {
        looping = true;
        start = listenLoop_->first;
        end = listenLoop_->second;
    }

    auto wanted = domain::Value::object(
        {{"looping", domain::Value{looping}}, {"start", domain::Value{start}}, {"end", domain::Value{end}}});

    if (!force && wanted == projectedLoop_)
        return;

    transport_.setLoop(looping, start, end);
    projectedLoop_ = std::move(wanted);
}

void ProjectProjector::holdSongEnd(bool taking)
{
    if (taking_ == taking)
        return;
    taking_ = taking;
    reconcileLoop(false);
}

double ProjectProjector::songEndBeats() const
{
    double end = 0.0;
    for (const auto& placement : state_.arrangement())
        end = std::max(end, placement.startBeats + state_.playedLength(placement));
    for (const auto& clip : state_.audioClips())
    {
        const auto from = edit_.tempoSequence.toTime(tracktion::BeatPosition::fromBeats(clip.startBeats));
        const auto to = from + tracktion::TimeDuration::fromSeconds(playedSeconds(state_, clip));
        end = std::max(end, edit_.tempoSequence.toBeats(to).inBeats());
    }
    for (const auto& line : state_.automation())
    {
        if (!line.points.empty())
            end = std::max(end, line.points.back().beats);
    }
    return end;
}

bool ProjectProjector::reconcileTempo()
{
    domain::Value::Array snapshot;
    snapshot.reserve(state_.tempoPoints().size());
    for (const auto& point : state_.tempoPoints())
        snapshot.push_back(point.toValue());

    auto wanted = domain::Value::array(std::move(snapshot));
    if (wanted == projectedTempo_)
        return false;

    auto& sequence = edit_.tempoSequence;

    // Rebuilt whole rather than diffed. A tempo sequence holds a handful of
    // points, and matching them one by one would mean binding by index — the
    // very thing the track and plugin projections refuse to do.
    while (sequence.getNumTempos() > 1)
        sequence.removeTempo(sequence.getNumTempos() - 1, false);

    const auto& points = state_.tempoPoints();

    // The first Tracktion tempo is the one a new Edit already has, and it sits
    // at beat 0 like the domain's own origin point. They are the same object,
    // so it is set and never inserted.
    if (auto* first = sequence.getTempo(0); first != nullptr)
        first->setBpm(points.front().beatsPerMinute);

    // The time signature is not projected, on purpose. Tracktion reads a beat
    // as the signature's unit: under 6/8 an eighth, so every clip would play
    // twice as fast. Told to count quarter notes instead, it makes a bar of
    // 6/8 six quarter notes long, not three. Nothing it renders depends on
    // bars — no metronome yet — so the Edit stays in 4/4 and the bars live in
    // the domain, which the grids read.

    for (std::size_t index = 1; index < points.size(); ++index)
    {
        // remapEdit is false throughout, and insertTempo takes beats: the
        // domain anchors its points in beats, so a tempo change moves no
        // musical content. Nothing to remap, by construction. A curve of 1 is
        // a step: the domain has no curve, and Tracktion's 0 ramps towards the
        // next point (240 then 120 two beats later lasted 0.19 s
        // too long).
        sequence.insertTempo(
            tracktion::BeatPosition::fromBeats(points[index].startBeats), points[index].beatsPerMinute, 1.0f);
    }

    projectedTempo_ = std::move(wanted);
    return true;
}

void ProjectProjector::reconcile()
{
    // Everything written into the Edit from here on is a projection, not a user
    // action. The parameter bridge watches this flag to tell the two apart.
    projecting_ = true;
    const struct Guard
    {
        bool& flag;
        ~Guard() { flag = false; }
    } guard{projecting_};

    // The hosts of the plugins this pass creates, started side by side first:
    // a project of twenty plugins, or a render's copy of it, waited for
    // twenty hosts one after the other.
    startHostsAhead();
    madeThisPass_ = 0;

    // The plugins that waited for their host at the pass before: their
    // strips are laid again, and those whose host answered are created.
    waited_ = std::exchange(starting_, {});

    // Every clip was placed in seconds computed from the old sequence. They
    // are all set again below, and none of them is rebuilt: a tempo change
    // moves seconds, never beats, and the notes are in beats.
    const bool retimed = reconcileTempo();

    removeUnknownTracks();

    // The tracks by identity and part, for this pass; created ones join it, none is deleted until the next.
    index_.emplace();
    for (auto* track : tracktion::getAudioTracks(edit_))
        if (track != nullptr) // emplace: the first wins, as the walk of findTrack found it
            index_->emplace(std::pair{track->state.getProperty(domainTrackIdProperty).toString(),
                                      track->state.getProperty(domainRoleProperty).toString()},
                            track);
    const struct IndexGuard
    {
        std::optional<std::map<std::pair<juce::String, juce::String>, tracktion::AudioTrack*>>& index;
        ~IndexGuard() { index.reset(); }
    } indexGuard{index_};

    std::vector<std::pair<domain::TrackId, domain::Value>> stillProjected;
    const auto& heard = heardTracks();
    stillProjected.reserve(heard.size() + state_.buses().size());

    // The buses first: a channel routed into a bus needs the bus to be there.
    for (const auto& bus : state_.buses())
        reconcileBus(bus, stillProjected);

    for (const auto& source : heard)
    {
        auto* target = findTrack(source.id, Part::strip);
        if (target == nullptr)
            target = createTrackFor(source.id, Part::strip);
        auto* notes = findTrack(source.id, Part::notes);
        if (notes == nullptr)
            notes = createTrackFor(source.id, Part::notes);
        if (target == nullptr || notes == nullptr)
            continue;

        // The track's own form, and what it plays. The second is not a
        // property of the track any more — the notes live in the patterns —
        // so a snapshot made of the track alone would miss every edit made to
        // a pattern and leave the Edit silent.
        // And the sound of its sampler, which a sample stretched to the tempo
        // changes with the tempo alone.
        const auto sound = source.sample.has_value() ? soundName(*source.sample, state_.tempoAt(0.0)) : "";
        const auto snapshot = domain::Value::object({{"track", source.toValue()},
                                                     {"sound", domain::Value{sound}},
                                                     {"played", playedValue(source.id)},
                                                     {"route", routeValue(source)}});

        const auto previous = std::find_if(projected_.begin(),
                                           projected_.end(),
                                           [&source](const auto& entry) { return entry.first == source.id; });
        const bool isNew = previous == projected_.end();

        const auto partChanged = [&](std::string_view part)
        {
            const auto* before = isNew ? nullptr : previous->second.find(part);
            const auto* now = snapshot.find(part);
            return before == nullptr || now == nullptr || !(*before == *now);
        };

        const bool trackChanged = partChanged("track") || partChanged("sound") || heldWaiting(source);
        const bool playedChanged = partChanged("played");
        const bool routeChanged = partChanged("route");

        if (trackChanged)
        {
            applyMix(*target, source);
            notes->setName(toJuce(source.name));

            // What plays the notes, on their own track: the live input
            // first, then the fallback synth or the sampler, then the
            // user's plugins up to their instrument. What comes after it is on
            // the strip, where the notes and the recordings are summed: the
            // user's inserts treat both. The flux's taps are the strip's only.
            const auto [played, inserts] = splitAtInstrument(source);
            const auto live = ensureLiveInput(notes->pluginList, source.id);
            ensureInstrument(*notes, played);
            reconcilePlugins(notes->pluginList,
                             played,
                             live + notes->pluginList.getPluginsOfType<tracktion::FourOscPlugin>().size() +
                                 notes->pluginList.getPluginsOfType<tracktion::SamplerPlugin>().size(),
                             toJuce(source.id.toString()),
                             false,
                             false);
            reconcilePlugins(target->pluginList, inserts, 0, toJuce(source.id.toString()), false);
        }
        static_cast<void>(ensureLiveInput(notes->pluginList, source.id));
        if (trackChanged || routeChanged)
            applyRoute(*target, source);
        playInto(*notes, *target);

        ensureFaderTap(target->pluginList,
                       target->getVolumePlugin(),
                       toJuce(source.id.toString()),
                       false,
                       audible(source.id));
        ensureMeterTap(target->pluginList, toJuce(source.id.toString()), audible(source.id));

        // Clips are the expensive part, so they are looked at only when what
        // the track plays changed, or when the tempo moved the seconds under
        // them. Even then each one is bound by its key and touched only in
        // what changed: moving one placement repositions one clip, and adding
        // a note to a pattern laid eight times rewrites eight sequences and
        // inserts nothing.
        if (playedChanged || retimed)
            reconcileClips(*notes, source.id, retimed);

        // The recordings, on a track of their own: made the first time the
        // track has one, playing into the strip like the notes.
        auto* recordings = findTrack(source.id, Part::recordings);
        const bool needsRecordings = recordings == nullptr && !laidOutAudio(state_, source.id).empty();
        if (needsRecordings)
            recordings = createTrackFor(source.id, Part::recordings);

        if (recordings != nullptr)
        {
            if (trackChanged || needsRecordings)
                recordings->setName(toJuce(source.name));
            playInto(*recordings, *target);
            if (playedChanged || retimed || needsRecordings)
                reconcileAudioTrack(*recordings, source.id, retimed);
        }

        stillProjected.emplace_back(source.id, snapshot);
    }

    reconcileMaster();
    reconcileSidechains();
    reconcileAutomation();
    // The hosts this pass started ahead and did not take. Starting hosts alone, it started none: the ones
    // waiting there are a render copy's (CopyHosts), which a fader moved meanwhile must not drop.
    if (!alone_)
        isolation::dropAhead();

    // A plugin that waited and waits no more entered the Edit, or left the
    // project while its host started: its host was taken, or is let go,
    // and the screen says it.
    bool settled = false;
    for (const auto& token : waited_)
    {
        if (starting_.count(token) > 0)
            continue;
        isolation::dropAlone(token);
        settled = true;
    }
    if (settled)
        isolation::changes().sendChangeMessage();

    projected_ = std::move(stillProjected);
    forgetClipsNotLaidOut();
    reconcileLoop(retimed);

    projecting_ = false;
    if (onProjected)
        onProjected();

    // The plugins held back by the budget of this pass: the next one, on the next message, makes two more.
    if (std::exchange(again_, false))
        juce::MessageManager::callAsync(
            [this, alive = std::weak_ptr<int>(alive_)]
            {
                if (!alive.expired())
                    reconcile();
            });
}

// --- automation --------------------------------------------------------------

tracktion::VolumeAndPanPlugin* ProjectProjector::masterFader() const
{
    for (auto* candidate : edit_.getMasterPluginList().getPluginsOfType<tracktion::VolumeAndPanPlugin>())
    {
        if (candidate != nullptr && candidate->state.hasProperty(masterFaderProperty))
            return candidate;
    }
    return nullptr;
}

std::vector<tracktion::AutomatableParameter*>
ProjectProjector::parametersOf(const domain::AutomationTarget& target)
{
    using Kind = domain::AutomationTarget::Kind;
    std::vector<tracktion::AutomatableParameter*> parameters;

    const auto fromFader = [&target, &parameters](tracktion::VolumeAndPanPlugin* fader)
    {
        if (fader == nullptr)
            return;
        auto& parameter = target.kind == Kind::volume ? fader->volParam : fader->panParam;
        if (parameter != nullptr)
            parameters.push_back(parameter.get());
    };

    if (target.kind != Kind::pluginParameter)
    {
        if (target.strip == domain::ProjectState::masterTrackId())
        {
            fromFader(masterFader());
            return parameters;
        }

        // The fader is the strip's: the notes and the recordings play into it.
        if (auto* track = findTrack(target.strip, Part::strip); track != nullptr)
            fromFader(track->getVolumePlugin());
        return parameters;
    }

    const auto location = state_.pluginLocation(target.plugin);
    if (!location)
        return parameters;

    // On the strip, or on the notes' track for an instrument and what comes
    // before it.
    std::vector<tracktion::PluginList*> lists;
    if (location.value().trackId == domain::ProjectState::masterTrackId())
        lists.push_back(&edit_.getMasterPluginList());
    else
    {
        for (const auto part : {Part::strip, Part::notes})
        {
            if (auto* track = findTrack(location.value().trackId, part); track != nullptr)
                lists.push_back(&track->pluginList);
        }
    }

    for (auto* list : lists)
    {
        if (auto* plugin = findPlugin(*list, target.plugin); plugin != nullptr)
        {
            if (auto* parameter = hostedParameter(*plugin, target.paramId); parameter != nullptr)
                parameters.push_back(parameter);
            break;
        }
    }
    return parameters;
}

void ProjectProjector::reconcileAutomation()
{
    struct Point
    {
        double seconds;
        float value;
        float curve;
    };

    const auto& tempo = edit_.tempoSequence;
    const auto secondsAt = [&tempo](double beats)
    { return tempo.toTime(tracktion::BeatPosition::fromBeats(beats)).inSeconds(); };

    const auto engineValue = [](const domain::AutomationLine& line, double value)
    {
        return line.target.kind == domain::AutomationTarget::Kind::volume
                   ? tracktion::decibelsToVolumeFaderPosition(static_cast<float>(value))
                   : static_cast<float>(value);
    };

    // The curve a line asks for, in seconds and in the engine's values.
    const auto curveOf = [&](const domain::AutomationLine& line)
    {
        std::vector<Point> points;
        const auto& source = line.points;
        for (std::size_t index = 0; index < source.size(); ++index)
        {
            const auto& from = source[index];
            points.push_back(
                Point{secondsAt(from.beats), engineValue(line, from.value), static_cast<float>(from.curve)});
            if (index + 1 == source.size())
                break;

            // The tempo changes strictly inside the segment. None: the
            // segment is one piece in seconds as it is in beats.
            const auto& to = source[index + 1];
            std::vector<double> cuts;
            for (const auto& change : state_.tempoPoints())
            {
                if (change.startBeats > from.beats && change.startBeats < to.beats)
                    cuts.push_back(change.startBeats);
            }
            if (cuts.empty())
                continue;

            // A straight segment stays straight inside each tempo, so a point
            // at each change is exact. A bent one is followed every eighth of
            // a beat instead, straight pieces between.
            if (from.curve != 0.0)
            {
                for (auto beat = from.beats + 0.125; beat < to.beats; beat += 0.125)
                    cuts.push_back(beat);
                std::sort(cuts.begin(), cuts.end());
                cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
                points.back().curve = 0.0f;
            }
            for (const auto beat : cuts)
                points.push_back(Point{secondsAt(beat), engineValue(line, line.valueAt(beat)), 0.0f});
        }
        return points;
    };

    const auto holds = [](const tracktion::AutomationCurve& curve, const std::vector<Point>& wanted)
    {
        if (curve.getNumPoints() != static_cast<int>(wanted.size()))
            return false;
        for (int index = 0; index < curve.getNumPoints(); ++index)
        {
            const auto& point = wanted[static_cast<std::size_t>(index)];
            if (std::abs(curve.getPointTime(index).inSeconds() - point.seconds) > 1.0e-9 ||
                !juce::exactlyEqual(curve.getPointValue(index), point.value) ||
                !juce::exactlyEqual(curve.getPointCurve(index), point.curve))
                return false;
        }
        return true;
    };

    const auto write = [](tracktion::AutomationCurve& curve, const std::vector<Point>& wanted)
    {
        curve.clear(nullptr);
        for (const auto& point : wanted)
            static_cast<void>(curve.addPoint(
                tracktion::TimePosition::fromSeconds(point.seconds), point.value, point.curve, nullptr));
    };

    const auto patternMode = state_.transport().mode == domain::PlayMode::pattern;
    std::vector<tracktion::AutomatableParameter::Ptr> driven;

    for (const auto& line : state_.automation())
    {
        // Pattern mode: the arrangement is silent, its automation too. An
        // empty line drives nothing. A muted master stays at the floor.
        if (patternMode || line.points.empty())
            continue;
        if (line.target.kind == domain::AutomationTarget::Kind::volume &&
            line.target.strip == domain::ProjectState::masterTrackId() && state_.master().muted)
            continue;

        const auto wanted = curveOf(line);
        for (auto* parameter : parametersOf(line.target))
        {
            auto& curve = parameter->getCurve();
            if (!holds(curve, wanted))
                write(curve, wanted);
            driven.emplace_back(parameter);
        }
    }

    // What no line drives any more goes back to its static value.
    for (auto& parameter : automated_)
    {
        if (parameter == nullptr)
            continue;
        const auto stillDriven = std::any_of(
            driven.begin(), driven.end(), [&parameter](const auto& other) { return other == parameter; });
        if (!stillDriven && parameter->getCurve().getNumPoints() > 0)
            parameter->getCurve().clear(nullptr);
    }
    automated_ = std::move(driven);
}

} // namespace daw::engine
