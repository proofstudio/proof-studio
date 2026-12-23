// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/Tr.h"
#include "daw/domain/kit/Replace.h"
#include "daw/ui/MiddleDragScroll.h"
#include "daw/ui/PanelRegistry.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace daw::ui
{

// The browser, redone as a table: on the
// left the places (the favourites, the person's folders, Proof's sounds, the
// plugins, the projects), on the right what a place holds, sortable by what the
// index measured; under it, the card of the sound chosen.
//
// The folders are given once, with "+ Dossier", and remembered by the
// application — not by the project, which never holds a path to a drumkit.
// Dragging a sample hands over its path; the page it is dropped on imports its
// bytes into the project and says what to do with them.
//
// Nothing here waits for the disk or for the search: the list of sounds is built
// elsewhere (SampleHost), each search runs on a thread of its own and what it
// answers is dropped if the person typed on, and the audition is asked, not
// opened. A click or an arrow chooses a sound and plays it. The words typed are
// read for what the index can answer (SampleSearch.h); the menus only write those
// words in the field, so what is typed and what is filtered are one thing.
class BrowserPanel final : public juce::Component, private juce::ChangeListener, private juce::KeyListener
{
public:
    explicit BrowserPanel(const PanelContext& context);
    ~BrowserPanel() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

    // Builds the places again from the folders the application holds.
    void refresh();

    // What the table shows, best first, and the row that shows one of them.
    // The verification types in the field and clicks a row.
    [[nodiscard]] std::vector<juce::File> results() const;
    [[nodiscard]] juce::Component* resultRow(int row);

    // What the last search cost on its own thread, and from the key to the table
    // filled, for the verification.
    [[nodiscard]] double lastSearchMilliseconds() const noexcept { return lastSearchMs_; }
    [[nodiscard]] double lastAnswerMilliseconds() const noexcept { return lastAnswerMs_; }
    // The longest ask() or show() held the message thread since this was last read.
    [[nodiscard]] double takeLongestHoldMilliseconds() noexcept { return std::exchange(longestHoldMs_, 0.0); }
    // The sound of the card; nothing chosen, an empty file.
    [[nodiscard]] juce::File chosen() const;
    // Shows a place as a click on it does; false when it is not in the list.
    bool showFolder(const juce::File& folder);
    void showPlace(int place); // 0 favourites, 1 every folder, 2 instruments, 3 effects, 4 projects
    // The plugin or the project row, by its name; -1 when it is not shown.
    [[nodiscard]] int rowNamed(const juce::String& name) const;
    [[nodiscard]] juce::TableListBox& table();
    // Shows a sound's folder at once and chooses it, as a click on its row does,
    // which plays it: for a verification that must not wait for the search's thread.
    bool selectSound(const juce::File& file);
    // What a row hands over when it is dragged.
    [[nodiscard]] juce::var dragOf(int row);
    [[nodiscard]] juce::String statusText() const { return status_; }
    [[nodiscard]] bool chipLit(int chip) const;
    // Whether the column lists a place of this title at its first level (« Les sons de Proof »).
    [[nodiscard]] bool railHas(const juce::String& title) const;

private:
    class RailItem;
    class RootItem;
    class Table;
    class Card;
    class HeaderLook;

    enum class Place
    {
        all,
        favourites,
        folder,
        instruments,
        effects,
        projects,
    };
    enum class Chip
    {
        role,
        pitch,
        length,
        brightness,
        tempo,
        loop,
    };

    void changeListenerCallback(juce::ChangeBroadcaster* source) override;
    bool keyPressed(const juce::KeyPress& key, juce::Component* origin) override;

    void chooseFolder();
    void place(Place kind, const juce::File& folder);
    void ask();
    void show(std::uint64_t asked,
              std::shared_ptr<const std::vector<SearchEntry>> entries,
              std::shared_ptr<std::vector<std::size_t>> found,
              double milliseconds);
    void showOthers();
    void rowChosen(int row, bool heard);
    void hear();
    void stopOrBack();
    void replaceOnChannel();
    void sendNeighbour(int step);
    void openProjectRow(int row);
    void toggleFavourite(const juce::File& file);
    void openChip(Chip chip);
    void writeWord(Chip chip, const juce::String& word);
    void openNear();
    void showNear(domain::kit::Word word);
    void showNearRows(std::vector<std::size_t> rows, const juce::String& said);
    void updateImportEdit();
    void updateStatus();
    void updateActions();

    [[nodiscard]] int rowCount() const noexcept;
    [[nodiscard]] const SearchEntry* soundAt(int row) const;
    [[nodiscard]] const SoundFacts* chosenFacts() const;
    [[nodiscard]] juce::File fileAt(int row) const;
    [[nodiscard]] double projectBpm() const;
    [[nodiscard]] std::optional<double> foldedSampleBpm() const;
    [[nodiscard]] bool canTune() const;
    [[nodiscard]] const domain::Track* samplerChosen() const;

    const Tokens& tokens_;
    DawLookAndFeel& lookAndFeel_;
    domain::CommandBus& bus_;
    const domain::ProjectState& state_;
    Selection& selection_;
    const TransportClock& clock_;
    SampleHost& samples_;
    PluginHost& plugins_;
    KitHost& kit_;

    juce::TreeView rail_;
    std::unique_ptr<RootItem> root_;
    std::shared_ptr<const std::map<std::string, int>> shownFolders_;
    std::map<std::string, std::vector<std::string>> childrenOf_;
    Place place_{Place::all};
    juce::File placeFolder_;

    juce::TextEditor search_;
    std::map<Chip, std::unique_ptr<juce::TextButton>> chips_;
    juce::TextButton addFolder_{tr("+ Dossier")};
    std::unique_ptr<juce::FileChooser> chooser_;

    std::unique_ptr<HeaderLook> headerLook_;
    std::unique_ptr<Table> table_;
    std::unique_ptr<MiddleDragScroll> middleDrag_;
    std::unique_ptr<Card> card_;
    juce::String status_;
    juce::Rectangle<int> statusArea_;

    // What the table shows: sounds, by their index in the list they were found
    // in, or the plugins, or the projects.
    std::shared_ptr<const std::vector<SearchEntry>> searched_;
    std::vector<std::size_t> sounds_;
    std::vector<domain::PluginRef> pluginRows_;
    std::vector<juce::File> projectRows_;
    std::optional<std::size_t> chosen_; // into searched_
    juce::File chosenOther_;
    juce::String nearSaid_; // « Proches » is showing: what it says
    SoundColumn sortColumn_{SoundColumn::relevance};
    bool sortAscending_{true};
    std::set<std::string> favourites_;

    juce::ThreadPool searching_{1};
    std::uint64_t asked_{0};
    double lastSearchMs_{0.0};
    double askedAtMs_{0.0};
    double lastAnswerMs_{0.0};
    double longestHoldMs_{0.0};

    bool wasSearching_{false};
    bool restoring_{false}; // the table is being filled: a row chosen by that is not a choice
    bool atTempo_{true};
    bool inC_{false};
    std::optional<domain::GroupId> sentGroup_; // the entry Maj + arrows keeps replacing
    domain::TrackId sentChannel_;              // on this channel

    bool titled_{false};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(BrowserPanel)
};

} // namespace daw::ui
