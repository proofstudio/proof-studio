// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "SongExporter.h"

#include "StallWatch.h"
#include "WaitCardView.h"
#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/engine/MidiFiles.h"
#include "daw/ui/DialogLayout.h"
#include "daw/ui/model/Inserts.h"

#include <algorithm>
#include <utility>

namespace daw::app
{
namespace
{

// What a first export is offered: a WAV, the master a mastering engineer asks
// for. The dialog remembers nothing between two exports yet.
constexpr int defaultFormatId = SongExporter::wavFormatId;

// The second quality of every list: 24 bits for WAV and FLAC, 192 kbit/s in
// MP3, 128 kbit/s in AAC.
constexpr int defaultQualityId = 2;

constexpr int progressPollMs = 100; // how often the card learns where the export is

juce::String formatName(engine::ExportFormat format)
{
    switch (format)
    {
    case engine::ExportFormat::wav:
        return "WAV";
    case engine::ExportFormat::flac:
        return "FLAC";
    case engine::ExportFormat::mp3:
        return "MP3";
    case engine::ExportFormat::aac:
        return "AAC (.m4a)";
    }
    return "WAV";
}

// The bit depths of WAV and FLAC, in the order the quality menu lists them.
std::vector<int> depthsFor(engine::ExportFormat format)
{
    if (format == engine::ExportFormat::wav)
        return {16, 24, 32};
    if (format == engine::ExportFormat::flac)
        return {16, 24};
    return {};
}

} // namespace

SongExporter::SongExporter(Wiring wiring)
    : wiring_(std::move(wiring))
{
}

SongExporter::~SongExporter()
{
    // An export still running is cancelled: nothing it wrote stays (the job writes beside its targets).
    stopTimer();
    job_.reset();
}

engine::ExportFormat SongExporter::formatAt(int id)
{
    switch (id)
    {
    case 2:
        return engine::ExportFormat::flac;
    case 3:
        return engine::ExportFormat::mp3;
    case 4:
        return engine::ExportFormat::aac;
    default:
        return engine::ExportFormat::wav;
    }
}

std::vector<engine::StemTrack> SongExporter::stripsOf(const domain::ProjectState& state)
{
    const auto goesInto = [&state](const domain::TrackId bus)
    {
        for (const auto* strips : {&state.tracks(), &state.buses()})
            for (const auto& strip : *strips)
                if (strip.output == bus ||
                    std::any_of(strip.sends.begin(),
                                strip.sends.end(),
                                [bus](const domain::Send& send) { return send.bus == bus; }))
                    return true;
        return false;
    };

    std::vector<engine::StemTrack> strips;
    for (const auto& bus : state.buses())
        if (goesInto(bus.id))
            strips.push_back({juce::String{bus.id.toString()},
                              juce::String::fromUTF8(ui::inserts::label(state, bus.id).c_str())});
    for (const auto& track : state.tracks())
        if (track.output.isNil())
            strips.push_back({juce::String{track.id.toString()}, juce::String::fromUTF8(track.name.c_str())});
    return strips;
}

void SongExporter::start()
{
    owner_ = ui::dialogs::windowOf(nullptr);

    auto* dialog = new juce::AlertWindow(
        tr("Exporter le morceau"),
        tr("Le morceau entier tel qu'il joue, ou la boucle seule, qui se recolle sans trou."),
        juce::MessageBoxIconType::NoIcon);

    const juce::StringArray formats{formatName(engine::ExportFormat::wav),
                                    formatName(engine::ExportFormat::flac),
                                    formatName(engine::ExportFormat::mp3),
                                    formatName(engine::ExportFormat::aac),
                                    tr("MIDI (les notes)")};
    dialog->addComboBox(formatField, formats, tr("Format"));
    dialog->addComboBox(qualityField, {}, tr("Qualité"));
    dialog->addComboBox(
        tracksField,
        juce::StringArray{juce::String{tr("Le morceau")}, juce::String{tr("Le morceau et chaque piste")}},
        tr("Pistes##export"));
    // The loop is offered when there is one: SONG with no loop has none.
    const auto loop = wiring_.loop ? wiring_.loop() : std::nullopt;
    dialog->addComboBox(
        spanField,
        juce::StringArray{
            juce::String{tr("Le morceau entier")},
            juce::String{loop.has_value() ? tr("La boucle") : tr("La boucle (aucune boucle en SONG)")}},
        tr("Étendue"));
    // A loop, when there is one, is what is exported unless told otherwise:
    // the pattern in PAT, the ruler's loop in SONG, as FL.
    dialog->getComboBoxComponent(spanField)->setSelectedId(loop.has_value() ? loopId : wholeSongId,
                                                           juce::dontSendNotification);
    dialog->getComboBoxComponent(spanField)->setItemEnabled(loopId, loop.has_value());
    dialog->getComboBoxComponent(formatField)->setSelectedId(defaultFormatId, juce::dontSendNotification);
    dialog->getComboBoxComponent(tracksField)->setSelectedId(songOnlyId, juce::dontSendNotification);
    fillQualities(*dialog);

    // The quality menu follows the format: bits for WAV and FLAC, a bit rate
    // for MP3 and AAC.
    dialog->getComboBoxComponent(formatField)->onChange = [this, dialog] { fillQualities(*dialog); };

    dialog->addButton(tr("Exporter"), exportButton, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton(tr("Annuler"), 0, juce::KeyPress(juce::KeyPress::escapeKey));

    juce::WeakReference<SongExporter> self{this};
    ui::dialogs::show(dialog,
                      nullptr,
                      [self, dialog](int result)
                      {
                          if (self == nullptr || result != exportButton)
                              return;
                          const auto* tracks = dialog->getComboBoxComponent(tracksField);
                          const auto* span = dialog->getComboBoxComponent(spanField);
                          if (dialog->getComboBoxComponent(formatField)->getSelectedId() == midiFormatId)
                          {
                              self->exportMidi(span != nullptr && span->getSelectedId() == loopId);
                              return;
                          }
                          auto settings = self->settingsOf(*dialog);
                          if (span != nullptr && span->getSelectedId() == loopId && self->wiring_.loop)
                              settings.loop = self->wiring_.loop();
                          self->chooseTarget(settings,
                                             tracks != nullptr && tracks->getSelectedId() == withStemsId);
                      });
}

void SongExporter::fillQualities(juce::AlertWindow& dialog) const
{
    auto* format = dialog.getComboBoxComponent(formatField);
    auto* quality = dialog.getComboBoxComponent(qualityField);
    if (format == nullptr || quality == nullptr)
        return;

    const auto chosen = formatAt(format->getSelectedId());
    quality->clear(juce::dontSendNotification);
    // MIDI has neither a quality nor a file per insert: the notes, one track per channel.
    const auto midi = format->getSelectedId() == midiFormatId;
    quality->setEnabled(!midi);
    if (auto* tracks = dialog.getComboBoxComponent(tracksField); tracks != nullptr)
        tracks->setEnabled(!midi);
    if (midi)
        return;

    int id = 1;
    for (const auto depth : depthsFor(chosen))
        quality->addItem(
            depth == 32 ? juce::String{tr("32 bits flottant")} : juce::String{tr("{1} bits", depth)}, id++);
    for (const auto rate : engine::bitRatesFor(chosen))
        quality->addItem(juce::String(rate) + " kbit/s", id++);

    quality->setSelectedId(defaultQualityId, juce::dontSendNotification);
}

engine::ExportSettings SongExporter::settingsOf(juce::AlertWindow& dialog) const
{
    engine::ExportSettings settings;
    settings.format = formatAt(dialog.getComboBoxComponent(formatField)->getSelectedId());

    const auto index = dialog.getComboBoxComponent(qualityField)->getSelectedId() - 1;
    const auto depths = depthsFor(settings.format);
    const auto rates = engine::bitRatesFor(settings.format);
    if (index >= 0 && index < static_cast<int>(depths.size()))
        settings.bitDepth = depths[static_cast<std::size_t>(index)];
    if (index >= 0 && index < static_cast<int>(rates.size()))
        settings.kilobitsPerSecond = rates[static_cast<std::size_t>(index)];
    return settings;
}

void SongExporter::chooseTarget(const engine::ExportSettings& settings, bool stems)
{
    const auto extension = engine::extensionFor(settings.format);
    auto name = wiring_.projectName().isNotEmpty() ? wiring_.projectName() : juce::String{"Export"};
    if (settings.loop.has_value())
        name += tr(" - boucle");

    if (fixedFolder_.has_value())
    {
        static_cast<void>(fixedFolder_->createDirectory());
        write(fixedFolder_->getChildFile(name + extension), settings, stems);
        return;
    }

    // Owned by Proof's window: unowned, Windows' dialog went behind Proof, which then waited for
    // it unseen, every click ignored (« rien ne se passe après le clic »).
    chooser_ = std::make_unique<juce::FileChooser>(tr("Exporter"),
                                                   wiring_.defaultFolder().getChildFile(name + extension),
                                                   "*" + extension,
                                                   true,
                                                   false,
                                                   owner_ != nullptr ? owner_.getComponent()
                                                                     : ui::dialogs::windowOf(nullptr));

    juce::WeakReference<SongExporter> self{this};
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::warnAboutOverwriting,
                          [self, settings, extension, stems](const juce::FileChooser& chooser)
                          {
                              if (self == nullptr || chooser.getResult() == juce::File{})
                                  return;
                              self->thenWrite(chooser.getResult(),
                                              extension,
                                              [self, settings, stems](const juce::File& target)
                                              {
                                                  if (self != nullptr)
                                                      self->announceThenWrite(target, settings, stems);
                                              });
                          });
}

void SongExporter::thenWrite(const juce::File& chosen,
                             const juce::String& extension,
                             std::function<void(const juce::File&)> writeTo)
{
    const auto target = chosen.withFileExtension(extension);
    if (target == chosen || !target.existsAsFile())
    {
        writeTo(target);
        return;
    }
    auto* box = new juce::AlertWindow(
        tr("Remplacer {1} ?", target.getFileName()),
        tr("Proof écrit un fichier {1} : {2} existe déjà dans ce dossier.", extension, target.getFileName()),
        juce::MessageBoxIconType::NoIcon);
    // Entrée cancels, as Windows' own question does: replacing loses a file.
    box->addButton(tr("Remplacer"), 1);
    box->addButton(tr("Annuler"), 0, juce::KeyPress(juce::KeyPress::returnKey));
    ui::dialogs::show(box,
                      nullptr,
                      [writeTo = std::move(writeTo), target](int result)
                      {
                          if (result == 1)
                              writeTo(target);
                      });
}

void SongExporter::exportMidi(bool loop)
{
    // No « - boucle » in the name: in SONG, « La boucle » still gives the whole canvas.
    exportMidi(wiring_.midi ? wiring_.midi(loop) : domain::midi::Song{},
               wiring_.projectName().isNotEmpty() ? wiring_.projectName() : juce::String{"Export"});
}

void SongExporter::exportMidi(domain::midi::Song song, const juce::String& name)
{
    if (song.tracks.empty())
    {
        wiring_.tell(tr("Rien à exporter en MIDI"),
                     tr("Ce qui s'exporte n'a aucune note : un canal en joue une, puis réessaie."));
        return;
    }
    if (fixedFolder_.has_value())
    {
        static_cast<void>(fixedFolder_->createDirectory());
        writeMidi(fixedFolder_->getChildFile(name + ".mid"), song);
        return;
    }
    chooser_ = std::make_unique<juce::FileChooser>(tr("Exporter les notes"),
                                                   wiring_.defaultFolder().getChildFile(name + ".mid"),
                                                   "*.mid",
                                                   true,
                                                   false,
                                                   owner_ != nullptr ? owner_.getComponent()
                                                                     : ui::dialogs::windowOf(nullptr));
    juce::WeakReference<SongExporter> self{this};
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::warnAboutOverwriting,
                          [self, song = std::move(song)](const juce::FileChooser& chooser)
                          {
                              if (self == nullptr || chooser.getResult() == juce::File{})
                                  return;
                              self->thenWrite(chooser.getResult(),
                                              ".mid",
                                              [self, song](const juce::File& target)
                                              {
                                                  if (self != nullptr)
                                                      self->writeMidi(target, song);
                                              });
                          });
}

