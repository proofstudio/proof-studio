// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/command/CommandBus.h"
#include "daw/domain/project/ProjectState.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/model/AboutHost.h"
#include "daw/ui/model/AudioHost.h"
#include "daw/ui/model/BaseHost.h"
#include "daw/ui/model/BusHost.h"
#include "daw/ui/model/CopilotHost.h"
#include "daw/ui/model/DirectionHost.h"
#include "daw/ui/model/FluxHost.h"
#include "daw/ui/model/History.h"
#include "daw/ui/model/KitHost.h"
#include "daw/ui/model/LevelSource.h"
#include "daw/ui/model/ListeningHost.h"
#include "daw/ui/model/LiveHost.h"
#include "daw/ui/model/MixHost.h"
#include "daw/ui/model/MixerStripsHost.h"
#include "daw/ui/model/NoteClipboard.h"
#include "daw/ui/model/PluginHost.h"
#include "daw/ui/model/PositionReadoutHost.h"
#include "daw/ui/model/ProjectObserver.h"
#include "daw/ui/model/ProofDesk.h"
#include "daw/ui/model/RollScaleHost.h"
#include "daw/ui/model/RollWindowHost.h"
#include "daw/ui/model/SampleHost.h"
#include "daw/ui/model/Selection.h"
#include "daw/ui/model/SoundHost.h"
#include "daw/ui/model/StemHost.h"
#include "daw/ui/model/SuiteHost.h"
#include "daw/ui/model/TerminalHost.h"
#include "daw/ui/model/TransportClock.h"
#include "daw/ui/model/VoiceHost.h"
#include "daw/ui/model/WorkspaceHost.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace daw::ui
{

// What a panel is given when it is built.
//
// It is given no position, no size, and no neighbour: hygiene rule 2 is not a
// convention here, it is the shape of this structure. A panel that wanted to
// know where it sits would have to be handed something that is not in it.
struct PanelServices
{
    const Tokens& tokens;
    DawLookAndFeel& lookAndFeel;

    // The bus is the only way a panel changes anything. The state is const:
    // a panel reads the project, it never writes into it.
    domain::CommandBus& bus;
    const domain::ProjectState& state;

    // What changed, what is selected, where the playhead is, what has been
    // done, which plugins this machine holds, and which workspaces exist. None
    // of these is project state.
    ProjectObserver& project;
    Selection& selection;
    const TransportClock& clock;
    History& history;
    PluginHost& plugins;
    WorkspaceHost& workspaces;

    // The copilot, as a panel is allowed to see it: a state, a conversation,
    // and a way to ask. The process and the socket behind it stop at the
    // application.
    CopilotHost& copilot;

    // The samples: their bytes into the project, and the folders of this
    // machine the browser shows.
    SampleHost& samples;

    // The levels the meters show, measured by the engine.
    LevelSource& levels;

    // What Ctrl+C took in the piano roll.
    Clipboard& clipboard;

    // Hearing a proposal before writing it.
    ListeningHost& listening;

    // The mix by the AI: measured, decided and verified behind it.
    MixHost& mix;

    // The stem separator: another process, minutes, cancellable.
    StemHost& stems;

    // The direction by references: what was understood, corrected by hand.
    DirectionHost& direction;
    // Playing live: the computer's keyboard as a piano, the track played.
    LiveHost& live;
    // The sound card: a machine setting, the « Audio » window's.
    AudioHost& audio;
    // The sound at each place of the audio flux, read from its taps.
    FluxHost& flux;
    // The kit chosen from the person's samples.
    KitHost& kit;
    // The smart buses.
    BusHost& buses;
    // The push-to-talk: the microphone heard, the phrase understood.
    VoiceHost& voice;
    // Which build this is, and what its licences ask to be said.
    AboutHost& about;
    // The scale the piano roll lights: a setting of this machine.
    RollScaleHost& rollScale;
    // The big window of the piano roll: a second view.
    RollWindowHost& rollWindow;
    // The Proof panel: what is chosen last, the trial in the canvas,
    // what was kept on this machine.
    ProofDesk& proof;
    // The suite in grey: the switch, the generator asked, the count kept on this
    // machine, and the one canvas that shows a suite.
    SuiteHost& suite;
    // The transport's position in bars or in time: a setting of this machine.
    PositionReadoutHost& positionReadout;
    // The Mixer's « Tranches » view, an option of this machine.
    MixerStripsHost& mixerStrips;
    // The front door: a song read, the base made from it.
    BaseHost& base;
    // The sounds Proof generates: a machine setting, a model per card.
    SoundHost& sounds;
    // The shell of the « Terminal » page: it outlives the page.
    TerminalHost& terminal;
};

// The services, plus the one thing that differs from one panel to the next.
struct PanelContext : PanelServices
{
    // The identifier the manifest used. A panel needs it to name itself, and
    // the placeholder needs it to say what is missing.
    std::string id;

    // True when the panel sits in a page window whose title bar already names
    // it. The panel then leaves its own caption out: one name per window, not
    // the same word twice, one above the other.
    bool titled{false};
};

// The height of a panel's own caption band: none in a page whose head names the panel, for a
// panel whose band holds nothing but its caption (no band left empty).
[[nodiscard]] inline int captionBand(const Tokens& tokens, bool titled)
{
    return titled ? 0 : tokens.integer("metric.panel.headerHeight");
}

// Maps a manifest identifier onto the component that answers for it.
//
// A workspace can name a panel this build does not implement, and that is not
// an error: a manifest may describe more than this build has. An unknown identifier yields a
// placeholder that says so, because a workspace that refuses to open teaches
// nothing, and a hole with no explanation teaches worse.
class PanelRegistry
{
public:
    using Factory = std::function<std::unique_ptr<juce::Component>(const PanelContext&)>;

    // The panels this build implements. The others fall back to the
    // placeholder, which is built here too.
    [[nodiscard]] static PanelRegistry withBuiltinPanels();

    void add(std::string id, Factory factory);

    [[nodiscard]] bool contains(std::string_view id) const noexcept;

    // Never null: an unknown identifier yields the placeholder.
    [[nodiscard]] std::unique_ptr<juce::Component> create(const PanelContext& context) const;

private:
    struct Entry
    {
        std::string id;
        Factory factory;
    };

    std::vector<Entry> entries_;
};

} // namespace daw::ui
