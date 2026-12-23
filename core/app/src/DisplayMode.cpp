// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "DisplayMode.h"

#include "NativeWindow.h"
#include "daw/ui/FrameTicker.h"

namespace daw::app::display
{
namespace
{

constexpr const char* settingKey = "display.light";
constexpr const char* themeKey = "display.dark";
constexpr const char* languageKey = "display.language"; // "fr" or "en"
constexpr const char* reduceKey = "motion.reduce";
constexpr const char* glassKey = "display.glass";

// JUCE names its Windows renderers; it does not number them in a promise.
constexpr const char* softwareRenderer = "Software Renderer";
constexpr const char* direct2dRenderer = "Direct2D";

} // namespace

bool isLight(const juce::PropertySet* settings)
{
    return settings != nullptr && settings->getBoolValue(settingKey, false);
}

void setLight(juce::PropertySet* settings, bool light)
{
    if (settings != nullptr)
        settings->setValue(settingKey, light);
}

// Windows counts a little less than is installed (what the hardware keeps): an 8 GB machine counts 7.5 GB at
// least.
static bool modestMachine(int megabytes, int threads)
{
    return megabytes < 7680 || threads < 4;
}

bool chooseForMachine(juce::PropertySet* settings, int megabytes, int threads)
{
    const auto modest = modestMachine(megabytes, threads);
    if (settings == nullptr || settings->containsKey(settingKey) || !modest)
        return false;
    setLight(settings, true);
    return true;
}

bool isGlass(const juce::PropertySet* settings, int megabytes, int threads)
{
    if (settings != nullptr && settings->containsKey(glassKey))
        return settings->getBoolValue(glassKey);
    return !modestMachine(megabytes, threads);
}

void setGlass(juce::PropertySet* settings, bool on)
{
    if (settings != nullptr)
        settings->setValue(glassKey, on);
}

bool isDark(const juce::PropertySet* settings)
{
    return settings != nullptr && settings->getBoolValue(themeKey, false);
}

void setDark(juce::PropertySet* settings, bool dark)
{
    if (settings != nullptr)
        settings->setValue(themeKey, dark);
}

bool isEnglish(const juce::PropertySet* settings)
{
    const auto chosen = settings != nullptr ? settings->getValue(languageKey) : juce::String{};
    if (chosen.isNotEmpty())
        return chosen == "en";
    return !juce::SystemStats::getDisplayLanguage().startsWithIgnoreCase("fr");
}

void setEnglish(juce::PropertySet* settings, bool english)
{
    if (settings != nullptr)
        settings->setValue(languageKey, english ? "en" : "fr");
}

bool isReduced(const juce::PropertySet* settings)
{
    if (settings != nullptr && settings->containsKey(reduceKey))
        return settings->getBoolValue(reduceKey);
    return native::animationsOff();
}

void setReduced(juce::PropertySet* settings, bool reduced)
{
    if (settings != nullptr)
        settings->setValue(reduceKey, reduced);
}

void apply(bool light)
{
    ui::FrameTicker::setPace(light ? ui::FrameTicker::Pace::light : ui::FrameTicker::Pace::fluid);

    for (int index = 0; index < juce::ComponentPeer::getNumPeers(); ++index)
    {
        if (auto* peer = juce::ComponentPeer::getPeer(index); peer != nullptr)
            applyTo(*peer);
    }

    juce::Logger::writeToLog(juce::String("display: ") + (light ? "light" : "fluid"));
}

void applyTo(juce::ComponentPeer& peer)
{
    const auto light = ui::FrameTicker::pace() == ui::FrameTicker::Pace::light;
    const auto wanted =
        peer.getAvailableRenderingEngines().indexOf(light ? softwareRenderer : direct2dRenderer);

    // Another system names its one renderer otherwise: nothing to choose.
    if (wanted >= 0 && wanted != peer.getCurrentRenderingEngine())
    {
        peer.setCurrentRenderingEngine(wanted);
        peer.getComponent().repaint();
    }
    // Drawn by the software renderer, the pixel of Windows' frame JUCE lays on each side shows.
    native::systemFrame(peer, !light);
}

juce::String rendererOf(juce::ComponentPeer& peer)
{
    return peer.getAvailableRenderingEngines()[peer.getCurrentRenderingEngine()];
}

} // namespace daw::app::display
