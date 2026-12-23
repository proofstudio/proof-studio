// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "SampleWindow.h"

#include "PluginWindow.h"
#include "RollWindow.h"
#include "daw/domain/Tr.h"
#include "daw/ui/FramedWindow.h"
#include "daw/ui/GestureSheetView.h"
#include "daw/ui/panels/SamplePanel.h"

namespace daw::app
{
namespace
{

// The page under Proof's bar: it takes its keys first, then hands Proof's
// shortcuts to the main window.
class Content final : public juce::Component
{
public:
    Content(std::unique_ptr<ui::SamplePanel> held,
            std::function<bool(const juce::KeyPress&)> forward,
            const ui::Tokens& tokens,
            ui::DawLookAndFeel& lookAndFeel)
        : panel(std::move(held))
        , forwardKey(std::move(forward))
        , tokens_(tokens)
        , lookAndFeel_(lookAndFeel)
    {
        addAndMakeVisible(*panel);
        setSize(panel->getWidth(), panel->getHeight());
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        // F1 here shows the page of the sample, not a page of the main window.
        if (key.getKeyCode() == juce::KeyPress::F1Key && !key.getModifiers().isAltDown())
        {
            ui::toggleSheet(sheet, *panel, tokens_, lookAndFeel_, ui::gestures::of("sample"));
            return true;
        }
        return isProofShortcut(key) && forwardKey && forwardKey(key);
    }

    void resized() override
    {
        panel->setBounds(getLocalBounds());
        ui::layOver(sheet, *panel);
    }

    std::unique_ptr<ui::SamplePanel> panel;
    std::function<bool(const juce::KeyPress&)> forwardKey;
    std::unique_ptr<ui::GestureSheet> sheet;

private:
    const ui::Tokens& tokens_;
    ui::DawLookAndFeel& lookAndFeel_;
};

} // namespace

SampleWindows::SampleWindows() = default;

SampleWindows::~SampleWindows()
{
    *alive_ = false;
    windows_.clear();
}

void SampleWindows::wire(const ui::PanelServices& services)
{
    services_.emplace(services);
}

std::string SampleWindows::keyOf(const ui::SampleHost::Page& page)
{
    return page.track.isNil() ? "clip:" + page.clip.toString() : "track:" + page.track.toString();
}

void SampleWindows::open(const ui::SampleHost::Page& page)
{
    if (!services_.has_value())
        return;
    const auto key = keyOf(page);
    if (const auto found = windows_.find(key); found != windows_.end())
    {
        found->second->toFront(true);
        return;
    }

    auto panel = std::make_unique<ui::SamplePanel>(services_->tokens,
                                                   services_->lookAndFeel,
                                                   services_->bus,
                                                   services_->state,
                                                   services_->project,
                                                   services_->samples,
                                                   page);
    if (panel->sample() == nullptr)
        return; // a channel without a sample, a clip already gone
    panel->onClose = [this, key] { closeLater(key); };
    const auto title = juce::String::fromUTF8((tr("Sample · {1}", panel->title())).c_str());
    auto* raw = panel.get();
    auto* main = mainWindow ? mainWindow() : nullptr;
    auto* owner =
        main != nullptr && main->getPeer() != nullptr ? main->getPeer()->getNativeHandle() : nullptr;
    auto window = std::make_unique<PluginWindow>(
        std::make_unique<Content>(
            std::move(panel),
            [this](const juce::KeyPress& press) { return forwardKey && forwardKey(press); },
            services_->tokens,
            services_->lookAndFeel),
        title,
        ui::frameLook(services_->tokens, services_->lookAndFeel.typography()),
        owner);
    window->onClose = [this, key] { closeLater(key); };
    raw->onTitle = [bar = window.get()](const std::string& name)
    {
        if (const auto said = juce::String::fromUTF8((tr("Sample · {1}", name)).c_str());
            bar->getName() != said)
            bar->setName(said);
    };
    if (const auto place = places_.find(key); place != places_.end())
        window->setTopLeftPosition(place->second.getPosition());
    window->toFront(true);
    raw->grabKeyboardFocus();
    juce::Logger::writeToLog("sample: page ouverte, " + juce::String{key});
    windows_.emplace(key, std::move(window));
}

void SampleWindows::closeLater(const std::string& key)
{
    juce::MessageManager::callAsync(
        [this, key, alive = alive_]
        {
            if (!*alive)
                return;
            const auto found = windows_.find(key);
            if (found == windows_.end())
                return;
            places_[key] = found->second->getBounds();
            windows_.erase(found);
            juce::Logger::writeToLog(juce::String::fromUTF8("sample: page fermée, ") + juce::String{key});
        });
}

void SampleWindows::close()
{
    windows_.clear();
}

ui::SamplePanel* SampleWindows::panel(const ui::SampleHost::Page& page) const
{
    const auto found = windows_.find(keyOf(page));
    if (found == windows_.end())
        return nullptr;
    const auto* content = dynamic_cast<Content*>(found->second->held());
    return content != nullptr ? content->panel.get() : nullptr;
}

void SampleWindows::stepAside(juce::Point<int> screenPoint)
{
    const auto* display =
        juce::Desktop::getInstance().getDisplays().getDisplayForPoint(screenPoint.toFloat());
    for (auto& [key, window] : windows_)
    {
        const auto bounds = window->getScreenBounds();
        if (!bounds.contains(screenPoint))
            continue;
        // Clear of its shadow too, on the side with room for it.
        const auto gap = bounds.getWidth() / 16;
        const auto area = display != nullptr ? display->userBounds.toNearestInt() : bounds;
        const auto right = screenPoint.x + gap;
        window->setTopLeftPosition(
            right + bounds.getWidth() <= area.getRight() ? right : screenPoint.x - gap - bounds.getWidth(),
            bounds.getY());
    }
}

juce::DocumentWindow* SampleWindows::window(const ui::SampleHost::Page& page) const
{
    const auto found = windows_.find(keyOf(page));
    return found != windows_.end() ? found->second.get() : nullptr;
}

} // namespace daw::app