void SongExporter::writeMidi(const juce::File& target, const domain::midi::Song& song)
{
    if (!engine::writeMidiFile(song, target))
    {
        wiring_.tell(tr("Le MIDI n'est pas écrit"),
                     tr("Proof n'a pas pu écrire {1} : choisis un autre dossier.", target.getFullPathName()));
        return;
    }
    lastExport_ = target;
    wiring_.status(tr("MIDI exporté : {1}", target.getFileName()), false);
}

void SongExporter::showOn(WaitCardView& card)
{
    card_ = &card;
    card.onCancel = [this] { cancel(); };
}

void SongExporter::cancel()
{
    if (job_ != nullptr)
        job_->cancel();
    // Still waiting for the copy's hosts: nothing was copied nor written; they are let go.
    if (hosts_ != nullptr)
    {
        hosts_.reset();
        if (card_ != nullptr)
            card_->end();
        wiring_.status(tr("export annulé : rien d'écrit"), false);
    }
}

void SongExporter::announceThenWrite(const juce::File& target,
                                     const engine::ExportSettings& settings,
                                     bool stems)
{
    // One at a time: a second one is refused and leaves the first one's card and its « Annuler ».
    if (running())
    {
        lastError_ = tr("Un export tourne déjà : attends sa fin, ou annule-le.");
        wiring_.tell(tr("Exporter"), lastError_);
        return;
    }
    // The card first, painted before the copy is made on the message thread.
    if (card_ != nullptr)
        card_->begin(tr("Proof prépare l'export"));
    juce::WeakReference<SongExporter> self{this};
    juce::Timer::callAfterDelay(80,
                                [self, target, settings, stems]
                                {
                                    if (self != nullptr)
                                        self->write(target, settings, stems);
                                });
}

