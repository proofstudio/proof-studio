// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "AuditSheetView.h"
#include "BaseSession.h"
#include "MixSession.h"
#include "PluginRack.h"
#include "Verification.h"
#include "daw/domain/Tr.h"
#include "daw/domain/flux/Graph.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/GalleryView.h"
#include "daw/ui/PageWindow.h"
#include "daw/ui/WorkspaceView.h"
#include "daw/ui/model/MixHost.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/ChannelRackPanel.h"
#include "daw/ui/panels/CopilotPanel.h"
#include "daw/ui/panels/FluxPanel.h"
#include "daw/ui/panels/MixerPanel.h"
#include "daw/ui/panels/TransportPanel.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace daw::app
{
namespace
{

// What the screen shows of Proof: its window, and each window of the process over it (a menu, a
// dialog, the page of a sample, the panel of an effect, a tooltip) at its place. A window on the
// desktop is placed in screen units; JUCE keeps them in their order from the back, the one
// brought to the front last.
juce::Image composite(juce::Component& window, float scale)
{
    const auto origin = window.getBounds();
    juce::Image image{juce::Image::ARGB,
                      juce::roundToInt(static_cast<float>(origin.getWidth()) * scale),
                      juce::roundToInt(static_cast<float>(origin.getHeight()) * scale),
                      true};
    juce::Graphics g{image};
    g.drawImageAt(window.createComponentSnapshot(window.getLocalBounds(), true, scale), 0, 0);
    auto& desktop = juce::Desktop::getInstance();
    for (auto index = 0; index < desktop.getNumComponents(); ++index)
    {
        auto* other = desktop.getComponent(index);
        if (other == nullptr || other == &window || !other->isVisible() || other->getWidth() <= 0 ||
            other->getHeight() <= 0 || !other->getBounds().intersects(origin))
            continue;
        g.drawImageAt(other->createComponentSnapshot(other->getLocalBounds(), true, scale),
                      juce::roundToInt(static_cast<float>(other->getX() - origin.getX()) * scale),
                      juce::roundToInt(static_cast<float>(other->getY() - origin.getY()) * scale));
    }
    return image;
}

[[nodiscard]] bool modalOpen()
{
    return juce::Component::getCurrentlyModalComponent() != nullptr;
}

void closeModal()
{
    juce::PopupMenu::dismissAllActiveMenus();
    if (auto* modal = juce::Component::getCurrentlyModalComponent(); modal != nullptr)
        modal->exitModalState(0); // 0 is « Annuler » in every dialog of Proof
}

} // namespace

// The audit: every page of the beatmaker as the screen shows it,
// at two sizes, in the run's theme, on the project the run was given (an empty
// one, then the demonstration); the house controls in each of their states; the menus, the
// dialogs, the windows of Proof over the window and the Proof panel's states. Pictures for a
// person to judge, taken before the steps of --verify-captures change the project. What these
// steps open they close, and what they try they refuse: they write nothing.
void Verification::addAuditSteps()
{
    const auto theme = ui::Tokens::theme().isEmpty() ? juce::String{"clair"} : ui::Tokens::theme();
    const auto save = [this, theme](const juce::Image& image, const std::string& name)
    {
        const auto file =
            folder_.getChildFile("audit-" + theme + "-" + juce::String::fromUTF8(name.c_str()) + ".png");
        static_cast<void>(file.deleteFile());
        juce::FileOutputStream stream{file};
        juce::PNGImageFormat png;
        if (stream.openedOk() && png.writeImageToStream(image, stream))
            report_.add("- capture : `" + file.getFileName() + "`");
        else
            check(false, "la capture " + name + " est écrite");
    };
    const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
    const auto scale = display != nullptr ? static_cast<float>(display->scale) : 1.0f;
    // The window as it is, at the screen's scale: what the person sees now.
    const auto shot = [this, save, scale](const std::string& name) { save(composite(window_, scale), name); };
    const auto waited = std::make_shared<double>(0.0);
    const auto after = [waited](double ms)
    { return [waited, ms] { return juce::Time::getMillisecondCounterHiRes() - *waited > ms; }; };
    const auto startWait = [waited] { *waited = juce::Time::getMillisecondCounterHiRes(); };

    // --- an empty project's three departures, first: the first gesture takes them away ----------
    add("Audit : les trois départs d'un projet vide",
        [this, shot]
        {
            auto* canvas = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (frontDoor_ == nullptr || canvas == nullptr || !state_.arrangement().empty())
                return note("le projet n'est pas vide : pas de départs à montrer");
            static_cast<void>(view_.showPage("canvas", true));
            frontDoor_->offerDepartures(true);
            settle();
            check(canvas->departuresShown(), "les départs sont montrés");
            shot("toile-departs");
            frontDoor_->offerDepartures(false);
            settle();
        });

    // --- every page, at the two sizes ---------------------------------------------------------
    struct Size
    {
        std::string name;
        int width;
        int height;
        float scale;
    };
    // 1920 × 1080 at 150 % is 1280 × 720 units, the reference laptop, the window over all of it;
    // 1366 × 768 at 100 %, the small laptop, with the 40 units of Windows' taskbar under it.
    const auto sizes = std::make_shared<std::vector<Size>>(std::vector<Size>{
        {"1920", juce::roundToInt(1920.0f / scale), juce::roundToInt(1080.0f / scale), scale},
        {"1366", 1366, 728, 1.0f}});
    const auto before = std::make_shared<juce::Rectangle<int>>();
    struct Page
    {
        const char* id;
        const char* name;
    };
    static const Page pages[] = {
        {"canvas", "toile"},
        {"channel_rack", "rack"},
        {"mixer", "mixer"},
        {"copilot", "proof"},
        {"direction", "direction"},
        {"audio", "audio"},
        {"kit", "kit"},
        {"history", "historique"},
        {"about", "a-propos"},
        {"browser", "navigateur"},
        {"plugin_chain", "plugins"},
        {"tracks", "pistes"},
    };
    for (std::size_t which = 0; which < sizes->size(); ++which)
    {
        add(
            "Audit : la fenêtre à " + (*sizes)[which].name,
            [this, sizes, which, before, startWait]
            {
                if (before->isEmpty())
                    *before = window_.getBounds();
                window_.setSize((*sizes)[which].width, (*sizes)[which].height);
                settle();
                startWait();
            },
            // A second for the canvas to glide to its new size.
            after(1000.0),
            3000.0);

        add("Audit : l'écran, puis chaque page ouverte, à " + (*sizes)[which].name,
            [this, sizes, which, save]
            {
                const auto& size = (*sizes)[which];
                save(composite(window_, size.scale), size.name + "-ecran");
                for (const auto& page : pages)
                {
                    const auto* open = view_.pageWindow(page.id);
                    const auto wasOpen = open != nullptr && open->isVisible();
                    if (!view_.showPage(page.id, true))
                    {
                        note(std::string{"la page "} + page.name + " ne s'ouvre pas");
                        continue;
                    }
                    settle();
                    save(composite(window_, size.scale), size.name + "-" + page.name);
                    if (!wasOpen)
                        static_cast<void>(view_.showPage(page.id, false));
                    settle();
                }
            });
    }
    add("Audit : la fenêtre rendue à sa taille",
        [this, before]
        {
            if (!before->isEmpty())
                window_.setSize(before->getWidth(), before->getHeight());
            settle();
        });

    // --- the controls in their states, and the gallery of the tokens --------------------------
    // The pointer fades in over motion.duration.state: a hover is photographed once
    // its fade has run, a first paint starting it.
    const auto lit = [this](juce::Component& component)
    {
        static_cast<void>(component.createComponentSnapshot(component.getLocalBounds()));
        juce::Thread::sleep(tokens_.integer("motion.duration.state") + 1);
    };
    add("Audit : les contrôles dans leurs états, et la galerie des jetons",
        [this, save, scale, lit]
        {
            AuditSheetView sheet{tokens_};
            lit(sheet);
            save(sheet.createComponentSnapshot(sheet.getLocalBounds(), true, scale), "etats-des-controles");
            auto* look = dynamic_cast<ui::DawLookAndFeel*>(&juce::LookAndFeel::getDefaultLookAndFeel());
            check(look != nullptr, "le look de Proof est celui par défaut");
            if (look == nullptr)
                return;
            ui::GalleryView gallery{tokens_, *look};
            gallery.setSize(window_.getWidth(), window_.getHeight());
            save(gallery.createComponentSnapshot(gallery.getLocalBounds(), true, scale), "galerie");
        });

    add("Audit : le survol d'un bouton vient en motion.duration.state, l'appui aussitôt",
        [this]
        {
            // Off the screen, the hover forced: the first paint is at rest, the one after the
            // fade is lit; a press is drawn at once.
            const auto fill = [this](juce::Button::ButtonState state, bool wait)
            {
                juce::TextButton button{"Lecture"};
                button.setSize(tokens_.integer("metric.effect.labelWidth"),
                               tokens_.integer("metric.transport.buttonSize"));
                button.setState(state);
                auto shot = button.createComponentSnapshot(button.getLocalBounds());
                if (wait)
                {
                    juce::Thread::sleep(tokens_.integer("motion.duration.state") + 1);
                    shot = button.createComponentSnapshot(button.getLocalBounds());
                }
                return shot.getPixelAt(tokens_.integer("space.sm"), button.getHeight() / 2);
            };
            const auto rest = fill(juce::Button::buttonNormal, false);
            check(fill(juce::Button::buttonOver, false) == rest, "au premier instant du survol, le repos");
            check(fill(juce::Button::buttonOver, true) != rest, "le fondu passé, le survol");
            check(fill(juce::Button::buttonDown, false) != rest, "l'appui, aussitôt");
        });

    // --- hover and press, in place --------------------------------------------------------------
    // The press is on the sheet: a press in place would let go on PAT and change the mode.
    add("Audit : le survol, en place (PAT, un canal du rack)",
        [this, save, scale, lit]
        {
            auto* transport = panel("transport");
            if (auto* pat = transport != nullptr ? button(*transport, "PAT") : nullptr; pat != nullptr)
            {
                const auto at = transport->getLocalPoint(pat, pat->getLocalBounds().getCentre());
                handMove(*transport, at);
                settle();
                lit(*transport);
                save(transport->createComponentSnapshot(transport->getLocalBounds(), true, scale),
                     "survol-pat");
            }
            static_cast<void>(view_.showPage("channel_rack", true));
            settle();
            if (auto* rack = panel("channel_rack"); rack != nullptr && !state_.tracks().empty())
            {
                handMove(*rack, rackChannel(0));
                settle();
                save(rack->createComponentSnapshot(rack->getLocalBounds(), true, scale), "survol-rack");
            }
            parkPointer();
        });

    // --- the menus ------------------------------------------------------------------------------
    const auto openFrom = [this](juce::Component& root, const juce::String& text)
    {
        auto* found = button(root, text);
        check(found != nullptr, "« " + text.toStdString() + " » est là");
        if (found == nullptr)
            return;
        parkPointer();
        handClick(root, root.getLocalPoint(found, found->getLocalBounds().getCentre()));
    };
    add("Audit : le menu Fichier", [openFrom, this] { openFrom(titleBar_, tr("Fichier")); }, modalOpen);
    add(
        "Audit : le menu Fichier, capturé ; « Affichage » déplié",
        [shot, startWait]
        {
            shot("menu-fichier");
            // « Affichage » is the eighth item that can be chosen (the separators are skipped);
            // the right arrow opens its submenu, which is not modal.
            if (auto* menu = juce::Component::getCurrentlyModalComponent(); menu != nullptr)
            {
                for (auto times = 0; times < 8; ++times)
                    static_cast<void>(menu->keyPressed(juce::KeyPress{juce::KeyPress::downKey}));
                static_cast<void>(menu->keyPressed(juce::KeyPress{juce::KeyPress::rightKey}));
            }
            startWait();
        },
        after(400.0));
    add("Audit : le sous-menu Affichage, capturé",
        [shot]
        {
            shot("menu-fichier-affichage");
            closeModal();
        });
    add(
        "Audit : le menu Fenêtres",
        [this, openFrom]
        {
            if (view_.hasWindowsMenu())
                openFrom(titleBar_, tr("Fenêtres"));
        },
        [this] { return !view_.hasWindowsMenu() || modalOpen(); });
    add("Audit : le menu Fenêtres, capturé",
        [shot]
        {
            if (modalOpen())
                shot("menu-fenetres");
            closeModal();
        });
    add(
        "Audit : le menu « … » du transport",
        [this]
        {
            auto* transport = dynamic_cast<ui::TransportPanel*>(panel("transport"));
            if (transport == nullptr)
                return check(false, "le transport");
            parkPointer();
            handClick(*transport, transport->moreBounds().getCentre());
        },
        modalOpen);
    add("Audit : le menu « … », capturé",
        [shot]
        {
            shot("menu-plus");
            closeModal();
        });
    add(
        "Audit : le menu du sélecteur de patterns (clic droit)",
        [this]
        {
            auto* transport = dynamic_cast<ui::TransportPanel*>(panel("transport"));
            if (transport == nullptr || state_.patterns().empty())
                return note("aucun pattern : pas de menu du sélecteur");
            selection_.selectPattern(state_.patterns().front().id);
            settle();
            parkPointer();
            handClick(*transport,
                      transport->patternChooserBounds().getCentre(),
                      juce::ModifierKeys{juce::ModifierKeys::rightButtonModifier});
        },
        [this] { return state_.patterns().empty() || modalOpen(); });
    add("Audit : le menu du sélecteur, capturé",
        [shot]
        {
            if (modalOpen())
                shot("menu-selecteur");
            closeModal();
        });
    add(
        "Audit : le menu d'un canal du rack (clic droit)",
        [this]
        {
            auto* rack = panel("channel_rack");
            if (rack == nullptr || state_.tracks().empty())
                return note("aucun canal : pas de menu du rack");
            static_cast<void>(view_.showPage("channel_rack", true));
            settle();
            parkPointer();
            click(*rack, rackChannel(0), true);
        },
        [this] { return state_.tracks().empty() || modalOpen(); });
    add("Audit : le menu d'un canal, capturé",
        [shot]
        {
            if (modalOpen())
                shot("menu-canal");
            closeModal();
        });

    // --- the dialogs ----------------------------------------------------------------------------
    add("Audit : Fichier > Exporter…", [this] { openExportDialog(); }, modalOpen);
    add("Audit : le dialogue d'export, capturé",
        [shot]
        {
            shot("dialogue-export");
            closeModal();
        });
    add(
        "Audit : Fichier > Clé d'API",
        [this] { titleBar_.runMenuItem(ui::TitleBarView::apiKeyItem); },
        modalOpen);
    add("Audit : le dialogue de la clé, capturé",
        [shot]
        {
            shot("dialogue-cle");
            closeModal();
        });
    // « Supprimer « … » », a box, and « Longueur du pattern… », typed in place
    // over the chooser, from the chooser's menu.
    for (const auto& [item, name] :
         {std::pair{language() == Language::english ? u8"Delete “" : u8"Supprimer « ",
                    "dialogue-supprimer-pattern"},
          std::pair{language() == Language::english ? u8"Pattern length" : u8"Longueur du pattern",
                    "dialogue-longueur"}})
    {
        add(
            std::string{"Audit : le menu du sélecteur, pour "} + name,
            [this]
            {
                auto* transport = dynamic_cast<ui::TransportPanel*>(panel("transport"));
                if (transport == nullptr || state_.patterns().empty())
                    return;
                parkPointer();
                handClick(*transport,
                          transport->patternChooserBounds().getCentre(),
                          juce::ModifierKeys{juce::ModifierKeys::rightButtonModifier});
            },
            [this] { return state_.patterns().empty() || modalOpen(); });
        add(
            std::string{"Audit : "} + name + ", ouvert",
            [this, item = item]
            {
                if (modalOpen())
                    chooseMenuItem(juce::String::fromUTF8(item), true); // a name, an ellipsis
            },
            [this]
            {
                return state_.patterns().empty() || fieldInPlace() != nullptr ||
                       dynamic_cast<juce::AlertWindow*>(juce::Component::getCurrentlyModalComponent()) !=
                           nullptr;
            });
        add(std::string{"Audit : "} + name + ", capturé",
            [this, shot, name = std::string{name}]
            {
                if (modalOpen() || fieldInPlace() != nullptr)
                    shot(name);
                closeModal();
                if (fieldInPlace() != nullptr)
                    answerInPlace(fieldInPlace()->getText(), false);
            });
    }

    // --- the Proof panel ------------------------------------------------------------------------
    add(
        "Audit : le panneau Proof, rien de choisi",
        [this]
        {
            static_cast<void>(view_.showPage("copilot", true));
            if (proof_ != nullptr)
                proof_->setFocus({});
            settle();
        },
        after(0.0));
    add("Audit : le panneau Proof, rien de choisi, capturé ; puis un bloc choisi",
        [this, shot]
        {
            shot("proof-rien");
            if (proof_ == nullptr || state_.arrangement().empty())
                return note("aucun bloc : pas de panneau d'un bloc");
            ui::proof::Focus focus;
            focus.kind = ui::proof::Focus::Kind::block;
            focus.placement = state_.arrangement().front().id;
            proof_->setFocus(focus);
            settle();
            shot("proof-bloc");
        });
    add(
        "Audit : le panneau Proof, la carte d'« Humaniser »",
        [this]
        {
            auto* shown = dynamic_cast<ui::CopilotPanel*>(panel("copilot"));
            auto* door = shown != nullptr ? shown->actionButton(ui::proof::Action::humanize) : nullptr;
            if (door == nullptr || state_.arrangement().empty())
                return note("pas de porte « Humaniser » à essayer");
            handClick(*shown, shown->getLocalPoint(door, door->getLocalBounds().getCentre()));
        },
        [this]
        {
            auto* shown = dynamic_cast<ui::CopilotPanel*>(panel("copilot"));
            return shown == nullptr || shown->actionButton(ui::proof::Action::humanize) == nullptr ||
                   state_.arrangement().empty() || shown->keepButton().isShowing();
        },
        8000.0);
    add(
        "Audit : la carte d'« Humaniser », capturée, puis refusée",
        [this, shot]
        {
            auto* shown = dynamic_cast<ui::CopilotPanel*>(panel("copilot"));
            if (shown == nullptr || !shown->keepButton().isShowing())
                return;
            shot("proof-carte-humaniser");
            auto& refuse = shown->refuseButton();
            handClick(*shown, shown->getLocalPoint(&refuse, refuse.getLocalBounds().getCentre()));
        },
        [this]
        {
            auto* shown = dynamic_cast<ui::CopilotPanel*>(panel("copilot"));
            return shown == nullptr || !shown->keepButton().isShowing();
        },
        8000.0);
    add("Audit : le panneau Proof, la phrase d'une porte qui échoue",
        [this, shot]
        {
            auto* shown = dynamic_cast<ui::CopilotPanel*>(panel("copilot"));
            if (shown == nullptr)
                return check(false, "le panneau Proof");
            shown->sayForCheck(
                tr("Le son du clip ne se lit pas : glisse de nouveau son fichier sur la toile."));
            settle();
            shot("proof-echec");
            shown->sayForCheck({});
            if (proof_ != nullptr)
                proof_->setFocus({});
            settle();
        });

    // --- the windows of Proof over the window --------------------------------------------------
    const auto sampled = [this]() -> std::optional<domain::TrackId>
    {
        for (const auto& track : state_.tracks())
            if (track.sample.has_value())
                return track.id;
        return std::nullopt;
    };
    add(
        "Audit : la page d'un sample",
        [this, sampled]
        {
            if (const auto track = sampled(); track.has_value())
                samples_.openPage({*track, {}});
            else
                note("aucun canal sampler : pas de page du sample");
        },
        [this, sampled]
        {
            const auto track = sampled();
            return !track.has_value() || sampleWindows_ == nullptr ||
                   sampleWindows_->window({*track, {}}) != nullptr;
        });
    add(
        "Audit : la page du sample, capturée",
        [this, sampled, shot, startWait]
        {
            startWait();
            const auto track = sampled();
            if (!track.has_value() || sampleWindows_ == nullptr)
                return;
            settle();
            shot("page-du-sample");
            if (auto* window = sampleWindows_->window({*track, {}}); window != nullptr)
                window->closeButtonPressed();
        },
        after(300.0));

    const auto internalEffect = [this]() -> std::optional<domain::PluginId>
    {
        for (const auto* strips : {&state_.buses(), &state_.tracks()})
            for (const auto& strip : *strips)
                for (const auto& plugin : strip.plugins)
                    if (plugin.ref.format == "internal")
                        return plugin.id;
        return std::nullopt;
    };
    add(
        "Audit : le panneau d'un effet de Proof",
        [this, internalEffect, startWait]
        {
            startWait();
            if (const auto plugin = internalEffect(); plugin.has_value() && rack_ != nullptr)
                rack_->openEditor(*plugin);
            else
                note("aucun effet de Proof posé : pas de panneau d'effet");
        },
        after(500.0));
    add("Audit : le panneau d'un effet, capturé",
        [this, internalEffect, shot]
        {
            const auto plugin = internalEffect();
            if (!plugin.has_value() || rack_ == nullptr)
                return;
            shot("panneau-effet");
            rack_->closeEditor(*plugin);
        });

    // --- the Mixer's other views ----------------------------------------------------------------
    add("Audit : le Mixer, un effet choisi dans le flux, puis la vue des bus",
        [this, internalEffect, shot]
        {
            static_cast<void>(view_.showPage("mixer", true));
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            if (mixer == nullptr)
                return check(false, "le Mixer");
            settle();
            if (auto* flux = fluxPanel(); flux != nullptr)
                if (const auto plugin = internalEffect(); plugin.has_value())
                {
                    flux->select(domain::flux::effectNode(*plugin));
                    settle();
                    shot("mixer-flux-effet-choisi");
                    flux->select({});
                }
            mixer->showView(ui::MixerPanel::View::buses);
            settle();
            shot("mixer-bus");
            mixer->showView(ui::MixerPanel::View::flux);
            settle();
        });
    add(
        "Audit : « Mixer », la proposition par les règles",
        [this]
        {
            if (mix_ == nullptr || state_.tracks().empty())
                return note("rien à mixer");
            mix_->start();
        },
        [this]
        {
            return mix_ == nullptr || state_.tracks().empty() || mix_->stage() == ui::MixHost::Stage::ready ||
                   mix_->stage() == ui::MixHost::Stage::failed;
        },
        180000.0);
    add("Audit : la proposition du mixage, capturée, puis refusée",
        [this, shot]
        {
            if (mix_ == nullptr || mix_->stage() != ui::MixHost::Stage::ready)
                return;
            static_cast<void>(view_.showPage("mixer", true));
            settle();
            shot("mixer-proposition");
            mix_->reject();
            settle();
        });
}

} // namespace daw::app
