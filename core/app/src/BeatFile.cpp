// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "BeatFile.h"

#include "daw/domain/serialization/Json.h"

namespace daw::app
{
namespace
{

constexpr int pollMs = 50;
constexpr double settleMs = 1500.0; // the projection reconciles before the copy is taken

juce::String toJuce(const std::string& text)
{
    return juce::String::fromUTF8(text.c_str());
}

} // namespace

BeatFile::BeatFile(
    BaseSession& door, MakeCopy copy, juce::File entry, juce::File out, std::function<void()> done)
    : door_(door)
    , copy_(std::move(copy))
    , entry_(std::move(entry))
    , out_(std::move(out))
    , done_(std::move(done))
{
    startTimer(pollMs);
}

BeatFile::~BeatFile()
{
    stopTimer();
}

bool BeatFile::prepare()
{
    const auto parsed = domain::json::read(entry_.loadFileAsString().toStdString());
    if (!parsed || !out_.createDirectory().wasOk())
        return false;
    const auto* list = parsed.value().find("cas");
    if (list == nullptr || list->asArray() == nullptr)
        return false;
    for (const auto& item : *list->asArray())
    {
        const auto id = item.stringAt("id");
        const auto* value = item.find("plan");
        if (!id || value == nullptr)
            return false;
        auto plan = domain::beat::Plan::fromValue(*value);
        if (!plan)
        {
            juce::Logger::writeToLog(toJuce("beat-file: " + id.value() + ": " + plan.error().message));
            return false;
        }
        plans_.emplace_back(id.value(), std::move(plan).value());
    }
    return !plans_.empty();
}

void BeatFile::timerCallback()
{
    if (!prepared_)
    {
        prepared_ = true;
        if (!prepare())
            finish("the entry cannot be read, or lists no plan");
        return;
    }

    const auto& [id, plan] = plans_[next_];
    const auto now = juce::Time::getMillisecondCounterHiRes();
    if (writtenAtMs_ <= 0.0)
    {
        if (const auto why = door_.beat(plan); !why.empty())
        {
            finish(toJuce(id + ": " + why));
            return;
        }
        writtenAtMs_ = now;
        return;
    }
    if (job_ == nullptr)
    {
        if (now - writtenAtMs_ < settleMs)
            return;
        auto copy = copy_();
        if (copy == nullptr)
        {
            finish(toJuce(id + ": no render copy"));
            return;
        }
        exported_ = false;
        job_ = engine::ExportJob::start(std::move(copy),
                                        out_.getChildFile(toJuce(id) + ".wav"),
                                        {},
                                        {},
                                        [this](const juce::String& error, const auto&, const auto&)
                                        {
                                            exported_ = true;
                                            error_ = error;
                                        });
        return;
    }
    if (!exported_)
        return;
    job_.reset();
    writtenAtMs_ = 0.0;
    if (error_.isNotEmpty())
    {
        finish(toJuce(id + ": ") + error_);
        return;
    }
    if (const auto why = door_.refuse(); !why.empty())
    {
        finish(toJuce(id + ": " + why));
        return;
    }
    juce::Logger::writeToLog(toJuce("beat-file: " + id));
    if (++next_ == plans_.size())
        finish(juce::String(static_cast<int>(next_)) + " songs written");
}

void BeatFile::finish(const juce::String& why)
{
    stopTimer();
    juce::Logger::writeToLog("beat-file: " + why);
    if (done_)
        done_();
}

} // namespace daw::app