void SongExporter::write(const juce::File& target, const engine::ExportSettings& settings, bool stems)
{
    lastFiles_.clear();
    lastError_.clear();
    const auto refuse = [this](const juce::String& why)
    {
        lastExport_ = juce::File{};
        lastError_ = why;
        if (card_ != nullptr)
            card_->end();
        wiring_.tell(tr("Exporter"), lastError_);
    };
    if (running())
    {
        refuse(tr("Un export tourne déjà : attends sa fin, ou annule-le."));
        return;
    }
    if (const auto name = wiring_.starting ? wiring_.starting() : juce::String{}; name.isNotEmpty())
    {
        refuse(tr("{1} démarre encore : exporte dans un instant", name));
        return;
    }
    if (!wiring_.startHosts)
    {
        writeCopy(target, settings, stems, false);
        return;
    }

    // The hosts of the copy's plugins start first, off the message thread (thirty held the screen 6
    // to 11 s at the click); the copy and its render go on once they all answered. « Annuler » lets them go.
    if (card_ != nullptr)
        card_->update(tr("Les plugins démarrent pour l'export…"), {}, 0.0);
    juce::WeakReference<SongExporter> self{this};
    hosts_ = wiring_.startHosts(
        [self, target, settings, stems]
        {
            juce::MessageManager::callAsync(
                [self, target, settings, stems]
                {
                    if (self == nullptr || self->hosts_ == nullptr)
                        return;
                    self->hosts_.reset();
                    self->writeCopy(target, settings, stems, true);
                });
        });
}

