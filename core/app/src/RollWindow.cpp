// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "RollWindow.h"

#include "DisplayMode.h"
#include "daw/domain/Tr.h"
#include "daw/ui/FramedWindow.h"
#include "daw/ui/GestureSheetView.h"
#include "daw/ui/GlassTooltipWindow.h"
#include "daw/ui/panels/CanvasPanel.h"

namespace daw::app
{

// The window itself, in Proof's frame: its bar
// names the roll's channel and holds « Rattacher » left of the cross, the
// canvas under it. A layout host: it places what it holds and nothing else
// knows where that is.
class RollWindow final : public ui::FramedWindow
{
public:
    RollWindow(const ui::PanelServices& services,
               std::unique_ptr<juce::Component> canvas,
               std::function<void()> onAttach,
               std::function<bool(const juce::KeyPress&)> forward)
        : ui::FramedWindow(juce::String::fromUTF8("Piano-roll"),
                           ui::frameLook(services.tokens, services.lookAndFeel.typography()))
        , lookAndFeel_(services.lookAndFeel)
        , onAttach_(std::move(onAttach))
    {
        setLookAndFeel(&lookAndFeel_);
        attach_.setButtonText(tr("Rattacher"));
        attach_.onClick = [this] { onAttach_(); };
        addToBar(attach_, services.tokens.integer("metric.canvas.toolWidth"));
        hold(new Content(std::move(canvas), [this] { onAttach_(); }, std::move(forward), services), true);
        onClose = [this] { onAttach_(); };
        setResizable(true, false);
    }

    ~RollWindow() override
    {
        hold(nullptr, false);
        setLookAndFeel(nullptr);
    }

    [[nodiscard]] ui::CanvasPanel* canvas() const
    {
        const auto* content = dynamic_cast<Content*>(held());
        return content != nullptr ? dynamic_cast<ui::CanvasPanel*>(content->canvas.get()) : nullptr;
    }

    // The bar says whose roll it is.
    void name(const juce::String& channel) { setName(juce::String::fromUTF8("Piano-roll · ") + channel); }

private:
    struct Content final : public juce::Component
    {
        Content(std::unique_ptr<juce::Component> held,
                std::function<void()> attach,
                std::function<bool(const juce::KeyPress&)> forward,
                const ui::PanelServices& services)
            : canvas(std::move(held))
            , onAttach(std::move(attach))
            , forwardKey(std::move(forward))
            , tokens(services.tokens)
            , lookAndFeel(services.lookAndFeel)
        {
            addAndMakeVisible(*canvas);
        }

        bool keyPressed(const juce::KeyPress& key) override
        {
            if (key == juce::KeyPress{juce::KeyPress::F7Key})
            {
                onAttach();
                return true;
            }
            // F1 here shows this window's gestures, then the piano roll's of the canvas: it went
            // to a page of the main window.
            if (key.getKeyCode() == juce::KeyPress::F1Key && !key.getModifiers().isAltDown())
            {
                auto shown = ui::gestures::of("roll");
                for (const auto& line : ui::gestures::of("canvas"))
                    if (line.gesture.find("piano-roll") != std::string::npos)
                        shown.push_back(line);
                ui::toggleSheet(sheet, *canvas, tokens, lookAndFeel, std::move(shown));
                return true;
            }
            // What the canvas did not take, and is one of Proof's shortcuts: to the
            // main window, as from a plugin's window.
            return isProofShortcut(key) && forwardKey && forwardKey(key);
        }

        void resized() override
        {
            canvas->setBounds(getLocalBounds());
            ui::layOver(sheet, *canvas);
        }

        std::unique_ptr<juce::Component> canvas;
        std::function<void()> onAttach;
        std::function<bool(const juce::KeyPress&)> forwardKey;
        const ui::Tokens& tokens;
        ui::DawLookAndFeel& lookAndFeel;
        std::unique_ptr<ui::GestureSheet> sheet;
    };

