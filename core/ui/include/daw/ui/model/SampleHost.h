// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Result.h"
#include "daw/domain/Tr.h"
#include "daw/domain/kit/Features.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/domain/sample/SampleEdit.h"
#include "daw/ui/model/SampleSearch.h"
#include "daw/ui/model/WaveformPeaks.h"

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace daw::ui
{

// What the browser, the channel rack and the playlist cannot do by themselves
// with a sample: bring its bytes into the project, and know which folders of
// this machine hold the user's drumkits.
//
// Importing is not a command. The bytes go to the project's content store
// first, the way a plugin's state does, and the command that follows names
// them by digest — so the journal never holds a path to a drumkit that may
// move, and a replay never reads outside the project.
//
// The folders are not project state either: they are this machine's, like the
// plugins it has installed, and they are kept with the application's settings.
//
// It broadcasts when a waveform it was measuring is ready, and when the list
// of samples the search reads has been built again.
class SampleHost : public juce::ChangeBroadcaster
{
public:
    SampleHost() = default;
    ~SampleHost() override = default;

    SampleHost(const SampleHost&) = delete;
    SampleHost& operator=(const SampleHost&) = delete;
    SampleHost(SampleHost&&) = delete;
    SampleHost& operator=(SampleHost&&) = delete;

    // The extensions a sample may have, lowercase, without the dot.
    [[nodiscard]] static bool isSampleFile(const juce::File& file)
    {
        static const juce::StringArray formats{"wav", "aif", "aiff", "flac", "mp3", "ogg"};
        return formats.contains(file.getFileExtension().trimCharactersAtStart(".").toLowerCase());
    }

    // Copies the file's bytes into the project and measures it. Refused, and
    // said, for a file that is not audio this build can read.
    [[nodiscard]] virtual domain::Result<domain::SampleRef> import(const juce::File& file) = 0;

    // How long a file of this machine lasts, read from its header; nothing
    // when it cannot be read (a one-shot dropped on the empty canvas is
    // a sample, a song a model).
    [[nodiscard]] virtual std::optional<double> secondsOf(const juce::File& file) = 0;

    // The folders the browser shows, in the order they were given.
    [[nodiscard]] virtual std::vector<juce::File> folders() const = 0;

    // A sample of the project in a file of this machine, written once from
    // the store under its digest (an audio clip read as a reference, or
    // mixed towards). Nothing when the store cannot give its bytes.
    [[nodiscard]] virtual juce::File fileOf(const domain::SampleRef& sample) = 0;
    virtual void addFolder(const juce::File& folder) = 0;

    // The page of a sample: a sampler
    // channel's, or an audio clip's, the other id nil. The application opens
    // it in a window of its own, one per sample, and brings it back in front.
    struct Page
    {
        domain::TrackId track;
        domain::AudioClipId clip;
    };
    virtual void openPage(const Page& page) = 0;

    // The file a sample plays with its edit at that tempo, rendered once and
    // then found (« ▶ Écouter », « ▶ Avant », « ▶ Après » of the page): what
    // the engine plays, to the sample. Its own file without an edit; nothing
    // when the store cannot give its bytes.
    [[nodiscard]] virtual juce::File playedFileOf(const domain::SampleRef& sample, double bpm) = 0;
    // The engine's own render of that edit once it is written (it renders off the message thread), else
    // none; never renders.
    [[nodiscard]] virtual juce::File engineRenderOf(const domain::SampleRef& sample, double bpm) const
    {
        static_cast<void>(sample);
        static_cast<void>(bpm);
        return {};
    }

    // The part of the file a sample keeps, measured (its pitch for « Accorder
    // en do »), with the file's rate and channels for the page's header. Once
    // per part kept, on this thread: its first ten seconds read in
    // milliseconds. Nothing when it cannot be read.
    struct Measure
    {
        double sampleRate{0.0};
        int channels{0};
        domain::kit::Features features;
    };
    [[nodiscard]] virtual std::optional<Measure> measureKept(const domain::SampleRef& sample) = 0;

    // The sound a sample plays with its edit at that tempo (its file from
    // playedFileOf), measured whole as the kit measures a file: what
    // « Remplacer ce son » starts from, the cut and the pitch heard
    // included. On this thread. Nothing when it cannot be read.
    [[nodiscard]] virtual std::optional<domain::kit::Features> measurePlayed(const domain::SampleRef& sample,
                                                                             double bpm) = 0;
    virtual void removeFolder(const juce::File& folder) = 0;

    // The shape of a sample the project holds, measured from its bytes.
    //
    // Nothing while it is being measured: the first call starts the work on
    // another thread and returns at once, and the host broadcasts when it is
    // done. Measured once per digest, however many clips play the sample.
    [[nodiscard]] virtual std::shared_ptr<const WaveformPeaks> waveform(const domain::SampleRef& sample) = 0;

    // How many samples were measured since the start, for the verification,
    // which has to prove that ten clips of one sample cost one measurement.
    [[nodiscard]] virtual std::size_t waveformsMeasured() const = 0;

    // How a sample of the machine is heard in the browser.
    struct Hearing
    {
        double speed{1.0};        // a loop at the project's tempo: its pitch stays
        double cents{0.0};        // « En do »: resampled, as a tuned sample plays
        double afterSeconds{0.0}; // the song playing: from its next beat
    };

    // Plays a sample of the machine to the speakers, before it is dropped:
    // nothing enters the project. A second audition stops the first. It returns
    // at once: the file is opened on another thread, and one asked and replaced
    // before its turn is never opened (the arrows go faster than a disk).
    virtual void audition(const juce::File& file) = 0;
    virtual void audition(const juce::File& file, const Hearing& hearing) = 0;
    virtual void stopAudition() = 0;

    // How far the sample being heard is, from 0 to 1; nothing playing, below 0.
    [[nodiscard]] virtual double auditionFraction() const = 0;
    // From the asking to its first sound, in milliseconds, for the verification.
    [[nodiscard]] virtual double auditionStartMilliseconds() const = 0;

    // What the next import of this file writes on the sample (« En do » and « Au
    // tempo »: what is heard is what lands); a neutral edit clears it. The panels
    // that receive a sample keep importing as they always did.
    virtual void editOnImport(const juce::File& file, const domain::sample::SampleEdit& edit) = 0;

    // The whole shape of a file of the machine, for the browser. Nothing while
    // it is read: the first call starts the work on another thread and the host
    // broadcasts when it is done.
    [[nodiscard]] virtual std::shared_ptr<const WaveformPeaks> waveformOf(const juce::File& file) = 0;

    // The sounds the person marked, by path: on the machine, never in a project.
    [[nodiscard]] virtual std::set<std::string> favourites() const = 0;
    virtual void setFavourite(const juce::File& file, bool favourite) = 0;

    // Proof's own sounds, listed with the rest and apart from the person's.
    [[nodiscard]] virtual juce::File proofSounds() const = 0;

    // The name a file is shown by, and gives to its channel: one of Proof's own six in the language of the
    // screen (the guide of the first beat asks for them by name), any other its own, never translated.
    [[nodiscard]] juce::String titleOf(const juce::File& file) const
    {
        const auto own = file.getFileNameWithoutExtension();
        if (file.getParentDirectory() == proofSounds())
            for (const auto* shipped : {trKey("Kick"),
                                        trKey("Caisse claire"),
                                        trKey("Charley fermé"),
                                        trKey("Charley ouvert"),
                                        trKey("Clap"),
                                        trKey("808")})
                if (own == juce::String::fromUTF8(shipped))
                    return tr(shipped);
        return own;
    }

    // The projects of this machine, the last touched first, and opening one as
    // Fichier > Ouvrir does.
    [[nodiscard]] virtual std::vector<juce::File> projects() const = 0;
    virtual void openProject(const juce::File& project) = 0;

    // The sample being heard, and how loud what it sends out is now, in dBFS:
    // for the verification, which cannot listen.
    [[nodiscard]] virtual juce::File auditioned() const = 0;
    [[nodiscard]] virtual float auditionPeakDb() const = 0;

    // Every sample of the folders, as the search reads them. Built on another
    // thread when the folders change or when asked, because a sample library
    // of fifty thousand files takes seconds to list; until then the last
    // list built, or nothing.
    [[nodiscard]] virtual std::shared_ptr<const std::vector<SearchEntry>> searchIndex() const = 0;
    virtual void indexSamples() = 0;

    // Every folder that holds samples, with how many at any depth under it, by
    // path, built with the list: the browser never asks the disk.
    [[nodiscard]] virtual std::shared_ptr<const std::map<std::string, int>> searchFolders() const = 0;
};

} // namespace daw::ui