void SongExporter::writeCopy(const juce::File& target,
                             const engine::ExportSettings& settings,
                             bool stems,
                             bool hostsStarted)
{
    const auto refuse = [this](const juce::String& why)
    {
        lastExport_ = juce::File{};
        lastError_ = why;
        if (card_ != nullptr)
            card_->end();
        wiring_.tell(tr("Exporter"), lastError_);
    };
    // A plugin added while the hosts started: its host is not among them, the copy would start it here.
    if (const auto name = wiring_.starting ? wiring_.starting() : juce::String{}; name.isNotEmpty())
    {
        refuse(tr("{1} démarre encore : exporte dans un instant", name));
        return;
    }

    // The sentinel names the export, not the last command (note 34). The copy is made here, on the message
    // thread; the rest runs on the export's own thread.
    StallWatch::context("l'export");
    auto copy = wiring_.copy ? wiring_.copy(hostsStarted) : nullptr;
    if (copy == nullptr)
    {
        StallWatch::context({});
        refuse(tr("le projet n'a pas pu être copié pour l'export"));
        return;
    }

    auto strips = stems && wiring_.stemTracks ? wiring_.stemTracks() : std::vector<engine::StemTrack>{};
    juce::WeakReference<SongExporter> self{this};
    job_ = engine::ExportJob::start(
        std::move(copy),
        target,
        std::move(strips),
        settings,
        [self, target](const juce::String& error, const auto& written, const auto& silent)
        {
            if (self != nullptr)
                self->finish(target, error, written, silent);
        });
    if (card_ != nullptr && !card_->isVisible())
        card_->begin(juce::String::fromUTF8(u8"Export"));
    startTimer(progressPollMs);
    timerCallback();
}

