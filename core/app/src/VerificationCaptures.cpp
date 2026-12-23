// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "BaseSession.h"
#include "DisplayMode.h"
#include "NativeWindow.h"
#include "Verification.h"
#include "daw/domain/commands/AddNote.h"
#include "daw/domain/commands/DirectionCommands.h"
#include "daw/domain/commands/PatternCommands.h"
#include "daw/domain/commands/TrackCommands.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/serialization/Json.h"
#include "daw/ui/DawLookAndFeel.h"
#include "daw/ui/DialogLayout.h"
#include "daw/ui/FrameTicker.h"
#include "daw/ui/Icons.h"
#include "daw/ui/PageWindow.h"
#include "daw/ui/WorkspaceView.h"
#include "daw/ui/model/Gestures.h"
#include "daw/ui/model/RollScale.h"
#include "daw/ui/panels/CanvasPanel.h"
#include "daw/ui/panels/CopilotPanel.h"
#include "daw/ui/panels/MixerPanel.h"
#include "daw/ui/panels/TransportPanel.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace daw::app
{
namespace
{

// The texts of the buttons, labels and lists of a page that do not fit their
// place: what the font of the screen cuts, said with what it needs and what
// it has (the change of font).
void collectCuts(juce::Component& component, std::vector<std::string>& cuts, int buttonMargin)
{
    // Laid out at no size, a control is not on the screen: nothing of it reads.
    if (!component.isShowing() || component.getWidth() <= 0 || component.getHeight() <= 0)
        return;

    auto& look = component.getLookAndFeel();
    const auto said = [&cuts](const juce::String& text, int needs, int has)
    {
        cuts.push_back("« " + text.toStdString() + " » : " + std::to_string(needs) + " px pour " +
                       std::to_string(has));
    };

    // A button that shows an icon keeps its word for its bubble: it does not draw it. The copilot's round
    // buttons say so by their « glyph » property.
    if (auto* button = dynamic_cast<juce::TextButton*>(&component);
        button != nullptr && dynamic_cast<ui::GlyphButton*>(&component) == nullptr &&
        !static_cast<bool>(component.getProperties().getWithDefault("glyph", false)))
    {
        const auto text = button->getButtonText();
        const auto font = look.getTextButtonFont(*button, button->getHeight());
        const auto needs = juce::GlyphArrangement::getStringWidthInt(font, text);
        const auto has = button->getWidth() - 2 * buttonMargin;
        if (text.isNotEmpty() && needs > has)
            said(text, needs, has);
    }
    else if (auto* label = dynamic_cast<juce::Label*>(&component); label != nullptr)
    {
        const auto text = label->getText();
        const auto font = look.getLabelFont(*label);
        const auto needs = juce::GlyphArrangement::getStringWidthInt(font, text);
        const auto has = label->getBorderSize().subtractedFrom(label->getLocalBounds()).getWidth();
        // A label of several lines wraps, it does not cut.
        const auto lines =
            std::max(1, static_cast<int>(label->getHeight() / std::max(1.0f, font.getHeight())));
        if (text.isNotEmpty() && lines == 1 && needs > has && !label->isEditable())
            said(text, needs, has);
    }
    else if (auto* box = dynamic_cast<juce::ComboBox*>(&component); box != nullptr)
    {
        const auto text = box->getText();
        const auto font = look.getComboBoxFont(*box);
        const auto needs = juce::GlyphArrangement::getStringWidthInt(font, text);
        // The arrow takes the right of the box, about its height.
        const auto has = box->getWidth() - box->getHeight() - buttonMargin;
        if (text.isNotEmpty() && needs > has)
            said(text, needs, has);
    }

    for (auto* child : component.getChildren())
        collectCuts(*child, cuts, buttonMargin);
}

} // namespace

std::vector<std::string> Verification::cutTexts(juce::Component& component) const
{
    std::vector<std::string> cuts;
    collectCuts(component, cuts, tokens_.integer("space.sm"));
    return cuts;
}

// --verify-captures: every page and window of the beatmaker photographed, and
// the texts their font cuts. Run before and after a change
// of font, the two folders side by side.
void Verification::buildCaptures()
{
    // First, before the steps below write melodies and lay blocks: the project as it was given.
    addAuditSteps();
    addDirectionSteps();

    // A part of the window as the screen shows it, the windows of glass over it included: a
    // snapshot of the components does not hold a glass the graphics card draws.
    const auto shootScreen = [this](juce::Rectangle<int> area, const char* name)
    {
        auto* peer = window_.getPeer();
        if (peer == nullptr)
            return;
        const auto whole = native::onScreen(*peer, true);
        const auto pixels =
            (area.toFloat() * ui::FrameTicker::screenScale(window_)).getSmallestIntegerContainer();
        const auto file = folder_.getChildFile(name);
        static_cast<void>(file.deleteFile());
        juce::FileOutputStream stream{file};
        if (stream.openedOk() &&
            juce::PNGImageFormat{}.writeImageToStream(
                whole.getClippedImage(pixels.getIntersection(whole.getBounds())), stream))
            report_.add("- capture : `" + file.getFileName() + "`");
    };

    struct Page
    {
        const char* id;
        const char* name;
    };
    static const Page pages[] = {
        {"canvas", "toile"},
        {"channel_rack", "rack"},
        {"mixer", "mixer"},
        {"copilot", "copilote"},
        {"direction", "direction"},
        {"audio", "audio"},
        {"kit", "kit"},
        {"history", "historique"},
        {"about", "a-propos"},
        {"browser", "navigateur"},
        {"plugin_chain", "plugins"},
        {"tracks", "pistes"},
        {"transport", "transport"},
    };

    for (const auto& page : pages)
    {
        add(std::string{"Captures : la page « "} + page.name + " », et ses textes qui tiennent",
            [this, page]
            {
                static_cast<void>(view_.showPage(page.id, true));
                auto* shown = panel(page.id);
                check(shown != nullptr && shown->isShowing(),
                      std::string{"la page "} + page.name + " est ouverte");
                if (shown == nullptr)
                    return;
                const auto image = shown->createComponentSnapshot(shown->getLocalBounds(), true, 2.0f);
                const auto file = folder_.getChildFile(std::string{"police-"} + page.name + ".png");
                static_cast<void>(file.deleteFile());
                juce::FileOutputStream stream{file};
                juce::PNGImageFormat png;
                if (stream.openedOk() && png.writeImageToStream(image, stream))
                    report_.add("- capture : `" + file.getFileName() + "`");

                const auto cuts = cutTexts(*shown);
                for (const auto& cut : cuts)
                    note("texte coupé : " + cut);
                check(cuts.empty(),
                      std::string{"aucun texte coupé dans la page "} + page.name + " (" +
                          std::to_string(cuts.size()) + ")");
            });
    }

    // The mixer opens on its flux; its strips are a view of their own:
    // photographed too, and their texts read.
    add("Captures : le Mixer, vue Tranches, et ses textes qui tiennent",
        [this]
        {
            static_cast<void>(view_.showPage("mixer", true));
            auto* mixer = dynamic_cast<ui::MixerPanel*>(panel("mixer"));
            check(mixer != nullptr && mixer->isShowing(), "le Mixer est ouvert");
            if (mixer == nullptr)
                return;
            mixer->showView(ui::MixerPanel::View::strips);
            const auto image = mixer->createComponentSnapshot(mixer->getLocalBounds(), true, 2.0f);
            const auto file = folder_.getChildFile("police-mixer-tranches.png");
            static_cast<void>(file.deleteFile());
            juce::FileOutputStream stream{file};
            juce::PNGImageFormat png;
            if (stream.openedOk() && png.writeImageToStream(image, stream))
                report_.add("- capture : `" + file.getFileName() + "`");
            const auto cuts = cutTexts(*mixer);
            for (const auto& cut : cuts)
                note("texte coupé : " + cut);
            check(mixer->view() == ui::MixerPanel::View::strips, "la vue Tranches est montrée");
            check(cuts.empty(), "aucun texte coupé dans les Tranches (" + std::to_string(cuts.size()) + ")");
            mixer->showView(ui::MixerPanel::View::flux);
        });

    // A gap between two pages and under the bar (in place of the one line, D2): the
    // pages keep their whole place, side by side, and each leaves half the gap around its island.
    add("Captures : un écart entre deux pages, et sous la barre",
        [this]
        {
            // The pages opened above and left there lie under the browser now that the table
            // widens it, and raise it, rightly: the scene these two steps look at has
            // them closed.
            for (const auto* id : {"direction", "audio", "kit", "about"})
                static_cast<void>(view_.showPage(id, false));
            settle();
            const auto* left = view_.pageWindow("browser");
            const auto* right = view_.pageWindow("canvas");
            const auto* transport = panel("transport");
            if (left == nullptr || right == nullptr || transport == nullptr || !left->isVisible() ||
                !right->isVisible() || left->getRight() != right->getX())
            {
                if (left != nullptr && right != nullptr)
                    note("le Navigateur " + left->getBounds().toString().toStdString() + ", la toile " +
                         right->getBounds().toString().toStdString());
                return check(false, "le Navigateur et la toile côte à côte");
            }
            const auto gap = tokens_.integer("metric.page.gap");
            const auto image = view_.createComponentSnapshot(view_.getLocalBounds(), true, 1.0f);
            const juce::Image::BitmapData pixels{image, juce::Image::BitmapData::readOnly};
            const auto ground = tokens_.colour("color.surface.panel");
            const auto head = tokens_.integer("metric.page.titleHeight");
            const auto in = pixels.getPixelColour(left->getRight() - gap - gap, left->getY() + head / 2);
            const auto between = pixels.getPixelColour(left->getRight(), left->getY() + head / 2);
            check(in == ground, "le titre de la page, sur sa surface");
            check(between != ground, "entre les deux pages, le fond");
            check(left->getY() == transport->getBottom() + gap / 2, "sous la barre, le même écart");
        });

    // A page laid over another is raised, its shadow under it; pages side by side are not.
    // The Mixer over the rack, then closed, then opened again for the steps after.
    add("Captures : le Mixer posé sur le rack est levé, le rack non ; le Mixer fermé, aucune page",
        [this]
        {
            const auto* mixer = view_.pageWindow("mixer");
            const auto* rack = view_.pageWindow("channel_rack");
            if (mixer == nullptr || rack == nullptr || !mixer->isVisible() || !rack->isVisible())
                return check(false, "le Mixer et le rack ouverts");
            check(mixer->getBounds().intersects(rack->getBounds()), "le Mixer est posé sur le rack");
            // Its round corners show the page under it; laid on the ground, a page paints what is behind it.
            check(!mixer->isOpaque() && rack->isOpaque(), "levé, le Mixer n'est plus opaque ; le rack l'est");
            check(mixer->isRaised() && !rack->isRaised(), "le Mixer est levé, le rack non");
            static_cast<void>(view_.showPage("mixer", false));
            settle();
            auto raised = 0;
            for (const auto* id : {"browser", "canvas", "channel_rack", "history", "copilot"})
                if (const auto* page = view_.pageWindow(id); page != nullptr && page->isRaised())
                    ++raised;
            check(raised == 0, "le Mixer fermé, aucune page levée (" + std::to_string(raised) + ")");
            static_cast<void>(view_.showPage("mixer", true));
            settle();
        });

    // The mouse of the machine over the Mixer's window, away from the canvas's: where F1 by the
    // keyboard would open the Mixer's sheet. Said false when no such point is on screen.
    const auto pointerOnMixer = [this]
    {
        const auto* mixer = view_.pageWindow("mixer");
        const auto* canvas = view_.pageWindow("canvas");
        if (mixer == nullptr || canvas == nullptr || !mixer->isVisible())
            return false;
        const auto box = mixer->getBounds();
        for (auto y = box.getY() + 4; y < box.getBottom(); y += 8)
            for (auto x = box.getX() + 4; x < box.getRight(); x += 8)
                if (!canvas->getBounds().contains(x, y) && view_.getLocalBounds().contains(x, y))
                {
                    const auto screen = view_.localPointToGlobal(juce::Point<int>{x, y});
                    juce::Desktop::getInstance().getMainMouseSource().setScreenPosition(screen.toFloat());
                    return true;
                }
        return false;
    };

    // The sheet is opened on the canvas's own window: F1 by the keyboard opens the one of the page
    // window under the mouse, which these steps do not prove, and which on another page would leave
    // the canvas without a sheet.
    add("Captures : F1 sur la toile",
        [this, pointerOnMixer]
        {
            static_cast<void>(view_.showPage("canvas", true));
            auto* window = view_.pageWindow("canvas");
            if (window == nullptr)
                return check(false, "la fenêtre de la toile");
            const auto expected = ui::gestures::of("canvas");
            check(pointerOnMixer(), "la souris est sur la fenêtre du Mixer, pas sur celle de la toile");
            const auto shown = window->toggleGestures(expected);
            check(shown && view_.showsGestures("canvas"), "la feuille des gestes est sur la toile");
            check(window->gestureRows() == expected.size(),
                  "F1 montre les gestes de la toile : " + std::to_string(window->gestureRows()) +
                      " lignes sur " + std::to_string(expected.size()));
            snapshot("police-f1-toile");
            if (shown)
                static_cast<void>(window->toggleGestures(expected));
        });

    // F1 shows every gesture of the page, at any size of the window:
    // as many rows as the page has (the table of docs/gestes.md, the same text by rule 5), at the
    // size the window has and at the smallest it can have; what is taller than the window scrolls.
    add("Captures : F1 sur la toile montre tous ses gestes, à la taille de la fenêtre et à la plus petite",
        [this, pointerOnMixer]
        {
            static_cast<void>(view_.showPage("canvas", true));
            auto* window = view_.pageWindow("canvas");
            if (window == nullptr)
                return check(false, "la fenêtre de la toile");
            const auto expected = ui::gestures::of("canvas").size();
            const auto size = window->getBounds();
            check(pointerOnMixer(), "la souris est sur la fenêtre du Mixer, pas sur celle de la toile");
            check(window->toggleGestures(ui::gestures::of("canvas")) && view_.showsGestures("canvas"),
                  "la feuille des gestes est sur la toile");
            check(window->gestureRows() == expected,
                  "à la taille de la fenêtre : " + std::to_string(window->gestureRows()) + " lignes sur " +
                      std::to_string(expected));
            note("hauteur des lignes " + std::to_string(window->gestureRowsHeight()) + " pour " +
                 std::to_string(window->gestureRoomHeight()) + " de place, fenêtre " +
                 std::to_string(size.getWidth()) + " par " + std::to_string(size.getHeight()));
            snapshot("police-f1-toile-toutes");

            window->setSize(tokens_.integer("metric.page.minWidth"),
                            tokens_.integer("metric.page.minHeight"));
            settle();
            check(window->gestureRows() == expected,
                  "à la plus petite : " + std::to_string(window->gestureRows()) + " lignes sur " +
                      std::to_string(expected));
            check(window->gestureRowsHeight() > window->gestureRoomHeight(),
                  "à la plus petite, les lignes dépassent la place : elles défilent");
            snapshot("police-f1-toile-petite");

            window->setSize(size.getWidth(), size.getHeight());
            settle();
            if (view_.showsGestures("canvas"))
                static_cast<void>(window->toggleGestures(ui::gestures::of("canvas")));
        });

    // F1 holds the keyboard, and the rows taller than the window scroll by the keys too:
    // Page down moves the view, Home brings it back.
    add("Captures : F1 sur la toile défile au clavier : Page bas, puis Début",
        [this, pointerOnMixer]
        {
            static_cast<void>(view_.showPage("canvas", true));
            auto* window = view_.pageWindow("canvas");
            if (window == nullptr)
                return check(false, "la fenêtre de la toile");
            check(pointerOnMixer(), "la souris est sur la fenêtre du Mixer, pas sur celle de la toile");
            if (auto* canvas = panel("canvas"); canvas != nullptr)
                canvas->grabKeyboardFocus();
            const juce::Component::SafePointer<juce::Component> focused{
                juce::Component::getCurrentlyFocusedComponent()};
            check(window->toggleGestures(ui::gestures::of("canvas")) && view_.showsGestures("canvas"),
                  "la feuille des gestes est sur la toile");
            // The scroll bar tells its view by a message of its own: the loop runs to let it through.
            const auto pump = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil(60); };
            pump();
            check(window->gestureRowsHeight() > window->gestureRoomHeight(),
                  "les lignes dépassent la place : de quoi défiler");
            check(window->gestureScrolled() == 0, "la feuille s'ouvre en haut");
            check(handKey(juce::KeyPress{juce::KeyPress::pageDownKey}), "Page bas est prise");
            pump();
            check(window->gestureScrolled() > 0,
                  "Page bas fait défiler : " + std::to_string(window->gestureScrolled()) + " px");
            check(handKey(juce::KeyPress{juce::KeyPress::homeKey}), "Début est prise");
            pump();
            check(window->gestureScrolled() == 0, "Début revient en haut");
            if (view_.showsGestures("canvas"))
                static_cast<void>(window->toggleGestures(ui::gestures::of("canvas")));
            check(focused != nullptr &&
                      juce::Component::getCurrentlyFocusedComponent() == focused.getComponent(),
                  "F1 fermé rend le clavier où il était");
        });

    // The page wheel, open over the canvas, the Mixer lit:
    // run with --theme sombre too, for both themes.
    add("Captures : la roue des pages ouverte, le Mixer éclairé",
        [this, shootScreen]
        {
            static_cast<void>(view_.showPage("canvas", true));
            auto* canvas = panel("canvas");
            if (canvas == nullptr)
                return check(false, "la toile");
            canvas->grabKeyboardFocus();
            handMove(*canvas, canvas->getLocalBounds().getCentre());
            const auto held = std::make_shared<bool>(true);
            view_.setTabDownForTest([held] { return *held; });
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::tabKey}));
            auto& radial = view_.radial();
            check(radial.isOpen(), "la roue est ouverte");
            handMove(view_, radial.sectorCentre(2));
            radial.repaint();
            snapshot("police-roue");
            settle();
            shootScreen(window_.getLocalArea(&radial,
                                             juce::Rectangle<int>{}
                                                 .withCentre(radial.centre())
                                                 .expanded(tokens_.integer("metric.radial.radius") * 3 / 2)),
                        "roue-verre.png");
            *held = false;
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            check(!radial.isOpen(), "Échap la ferme");
        });

    const auto screenScale = []
    {
        const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
        return display != nullptr ? display->scale : 1.0;
    };
    // A picture of the canvas, written to the folder and said in the report.
    const auto shoot = [this](juce::Component& view, const char* name, float scale = 2.0f)
    {
        const auto image = view.createComponentSnapshot(view.getLocalBounds(), true, scale);
        const auto file = folder_.getChildFile(name);
        static_cast<void>(file.deleteFile());
        juce::FileOutputStream stream{file};
        juce::PNGImageFormat png;
        if (stream.openedOk() && png.writeImageToStream(image, stream))
            report_.add("- capture : `" + file.getFileName() + "`");
    };

    // The edges of the window on the screen.
    // Read on the screen, what Windows draws included, maximised and
    // not, in the fluid display and the light one: the outermost column on each side and the
    // outermost row at the top and at the bottom are what the window paints there (not maximised,
    // a floating page may reach an edge).
    add("Captures : les bords de la fenêtre à l'écran, agrandie ou non, en affichage fluide et léger",
        [this, screenScale]
        {
            if (window_.getPeer() == nullptr)
                return check(false, "la fenêtre est à l'écran");
            const auto before = window_.getBounds();
            const auto wasFull = window_.isFullScreen();
            const auto wasLight = ui::FrameTicker::pace() == ui::FrameTicker::Pace::light;
            const auto ground = tokens_.colour("color.surface.base");
            const auto* screen = juce::Desktop::getInstance().getDisplays().getDisplayForRect(before);
            const auto room = screen != nullptr ? screen->userArea : before;
            // Past the corners, where a resizer of the system may sit.
            const auto corner = tokens_.integer("space.lg");
            // Its waits run the messages: the list's own timer held, a step must not start inside this one
            // (three steps did, the screen slow to show a size, and the next fifteen checks fell).
            const auto tick = getTimerInterval();
            stopTimer();
            for (const auto light : {false, true})
            {
                display::apply(light);
                for (const auto full : {true, false})
                {
                    window_.setFullScreen(full);
                    if (!full)
                        window_.centreWithSize(room.getWidth() * 3 / 4, room.getHeight() * 3 / 4);
                    settle();
                    // Painted, then composed by Windows.
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(500);
                    const std::string where =
                        std::string{light ? "léger" : "fluide"} + ", " + (full ? "agrandie" : "non agrandie");
                    juce::Image image;
                    juce::Image painted;
                    int left = 0;
                    int right = 0;
                    int top = 0;
                    int bottom = 0;
                    // In the light display, the screen can still show the old size a while after the resize
                    // (two passes in six): read it again until it shows the paint, two seconds at most.
                    for (auto tries = 0; tries < 8; ++tries)
                    {
                        if (tries > 0)
                            juce::MessageManager::getInstance()->runDispatchLoopUntil(250);
                        auto* peer = window_.getPeer();
                        image = peer != nullptr ? native::onScreen(*peer) : juce::Image{};
                        // What the window paints, at the screen's scale: on the screen, a pixel of Windows'
                        // frame differs from it.
                        painted = window_.createComponentSnapshot(
                            window_.getLocalBounds(), true, static_cast<float>(screenScale()));
                        if (!image.isValid() || image.getWidth() <= 2 * corner ||
                            image.getHeight() <= 2 * corner || painted.getBounds() != image.getBounds())
                            continue;
                        const juce::Image::BitmapData pixels{image, juce::Image::BitmapData::readOnly};
                        const juce::Image::BitmapData own{painted, juce::Image::BitmapData::readOnly};
                        const auto width = image.getWidth();
                        const auto height = image.getHeight();
                        // Off when no painted pixel around it matches: at 150 %, the screen and the picture
                        // round what an edge cuts a pixel apart, but a line of Windows matches none of them.
                        const auto off = [&](int x, int y)
                        {
                            const auto c = pixels.getPixelColour(x, y);
                            for (auto dy = -1; dy <= 1; ++dy)
                                for (auto dx = -1; dx <= 1; ++dx)
                                {
                                    if (!painted.getBounds().contains(x + dx, y + dy))
                                        continue;
                                    const auto p = own.getPixelColour(x + dx, y + dy);
                                    if (std::abs(c.getRed() - p.getRed()) <= 3 &&
                                        std::abs(c.getGreen() - p.getGreen()) <= 3 &&
                                        std::abs(c.getBlue() - p.getBlue()) <= 3)
                                        return false;
                                }
                            return true;
                        };
                        left = right = top = bottom = 0;
                        for (auto y = corner; y < height - corner; ++y)
                        {
                            left += off(0, y) ? 1 : 0;
                            right += off(width - 1, y) ? 1 : 0;
                        }
                        for (auto x = corner; x < width - corner; ++x)
                        {
                            top += off(x, 0) ? 1 : 0;
                            bottom += off(x, height - 1) ? 1 : 0;
                        }
                        if (left + right + top + bottom == 0)
                            break;
                    }
                    if (!image.isValid() || image.getWidth() <= 2 * corner || image.getHeight() <= 2 * corner)
                    {
                        check(false, where + " : la fenêtre lue sur l'écran");
                        continue;
                    }
                    if (painted.getBounds() != image.getBounds())
                    {
                        check(false, where + " : la fenêtre peinte a la taille de celle de l'écran");
                        continue;
                    }
                    const juce::Image::BitmapData pixels{image, juce::Image::BitmapData::readOnly};
                    const auto width = image.getWidth();
                    const auto height = image.getHeight();
                    const auto said = [&pixels](int x, int y)
                    { return pixels.getPixelColour(x, y).toDisplayString(false).toStdString(); };
                    note(where + " : le bord gauche #" + said(0, height / 2) + ", droit #" +
                         said(width - 1, height / 2) + ", haut #" + said(width / 2, 0) + ", bas #" +
                         said(width / 2, height - 1) + ", le fond #" +
                         ground.toDisplayString(false).toStdString());
                    const auto clean = left == 0 && right == 0 && top == 0 && bottom == 0;
                    check(clean,
                          where + " : les quatre bords montrent ce que la fenêtre peint (" +
                              std::to_string(left) + " pixels autres à gauche, " + std::to_string(right) +
                              " à droite, " + std::to_string(top) + " en haut, " + std::to_string(bottom) +
                              " en bas)");
                    const auto write = [this](const juce::Image& picture, const std::string& name)
                    {
                        const auto file = folder_.getChildFile(name);
                        static_cast<void>(file.deleteFile());
                        juce::FileOutputStream stream{file};
                        juce::PNGImageFormat png;
                        if (stream.openedOk() && png.writeImageToStream(picture, stream))
                            report_.add("- capture : `" + file.getFileName() + "`");
                    };
                    const std::string named =
                        std::string{light ? "leger-" : "fluide-"} + (full ? "agrandie" : "non-agrandie");
                    if (light || !clean)
                        write(image, "bords-" + named + ".png");
                    if (!clean) // what it was compared with
                        write(painted, "bords-" + named + "-peinte.png");
                }
            }
            display::apply(wasLight);
            window_.setFullScreen(wasFull);
            if (!wasFull)
                window_.setSize(before.getWidth(), before.getHeight());
            settle();
            startTimer(tick);
        });

    // The three departures of an empty canvas.
    // One sentence above them, air between
    // them, nothing else written, at the size of a full screen and in the narrowest
    // window. Read on a picture of the canvas: inside their card, away from the sentence and
    // the buttons, the card's colour only; beside the card, each row of one colour. Once they
    // are gone, the hint is back.
    add("Captures : les départs, une phrase au-dessus, de l'air entre eux, rien d'autre écrit",
        [this, shoot, screenScale]
        {
            static_cast<void>(view_.showPage("canvas", true));
            auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (view == nullptr || frontDoor_ == nullptr)
                return check(false, "la toile et la porte d'entrée");
            // The departures are offered to a project with no music only (the demonstration's pass).
            if (!state_.arrangement().empty() || !state_.audioClips().empty())
                return note("le projet n'est pas vide : pas de départs à montrer");
            const auto before = window_.getBounds();
            const auto gap = tokens_.integer("space.md");
            const auto row = tokens_.integer("metric.history.rowHeight");
            const auto card = tokens_.colour("color.surface.panel");
            // A pixel of text differs from its ground by far more than the rounding of a fill.
            const auto alike = [](juce::Colour a, juce::Colour b)
            {
                return std::abs(a.getRed() - b.getRed()) <= 2 && std::abs(a.getGreen() - b.getGreen()) <= 2 &&
                       std::abs(a.getBlue() - b.getBlue()) <= 2;
            };
            const auto picture = [view]
            { return view->createComponentSnapshot(view->getLocalBounds(), true, 1.0f); };
            // The pixels of a box that are not `ground` (or, without one, not their row's first).
            const auto stray = [&alike](const juce::Image& image,
                                        juce::Rectangle<int> box,
                                        std::optional<juce::Colour> ground,
                                        const std::vector<juce::Rectangle<int>>& skipped)
            {
                const juce::Image::BitmapData pixels{image, juce::Image::BitmapData::readOnly};
                box = box.getIntersection(image.getBounds());
                int count = 0;
                for (auto y = box.getY(); y < box.getBottom(); ++y)
                {
                    const auto first = ground.value_or(pixels.getPixelColour(box.getX(), y));
                    for (auto x = box.getX(); x < box.getRight(); ++x)
                    {
                        const auto skip = std::any_of(skipped.begin(),
                                                      skipped.end(),
                                                      [x, y](const auto& r) { return r.contains(x, y); });
                        if (!skip && !alike(pixels.getPixelColour(x, y), first))
                            ++count;
                    }
                }
                return count;
            };

            const auto scale = screenScale();
            struct Size
            {
                int width;
                int height;
                const char* name;
            };
            const Size sizes[] = {
                {juce::roundToInt(1920.0 / scale), juce::roundToInt(1078.0 / scale), "1920"},
                {tokens_.integer("window.minimum.width"),
                 tokens_.integer("window.minimum.height"),
                 "etroite"},
            };
            frontDoor_->offerDepartures(true);
            for (const auto& size : sizes)
            {
                window_.setSize(size.width, size.height);
                settle();
                const std::string where = std::string{"fenêtre "} + std::to_string(window_.getWidth()) +
                                          " × " + std::to_string(window_.getHeight());
                check(view->departuresShown(), where + " : les départs sont offerts");
                check(!view->scrollBarsShown(), where + " : aucune barre de défilement sur la toile vide");
                std::vector<juce::Rectangle<int>> buttons;
                for (std::size_t which = 0; which < view->departureCount(); ++which)
                {
                    auto& button = view->departureButton(which);
                    check(button.isShowing(),
                          where + " : « " + button.getButtonText().toStdString() + " » est à l'écran");
                    check(view->getLocalBounds().contains(button.getBounds()),
                          where + " : « " + button.getButtonText().toStdString() +
                              " » entier dans la toile (bas à " + std::to_string(button.getBottom()) +
                              ", la toile " + std::to_string(view->getHeight()) + ")");
                    buttons.push_back(button.getBounds());
                }
                // Top to bottom: « Ton premier beat » is laid first.
                std::sort(buttons.begin(),
                          buttons.end(),
                          [](const auto& a, const auto& b) { return a.getY() < b.getY(); });
                // The card's air: space.md, space.xs on a canvas too short for one column, where the buttons
                // fold on two and the drop sentence is silent.
                const auto folded = view->departuresFolded();
                const auto air = view->departuresGap();
                auto first = buttons[0]; // the top row, two buttons wide when folded
                for (const auto& button : buttons)
                    if (button.getY() == first.getY())
                        first = first.getUnion(button);
                const auto sentence = first.withHeight(row).translated(0, -air - row);
                const auto title = folded ? sentence : sentence.translated(0, -row); //
                auto apart = !sentence.intersects(buttons[0]);
                for (std::size_t one = 0; one < buttons.size(); ++one)
                    for (auto other = one + 1; other < buttons.size(); ++other)
                    {
                        const auto& a = buttons[one];
                        const auto& b = buttons[other];
                        const auto across = std::max(b.getX() - a.getRight(), a.getX() - b.getRight());
                        const auto down = std::max(b.getY() - a.getBottom(), a.getY() - b.getBottom());
                        apart = apart && std::max(across, down) >= air;
                    }
                check(apart,
                      where + " : la phrase et les boutons ne se recoupent pas, " + std::to_string(air) +
                          " px au moins entre eux" + (folded ? " (sur deux colonnes)" : ""));

                const auto image = picture();
                auto area = title;
                for (const auto& button : buttons)
                    area = area.getUnion(button);
                auto skipped = buttons;
                skipped.push_back(sentence);
                skipped.push_back(title); // « Nouveau projet… »
                // The sentence of « Fais-moi un beat », beside its button.
                auto& beat = view->beatField();
                const auto field = beat.getBounds();
                check(beat.isShowing() && view->getLocalBounds().contains(field) &&
                          juce::GlyphArrangement::getStringWidthInt(beat.getFont(),
                                                                    beat.getTextToShowWhenEmpty()) <=
                              field.getWidth() - 2 * beat.getLeftIndent(),
                      where + " : la case de la phrase, entière, son exemple pas coupé");
                skipped.push_back(field);
                // Half the air: « Ouvrir un projet… » starts one air under the last row.
                const auto inside = stray(image, area.expanded(air / 2), card, skipped);
                // Past the card's hairline, drawn astride its edge.
                const auto outside = area.expanded(gap + 2 * tokens_.integer("stroke.hairline"));
                const auto beside = 2 * gap;
                const auto left =
                    stray(image, outside.withWidth(beside).translated(-beside, 0), std::nullopt, {});
                const auto right =
                    stray(image, outside.withX(outside.getRight()).withWidth(beside), std::nullopt, {});
                check(inside == 0,
                      where + " : rien d'autre écrit dans la carte des départs (" + std::to_string(inside) +
                          " pixels d'une autre couleur)");
                check(left == 0 && right == 0,
                      where + " : rien d'écrit à côté de la carte (" + std::to_string(left) + " à gauche, " +
                          std::to_string(right) + " à droite)");
                shoot(window_,
                      (std::string{"departs-"} + size.name + ".png").c_str(),
                      static_cast<float>(scale));
            }

            frontDoor_->offerDepartures(false);
            settle();
            const auto centre = view->getLocalBounds().withSizeKeepingCentre(view->getWidth() / 2, row);
            check(!view->departuresShown() && stray(picture(), centre, std::nullopt, {}) > 0,
                  "les départs partis, l'indication de la toile vide revient");
            window_.setSize(before.getWidth(), before.getHeight());
            settle();
        });

    // The piano roll unfolded on a melody: long and short
    // notes, soft and loud, one picked, a bass in the same pattern as its
    // ghosts. The picture every change of how notes are drawn is judged on,
    // before and after, in both themes.
    struct RollIds
    {
        domain::PlacementId placement{};
        domain::TrackId lead{};
        domain::TrackId bass{};
        std::size_t depth{0};
        std::size_t armed{0}; // the depth with the reference put in, the menu about to open
        std::string before;
    };
    auto rollIds = std::make_shared<RollIds>();

    add("Captures : le piano-roll déplié, une mélodie, une note choisie, la basse en fantôme",
        [this, rollIds, shoot]
        {
            const auto lead = domain::TrackId::generate();
            const auto bass = domain::TrackId::generate();
            const auto pattern = domain::PatternId::generate();
            const auto leadRow = domain::ClipId::generate();
            const auto bassRow = domain::ClipId::generate();
            const auto placement = domain::PlacementId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(lead, "Lead", 0.0));
            commands.push_back(std::make_unique<domain::AddTrack>(bass, "Basse", 0.0));
            commands.push_back(std::make_unique<domain::CreatePattern>(pattern, "Mélodie", 8.0));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(pattern, leadRow, lead));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(pattern, bassRow, bass));
            const auto note = [](int pitch, double start, double length, int velocity)
            {
                domain::Note made{};
                made.id = domain::NoteId::generate();
                made.pitch = pitch;
                made.startBeats = start;
                made.lengthBeats = length;
                made.velocity = velocity;
                return made;
            };
            const struct
            {
                int pitch;
                double start;
                double length;
                int velocity;
            } melody[] = {{72, 0.0, 1.0, 110},
                          {74, 1.0, 0.5, 70},
                          {76, 1.5, 0.5, 90},
                          {77, 2.0, 1.5, 120},
                          {76, 3.5, 0.5, 50},
                          {74, 4.0, 1.0, 100},
                          {72, 5.0, 0.25, 40},
                          {71, 5.25, 0.75, 80},
                          {72, 6.0, 2.0, 127}};
            for (const auto& each : melody)
                commands.push_back(std::make_unique<domain::AddNote>(
                    leadRow, note(each.pitch, each.start, each.length, each.velocity)));
            for (const auto& [pitch, start] :
                 std::vector<std::pair<int, double>>{{69, 0.0}, {65, 2.0}, {67, 4.0}, {72, 6.0}})
                commands.push_back(std::make_unique<domain::AddNote>(bassRow, note(pitch, start, 2.0, 100)));
            double end = 0.0;
            for (const auto& laid : state_.arrangement())
                if (const auto* found = state_.findPattern(laid.patternId); found != nullptr)
                    end = std::max(end, laid.startBeats + found->lengthBeats);
            commands.push_back(
                std::make_unique<domain::PlacePattern>(placement, pattern, std::ceil(end / 4.0) * 4.0 + 4.0));
            domain::GroupOptions group{};
            group.label = "captures : une mélodie";
            check(bus_.executeGroup(std::move(commands), group).ok(), "une mélodie et sa basse, posées");

            static_cast<void>(view_.showPage("canvas", true));
            auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (view == nullptr)
                return check(false, "la toile");
            settle();
            view->frameBlock(placement);
            settle();
            rollIds->placement = placement;
            rollIds->lead = lead;
            rollIds->bass = bass;
            check(writePoint(*view, placement, lead, 1.0, 74).has_value() && view->rollOpen(),
                  "le piano-roll du Lead est déplié");
            // The note of 1,5 temps, picked by a click on its middle.
            if (const auto at = noteInSight(*view, placement, lead, 2.75, 77); at.has_value())
                click(*view, *at);
            settle();
            shoot(*view, "police-piano-roll.png");

            // The keyboard's two states: a black key
            // under the pointer, named whole, then the same key held, in the
            // accent and in its own short shape. Both on a black key: it is the
            // narrow one, where a name and a fill can run onto the white beside it.
            const auto black = view->rollKey(73);
            check(black.has_value(), "do#5 est à l'écran");
            if (black.has_value())
            {
                handMove(*view, *black);
                settle();
                shoot(*view, "police-piano-roll-survol.png");
                handMove(*view, *black, juce::ModifierKeys{juce::ModifierKeys::leftButtonModifier});
                settle();
                shoot(*view, "police-piano-roll-touche.png");
                handMove(*view, *black);
            }

            // The scale lit: ré mineur, the rows out of
            // it darkened, its tonic filleted, its keys pointed. Put back after.
            const auto before = view->scaleChoice();
            ui::rollScale::Choice minor;
            minor.kind = ui::rollScale::Choice::Kind::custom;
            minor.key = domain::generation::Key{2, domain::generation::Mode::minor};
            view->chooseScale(minor);
            // The pointer off the keyboard: no key is named on this picture.
            handMove(*view, {1, 1});
            settle();
            shoot(*view, "police-piano-roll-gamme.png");
            view->chooseScale(before);
        });

    // The grid of the unfolded roll measured on its picture.
    // On rows white and black, in ré mineur and
    // out of it, the luma a line takes from its ground: the steps alike on every row and faint,
    // the beats above them, the bars above the beats, the notes above every line.
    add("Captures : la grille du piano-roll mesurée : un pas pareil sur chaque rangée, sous le temps et la "
        "mesure",
        [this, rollIds, shoot]
        {
            auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (view == nullptr || !view->rollOpen())
                return check(false, "le piano-roll du Lead est déplié");
            // The lead's ré from 4 to 5, and its row past it, brought into sight: the roll keeps
            // the scroll the steps before left, which showed the rows above it only.
            static_cast<void>(noteInSight(*view, rollIds->placement, rollIds->lead, 4.125, 74));
            static_cast<void>(noteInSight(*view, rollIds->placement, rollIds->lead, 6.125, 74));
            const auto before = view->scaleChoice();
            ui::rollScale::Choice minor;
            minor.kind = ui::rollScale::Choice::Kind::custom;
            minor.key = domain::generation::Key{2, domain::generation::Mode::minor};
            view->chooseScale(minor);
            // The measured ré must be on the screen, whatever the layout gave the roll.
            static_cast<void>(noteInSight(*view, rollIds->placement, rollIds->lead, 4.25, 74));
            handMove(*view, {1, 1});
            settle();
            const auto image = view->createComponentSnapshot(view->getLocalBounds(), true, 1.0f);
            const juce::Image::BitmapData pixels{image, juce::Image::BitmapData::readOnly};
            const auto luma = [&pixels](juce::Point<int> at)
            {
                const auto c = pixels.getPixelColour(at.x, at.y);
                return 0.2126 * c.getRed() + 0.7152 * c.getGreen() + 0.0722 * c.getBlue();
            };
            // A point of the lead's roll at `beats` of the pattern, when it is on the screen.
            const auto at = [&](double beats, int pitch) -> std::optional<juce::Point<int>>
            {
                // notePointIn answers the middle of the step that starts at `beats`.
                const auto point = view->notePointIn(rollIds->placement, rollIds->lead, beats - 0.125, pitch);
                if (!point.has_value() || !view->timelineArea().contains(*point) ||
                    !image.getBounds().contains(point->translated(-1, 0)) ||
                    !image.getBounds().contains(point->translated(1, 0)))
                    return std::nullopt;
                return point;
            };
            // What the line at `beats` takes from the middle of the step after it, on its row.
            const auto contrast = [&](double beats, int pitch) -> std::optional<double>
            {
                const auto line = at(beats, pitch);
                const auto ground = at(beats + 0.125, pitch);
                if (!line.has_value() || !ground.has_value())
                    return std::nullopt;
                double most = 0.0;
                for (auto dx = -1; dx <= 1; ++dx)
                    most = std::max(most, std::abs(luma(line->translated(dx, 0)) - luma(*ground)));
                return most;
            };
            struct Range
            {
                double low{1e9};
                double high{-1.0};
                void add(double value)
                {
                    low = std::min(low, value);
                    high = std::max(high, value);
                }
                [[nodiscard]] bool any() const { return high >= 0.0; }
            };
            Range step;
            Range beat;
            Range bar;
            bool white = false;
            bool black = false;
            // Rows the lead and the bass's ghosts leave empty: sol and la in the scale, fa#, sol#
            // and do# out of it, sib in it, si out of it.
            for (const auto pitch : {79, 81, 78, 80, 73, 75, 70, 83})
            {
                const auto shown = contrast(4.0, pitch);
                if (!shown.has_value())
                    continue;
                const auto key = pitch % 12;
                const auto isBlack = key == 1 || key == 3 || key == 6 || key == 8 || key == 10;
                black = black || isBlack;
                white = white || !isBlack;
                bar.add(*shown); // the second bar of the pattern
                for (const auto beats : {1.0, 2.0, 3.0, 5.0})
                    if (const auto value = contrast(beats, pitch); value.has_value())
                        beat.add(*value);
                for (const auto beats : {4.25, 4.5, 4.75, 6.25})
                    if (const auto value = contrast(beats, pitch); value.has_value())
                        step.add(*value);
            }
            // A note of the lead (ré, from 4 to 5) against its row, past it, by the channel that
            // differs most: its colour is its channel's, drawn from an identifier new at each pass,
            // and a yellow one on a white row reads by its hue more than its luma. A grey line takes as
            // much on each channel as in luma. Both in the middle of a step, past the note's name: at
            // 4.25 the probe fell on « ré5 », black against a dark row (7 to 31).
            const auto onNote = at(4.625, 74);
            const auto offNote = at(5.625, 74);
            const auto colourApart = [&pixels](juce::Point<int> a, juce::Point<int> b)
            {
                const auto x = pixels.getPixelColour(a.x, a.y);
                const auto y = pixels.getPixelColour(b.x, b.y);
                return static_cast<double>(std::max({std::abs(x.getRed() - y.getRed()),
                                                     std::abs(x.getGreen() - y.getGreen()),
                                                     std::abs(x.getBlue() - y.getBlue())}));
            };
            const auto noteContrast =
                onNote.has_value() && offNote.has_value() ? colourApart(*onNote, *offNote) : -1.0;
            const auto said = [](double value) { return juce::String(value, 1).toStdString(); };
            note("contraste en luma (0 à 255) : pas " + said(step.low) + " à " + said(step.high) +
                 ", temps " + said(beat.low) + " à " + said(beat.high) + ", mesure " + said(bar.low) + " à " +
                 said(bar.high) + ", note par sa couleur " + said(noteContrast));
            check(white && black && step.any() && beat.any() && bar.any() && noteContrast >= 0.0,
                  "des rangées blanches et noires vides, et une note, à l'écran");
            check(step.high - step.low <= 3.0, "un pas se lit pareil sur chaque rangée, sans pointillés");
            check(step.high <= 10.0, "les pas s'effacent");
            check(beat.low >= step.high + 6.0, "les temps se lisent au-dessus des pas");
            check(bar.low >= beat.high + 6.0, "les mesures se lisent au-dessus des temps");
            // Not above the bars: a note's colour is its channel's, drawn from its identifier, and a
            // yellow one on a white row takes less luma than a bar line, read by its colour.
            check(noteContrast >= beat.high + 6.0, "les notes se lisent au-dessus des temps et des pas");
            // The line along each do, in do majeur, for the choice of its weight.
            ui::rollScale::Choice major;
            major.kind = ui::rollScale::Choice::Kind::custom;
            major.key = domain::generation::Key{0, domain::generation::Mode::major};
            view->chooseScale(major);
            settle();
            shoot(*view, "grille-do-majeur.png");
            view->chooseScale(before);
            settle();
        });

    // The roll measured at the size of a
    // full screen, 1920 × 1078 at the screen's scale, unfolded on the Toile
    // page, maximised, and in the big window. The table every
    // change of the roll's room is judged on, and a picture of each, set beside
    // FL's. Each measure has a step of its own:
    // the canvas paints a resized roll on the next message, not at once.
    const auto measureBefore = std::make_shared<juce::Rectangle<int>>();
    const auto measureResized = std::make_shared<double>(0.0);
    // The roll's parts in a table, in logical pixels and on the screen, as a capture is
    // measured; `page` is where « au-dessus » counts from; `fewest`, the rows
    // it must show at least (0: none asked).
    const auto measureRoll = [this, screenScale](ui::CanvasPanel& canvas,
                                                 juce::Component& page,
                                                 juce::Component& whole,
                                                 const char* where,
                                                 int fewest)
    {
        const auto parts = canvas.rollParts();
        check(parts.has_value(), std::string{where} + " : le roll est à l'écran");
        if (!parts.has_value())
            return;
        const auto scale = screenScale();
        const auto both = [scale](double logical)
        { return juce::String(logical, 1) + " | " + juce::String(juce::roundToInt(logical * scale)); };
        const auto line = [this](const char* text, const juce::String& values)
        { report_.add("| " + juce::String::fromUTF8(text) + " | " + values + " |"); };
        const auto in = [&](juce::Rectangle<int> area) { return page.getLocalArea(&canvas, area); };
        const auto rows = in(parts->rows);
        const auto below = parts->velocity.isEmpty() ? rows : in(parts->velocity);
        const auto shown = rows.getHeight() / parts->row;
        const auto pitches = canvas.rollPitches();
        report_.add({});
        report_.add("| " + juce::String::fromUTF8(where) + " (" + juce::String(page.getWidth()) + " x " +
                    juce::String(page.getHeight()) + juce::String::fromUTF8(") | unités | px à l'écran |"));
        report_.add("|---|---|---|");
        line("rangées visibles",
             juce::String(shown, 1) + " | " +
                 (pitches.has_value() ? juce::String(pitches->first) + "-" + juce::String(pitches->second)
                                      : juce::String{}));
        line("octaves visibles", juce::String(shown / 12.0, 2) + " | ");
        line("une rangée", both(parts->row));
        line("le clavier", both(parts->keys.getWidth()));
        line("la colonne à gauche du clavier", both(parts->column.getWidth() - parts->keys.getWidth()));
        line("au-dessus des rangées, du haut de la page", both(rows.getY()));
        line("le haut des rangées, dans la fenêtre", both(whole.getLocalArea(&canvas, parts->rows).getY()));
        line("la vélocité", both(parts->velocity.getHeight()));
        line("sous les rangées et la vélocité", both(page.getHeight() - below.getBottom()));
        report_.add({});
        if (fewest > 0)
            check(shown >= fewest,
                  std::string{where} + " : " + std::to_string(fewest) + " rangées au moins, " +
                      juce::String(shown, 1).toStdString() + " vues");
    };
    add(
        "Captures : la fenêtre à 1280 x 719, la page Toile agrandie",
        [this, measureBefore, measureResized]
        {
            auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            auto* page = view_.pageWindow("canvas");
            if (view == nullptr || !view->rollOpen() || page == nullptr || !page->onMaximise)
                return check(false, "le piano-roll du Lead est déplié, sur sa page");
            *measureBefore = window_.getBounds();
            // The window keeps its place (the pictures are drawn off the screen, nothing is clicked).
            // A full screen in units, 1920 by 1078 at 150 %, whatever the machine's scale:
            // at 100 % the same pixels hold half as many units again, and the rows prove nothing.
            constexpr int laptopWidth = 1280; // 1920 px at 150 %
            constexpr int laptopHeight = 719; // 1078 px at 150 %
            window_.setSize(laptopWidth, laptopHeight);
            // The page's own « □ », as a maximised Toile fills the window under the transport.
            page->onMaximise();
            settle();
            *measureResized = juce::Time::getMillisecondCounterHiRes();
        },
        // A second for the canvas to paint the roll at its new height (on the fluid pace
        // it glides there): a picture taken at once showed the rows of the small page.
        [measureResized] { return juce::Time::getMillisecondCounterHiRes() - *measureResized > 1000.0; },
        3000.0);

    add("Captures : la mesure du piano-roll déplié sur la page Toile, puis la grande fenêtre ouverte",
        [this, measureRoll, shoot, screenScale]
        {
            auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (view == nullptr || rollWindows_ == nullptr)
                return check(false, "la toile et la grande fenêtre sont là");
            // From the top of its frame, where « Toile » is written.
            juce::Component* frame = view_.pageWindow("canvas");
            if (frame == nullptr)
                frame = view;
            // Three octaves at least, the bass's strip above the roll: FL shows 3,15.
            measureRoll(*view, *frame, window_, "le roll déplié, la page Toile", 36);
            // At the screen's scale.
            shoot(window_, "mesure-piano-roll-page.png", static_cast<float>(screenScale()));
            // F7's way.
            static_cast<void>(rollWindows_->toggle());
            settle();
        });

    add(
        "Captures : la mesure du piano-roll dans la grande fenêtre, puis rattaché",
        [this, measureRoll, shoot, screenScale]
        {
            auto* big = rollWindows_ != nullptr ? rollWindows_->canvas() : nullptr;
            auto* bigFrame = rollWindows_ != nullptr ? rollWindows_->window() : nullptr;
            check(big != nullptr && bigFrame != nullptr, "la grande fenêtre est ouverte");
            if (big == nullptr || bigFrame == nullptr)
                return;
            measureRoll(*big, *bigFrame, *bigFrame, "le roll dans la grande fenêtre", 0);
            shoot(*bigFrame, "mesure-piano-roll-fenetre.png", static_cast<float>(screenScale()));
            // Attached on the next message (RollWindows::attach), as F7 does.
            static_cast<void>(rollWindows_->toggle());
        },
        [this] { return rollWindows_ == nullptr || !rollWindows_->detached(); },
        3000.0);

    add("Captures : la mesure faite, le roll rattaché, la page et la fenêtre rendues",
        [this, measureBefore]
        {
            auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            settle();
            check(rollWindows_ != nullptr && !rollWindows_->detached() && view != nullptr && view->rollOpen(),
                  "le roll est rattaché, déplié dans sa bande");
            if (auto* page = view_.pageWindow("canvas"); page != nullptr && page->onMaximise)
                page->onMaximise();
            if (!measureBefore->isEmpty())
                window_.setSize(measureBefore->getWidth(), measureBefore->getHeight());
            settle();
        });

    // The roll of the second channel: « Pad », a third
    // channel outside the pattern, is offered by the roll's « Canal » menu;
    // the chevron after the channel's name opens « Canal », the bass is chosen, and
    // the picture shows its roll, the bar, and the lead in outline. What these steps
    // make is taken back, and the project compared to what it was.
    const auto canvasOf = [this] { return dynamic_cast<ui::CanvasPanel*>(panel("canvas")); };
    add(
        "Captures : le chevron du nom du canal ouvre le menu « Canal » du piano-roll",
        [this, canvasOf, rollIds]
        {
            auto* view = canvasOf();
            if (view == nullptr || !view->rollOpen())
                return check(false, "le piano-roll est déplié");
            rollIds->depth = bus_.undoDepth();
            rollIds->before = domain::json::write(state_.toValue());
            static_cast<void>(
                bus_.execute(std::make_unique<domain::AddTrack>(domain::TrackId::generate(), "Pad", 0.0)));
            settle();
            const auto chevron = view->channelButtonBounds();
            check(chevron.has_value() && !chevron->isEmpty(), "le chevron est à l'écran");
            if (chevron.has_value())
            {
                parkPointer();
                handClick(*view, chevron->getCentre());
            }
        },
        [] { return juce::Component::getCurrentlyModalComponent() != nullptr; });

    add(
        "Captures : « Basse » choisie au menu : le roll passe à la basse, le Lead en contour",
        [this, canvasOf, rollIds]
        {
            auto* view = canvasOf();
            if (view == nullptr)
                return check(false, "la toile");
            const auto channels = view->rollChannels();
            const auto found = std::find(channels.begin(), channels.end(), rollIds->bass);
            check(found != channels.end(), "la basse est au menu");
            if (const auto* bass = state_.findTrack(rollIds->bass);
                found != channels.end() && bass != nullptr)
                chooseMenuItem(juce::String::fromUTF8(bass->name.c_str()));
        },
        [canvasOf, rollIds]
        {
            auto* view = canvasOf();
            return view != nullptr && view->rollTrack() == rollIds->bass;
        });

    add("Captures : le piano-roll de la basse : ses quatre notes et la barre à l'écran, aucune bande « "
        "Ajouter un "
        "canal » sur le roll",
        [this, canvasOf, rollIds, shoot]
        {
            auto* view = canvasOf();
            if (view == nullptr)
                return check(false, "la toile");
            settle();
            // The four notes of the bass, in the canvas, with no scrolling (with the
            // line's top framed, the roll of the second channel was pushed out of the
            // canvas and only one was left).
            for (const auto pitch : {65, 67, 69, 72})
                check(view->rollKey(pitch).has_value(),
                      "la touche " + std::to_string(pitch) + " du roll de la basse est à l'écran");
            // « Pad » is outside the pattern: the roll's « Canal » menu offers it, no band does.
            check(!view->addBandIn(rollIds->placement).has_value(),
                  "aucune bande « Ajouter un canal » sur le roll");
            const auto chevron = view->channelButtonBounds();
            const auto gamme = view->scaleButtonBounds();
            check(chevron.has_value() && !chevron->isEmpty() && view->getLocalBounds().contains(*chevron) &&
                      gamme.has_value() && !gamme->isEmpty(),
                  "la barre du roll n'est pas vide, elle est à l'écran");
            shoot(*view, "police-piano-roll-canal.png");
        });

    // The Direction has the sections of a reference: the question « Arranger comme la
    // référence » is shown in the same row as the roll's bar, and cedes its place to
    // it: the bar is there, not empty, not over the tools, and a
    // click on it opens its menu, it does not start an arrangement.
    add(
        "Captures : des sections de référence dans la Direction : la barre est là, non vide, et répond",
        [this, canvasOf, rollIds]
        {
            auto* view = canvasOf();
            if (view == nullptr)
                return check(false, "la toile");
            domain::direction::Reference reference;
            reference.reading.name = "reference.wav";
            reference.reading.digest = std::string(64, 'e');
            reference.reading.seconds = 54.0;
            reference.reading.bpm = 120.0;
            const auto section = [&reference](double from, double to, char label)
            {
                domain::direction::Section made;
                made.fromSeconds = from;
                made.toSeconds = to;
                made.label = label;
                made.activity = {0.0, 1.0, 0.0, 1.0};
                made.loudnessDb = -10.0;
                reference.reading.sections.push_back(made);
            };
            section(0.0, 16.0, 'A');
            section(16.0, 32.0, 'B');
            auto direction = state_.direction();
            direction.references = {reference};
            check(bus_.execute(std::make_unique<domain::SetDirection>(direction)).ok(), "la référence");
            settle();
            rollIds->armed = bus_.undoDepth();
            const auto chevron = view->channelButtonBounds();
            const auto gamme = view->scaleButtonBounds();
            check(chevron.has_value() && !chevron->isEmpty() && gamme.has_value() && !gamme->isEmpty(),
                  "la barre est là, non vide, avec les sections de référence");
            // Seen before compared: an « Arranger » never shown would pass for ceding. The toile
            // of the table's default has no room for it: the rule
            // is looked at where the button is.
            const auto full = view->getBounds();
            note("à la largeur par défaut (" + std::to_string(full.getWidth()) + " px), « Arranger » " +
                 (view->arrangeButton().isEmpty() ? "n'a pas la place" : "est là"));
            view->setSize(std::max(full.getWidth(), 1100), full.getHeight());
            const auto arrange = view->arrangeButton();
            const auto chevronWide = view->channelButtonBounds();
            check(!arrange.isEmpty(), "« Arranger » est affiché, avec les sections de référence");
            check(chevronWide.has_value() && arrange.getRight() <= chevronWide->getX(),
                  "« Arranger » cède la place : il ne recouvre pas la barre");
            view->setSize(full.getWidth(), full.getHeight());
            if (chevron.has_value())
            {
                parkPointer();
                handClick(*view, chevron->getCentre());
            }
        },
        [] { return juce::Component::getCurrentlyModalComponent() != nullptr; });

    add(
        "Captures : le clic sur la barre a ouvert son menu, pas un arrangement ; un autre canal choisi : le "
        "roll y passe",
        [this, canvasOf, rollIds, shoot, shootScreen]
        {
            auto* view = canvasOf();
            if (view == nullptr)
                return check(false, "la toile");
            // The roll is on the bass: the menu is the one that was clicked if the lead,
            // the other channel, can be chosen from it, and the roll goes there. Which it
            // could not do without leaving the bass first.
            check(view->rollTrack() == rollIds->bass, "le roll est sur la basse avant le choix");
            check(juce::Component::getCurrentlyModalComponent() != nullptr, "un menu est ouvert");
            // An island, rounded, its shadow around it; the corners of its window
            // clear.
            if (auto* menu = juce::Component::getCurrentlyModalComponent(); menu != nullptr)
            {
                const auto image = menu->createComponentSnapshot(menu->getLocalBounds(), true, 1.0f);
                const auto shadow = ui::Tokens::builtIn().integer("metric.menu.shadow");
                const auto middle = image.getHeight() / 2;
                const auto corner = image.getPixelAt(0, 0).getAlpha();
                const auto inShadow = image.getPixelAt(shadow / 2, middle).getAlpha();
                const auto inside = image.getPixelAt(shadow + 3, middle).getAlpha();
                note("le menu : coin " + std::to_string(corner) + ", ombre " + std::to_string(inShadow) +
                     ", dedans " + std::to_string(inside) + " (opacité sur 255)");
                // The corner keeps the shadow's floor, 1 on 255, seen by no one, which takes a
                // click in the shadow (MenuShadowClicks).
                const auto floor = ui::Tokens::builtIn().colour("color.shadow.floor").getAlpha();
                check(!menu->isOpaque() && corner <= floor,
                      "la fenêtre du menu n'est pas opaque, son coin est vide (au plus le fond de l'ombre)");
                check(inShadow > 0 && inShadow < 255, "une ombre autour du menu");
                check(inside == 255, "le menu lui-même est plein");
                shoot(*menu, "menu-arrondi.png");
                // The menu in its glass over what it covers, as the screen shows it (a snapshot of
                // the menu alone does not hold its glass, drawn by the graphics card).
                shootScreen(window_.getLocalArea(nullptr, menu->localAreaToGlobal(menu->getLocalBounds()))
                                .expanded(menu->getHeight() / 2),
                            "menu-verre.png");
            }
            const auto channels = view->rollChannels();
            const auto found = std::find(channels.begin(), channels.end(), rollIds->lead);
            check(found != channels.end(), "le menu « Canal » propose le Lead");
            if (const auto* lead = state_.findTrack(rollIds->lead);
                found != channels.end() && lead != nullptr)
                chooseMenuItem(juce::String::fromUTF8(lead->name.c_str()));
        },
        [canvasOf, rollIds]
        {
            auto* view = canvasOf();
            return view != nullptr && view->rollTrack() == rollIds->lead;
        });

    add("Captures : le roll est au Lead, et aucun arrangement n'a été lancé : rien d'écrit",
        [this, rollIds] { check(bus_.undoDepth() == rollIds->armed, "l'historique est resté où il était"); });

    // « Arrangement de la référence : 4 sections » covered « Sélection E » at
    // 675 px, the roll folded. The question and the pending arrangement share
    // that zone (headerZone).
    add("Captures : la toile à 675 px, le roll replié : « Arranger comme la référence » ne couvre pas les "
        "outils",
        [this, canvasOf]
        {
            auto* view = canvasOf();
            if (view == nullptr)
                return check(false, "la toile");
            view->closeRoll();
            const auto full = view->getBounds();
            for (const auto width : {full.getWidth(), 900, 675, 560})
            {
                // Wider than its page if need be: the table's default leaves it narrower than these.
                view->setSize(width, full.getHeight());
                const auto arrange = view->arrangeButton();
                const auto tools = view->toolArea(3);
                const auto at = std::to_string(view->getWidth()) + " px";
                note(at + " : « Arranger » de " + std::to_string(arrange.getX()) + " à " +
                     std::to_string(arrange.getRight()) + ", les outils jusqu'à " +
                     std::to_string(tools.getRight()));
                check(arrange.isEmpty() || arrange.getX() >= tools.getRight(),
                      at + " : rien sur « Sélection E »");
                // « Arranger » without its room goes to « … » after the tools.
                check(!arrange.isEmpty() || view->moreButtonBounds().has_value(),
                      at + " : sans la place d'« Arranger », « … » est là");
            }
            view->setSize(full.getWidth(), full.getHeight());
        });

    // An icon and its letter, its name in a bubble under the real pointer.
    add("Captures : chaque outil de la toile et l'aimant ont leur bulle",
        [this, canvasOf]
        {
            auto* view = canvasOf();
            if (view == nullptr)
                return check(false, "la toile");
            std::vector<juce::Rectangle<int>> spots;
            for (std::size_t tool = 0; tool < 4; ++tool)
                spots.push_back(view->toolArea(tool));
            if (const auto magnet = view->magnetButtonBounds(); magnet.has_value())
                spots.push_back(*magnet);
            for (const auto& spot : spots)
            {
                juce::Desktop::getInstance().getMainMouseSource().setScreenPosition(
                    view->localPointToGlobal(spot.getCentre()).toFloat());
                handMove(*view, spot.getCentre());
                const auto said = static_cast<juce::TooltipClient*>(view)->getTooltip();
                check(said.isNotEmpty(),
                      "une bulle à (" + std::to_string(spot.getCentreX()) + ") : « " + said.toStdString() +
                          " »");
            }
            parkPointer();
        });

    auto narrow = std::make_shared<std::pair<std::string, juce::Rectangle<int>>>();
    add(
        "Captures : la toile à sa largeur de la table : « … » après les outils, un clic de la main l'ouvre",
        [this, canvasOf, narrow]
        {
            auto* view = canvasOf();
            if (view == nullptr)
                return check(false, "la toile");
            // At the table's default (30 %), the magnet and « Arranger » have no room: « … » takes them.
            narrow->second = view->getBounds();
            note("la toile : " + std::to_string(view->getWidth()) + " px");
            const auto more = view->moreButtonBounds();
            check(more.has_value() && more->getX() >= view->toolArea(3).getRight(), "« … » après les outils");
            narrow->first = domain::json::write(state_.toValue());
            parkPointer();
            if (more.has_value())
                handClick(*view, more->getCentre());
        },
        [] { return juce::Component::getCurrentlyModalComponent() != nullptr; });
    add("Captures : « Arranger comme la référence », pris dans « … » : l'arrangement attend ; « Refuser » "
        "rend "
        "le projet à l'octet",
        [this, canvasOf, narrow]
        {
            auto* view = canvasOf();
            if (view == nullptr || direction_ == nullptr)
                return check(false, "la toile et la Direction");
            chooseMenuItem(juce::String::fromUTF8(u8"Arranger comme la référence"));
            // The menu answers after it closes, a turn of the messages later.
            for (auto tries = 0;
                 tries < 40 && !direction_->arrangementPending() && view->arrangeSaid().empty();
                 ++tries)
                juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
            // Asked from « … »: laid, or what it says when it lays nothing (this project's lines may have no
            // drums, bass or chords for it).
            if (!view->arrangeSaid().empty())
                note("« Arranger » dit : « " + view->arrangeSaid() + " »");
            check(direction_->arrangementPending() || !view->arrangeSaid().empty(),
                  "« Arranger comme la référence » a été demandé par « … »");
            static_cast<void>(direction_->refuseArrangement());
            settle();
            check(domain::json::write(state_.toValue()) == narrow->first, "refusé : le projet à l'octet");
            view->setSize(narrow->second.getWidth(), narrow->second.getHeight());
        });

    add("Captures : le piano-roll refermé, le canal « Pad » repris, le projet rendu à l'octet",
        [this, canvasOf, rollIds]
        {
            if (auto* view = canvasOf(); view != nullptr)
                view->closeRoll();
            // The set-up did not happen: nothing to give back, and not the whole history.
            if (rollIds->before.empty())
                return check(false, "la mise en place du canal a eu lieu");
            // Only what the steps above made (the channel), not the melody of the
            // step before, which the pictures that follow show.
            while (bus_.undoDepth() > rollIds->depth && bus_.undo().ok())
            {
            }
            settle();
            check(domain::json::write(state_.toValue()) == rollIds->before, "le projet est rendu à l'octet");
        });

    // The loop of the piano roll: a pattern whose notes fit in its first bar lasts one bar, and
    // a block of two bars plays it once, its second bar
    // silent, unless « Répéter le pattern dans le bloc » is asked.
    add("Captures : un pattern d'une mesure dans un bloc de deux, joué une fois, le piano-roll déplié",
        [this]
        {
            const auto track = domain::TrackId::generate();
            const auto pattern = domain::PatternId::generate();
            const auto row = domain::ClipId::generate();
            const auto placement = domain::PlacementId::generate();
            std::vector<std::unique_ptr<domain::Command>> commands;
            commands.push_back(std::make_unique<domain::AddTrack>(track, "Accords", 0.0));
            commands.push_back(std::make_unique<domain::CreatePattern>(pattern, "Couplet", 4.0));
            commands.push_back(std::make_unique<domain::AddPatternTrack>(pattern, row, track));
            for (const auto& [pitch, start] : std::vector<std::pair<int, double>>{
                     {60, 0.0}, {64, 0.0}, {67, 0.0}, {65, 2.0}, {69, 2.0}, {72, 2.0}})
            {
                domain::Note made{};
                made.id = domain::NoteId::generate();
                made.pitch = pitch;
                made.startBeats = start;
                made.lengthBeats = 2.0;
                commands.push_back(std::make_unique<domain::AddNote>(row, made));
            }
            double end = 0.0;
            for (const auto& laid : state_.arrangement())
                if (const auto* found = state_.findPattern(laid.patternId); found != nullptr)
                    end = std::max(end, laid.startBeats + state_.playedLength(laid));
            const auto start = std::ceil(end / 4.0) * 4.0 + 4.0;
            commands.push_back(std::make_unique<domain::PlacePattern>(placement, pattern, start));
            commands.push_back(std::make_unique<domain::TrimPlacement>(placement, start, 0.0, 8.0));
            domain::GroupOptions group{};
            group.label = "captures : un bloc de deux mesures";
            check(bus_.executeGroup(std::move(commands), group).ok(),
                  "un pattern d'une mesure, un bloc de deux");

            static_cast<void>(view_.showPage("canvas", true));
            auto* view = dynamic_cast<ui::CanvasPanel*>(panel("canvas"));
            if (view == nullptr)
                return check(false, "la toile");
            settle();
            view->frameBlock(placement);
            settle();
            check(writePoint(*view, placement, track, 1.0, 64).has_value() && view->rollOpen(),
                  "le piano-roll des accords est déplié");
            settle();
            const auto image = view->createComponentSnapshot(view->getLocalBounds(), true, 2.0f);
            const auto file = folder_.getChildFile("police-boucle.png");
            static_cast<void>(file.deleteFile());
            juce::FileOutputStream stream{file};
            juce::PNGImageFormat png;
            if (stream.openedOk() && png.writeImageToStream(image, stream))
                report_.add("- capture : `" + file.getFileName() + "`");
            view->closeRoll();
        });

    // A box of Proof, through the path every box of Proof takes: centred on its
    // window, over a veil of that window, the action Entrée presses filled and the other not, the
    // keyboard given back where it was once the box is closed. Read on pictures: the window's own
    // without and with its box (the box is a window of its own: the window's picture shows the
    // veil, never the box), then each button's.
    const auto answered = std::make_shared<int>(-1);
    const auto beforeBox = std::make_shared<juce::Image>();
    const auto focusedBefore = std::make_shared<juce::Component::SafePointer<juce::Component>>();
    const auto veiled = [this](const juce::Image& under, const juce::Image& over, juce::Colour veil)
    {
        // The share of a grid of points of the window where `over` is `under` seen through `veil`.
        if (!under.isValid() || under.getBounds() != over.getBounds())
            return 0.0;
        const juce::Image::BitmapData a{under, juce::Image::BitmapData::readOnly};
        const juce::Image::BitmapData b{over, juce::Image::BitmapData::readOnly};
        auto matched = 0;
        auto points = 0;
        const auto step = tokens_.integer("space.xl");
        for (auto y = step / 2; y < under.getHeight(); y += step)
            for (auto x = step / 2; x < under.getWidth(); x += step)
            {
                const auto expected = a.getPixelColour(x, y).overlaidWith(veil);
                const auto seen = b.getPixelColour(x, y);
                matched += std::abs(expected.getRed() - seen.getRed()) <= 4 &&
                                   std::abs(expected.getGreen() - seen.getGreen()) <= 4 &&
                                   std::abs(expected.getBlue() - seen.getBlue()) <= 4
                               ? 1
                               : 0;
                ++points;
            }
        return points > 0 ? static_cast<double>(matched) / points : 0.0;
    };
    add(
        "Captures : une boîte de Proof au centre de sa fenêtre, sur un voile, son action pleine",
        [this, answered, beforeBox, focusedBefore, veiled, shootScreen]
        {
            auto* transport = panel("transport");
            auto* canvas = panel("canvas");
            if (transport == nullptr || canvas == nullptr)
                return check(false, "le transport et la toile");
            canvas->grabKeyboardFocus();
            settle();
            *focusedBefore = juce::Component::getCurrentlyFocusedComponent();
            check(*focusedBefore != nullptr, "le clavier est à la toile avant la boîte");
            *beforeBox = window_.createComponentSnapshot(window_.getLocalBounds(), true, 1.0f);

            auto* box = new juce::AlertWindow(juce::String::fromUTF8(u8"Supprimer « Pattern 1 » ?"),
                                              juce::String::fromUTF8(u8"Ses blocs partent avec lui."),
                                              juce::MessageBoxIconType::NoIcon,
                                              transport);
            box->addButton("Supprimer", 1, juce::KeyPress{juce::KeyPress::returnKey});
            box->addButton("Annuler", 0, juce::KeyPress{juce::KeyPress::escapeKey});
            *answered = -1;
            ui::dialogs::show(box, transport, [answered](int result) { *answered = result; });
            settle();

            const auto offset = box->getBounds().getCentre() - window_.getBounds().getCentre();
            note("la boîte à " + std::to_string(offset.x) + ", " + std::to_string(offset.y) +
                 " px du centre de la fenêtre");
            check(std::abs(offset.x) <= 1 && std::abs(offset.y) <= 1, "la boîte est au centre de sa fenêtre");
            shootScreen(window_.getLocalArea(nullptr, box->getBounds()).expanded(box->getHeight() / 2),
                        "boite-verre.png");

            const auto during = window_.createComponentSnapshot(window_.getLocalBounds(), true, 1.0f);
            const auto share = veiled(*beforeBox, during, tokens_.colour("color.surface.scrim"));
            note("la fenêtre vue sous son voile en " + std::to_string(juce::roundToInt(share * 100.0)) +
                 " % des points");
            check(share >= 0.95, "la fenêtre est sous un voile, du ton de « color.surface.scrim »");

            // The share of a button's pixels in the accent: its fill, the pointer over it or not.
            const auto accent = tokens_.colour("color.accent.fill");
            const auto filled = [&accent](juce::Button& button)
            {
                const auto picture = button.createComponentSnapshot(button.getLocalBounds(), true, 1.0f);
                const juce::Image::BitmapData pixels{picture, juce::Image::BitmapData::readOnly};
                auto near = 0;
                for (auto y = 0; y < picture.getHeight(); ++y)
                    for (auto x = 0; x < picture.getWidth(); ++x)
                    {
                        const auto c = pixels.getPixelColour(x, y);
                        near += std::abs(c.getRed() - accent.getRed()) <= 24 &&
                                        std::abs(c.getGreen() - accent.getGreen()) <= 24 &&
                                        std::abs(c.getBlue() - accent.getBlue()) <= 24
                                    ? 1
                                    : 0;
                    }
                const auto all = picture.getWidth() * picture.getHeight();
                return all > 0 ? static_cast<double>(near) / all : 0.0;
            };
            if (box->getNumButtons() == 2)
            {
                const auto action = filled(*box->getButton(0));
                const auto other = filled(*box->getButton(1));
                note("dans l'accent : « Supprimer » " + std::to_string(juce::roundToInt(action * 100.0)) +
                     " %, « Annuler » " + std::to_string(juce::roundToInt(other * 100.0)) + " %");
                check(action >= 0.5, "« Supprimer », l'action d'Entrée, est pleine, dans l'accent");
                check(other < 0.1, "« Annuler » ne l'est pas");
            }
            else
            {
                check(false, "la boîte a ses deux boutons");
            }
            box->exitModalState(0);
        },
        [answered] { return *answered >= 0; },
        3000.0);

    add("Captures : la boîte fermée, son voile parti et le clavier rendu à la toile",
        [this, answered, beforeBox, focusedBefore, veiled]
        {
            check(*answered == 0, "Échap, ou « Annuler », répond 0");
            check(*focusedBefore != nullptr &&
                      juce::Component::getCurrentlyFocusedComponent() == focusedBefore->getComponent(),
                  "le clavier est rendu à la toile, où il était");
            const auto after = window_.createComponentSnapshot(window_.getLocalBounds(), true, 1.0f);
            check(veiled(*beforeBox, after, juce::Colour{}) >= 0.95, // nothing over it
                  "la fenêtre est rendue sans voile");
        });

    // The line of the transport at the window's minimum width: what
    // does not fit is in « … », its button at the end of the line, and the picture says so.
    add("Captures : la ligne du transport à la largeur minimale, « … » à son bout",
        [this, shoot]
        {
            auto* transport = dynamic_cast<ui::TransportPanel*>(panel("transport"));
            if (transport == nullptr)
                return check(false, "le transport");
            const auto width = transport->getWidth();
            transport->setSize(tokens_.integer("window.minimum.width"), transport->getHeight());
            settle();
            check(!transport->moreBounds().isEmpty(), "« … » est au bout de la ligne");
            shoot(*transport, "police-transport-etroit.png");
            transport->setSize(width, transport->getHeight());
            settle();
            check(transport->undoOnLine(), "la ligne rendue : Annuler et Rétablir de nouveau sur elle");
        });

    add("Captures : l'écran entier", [this] { snapshot("police-ecran"); });
}

} // namespace daw::app
