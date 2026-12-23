// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "GuideView.h"

#include "daw/domain/Numbers.h"
#include "daw/domain/Tr.h"
#include "daw/domain/project/PatternNames.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/PageWindow.h"
#include "daw/ui/TitleBarView.h"
#include "daw/ui/Tokens.h"
#include "daw/ui/Typography.h"
#include "daw/ui/WorkspaceView.h"
#include "daw/ui/history/HistoryLog.h"
#include "daw/ui/model/Inserts.h"
#include "daw/ui/model/MixHost.h"
#include "daw/ui/model/SuiteHost.h"
#include "daw/ui/model/VoiceHost.h"
#include "daw/ui/panels/AudioPanel.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/FluxPanel.h"
#include "daw/ui/panels/KitPanel.h"
#include "daw/ui/panels/MixerPanel.h"
#include "daw/ui/panels/TransportPanel.h"
#include "daw/ui/workspace/LayoutTree.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace daw::app
{

namespace guide = ui::guide;

namespace
{

constexpr int refreshHz = 10;

juce::String text(std::string_view s)
{
    return juce::String::fromUTF8(s.data(), static_cast<int>(s.size()));
}

// The card's three texts, their keys as this machine says them (« Fn+F5 » on a laptop).
// shortcut: a channel named « F5 » quoted in a sentence is said « Fn+F5 » too; split the name out if seen.
juce::String said(std::string_view s)
{
    return ui::DawLookAndFeel::keysSaid(text(s));
}

bool same(std::string_view a, std::string_view b)
{
    // The channels the guide looks for, laid when Proof spoke the other language.
    const auto plain = [](std::string_view name)
    {
        const auto said = text(name).trim();
        return said.equalsIgnoreCase("Snare")    ? juce::String{"Caisse claire"}
               : said.equalsIgnoreCase("Melody") ? text("Mélodie")
                                                 : said;
    };
    return plain(a).equalsIgnoreCase(plain(b));
}

// Whether a payload names one of these identifiers, at any depth: the bus names what a command touches by
// identifier (« trackId », « busId », « laneId »...), the step by name.
bool names(const domain::Value& value, const std::vector<std::string>& ids)
{
    if (const auto said = value.asString(); said)
        return std::find(ids.begin(), ids.end(), said.value()) != ids.end();
    if (const auto* items = value.asArray(); items != nullptr)
        return std::any_of(items->begin(), items->end(), [&](const auto& item) { return names(item, ids); });
    if (const auto* members = value.asObject(); members != nullptr)
        return std::any_of(
            members->begin(), members->end(), [&](const auto& member) { return names(member.second, ids); });
    return false;
}

// The first child, at any depth, of this type, or that passes `wanted`.
template <typename Kind>
Kind* childOf(juce::Component& parent, const std::function<bool(Kind&)>& wanted = {})
{
    for (auto* child : parent.getChildren())
    {
        if (auto* found = dynamic_cast<Kind*>(child); found != nullptr && (!wanted || wanted(*found)))
            return found;
        if (auto* deeper = childOf<Kind>(*child, wanted); deeper != nullptr)
            return deeper;
    }
    return nullptr;
}

juce::Button* buttonOf(juce::Component& parent, const juce::String& said)
{
    return childOf<juce::Button>(parent,
                                 [&said](juce::Button& button) { return button.getButtonText() == said; });
}

// The panels a page is opened with, the keys F1's page titles give.
std::string_view keyOf(std::string_view panel)
{
    if (panel == "canvas")
        return "F5";
    if (panel == "channel_rack")
        return "F6";
    if (panel == "mixer")
        return "F10";
    return {};
}

// Every way a page comes in front, its key, the wheel, « Fenêtres ».
std::string waysTo(std::string_view panel)
{
    const auto& onWheel = ui::WorkspaceView::wheelPages();
    std::string ways{keyOf(panel)};
    if (std::any_of(onWheel.begin(), onWheel.end(), [panel](const char* page) { return panel == page; }))
        ways += ways.empty() ? "Tab" : ", Tab";
    return ways.empty() ? tr("« Fenêtres »") : tr("{1} ou « Fenêtres »", ways);
}

// A page by the name the copilot or a person gives it.
std::string panelNamed(const std::string& name)
{
    static const std::array<std::pair<std::string_view, std::string_view>, 11> names{
        {{"canvas", "canvas"},
         {"toile", "canvas"},
         {"channel_rack", "channel_rack"},
         {"rack", "channel_rack"},
         {"mixer", "mixer"},
         {"flux", "mixer"},
         {"flow", "mixer"},
         {"browser", "browser"},
         {"navigateur", "browser"},
         {"copilot", "copilot"},
         {"proof", "copilot"}}};
    for (const auto& [said, panel] : names)
    {
        if (same(said, name))
            return std::string{panel};
    }
    return {};
}

bool teachesSuite(const guide::Step& step)
{
    return step.target == "canvas.suite";
}

std::string capitalised(std::string_view words)
{
    auto out = text(words);
    return (out.substring(0, 1).toUpperCase() + out.substring(1)).toStdString();
}

} // namespace

GuideView::GuideView(Wiring wiring)
    : wiring_(std::move(wiring))
{
    setInterceptsMouseClicks(false, false);
    setVisible(false);
    observer_ = wiring_.bus.addObserver(*this);
}

GuideView::~GuideView()
{
    unlisten();
    juce::Desktop::getInstance().removeFocusChangeListener(this);
    wiring_.bus.removeObserver(observer_);
}

domain::Value GuideView::catalogue()
{
    domain::Value::Array out;
    for (const auto& target : guide::targets())
    {
        if (target.routeOnly)
            continue;
        static const std::array<const char*, 8> kinds{
            "",
            trKey("une ligne de la toile"),
            trKey("un canal du rack"),
            trKey("un bloc"),
            trKey("un clip audio"),
            trKey("un insert du Mixer"),
            trKey("un outil : P, B, C ou E"),
            trKey("une page : canvas, channel_rack, mixer, browser, copilot")};
        out.emplace_back(domain::Value::object(
            {{"id", domain::Value{std::string{target.id}}},
             {"what", domain::Value{tr(target.what).view()}},
             {"gesture", domain::Value{tr(target.gesture).view()}},
             {"subject", domain::Value{tr(kinds[static_cast<std::size_t>(target.subject)]).view()}}}));
    }
    return domain::Value::array(std::move(out));
}

domain::Result<domain::Value> GuideView::show(const domain::Value& arguments)
{
    const auto* steps = arguments.find("steps");
    if (steps == nullptr || steps->asArray() == nullptr || steps->asArray()->empty())
        return domain::fail(domain::ErrorCode::invalidPayload, tr("steps : une à huit étapes"));
    if (steps->asArray()->size() > guide::maxSteps)
        return domain::fail(
            domain::ErrorCode::invalidPayload,
            tr("huit étapes au plus : montre le premier chapitre, dis les suivants dans plan"));

    guide::Plan plan;
    for (const auto& item : *steps->asArray())
    {
        const auto id = item.stringAt("target");
        const auto* target = id ? guide::find(id.value()) : nullptr;
        if (target == nullptr)
            return domain::fail(
                domain::ErrorCode::invalidPayload,
                tr("cible inconnue : {1} ; si aucune cible ne fait ce qui est demandé, dis-le sans montrer",
                   (id ? id.value() : std::string{})));
        guide::Step step{std::string{target->id}, {}, {}};
        if (const auto said = item.stringAt("subject"); said && !said.value().empty())
            step.subject = said.value();
        if (const auto phrase = item.stringAt("phrase"); phrase)
            step.phrase = phrase.value();
        if (target->subject == guide::Subject::page)
        {
            step.subject = panelNamed(step.subject);
            if (step.subject.empty())
                return domain::fail(
                    domain::ErrorCode::invalidPayload,
                    tr("transport.windows demande une page : canvas, channel_rack, mixer, browser, "
                       "copilot"));
        }
        else if (target->subject != guide::Subject::none && !step.subject.empty() &&
                 !exists(target->subject, step.subject))
            return domain::fail(
                domain::ErrorCode::notFound,
                tr("« {1} » n'est pas dans le projet, pour {2}", step.subject, std::string{target->id}));
        plan.steps.push_back(std::move(step));
    }
    if (const auto next = arguments.stringAt("plan"); next)
        plan.next = next.value();

    const auto count = plan.steps.size();
    start(std::move(plan));
    return domain::Value::object({{"shown", domain::Value{true}},
                                  {"steps", domain::Value{static_cast<std::int64_t>(count)}},
                                  {"said",
                                   domain::Value{tr("la personne fait chaque geste ; rien n'est fait à "
                                                    "sa place")
                                                     .view()}}});
}

bool GuideView::showFromWords(const std::string& request)
{
    if (auto plan = guide::route(request); plan.has_value())
    {
        start(std::move(*plan));
        return true;
    }
    const auto found = guide::search(request, 4);
    if (found.empty())
        return false;
    start(guide::Plan{{guide::Step{found.front(), {}, {}}}, {}});
    if (found.size() > 1)
    {
        std::string others = tr("Ou bien, d'après F1 : ");
        for (std::size_t rank = 1; rank < found.size(); ++rank)
        {
            const auto* target = guide::find(found[rank]);
            others += (rank > 1 ? domain::semicolon() : std::string{}) + std::string{tr(target->what)} +
                      " (" + std::string{tr(target->gesture)} + ")";
        }
        say(others + ".");
    }
    return true;
}

bool GuideView::resume()
{
    if (!paused_.has_value())
        return false;
    auto plan = std::move(*paused_);
    const auto from = pausedAt_;
    const auto added = added_; // the channel a step added, for « $nouveau » after it
    paused_.reset();
    start(std::move(plan), false); // the conversation says it is taken up, once the person's word is there
    added_ = added;
    if (from > 0)
        enter(from);
    return true;
}

void GuideView::stop(const std::string& why)
{
    if (!plan_.has_value())
        return;
    const auto offer = mode_ == Mode::finished ? plan_->offer : guide::Offer::none;
    if (mode_ != Mode::finished)
    {
        paused_ = plan_;
        pausedAt_ = index_;
    }
    plan_.reset();
    wiring_.suite.hold(false);
    if (auto* canvas = dynamic_cast<ui::CanvasPanel*>(panel("canvas")); canvas != nullptr)
        canvas->guideStay(false);
    stopTimer();
    ticker_.reset();
    unlisten();
    juce::Desktop::getInstance().removeFocusChangeListener(this);
    repaint(ring_.expanded(wiring_.tokens.integer("metric.guide.halo") * 2));
    repaint(card_.expanded(wiring_.tokens.integer("metric.page.shadow")));
    ring_ = {};
    card_ = {};
    setVisible(false);
    if (!why.empty())
        say(why);
    if (offer != guide::Offer::none && wiring_.offer)
        wiring_.offer(offer);
}

void GuideView::start(guide::Plan plan, bool tell)
{
    if (plan_.has_value())
        stop({});
    paused_.reset();
    if (wiring_.offer)
        wiring_.offer(guide::Offer::none); // the card of the chapter before leaves
    if (!wiring_.suite.on())               // Alt+S: nothing would come in grey
        std::erase_if(plan.steps, teachesSuite);
    std::vector<std::string> told;
    for (const auto& step : plan.steps)
        told.push_back(step.phrase.empty() ? capitalised(tr(guide::find(step.target)->what)) : step.phrase);
    plan_ = std::move(plan);
    added_.clear();
    seen_.clear();
    setVisible(true);
    toFront(false);
    juce::Desktop::getInstance().addFocusChangeListener(this);
    top_ = getTopLevelComponent();
    if (top_ != nullptr)
        top_->addKeyListener(this);
    listen(juce::Component::getCurrentlyFocusedComponent());
    if (tell && wiring_.steps)
        wiring_.steps(tr("Je te montre, tu fais :"), std::move(told));
    startTimerHz(refreshHz);
    enter(0);
}

void GuideView::enter(std::size_t index)
{
    // A step whose effect is already there is passed: the roll already unfolded, the page open.
    while (plan_.has_value() && index < plan_->steps.size())
    {
        index_ = index;
        const auto& step = target();
        if (auto* canvas = dynamic_cast<ui::CanvasPanel*>(panel("canvas")); canvas != nullptr)
            canvas->guideMark();
        const auto already = (step.done == guide::Done::state && step.expects != "zoomed" &&
                              shown(step.place) && stateOf(step, subject())) ||
                             (step.done == guide::Done::page && shown(plan_->steps[index].subject) &&
                              wiring_.workspace.frontPage() == plan_->steps[index].subject);
        if (!already)
            break;
        ++index;
    }
    if (!plan_.has_value())
        return;
    // A chapter that teaches the suite in grey keeps it for that step: from the first note on it
    // would write the melody in the person's place, and Espace would play it instead of the song.
    const auto& steps = plan_->steps;
    const auto melody = plan_->offer == guide::Offer::after;
    const auto suite = index < steps.size() && teachesSuite(steps[index]);
    wiring_.suite.hold(melody && index < steps.size() && !suite);
    if (auto* canvas = dynamic_cast<ui::CanvasPanel*>(panel("canvas")); canvas != nullptr)
    {
        canvas->guideStay(melody);
        if (suite)
            canvas->guideRoom();
    }
    if (wiring_.reached)
        wiring_.reached(std::min(index, plan_->steps.size()));
    if (index >= plan_->steps.size())
    {
        doneAtMs_ = ui::FrameTicker::nowMs();
        setCard(Mode::finished,
                tr("Fait"),
                plan_->next.empty() ? tr("Tu l'as fait toi-même.") : tr("Ensuite : {1}.", plan_->next),
                {});
        return;
    }
    // The step's page open but covered (the Rack under the Kit): brought in front
    // once, as the step begins, never at each refresh (the person may move it). A closed page keeps its card.
    if (const auto place = std::string{target().place};
        shown(place) && wiring_.workspace.frontPage() != place)
        wiring_.workspace.showPage(place, true);
    mode_ = Mode::step;
    refresh();
}

void GuideView::done()
{
    doneAtMs_ = ui::FrameTicker::nowMs();
    setCard(Mode::done, tr("Fait"), {}, {});
}

void GuideView::say(std::string words) const
{
    if (wiring_.say)
        wiring_.say(std::move(words));
}

const guide::Target& GuideView::target() const
{
    return *guide::find(plan_->steps[index_].target);
}

bool GuideView::onSubject(const ui::guide::Target& step, const domain::Receipt& receipt) const
{
    const auto named = subject().toStdString();
    const auto& state = wiring_.state;
    std::vector<std::string> ids;
    switch (step.subject)
    {
    case guide::Subject::channel:
        for (const auto& track : state.tracks())
            if (same(track.name, named))
            {
                ids.push_back(track.id.toString());
                // A note says its row, not its channel (rack.steps expects note.add): the channel's rows.
                for (const auto& pattern : state.patterns())
                    if (const auto* row = pattern.findClipForTrack(track.id); row != nullptr)
                        ids.push_back(row->id.toString());
            }
        break;
    case guide::Subject::insert:
        for (const auto& bus : state.buses())
            if (same(ui::inserts::label(state, bus.id), named) || same(bus.name, named))
                ids.push_back(bus.id.toString());
        break;
    case guide::Subject::line: // by its name, its pattern's or its channel's, as spotOf finds it
        for (const auto& lane : state.lanes())
            if (same(lane.name, named))
                ids.push_back(lane.id.toString());
        for (const auto& track : state.tracks())
            if (same(track.name, named))
                ids.push_back(track.id.toString());
        [[fallthrough]];
    case guide::Subject::block:
        // A removed block is gone from the project when its receipt comes: its command is enough.
        if (receipt.type == "placement.remove")
            return true;
        for (const auto& pattern : state.patterns())
            if (same(domain::shownName(state, pattern), named))
            {
                ids.push_back(pattern.id.toString());
                for (const auto& row : pattern.clips) // a note says its row
                    ids.push_back(row.id.toString());
                for (const auto* placement : state.placementsOf(pattern.id))
                    ids.push_back(placement->id.toString());
            }
        break;
    case guide::Subject::none:
    case guide::Subject::clip:
    case guide::Subject::tool:
    case guide::Subject::page:
        break;
    }
    return ids.empty() || names(receipt.payload, ids);
}

juce::String GuideView::subject() const
{
    const auto& step = plan_->steps[index_];
    if (step.subject == "$nouveau")
    {
        for (const auto& track : wiring_.state.tracks())
        {
            if (track.id.toString() == added_)
                return text(track.name);
        }
        return {};
    }
    return text(step.subject.empty() ? defaultSubject(target()) : step.subject);
}

juce::Component* GuideView::panel(std::string_view place) const
{
    return wiring_.workspace.panel(place);
}

bool GuideView::shown(std::string_view place) const
{
    if (place == "title")
        return true;
    const auto* found = panel(place);
    return found != nullptr && found->isShowing();
}

bool GuideView::under(juce::Component& holder, juce::Point<int> at) const
{
    auto& workspace = wiring_.workspace;
    const auto* top = workspace.getComponentAt(workspace.getLocalPoint(this, at));
    const auto* above = top != nullptr ? top->findParentComponentOfClass<ui::PageWindow>() : nullptr;
    const auto* own = holder.findParentComponentOfClass<ui::PageWindow>();
    // Only a page over another page: the wheel, a shadow or the bar are not what hides a step.
    return above != nullptr && own != nullptr && above != own;
}

std::optional<juce::Rectangle<int>>
GuideView::spotOf(const guide::Target& target, const juce::String& named, bool& inMore) const
{
    inMore = false;
    juce::Component* host = nullptr;
    std::optional<juce::Rectangle<int>> local;
    if (target.place == "title")
    {
        host = &wiring_.titleBar.windowsButton();
        local = host->getLocalBounds();
    }
    else if (auto* found = panel(target.place); found != nullptr)
    {
        host = found;
        if (auto* canvas = dynamic_cast<ui::CanvasPanel*>(found); canvas != nullptr)
        {
            local = canvas->guideSpot(target.spot, named);
        }
        else if (auto* transport = dynamic_cast<ui::TransportPanel*>(found); transport != nullptr)
        {
            local = transport->guideSpot(target.spot, inMore);
        }
        else if (auto* rack = dynamic_cast<ui::ChannelRackPanel*>(found); rack != nullptr)
        {
            if (target.spot == "add_sample" || target.spot == "add_instrument" || target.spot == "add_audio")
            {
                host = buttonOf(*rack,
                                target.spot == "add_sample"       ? tr("+ Sample")
                                : target.spot == "add_instrument" ? "+ Instrument"
                                                                  : tr("+ Audio"));
                if (host != nullptr)
                    local = host->getLocalBounds();
            }
            else
            {
                const auto& tracks = wiring_.state.tracks();
                for (std::size_t row = 0; row < tracks.size(); ++row)
                {
                    if (!same(tracks[row].name, named.toStdString()))
                        continue;
                    const auto part = target.spot == "volume" ? ui::ChannelRackPanel::Part::volume
                                                              : ui::ChannelRackPanel::Part::steps;
                    const auto area = rack->partBounds(static_cast<int>(row), part);
                    // shortcut: a row scrolled under the buttons still counts as on screen; the rack scrolls
                    // rarely.
                    if (area.intersects(rack->getLocalBounds()))
                        local = area.getIntersection(rack->getLocalBounds());
                    break;
                }
            }
        }
        else if (auto* mixer = dynamic_cast<ui::MixerPanel*>(found); mixer != nullptr)
        {
            if (target.spot == "mix_song")
            {
                host = &mixer->mixButton();
                local = host->getLocalBounds();
            }
            else if (auto* flux = childOf<ui::FluxPanel>(*mixer); flux != nullptr && !flux->isShowing())
            {
                // The Mixer opens on its strips: the step is on the flux, the ring shows the
                // way to it, and moves to the step once the person is there.
                host = buttonOf(*mixer, tr("Flux"));
                if (host != nullptr)
                    local = host->getLocalBounds();
            }
            else if (flux != nullptr)
            {
                host = flux;
                for (const auto& bus : wiring_.state.buses())
                {
                    if (!same(ui::inserts::label(wiring_.state, bus.id), named.toStdString()) &&
                        !same(bus.name, named.toStdString()))
                        continue;
                    for (const auto* link : flux->chainEnds())
                    {
                        if (link->strip == bus.id)
                            local = flux->plusOf(*link).toNearestInt();
                    }
                }
            }
        }
        else if (target.spot == "search")
        {
            host = childOf<juce::TextEditor>(*found);
            if (host != nullptr)
                local = host->getLocalBounds();
        }
        else if (target.spot == "speak")
        {
            host = buttonOf(*found, tr("Parler"));
            if (host != nullptr)
                local = host->getLocalBounds();
        }
        else if (target.place == "kit" || target.place == "audio")
        {
            // Their spot is the button's own words.
            host = buttonOf(*found, juce::String::fromUTF8(std::string{target.spot}.c_str()));
            if (host != nullptr)
                local = host->getLocalBounds();
        }
    }
    if (host == nullptr || !local.has_value() || local->isEmpty() || !host->isShowing())
        return std::nullopt;
    return getLocalArea(host, *local);
}

bool GuideView::stateOf(const guide::Target& target, const juce::String& named) const
{
    const auto& state = target.expects;
    if (state == "recording")
    {
        const auto* transport = dynamic_cast<const ui::TransportPanel*>(panel("transport"));
        return transport != nullptr && transport->recordButtonLit();
    }
    if (state == "song")
        return wiring_.state.transport().mode == domain::PlayMode::song;
    if (state == "playing_song")
        return wiring_.state.transport().mode == domain::PlayMode::song && wiring_.state.transport().playing;
    if (state == "mixing")
        return wiring_.mix.stage() != ui::MixHost::Stage::idle &&
               wiring_.mix.stage() != ui::MixHost::Stage::failed;
    if (state == "speaking")
    {
        const auto stage = wiring_.voice.stage();
        return stage == ui::VoiceHost::Stage::opening || stage == ui::VoiceHost::Stage::listening ||
               stage == ui::VoiceHost::Stage::transcribing;
    }
    if (state == "searching")
    {
        auto* browser = panel("browser");
        const auto* field = browser != nullptr ? childOf<juce::TextEditor>(*browser) : nullptr;
        return field != nullptr && field->getText().isNotEmpty();
    }
    // « steps:4 »: the named channel plays that many notes at least; « blocks:4 », the song that many blocks
    // (« Ton premier beat »): a step of steps is done by its effect, not at the first click.
    if (state.starts_with("steps:") || state.starts_with("blocks:"))
    {
        const auto wanted = static_cast<std::size_t>(
            juce::String{std::string{state.substr(state.find(':') + 1)}}.getIntValue());
        if (state.starts_with("blocks:"))
            return wiring_.state.arrangement().size() >= wanted;
        std::size_t notes = 0;
        for (const auto& track : wiring_.state.tracks())
        {
            if (!same(track.name, named.toStdString()))
                continue;
            for (const auto& pattern : wiring_.state.patterns())
                if (const auto* row = pattern.findClipForTrack(track.id); row != nullptr)
                    notes += row->notes.size();
        }
        return notes >= wanted;
    }
    // « notes:4 », « second_bar »: the notes of the named pattern alone, and whether one starts past its
    // first bar (the first melody).
    if (state.starts_with("notes:") || state == "second_bar")
    {
        auto notes = 0;
        auto second = false;
        for (const auto& pattern : wiring_.state.patterns())
        {
            if (!same(domain::shownName(wiring_.state, pattern), named.toStdString()))
                continue;
            for (const auto& row : pattern.clips)
                for (const auto& note : row.notes)
                {
                    ++notes;
                    second = second || note.startBeats >= wiring_.state.beatsPerBar();
                }
        }
        return state == "second_bar"
                   ? second
                   : notes >= juce::String{std::string{state.substr(state.find(':') + 1)}}.getIntValue();
    }
    if (state == "kit_composed")
    {
        const auto* kit = dynamic_cast<const ui::KitPanel*>(panel("kit"));
        return kit != nullptr && !kit->shown().empty();
    }
    if (state == "audio_testing")
    {
        const auto* audio = dynamic_cast<const ui::AudioPanel*>(panel("audio"));
        return audio != nullptr && audio->trialRunning();
    }
    const auto* canvas = dynamic_cast<const ui::CanvasPanel*>(panel("canvas"));
    return canvas != nullptr && canvas->guideState(state, named);
}

std::string GuideView::defaultSubject(const guide::Target& target) const
{
    const auto& state = wiring_.state;
    switch (target.subject)
    {
    case guide::Subject::line:
    case guide::Subject::block:
    {
        // The first pattern whose rows play notes on instruments, where a melody is written; else the first.
        const domain::Pattern* chosen = nullptr;
        for (const auto& placement : state.arrangement())
        {
            const auto* pattern = state.findPattern(placement.patternId);
            if (pattern == nullptr)
                continue;
            if (chosen == nullptr)
                chosen = pattern;
            const auto pitched =
                std::all_of(pattern->clips.begin(),
                            pattern->clips.end(),
                            [&state](const domain::Clip& clip)
                            {
                                const auto* track = state.findTrack(clip.trackId);
                                return track != nullptr && !track->sample.has_value() && !clip.notes.empty();
                            });
            if (pitched && !pattern->clips.empty())
                return domain::shownName(state, *pattern);
        }
        return chosen != nullptr ? domain::shownName(state, *chosen) : std::string{};
    }
    case guide::Subject::channel:
    {
        for (const auto& track : state.tracks())
        {
            if (target.spot != "steps" || track.sample.has_value())
                return track.name;
        }
        return {};
    }
    case guide::Subject::clip:
        return state.audioClips().empty() ? std::string{} : state.audioClips().front().sample.name;
    case guide::Subject::insert:
        return state.buses().empty() ? std::string{} : ui::inserts::label(state, state.buses().front().id);
    case guide::Subject::tool:
        return "P";
    case guide::Subject::page:
    case guide::Subject::none:
        break;
    }
    return {};
}

bool GuideView::exists(guide::Subject kind, const std::string& name) const
{
    const auto& state = wiring_.state;
    const auto anyOf = [&name](const auto& items, const auto& nameOf)
    {
        return std::any_of(
            items.begin(), items.end(), [&](const auto& item) { return same(nameOf(item), name); });
    };
    const auto trackName = [](const domain::Track& track) { return track.name; };
    const auto patternName = [&state](const domain::Pattern& pattern)
    { return domain::shownName(state, pattern); };
    switch (kind)
    {
    case guide::Subject::line:
        return anyOf(state.lanes(), [](const domain::Lane& lane) { return lane.name; }) ||
               anyOf(state.patterns(), patternName) || anyOf(state.tracks(), trackName);
    case guide::Subject::channel:
        return anyOf(state.tracks(), trackName);
    case guide::Subject::block:
        return anyOf(state.patterns(), patternName);
    case guide::Subject::clip:
        return anyOf(state.audioClips(), [](const domain::AudioClip& clip) { return clip.sample.name; }) ||
               anyOf(state.audioClips(),
                     [](const domain::AudioClip& clip) {
                         return text(clip.sample.name).upToLastOccurrenceOf(".", false, false).toStdString();
                     });
    case guide::Subject::insert:
        return anyOf(state.buses(), trackName) ||
               anyOf(state.buses(),
                     [&state](const domain::Track& bus) { return ui::inserts::label(state, bus.id); });
    case guide::Subject::tool:
        return same(name, "P") || same(name, "B") || same(name, "C") || same(name, "E");
    case guide::Subject::page:
        return !panelNamed(name).empty();
    case guide::Subject::none:
        break;
    }
    return true;
}

void GuideView::refresh()
{
    if (!plan_.has_value())
        return;
    const auto now = ui::FrameTicker::nowMs();
    if (mode_ == Mode::done)
    {
        if (now - doneAtMs_ >= wiring_.tokens.number("motion.duration.guideNext"))
            enter(index_ + 1);
        return;
    }
    if (mode_ == Mode::finished)
    {
        if (now - doneAtMs_ >= wiring_.tokens.number("motion.duration.guideEnd"))
            stop(tr("Montre-moi : fait, {1} sur {1}.", plan_->steps.size()));
        return;
    }

    const auto& step = target();
    const auto& said = plan_->steps[index_];
    const auto named = subject();
    const auto phrase = said.phrase.empty() ? capitalised(tr(step.what)) : said.phrase;

    if (step.subject != guide::Subject::none && step.subject != guide::Subject::page && !named.isEmpty())
    {
        const auto name = named.toStdString();
        const auto wasSeen = std::find(seen_.begin(), seen_.end(), name) != seen_.end();
        if (!exists(step.subject, name))
        {
            // Never there (« montre-moi un beat » typed in a project without its kick): only the departure
            // lays it, Montre-moi never does.
            if (wasSeen)
                setCard(Mode::gone,
                        tr("« {1} » n'est plus là", name),
                        tr("Ctrl+Z le rend, et l'étape reprend. Échap pour sortir."),
                        {});
            else
                setCard(
                    Mode::gone,
                    tr("« {1} » n'est pas dans ce projet", name),
                    tr("« Ton premier beat », sur la toile d'un projet neuf, le pose. Échap pour sortir."),
                    {});
            setRing(std::nullopt);
            return;
        }
        if (!wasSeen)
            seen_.push_back(name);
    }

    const auto* windows = guide::find("transport.windows");
    // The page the step is on, closed: the person opens it, by any way (waysTo).
    const auto page = step.done == guide::Done::page ? said.subject : std::string{step.place};
    if (step.done != guide::Done::page && !shown(step.place))
    {
        setCard(Mode::page,
                tr("Ouvre {1} : {2}", std::string{guide::pageTitle(step.place)}, waysTo(step.place)),
                tr("L'étape est dessus : {1}.", phrase),
                std::string{tr(windows->gesture)});
        setRing(getLocalArea(&wiring_.titleBar.windowsButton(),
                             wiring_.titleBar.windowsButton().getLocalBounds()));
        return;
    }

    if ((step.done == guide::Done::state && stateOf(step, named)) ||
        (step.done == guide::Done::page && shown(page) && wiring_.workspace.frontPage() == page))
    {
        done();
        return;
    }

    auto inMore = false;
    const auto spot = spotOf(step, named, inMore);
    if (!spot.has_value())
    {
        auto* holder = panel(step.place);
        setCard(Mode::hidden,
                phrase,
                tr("Hors de la vue : fais-le venir (la molette), puis l'étape."),
                std::string{tr(step.gesture)});
        setRing(holder != nullptr ? std::optional{getLocalArea(holder, holder->getLocalBounds())}
                                  : std::nullopt);
        return;
    }
    // The step's page open, its spot under another page (the rack brought over the canvas by the wheel):
    // a ring drawn there lit the page above and the step could not be done. Said as a closed
    // page is: the person brings it in front, by any way (its key, « Fenêtres », the wheel).
    if (auto* holder = panel(step.place); holder != nullptr && under(*holder, spot->getCentre()))
    {
        setCard(Mode::page,
                tr("{1} est sous une autre page : {2} la ramène devant",
                   capitalised(guide::pageTitle(step.place)),
                   waysTo(step.place)),
                tr("L'étape est dessus : {1}.", phrase),
                std::string{tr(windows->gesture)});
        setRing(getLocalArea(&wiring_.titleBar.windowsButton(),
                             wiring_.titleBar.windowsButton().getLocalBounds()));
        return;
    }
    if (mode_ != Mode::other)
        setCard(Mode::step,
                phrase,
                inMore ? tr("Dans « … », au bout de la barre.")
                       : (said.phrase.empty() ? std::string{} : capitalised(tr(step.what)) + "."),
                std::string{tr(step.gesture)});
    setRing(spot);
}

void GuideView::setCard(Mode mode, std::string title, std::string line, std::string gesture)
{
    const auto changed = mode != mode_ || title != title_ || line != line_ || gesture != gesture_;
    mode_ = mode;
    if (plan_.has_value())
        meta_ =
            tr("Montre-moi · {1} sur {2}", std::min(index_ + 1, plan_->steps.size()), plan_->steps.size());
    if (!changed)
        return;
    title_ = std::move(title);
    line_ = std::move(line);
    gesture_ = std::move(gesture);
    repaint(card_.expanded(wiring_.tokens.integer("metric.page.shadow")));
    card_ = cardFor(ring_);
    repaint(card_.expanded(wiring_.tokens.integer("metric.page.shadow")));
}

void GuideView::setRing(std::optional<juce::Rectangle<int>> area)
{
    const auto gap = wiring_.tokens.integer("metric.guide.ringGap");
    const auto halo = wiring_.tokens.integer("metric.guide.halo");
    const auto wanted = area.has_value() ? area->expanded(gap) : juce::Rectangle<int>{};
    if (wanted == ring_)
        return;
    repaint(ring_.expanded(halo * 2));
    const auto fresh = ring_.isEmpty() || !wanted.intersects(ring_);
    ring_ = wanted;
    repaint(ring_.expanded(halo * 2));
    // It traces itself once when it lands somewhere new, then stays still.
    if (fresh && !ring_.isEmpty())
    {
        const auto animates = ui::FrameTicker::animates() && !ui::FrameTicker::reduced();
        const auto now = ui::FrameTicker::nowMs();
        traced_ = ui::Glide{0.0, 1.0, now, animates ? wiring_.tokens.number("motion.duration.check") : 0.0};
        if (animates)
            ticker_ = std::make_unique<ui::FrameTicker>(
                *this,
                [this]
                {
                    repaint(ring_.expanded(wiring_.tokens.integer("metric.guide.halo") * 2));
                    // Let go after this frame, never inside it: the ticker is the one calling.
                    if (traced_.done(ui::FrameTicker::nowMs()))
                        juce::MessageManager::callAsync(
                            [safe = juce::Component::SafePointer<GuideView>{this}]
                            {
                                if (safe != nullptr && safe->traced_.done(ui::FrameTicker::nowMs()))
                                    safe->ticker_.reset();
                            });
                });
    }
    repaint(card_.expanded(wiring_.tokens.integer("metric.page.shadow")));
    card_ = cardFor(ring_);
    repaint(card_.expanded(wiring_.tokens.integer("metric.page.shadow")));
}

juce::Rectangle<int> GuideView::cardFor(juce::Rectangle<int> ring) const
{
    const auto& tokens = wiring_.tokens;
    const auto pad = tokens.integer("space.md");
    const auto gap = tokens.integer("metric.page.gap");
    const auto halo = tokens.integer("metric.guide.halo");
    const auto pointer = tokens.integer("metric.guide.pointer");
    const auto width = std::min(tokens.integer("metric.guide.cardWidth"), getWidth() - gap * 2);
    const auto inner = static_cast<float>(width - pad * 2);

    const auto heightOf = [inner](const juce::String& said, const juce::Font& font)
    {
        if (said.isEmpty())
            return 0;
        juce::AttributedString attributed{said};
        attributed.setFont(font);
        juce::TextLayout layout;
        layout.createLayout(attributed, inner);
        return static_cast<int>(std::ceil(layout.getHeight()));
    };
    const auto& type = wiring_.type;
    auto height = pad * 2 + tokens.integer("metric.row.small");
    height += heightOf(said(title_), type.sans("font.size.label", "font.weight.semibold"));
    height += heightOf(said(line_), type.sans("font.size.body", "font.weight.regular"));
    if (!gesture_.empty())
        height += tokens.integer("space.sm") +
                  std::max(tokens.integer("metric.row.small"),
                           heightOf(said(gesture_), type.sans("font.size.caption", "font.weight.regular")) +
                               tokens.integer("space.xs") * 2);

    const auto bounds = getLocalBounds().reduced(gap);
    juce::Rectangle<int> card{0, 0, width, height};
    if (ring.isEmpty())
        return card.withCentre({bounds.getCentreX(), bounds.getY() + height / 2 + gap * 8});
    // Under the ring, over it or beside it, and always whole in the window (beside a ring as wide
    // as the window it was laid past the left edge).
    const auto placed = ui::cardBeside({ring.getX(), ring.getY(), ring.getWidth(), ring.getHeight()},
                                       width,
                                       height,
                                       {bounds.getX(), bounds.getY(), bounds.getWidth(), bounds.getHeight()},
                                       halo + pointer);
    return card.withPosition(placed.x, placed.y);
}

void GuideView::timerCallback()
{
    // The focus callback of the desktop comes later than the focus: the keys are followed here too.
    listen(juce::Component::getCurrentlyFocusedComponent());
    refresh();
    // The card fades while the pointer is over it, to see under it; it never takes the click.
    const auto over = card_.contains(getMouseXYRelative());
    if (over != faded_)
    {
        faded_ = over;
        repaint(card_.expanded(wiring_.tokens.integer("metric.page.shadow")));
    }
}

void GuideView::onExecuted(const domain::Receipt& receipt)
{
    if (!plan_.has_value() || mode_ == Mode::done || mode_ == Mode::finished ||
        receipt.origin.actor != domain::Actor::user)
        return;
    if (receipt.type == "track.add")
    {
        if (const auto id = receipt.payload.stringAt("trackId"); id)
            added_ = id.value();
    }
    const auto& step = target();
    // A command step is done by its command on its subject: the volume of the Kick, not of any
    // channel. A subject the project does not name (none, a tool, a page) takes the command alone.
    if (step.done == guide::Done::command && receipt.type == step.expects && onSubject(step, receipt))
    {
        done();
        return;
    }
    // A gesture of a step of several gestures, on its subject (a kick's step, a block more): on the way, not
    // « Pas encore ». Its state says when the step is done.
    const auto towards = step.done == guide::Done::state &&
                         ((step.expects.starts_with("steps:") &&
                           (receipt.type == "note.add" || receipt.type == "pattern.add_track")) ||
                          (step.expects.starts_with("blocks:") && receipt.type == "pattern.place") ||
                          ((step.expects.starts_with("notes:") || step.expects == "second_bar") &&
                           (receipt.type.starts_with("note.") || receipt.type == "pattern.set_length"))) &&
                         onSubject(step, receipt);
    // A command of the person's that is not the step's: said, never undone (Ctrl+Z is theirs).
    if (receipt.policy == domain::HistoryPolicy::undoable && !towards)
    {
        const auto& said = plan_->steps[index_];
        const auto phrase = said.phrase.empty() ? capitalised(tr(step.what)) : said.phrase;
        setCard(Mode::other,
                tr("Pas encore : tu as fait « {1} »", std::string{ui::HistoryLog::describe(receipt.type)}),
                tr("L'étape : {1}. Ctrl+Z le défait si tu veux.", phrase),
                std::string{tr(step.gesture)});
    }
}

void GuideView::onUndone(const domain::Receipt& receipt)
{
    if (plan_.has_value() && mode_ != Mode::done && mode_ != Mode::finished &&
        target().done == guide::Done::undo && receipt.origin.actor == domain::Actor::user)
        done();
    else if (plan_.has_value() && mode_ == Mode::other)
        mode_ = Mode::step; // what was done is undone: the step is said again
}

void GuideView::globalFocusChanged(juce::Component* focused)
{
    listen(focused);
}

void GuideView::listen(juce::Component* component)
{
    if (component == listened_.get())
        return;
    // The window itself keeps its listener: it is the target of the keys when nothing has the focus.
    if (auto* before = listened_.get(); before != nullptr && before != top_.get())
        before->removeKeyListener(this);
    listened_ = component;
    if (component != nullptr && component != top_.get())
        component->addKeyListener(this);
}

void GuideView::unlisten()
{
    if (auto* before = listened_.get(); before != nullptr && before != top_.get())
        before->removeKeyListener(this);
    listened_ = nullptr;
    if (auto* top = top_.get(); top != nullptr)
        top->removeKeyListener(this);
    top_ = nullptr;
}

bool GuideView::keyPressed(const juce::KeyPress& key, juce::Component*)
{
    // Échap leaves the guide, and does nothing else this time: one Échap, one effect.
    if (!plan_.has_value() || key != juce::KeyPress{juce::KeyPress::escapeKey})
        return false;
    if (mode_ == Mode::finished)
    {
        stop({});
        return true;
    }
    const auto at = index_ + 1;
    const auto count = plan_->steps.size();
    stop(tr("Arrêté à l'étape {1} sur {2} (Échap). « Reprendre le guide », dans le panneau Proof, reprend où "
            "tu en étais.",
            at,
            count));
    return true;
}

void GuideView::resized()
{
    if (plan_.has_value())
        refresh();
}

void GuideView::paint(juce::Graphics& g)
{
    if (!plan_.has_value())
        return;
    const auto& tokens = wiring_.tokens;
    // Over the whole window, it is asked for every repaint under it (the playhead): only its own parts draw.
    const auto clip = g.getClipBounds();
    if (!clip.intersects(ring_.expanded(tokens.integer("metric.guide.halo") * 2)) &&
        !clip.intersects(card_.expanded(tokens.integer("metric.page.shadow"))))
        return;
    const auto& type = wiring_.type;

    if (!ring_.isEmpty())
    {
        const auto radius = static_cast<float>(tokens.integer("radius.lg"));
        const auto halo = static_cast<float>(tokens.integer("metric.guide.halo"));
        const auto line = static_cast<float>(tokens.integer("stroke.focus"));
        const auto progress = static_cast<float>(traced_.at(ui::FrameTicker::nowMs()));
        juce::Path around;
        around.addRoundedRectangle(ring_.toFloat(), radius);
        juce::Path glow;
        glow.addRoundedRectangle(ring_.toFloat().expanded(halo * 0.5f + line * 0.5f), radius + halo * 0.5f);
        g.setColour(tokens.colour("color.guide.halo").withMultipliedAlpha(progress));
        g.strokePath(glow, juce::PathStrokeType{halo});
        g.setColour(tokens.colour("color.accent.primary"));
        if (progress >= 1.0f)
        {
            g.strokePath(around, juce::PathStrokeType{line});
        }
        else
        {
            // Traced as the check of « Garder » is: the first part of its length.
            const auto length = around.getLength();
            const std::array<float, 2> dashes{length * progress, length};
            juce::Path traced;
            juce::PathStrokeType{line}.createDashedStroke(traced, around, dashes.data(), 2);
            g.fillPath(traced);
        }
    }

    if (card_.isEmpty())
        return;
    if (faded_)
        g.beginTransparencyLayer(static_cast<float>(tokens.integer("metric.guide.fadedPercent")) / 100.0f);

    const auto whole = card_.toFloat();
    const auto corner = static_cast<float>(tokens.integer("radius.page"));
    juce::Path shape;
    shape.addRoundedRectangle(whole, corner);
    juce::DropShadow{tokens.colour("color.shadow.page"), tokens.integer("metric.page.shadow"), {}}
        .drawForPath(g, shape);
    g.setColour(tokens.colour("color.surface.raised"));
    g.fillPath(shape);
    // The arrow towards the ring.
    if (!ring_.isEmpty())
    {
        const auto pointer = static_cast<float>(tokens.integer("metric.guide.pointer"));
        const auto x = std::clamp(static_cast<float>(ring_.getCentreX()),
                                  whole.getX() + corner + pointer,
                                  whole.getRight() - corner - pointer);
        juce::Path arrow;
        if (whole.getY() >= static_cast<float>(ring_.getBottom()))
            arrow.addTriangle(x - pointer,
                              whole.getY() + 1.0f,
                              x + pointer,
                              whole.getY() + 1.0f,
                              x,
                              whole.getY() - pointer);
        else if (whole.getBottom() <= static_cast<float>(ring_.getY()))
            arrow.addTriangle(x - pointer,
                              whole.getBottom() - 1.0f,
                              x + pointer,
                              whole.getBottom() - 1.0f,
                              x,
                              whole.getBottom() + pointer);
        g.fillPath(arrow);
    }
    const auto hairline = static_cast<float>(tokens.integer("stroke.hairline"));
    g.setColour(tokens.colour("color.border.strong"));
    g.drawRoundedRectangle(whole.reduced(hairline * 0.5f), corner, hairline);

    const auto pad = tokens.integer("space.md");
    auto area = card_.reduced(pad);
    const auto rowHeight = tokens.integer("metric.row.small");
    auto top = area.removeFromTop(rowHeight);
    g.setFont(type.sans("font.size.caption", "font.weight.regular"));
    g.setColour(tokens.colour("color.text.tertiary"));
    g.drawText(text(meta_), top, juce::Justification::centredLeft, true);
    if (mode_ != Mode::finished && mode_ != Mode::done)
        g.drawText(tr("Échap : sortir"), top, juce::Justification::centredRight, true);

    const auto paragraph = [&g, &area](const juce::String& said, const juce::Font& font, juce::Colour colour)
    {
        if (said.isEmpty())
            return;
        juce::AttributedString attributed{said};
        attributed.setFont(font);
        attributed.setColour(colour);
        juce::TextLayout layout;
        layout.createLayout(attributed, static_cast<float>(area.getWidth()));
        const auto height = static_cast<int>(std::ceil(layout.getHeight()));
        layout.draw(g, area.removeFromTop(height).toFloat());
    };
    const auto finishedOrDone = mode_ == Mode::done || mode_ == Mode::finished;
    paragraph(said(title_),
              type.sans("font.size.label", "font.weight.semibold"),
              tokens.colour(finishedOrDone ? "color.accent.text" : "color.text.primary"));
    paragraph(said(line_),
              type.sans("font.size.body", "font.weight.regular"),
              tokens.colour("color.text.secondary"));

    if (!gesture_.empty())
    {
        area.removeFromTop(tokens.integer("space.sm"));
        auto row = area;
        const auto f1Width = rowHeight + tokens.integer("space.sm");
        const auto f1 = row.removeFromLeft(f1Width).withHeight(rowHeight);
        row.removeFromLeft(tokens.integer("space.xs"));
        g.setColour(tokens.colour("color.surface.sunken"));
        g.fillRoundedRectangle(f1.toFloat(), static_cast<float>(rowHeight) * 0.5f);
        g.fillRoundedRectangle(row.toFloat(), static_cast<float>(tokens.integer("radius.lg")));
        g.setColour(tokens.colour("color.text.tertiary"));
        g.setFont(type.mono("font.size.caption", "font.weight.regular"));
        g.drawText("F1", f1, juce::Justification::centred, false);
        g.setColour(tokens.colour("color.text.primary"));
        g.setFont(type.sans("font.size.caption", "font.weight.regular"));
        g.drawFittedText(said(gesture_),
                         row.reduced(tokens.integer("space.sm"), tokens.integer("space.xs")),
                         juce::Justification::centredLeft,
                         3,
                         1.0f);
    }

    if (faded_)
        g.endTransparencyLayer();
}

} // namespace daw::app