void SongExporter::timerCallback()
{
    if (job_ == nullptr || card_ == nullptr)
        return;
    const auto now = job_->progress();
    const auto done =
        (static_cast<double>(now.done) + now.part) / static_cast<double>(std::max(1, now.total));
    if (now.total == 1)
    {
        card_->update(tr("Export du morceau"), {}, done);
        return;
    }
    const auto strips = now.total - 1;
    const auto stripsDone = std::max(0, now.done - 1);
    card_->update(tr("Export · {1} piste{1<2||s} sur {2}", stripsDone, strips),
                  now.done == 0 ? tr("Le morceau") : juce::String{domain::quoted(now.now.toStdString())},
                  done);
}

void SongExporter::finish(const juce::File& target,
                          const juce::String& error,
                          const std::vector<juce::File>& written,
                          const juce::StringArray& silent)
{
    stopTimer();
    job_.reset();
    StallWatch::context({});
    if (card_ != nullptr)
        card_->end();

    lastFiles_ = written;
    lastError_ = error;
    if (error == engine::ExportJob::cancelledError())
    {
        wiring_.status(tr("export annulé : rien d'écrit"), false);
        return;
    }
    if (error.isNotEmpty())
    {
        lastExport_ = juce::File{};
        wiring_.status({}, false);
        wiring_.tell(tr("Exporter"), error);
        return;
    }

    lastExport_ = target;
    if (!silent.isEmpty())
        wiring_.tell(tr("Exporter"),
                     tr("Exporté sans {1} : ce plugin est arrêté, son son n'est pas dans le fichier. "
                        "Relance-le dans le rack, puis exporte de nouveau.",
                        silent.joinIntoString(", ")));
    wiring_.status(
        lastFiles_.size() > 1
            ? tr("exporté : {1} et {2} pistes", target.getFileName(), static_cast<int>(lastFiles_.size()) - 1)
            : tr("exporté : {1}", target.getFileName()),
        false);
}

} // namespace daw::app
