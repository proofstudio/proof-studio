// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/midi/Midi.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/engine/Export.h"
#include "daw/engine/ExportJob.h"
#include "daw/engine/RenderCopy.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace daw::app
{

// Fichier > Exporter...: a dialog for the format and its quality, then where
// the file goes, then the render.
//
//   format     WAV, FLAC, MP3 or AAC
//   quality    the bit depth of WAV and FLAC, the bit rate of MP3 and AAC
// tracks     the song alone, or the song and each track beside it:
// the stems a rapper or an engineer asks for
// span       the whole song, or the loop alone, seamless:
//              the pattern in PAT, the transport's loop in SONG; the whole
//              song is rendered in SONG even when asked from PAT
//
// The dialog is an AlertWindow, so the verification answers it the way a
// person does. The system's save dialog after it is the one step it cannot
// drive: in a verification run the file goes to a folder given in advance.
//
// The export runs off the message thread (engine::ExportJob), on a copy of the project at the
// click; the wait card says how far it is and offers « Annuler ».
class WaitCardView;

class SongExporter final : private juce::Timer
{
public:
    struct Wiring
    {
        // A render copy of the project as it is now (message thread); none when it cannot be made.
        // `hostsStarted`: the hosts of its plugins were started by `startHosts` and answered.
        std::function<std::unique_ptr<engine::RenderCopy>(bool hostsStarted)> copy;
        // The hosts of the copy's plugins, started off the message thread; `ready` on the message thread once
        // all answered. Empty: the copy starts them itself, the message thread waiting (11 s for thirty).
        std::function<std::unique_ptr<engine::CopyHosts>(std::function<void()> ready)> startHosts;
        std::function<juce::String()> projectName;
        std::function<juce::File()> defaultFolder;

        // The title bar's word after the project name.
        std::function<void(const juce::String& status, bool lasting)> status;

        // A refusal said in a message box.
        std::function<void(const juce::String& title, const juce::String& message)> tell;

        // The strips a stem is written for (as FL splits its mixer tracks): every
        // insert something goes into, and every channel that goes straight to the master.
        std::function<std::vector<engine::StemTrack>()> stemTracks;

        // What « La boucle » renders: the pattern being worked on in PAT, the
        // transport's loop in SONG; empty when SONG has none.
        std::function<std::optional<engine::BeatSpan>()> loop;

        // The name of a plugin whose host still starts, empty when none:
        // it is not in the Edit yet, and the render would leave it out.
        std::function<juce::String()> starting;

        // The notes as MIDI: « La boucle » true, the pattern of PAT; else the whole canvas.
        std::function<domain::midi::Song(bool loop)> midi;
    };

    explicit SongExporter(Wiring wiring);
    ~SongExporter() override;

    // Where the export says how far it is.
    void showOn(WaitCardView& card);
    [[nodiscard]] bool running() const noexcept { return job_ != nullptr || hosts_ != nullptr; }
    // Where the running export is (the close asks with it); nothing when none runs.
    [[nodiscard]] engine::ExportJob::Progress progress() const
    {
        return job_ != nullptr ? job_->progress() : engine::ExportJob::Progress{};
    }
    void cancel();

    SongExporter(const SongExporter&) = delete;
    SongExporter& operator=(const SongExporter&) = delete;

    // Opens the dialog.
    void start();

    // A song of notes to a .mid the person names, `name` offered (« Exporter ce pattern en MIDI… »).
    void exportMidi(domain::midi::Song song, const juce::String& name);

    // The verification's run: no save dialog, the files go into this folder
    // under the project's name. None: Windows' dialog again, as for the person.
    void writeInto(std::optional<juce::File> folder) { fixedFolder_ = std::move(folder); }
    [[nodiscard]] const std::optional<juce::File>& fixedFolder() const noexcept { return fixedFolder_; }

    [[nodiscard]] const juce::File& lastExport() const noexcept { return lastExport_; }
    [[nodiscard]] const juce::String& lastError() const noexcept { return lastError_; }
    // Every file the last export wrote, the song first.
    [[nodiscard]] const std::vector<juce::File>& lastFiles() const noexcept { return lastFiles_; }

    // The dialog's fields and its answer, by name and by code.
    static constexpr const char* formatField = "format";
    static constexpr const char* qualityField = "quality";
    static constexpr const char* tracksField = "tracks";
    static constexpr const char* spanField = "span";
    static constexpr int songOnlyId = 1;
    static constexpr int withStemsId = 2;
    static constexpr int wholeSongId = 1;
    static constexpr int loopId = 2;
    static constexpr int exportButton = 1;
    static constexpr int wavFormatId = 1;
    // The fifth format: the notes, not the sound. Its id follows the four of formatAt().
    static constexpr int midiFormatId = 5;

    // The formats in the order the menu lists them, from 1.
    [[nodiscard]] static engine::ExportFormat formatAt(int id);

    // The strips a stem is written for (as FL splits its mixer tracks): every insert
    // something goes into, by its output or a send, named as the Mixer names it, and every channel that
    // goes straight to the master. A muted one is written too, silent as it is in the song.
    [[nodiscard]] static std::vector<engine::StemTrack> stripsOf(const domain::ProjectState& state);

private:
    void fillQualities(juce::AlertWindow& dialog) const;
    [[nodiscard]] engine::ExportSettings settingsOf(juce::AlertWindow& dialog) const;
    void chooseTarget(const engine::ExportSettings& settings, bool stems);
    // The notes in a .mid, written at once: no render, nothing to wait for.
    void exportMidi(bool loop);
    void writeMidi(const juce::File& target, const domain::midi::Song& song);
    // The chooser warned about the name typed; the extension added after it can
    // name another file that exists (« morceau.txt » becomes « morceau.mid »).
    // Then the person is asked before it is replaced.
    void thenWrite(const juce::File& chosen,
                   const juce::String& extension,
                   std::function<void(const juce::File&)> writeTo);
    void write(const juce::File& target, const engine::ExportSettings& settings, bool stems);
    // The copy and its render, once the hosts of its plugins answered (or at once without startHosts).
    void writeCopy(const juce::File& target,
                   const engine::ExportSettings& settings,
                   bool stems,
                   bool hostsStarted);
    // The person's export: « export en cours… » painted first, then write().
    void announceThenWrite(const juce::File& target, const engine::ExportSettings& settings, bool stems);
    void finish(const juce::File& target,
                const juce::String& error,
                const std::vector<juce::File>& written,
                const juce::StringArray& silent);
    void timerCallback() override;

    Wiring wiring_;
    std::unique_ptr<juce::FileChooser> chooser_;
    // The window the dialog was opened over, kept at start(): Windows' dialog belongs to it.
    juce::Component::SafePointer<juce::Component> owner_;
    std::optional<juce::File> fixedFolder_;
    juce::File lastExport_;
    std::vector<juce::File> lastFiles_;
    juce::String lastError_;
    std::unique_ptr<engine::ExportJob> job_;
    std::unique_ptr<engine::CopyHosts> hosts_; // the copy's hosts starting: an export under way too
    WaitCardView* card_{nullptr};

    JUCE_DECLARE_WEAK_REFERENCEABLE(SongExporter)
};

} // namespace daw::app