    ui::DawLookAndFeel& lookAndFeel_;
    juce::TextButton attach_;
    std::function<void()> onAttach_;
    // The main window's tooltips skip a component on another window: its tools say
    // what they do here too.
    ui::GlassTooltipWindow tooltips_{this, ui::Tokens::builtIn()};
};

bool isProofShortcut(const juce::KeyPress& key)
{
    const auto& mods = key.getModifiers();
    const auto code = key.getKeyCode();
    if (code == juce::KeyPress::spaceKey)
        return !mods.isCtrlDown() && !mods.isAltDown();
    if (code >= juce::KeyPress::F1Key && code <= juce::KeyPress::F12Key)
        return !mods.isAltDown();
    if (mods.isCtrlDown() && !mods.isAltDown())
    {
        const auto letter = juce::CharacterFunctions::toLowerCase(static_cast<juce::juce_wchar>(code));
        return letter == 'z' || letter == 'y' || letter == 's' || letter == 't';
    }
    return false;
}

RollWindows::RollWindows() = default;

RollWindows::~RollWindows()
{
    *alive_ = false;
    window_.reset();
}

void RollWindows::wire(const ui::PanelServices& services, const ui::PanelRegistry& registry)
{
    services_.emplace(services);
    registry_ = &registry;
}

void RollWindows::dock(Dock dock)
{
    dock_ = std::move(dock);
}

void RollWindows::undock(const void* owner)
{
    if (dock_.has_value() && dock_->owner == owner)
        dock_.reset();
}

void RollWindows::detach(const ui::RollHandover& roll)
{
    if (!services_.has_value() || registry_ == nullptr)
        return;
    if (window_ == nullptr)
    {
        // The same canvas, made by the registry under the name of the window's.
        ui::PanelContext context{*services_, "roll", true};
        window_ = std::make_unique<RollWindow>(
            *services_,
            registry_->create(context),
            [this] { attach(); },
            [this](const juce::KeyPress& key) { return forwardKey && forwardKey(key); });
        auto* main = mainWindow ? mainWindow() : nullptr;
        if (place_.has_value())
        {
            window_->setBounds(*place_);
        }
        else
        {
            // The first time: a share of the main window's screen, in its middle.
            const auto* display =
                main != nullptr
                    ? juce::Desktop::getInstance().getDisplays().getDisplayForRect(main->getScreenBounds())
                    : juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
            const auto screen = display != nullptr ? display->userBounds.toNearestInt()
                                : main != nullptr  ? main->getScreenBounds()
                                                   : juce::Rectangle<int>{};
            const auto share = services_->tokens.number("window.roll.screenShare");
            window_->setBounds(screen.withSizeKeepingCentre(static_cast<int>(screen.getWidth() * share),
                                                            static_cast<int>(screen.getHeight() * share)));
        }
        window_->setVisible(true);
        // Above the main window, hidden with it, out of the taskbar.
        if (auto* mainPeer = main != nullptr ? main->getPeer() : nullptr; mainPeer != nullptr)
            window_->ownedBy(mainPeer->getNativeHandle());
        if (auto* peer = window_->getPeer(); peer != nullptr)
            display::applyTo(*peer);
    }
    if (auto* held = canvas(); held != nullptr)
    {
        held->takeRoll(roll); // the bar named through rollShown
        window_->toFront(true);
        held->grabKeyboardFocus();
    }
}

void RollWindows::attach()
{
    juce::MessageManager::callAsync(
        [this, alive = alive_]
        {
            if (*alive)
                attachNow();
        });
}

void RollWindows::attachNow()
{
    if (window_ == nullptr)
        return;
    auto roll = canvas() != nullptr ? canvas()->giveRoll() : std::nullopt;
    place_ = window_->getBounds();
    window_.reset();
    if (roll.has_value() && dock_.has_value() && dock_->take)
        dock_->take(*roll);
}

void RollWindows::rollShown(domain::TrackId track)
{
    if (window_ == nullptr || !services_.has_value())
        return;
    if (const auto* shown = services_->state.findTrack(track); shown != nullptr)
        window_->name(juce::String::fromUTF8(shown->name.c_str()));
}

bool RollWindows::toggle()
{
    if (window_ != nullptr)
    {
        attach();
        return true;
    }
    if (!dock_.has_value() || !dock_->give)
        return false;
    const auto roll = dock_->give();
    if (!roll.has_value())
        return false;
    detach(*roll);
    return true;
}

void RollWindows::close()
{
    if (window_ == nullptr)
        return;
    place_ = window_->getBounds();
    window_.reset();
}

ui::CanvasPanel* RollWindows::canvas() const
{
    return window_ != nullptr ? window_->canvas() : nullptr;
}

juce::DocumentWindow* RollWindows::window() const
{
    return window_.get();
}

} // namespace daw::app
