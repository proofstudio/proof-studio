// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "EditorWindow.h"

#include <DawFontsData.h>

namespace daw::host
{
namespace
{

// Proof's typeface, linked into the host: the bar is written as Proof writes.
juce::Typeface::Ptr barFace()
{
    static const auto face = juce::Typeface::createSystemTypefaceFor(
        DawFontsData::HostGroteskSemiBold_ttf,
        static_cast<std::size_t>(DawFontsData::HostGroteskSemiBold_ttfSize));
    return face;
}

} // namespace

EditorWindow::EditorWindow(juce::AudioPluginInstance& plugin,
                           juce::int64 owner,
                           bool software,
                           const juce::ValueTree& frame,
                           std::function<void()> onClosed)
    : ui::FramedWindow(plugin.getName(), ui::FrameLook::fromTree(frame, barFace()))
{
    onClose = std::move(onClosed);
    if (auto* editor = plugin.createEditorAndMakeActive(); editor != nullptr)
    {
        hold(editor, true);
        setResizable(editor->isResizable(), false);
    }
    setVisible(true);

    if (auto* peer = getPeer(); peer != nullptr)
    {
        ownedBy(reinterpret_cast<void*>(static_cast<juce::pointer_sized_int>(owner)));
        // Léger on Proof's side: the plugin's window draws in software too.
        if (software)
        {
            const auto engine = peer->getAvailableRenderingEngines().indexOf("Software Renderer");
            if (engine >= 0)
                peer->setCurrentRenderingEngine(engine);
        }
    }
    placeOnScreen();
    toFront(true);
}

EditorWindow::~EditorWindow()
{
    // The editor goes while the plugin is still alive, never the other way round.
    hold(nullptr, false);
}

void EditorWindow::childBoundsChanged(juce::Component* child)
{
    juce::DocumentWindow::childBoundsChanged(child);
    if (child != nullptr && child == getContentComponent() && !layingOut())
        placeOnScreen();
}

void EditorWindow::placeOnScreen()
{
    // As PluginWindow::placeOnScreen: an editor larger than the screen keeps
    // its size when it cannot be resized, and its bar stays reachable. The screen of its case in Proof when
    // it has one.
    const auto& displays = juce::Desktop::getInstance().getDisplays();
    const auto* display =
        besideArea().isEmpty() ? displays.getPrimaryDisplay() : displays.getDisplayForRect(besideArea());
    if (display == nullptr)
    {
        centreAroundComponent(nullptr, getWidth(), getHeight());
        return;
    }

    const auto available = display->userBounds.toNearestInt();
    const auto width = isResizable() ? juce::jmin(getWidth(), available.getWidth()) : getWidth();
    const auto height = isResizable() ? juce::jmin(getHeight(), available.getHeight()) : getHeight();

    auto top = available.getY();
    auto left = available.getX();
    if (auto* peer = getPeer())
    {
        if (const auto frame = peer->getFrameSizeIfPresent())
        {
            top += frame->getTop();
            left += frame->getLeft();
        }
    }

    // Beside its case in Proof at the first placing, else centred.
    const juce::Point<int> centred{juce::jmax(left, available.getCentreX() - width / 2),
                                   juce::jmax(top, available.getCentreY() - height / 2)};
    const auto at = firstPlace(centred, width, height, available.withTrimmedTop(top - available.getY()));
    setBounds(at.x, at.y, width, height);
}

} // namespace daw::host
