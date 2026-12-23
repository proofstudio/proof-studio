// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "AskOnce.h"

#include "daw/domain/serialization/Json.h"

#include <memory>
#include <utility>

namespace daw::app
{
namespace
{

using Status = ui::CopilotHost::Status;
using domain::Value;

constexpr int pollMs = 250;
constexpr double copilotWaitMs = 60000.0;
constexpr double answerWaitMs = 600000.0;

const char* speaker(ui::CopilotHost::Line::From from)
{
    return from == ui::CopilotHost::Line::From::copilot   ? "copilot"
           : from == ui::CopilotHost::Line::From::daw     ? "daw"
           : from == ui::CopilotHost::Line::From::failure ? "failure"
           : from == ui::CopilotHost::Line::From::guide   ? "guide"
                                                          : "user";
}

} // namespace

AskOnce::AskOnce(CopilotBridge& copilot,
                 domain::CommandBus& bus,
                 std::string request,
                 std::function<void()> done)
    : copilot_(copilot)
    , bus_(bus)
    , request_(std::move(request))
    , done_(std::move(done))
    , prepared_(true)
{
    juce::Logger::writeToLog("ask-once: waiting for the copilot's process");
    startedAtMs_ = juce::Time::getMillisecondCounterHiRes();
    startTimer(pollMs);
}

AskOnce::AskOnce(CopilotBridge& copilot,
                 domain::CommandBus& bus,
                 const domain::ProjectState& state,
                 const domain::CommandRegistry& registry,
                 juce::File entry,
                 juce::File out,
                 std::function<void()> done)
    : copilot_(copilot)
    , bus_(bus)
    , state_(&state)
    , registry_(&registry)
    , done_(std::move(done))
    , entry_(std::move(entry))
    , out_(std::move(out))
{
    startedAtMs_ = juce::Time::getMillisecondCounterHiRes();
    startTimer(pollMs);
}

AskOnce::~AskOnce()
{
    stopTimer();
    copilot_.forgetRemark(); // a late remark must not write through this
}

void AskOnce::waitForSound(std::function<bool()> pending, std::function<domain::Value()> reading)
{
    soundPending_ = std::move(pending);
    reading_ = std::move(reading);
}

void AskOnce::timerCallback()
{
    const auto waited = juce::Time::getMillisecondCounterHiRes() - startedAtMs_;

    if (!prepared_)
    {
        prepared_ = true;
        prepare();
        return;
    }

    if (!asked_)
    {
        if (!copilot_.canInterpret() || copilot_.status() != Status::ready)
        {
            if (waited > copilotWaitMs)
                finish("no copilot after 60 s: is DAW_IA_ANTHROPIC_API_KEY set?");
            return;
        }
        if (state_ != nullptr)
        {
            const auto now = juce::Time::getMillisecondCounterHiRes();
            if (reads_ && soundPending_ && soundPending_())
            {
                if (soundSinceMs_ == 0.0)
                    soundSinceMs_ = now;
                if (now - soundSinceMs_ <= soundWaitMs)
                    return;
                juce::Logger::writeToLog(
                    "ask-file: the song's sound not measured after 180 s, asked without it");
            }
            soundSinceMs_ = 0.0;
            if (reads_ && reading_ && !readingWritten_)
            {
                readingWritten_ = true;
                static_cast<void>(out_.appendText(
                    juce::String::fromUTF8(
                        domain::json::write(Value::object({{"lecture", reading_()}})).c_str()) +
                    "\n"));
                // The remark Proof would make unasked on this song, before any request changes it.
                const auto asked = copilot_.offerRemark(
                    [this](const std::string& sentence, double cost, bool failed)
                    {
                        remarkWaiting_ = false;
                        static_cast<void>(out_.appendText(
                            juce::String::fromUTF8(
                                domain::json::write(
                                    Value::object({{"remarque", sentence.empty() ? Value{} : Value{sentence}},
                                                   {"cout", Value{cost}},
                                                   {"echec", Value{failed}}}))
                                    .c_str()) +
                            "\n"));
                    });
                remarkWaiting_ = asked.value_or(false);
                remarkSinceMs_ = now;
            }
            if (remarkWaiting_)
            {
                if (now - remarkSinceMs_ <= remarkWaitMs)
                    return;
                remarkWaiting_ = false;
                juce::Logger::writeToLog("ask-file: no remark after 60 s, asked without it");
            }
            askNext();
            return;
        }
        // The depth stays at 512 once the history is full (a reopened project
        // fills it): emptied, it counts the copilot's entries alone. The
        // journal keeps everything, and this process quits after.
        bus_.clearHistory();
        ask(request_);
        return;
    }

    if (askedAndWaiting())
    {
        if (waited <= answerWaitMs)
            return;
        if (state_ != nullptr)
            recordAnswer(true);
        else
            finish("no answer after 10 minutes");
        return;
    }

    if (state_ != nullptr)
    {
        // Asked instead of acting: the reply the entry gives, once.
        const auto& asked = requests_[next_];
        if (!replied_ && !asked.reply.empty() && bus_.undoDepth() == 0)
        {
            replied_ = true;
            ask(asked.reply);
            return;
        }
        if (thenSaid_ < asked.then.size())
        {
            steps_.push_back(project());
            ask(asked.then[thenSaid_++]);
            return;
        }
        recordAnswer(false);
        return;
    }

    logAnswer(waited);
    const auto applied = bus_.undoDepth();
    while (bus_.canUndo() && bus_.undo().ok())
    {
    }
    finish(juce::String(static_cast<int>(applied)) + " history entries undone: the project is untouched");
}

void AskOnce::ask(const std::string& request)
{
    juce::Logger::writeToLog(juce::String::fromUTF8(("ask-once: asking « " + request + " »").c_str()));
    linesBefore_ = copilot_.transcript().size();
    copilot_.ask(request);
    asked_ = true;
    startedAtMs_ = juce::Time::getMillisecondCounterHiRes();
}

// The request's own line, then at least the answer.
bool AskOnce::askedAndWaiting() const
{
    return copilot_.transcript().size() <= linesBefore_ + 1 || copilot_.status() == Status::working;
}

void AskOnce::logAnswer(double waited)
{
    juce::Logger::writeToLog("ask-once: answered in " + juce::String(waited / 1000.0, 1) + " s");
    const auto lines = copilot_.transcript();
    for (auto index = linesBefore_ + 1; index < lines.size(); ++index)
        juce::Logger::writeToLog(juce::String{"ask-once: "} + speaker(lines[index].from) + ": " +
                                 juce::String::fromUTF8(lines[index].text.c_str()));
}

void AskOnce::finish(const juce::String& why)
{
    stopTimer();
    juce::Logger::writeToLog("ask-once: " + why);
    if (done_)
        done_();
}

// --- the bench's list -------------------------------------------------------

Value AskOnce::project() const
{
    // The master is left out of a project that never touched it; the bench
    // needs its identifier to read an automation aimed at it.
    auto value = state_->toValue();
    static_cast<void>(value.set("master", state_->master().toValue()));
    return value;
}

bool AskOnce::run(const Value& commands)
{
    const auto* list = commands.asArray();
    if (list == nullptr || list->empty())
        return true;

    std::vector<std::unique_ptr<domain::Command>> built;
    built.reserve(list->size());
    for (const auto& command : *list)
    {
        const auto type = command.stringAt("type");
        const auto* payload = command.find("payload");
        if (!type || payload == nullptr)
            return false;
        auto made = registry_->create(type.value(), *payload);
        if (!made)
        {
            juce::Logger::writeToLog(juce::String::fromUTF8(
                ("ask-file: refused " + type.value() + ": " + made.error().message).c_str()));
            return false;
        }
        built.push_back(std::move(made).value());
    }
    domain::GroupOptions group{};
    group.label = "banc";
    const auto applied = bus_.executeGroup(std::move(built), group);
    if (!applied)
        juce::Logger::writeToLog(
            juce::String::fromUTF8(("ask-file: refused: " + applied.error().message).c_str()));
    return applied.ok();
}

void AskOnce::prepare()
{
    const auto parsed = domain::json::read(entry_.loadFileAsString().toStdString());
    if (!parsed)
    {
        finish("the entry cannot be read: " + juce::String{parsed.error().message});
        return;
    }
    const auto& entry = parsed.value();

    if (const auto* list = entry.find("demandes"); list != nullptr && list->asArray() != nullptr)
    {
        for (const auto& item : *list->asArray())
        {
            Asked asked{};
            if (const auto id = item.stringAt("id"); id)
                asked.id = id.value();
            if (const auto request = item.stringAt("demande"); request)
                asked.request = request.value();
            if (const auto reply = item.stringAt("reponse"); reply)
                asked.reply = reply.value();
            if (const auto* then = item.find("suite"); then != nullptr && then->asArray() != nullptr)
                for (const auto& said : *then->asArray())
                    if (const auto text = said.asString(); text)
                        asked.then.push_back(text.value());
            requests_.push_back(std::move(asked));
        }
    }
    if (const auto* reset = entry.find("remise"); reset != nullptr)
        reset_ = *reset;
    // Only a set that judges remarks reads the song: v1 and v2 neither wait for its sound
    // nor pay for a remark.
    if (const auto reads = entry.boolAt("lire"); reads)
        reads_ = reads.value();

    const auto* preparation = entry.find("preparation");
    if (preparation != nullptr && !run(*preparation))
    {
        finish("the project's commands are refused");
        return;
    }
    bus_.clearHistory();

    // What the project is: the first line, for whoever writes its answers.
    static_cast<void>(out_.appendText(
        juce::String::fromUTF8(domain::json::write(Value::object({{"etat", project()}})).c_str()) + "\n"));

    if (requests_.empty())
        finish("nothing to ask");
    startedAtMs_ = juce::Time::getMillisecondCounterHiRes();
}

void AskOnce::askNext()
{
    if (leave_)
        leave_();
    before_ = project();
    bus_.clearHistory();
    replied_ = false;
    thenSaid_ = 0;
    firstLine_ = copilot_.transcript().size();
    ask(requests_[next_].request);
    firstAskedAtMs_ = startedAtMs_;
}

void AskOnce::recordAnswer(bool timedOut)
{
    const auto seconds = (juce::Time::getMillisecondCounterHiRes() - firstAskedAtMs_) / 1000.0;

    Value::Array said;
    const auto lines = copilot_.transcript();
    for (auto index = firstLine_; index < lines.size(); ++index)
        said.push_back(Value::object(
            {{"de", Value{std::string{speaker(lines[index].from)}}}, {"texte", Value{lines[index].text}}}));
    if (timedOut)
        said.push_back(Value::object({{"de", Value{std::string{"failure"}}},
                                      {"texte", Value{std::string{"no answer after 10 minutes"}}}}));

    const auto after = project();
    steps_.push_back(after);
    while (bus_.canUndo() && bus_.undo().ok())
    {
    }
    static_cast<void>(run(reset_));
    bus_.clearHistory();
    const auto restored = domain::json::write(project()) == domain::json::write(before_);

    const auto& asked = requests_[next_];
    const auto line = Value::object({{"id", Value{asked.id}},
                                     {"demande", Value{asked.request}},
                                     {"reponse_envoyee", Value{replied_}},
                                     {"reponse", Value{asked.reply}},
                                     {"lignes", Value::array(std::move(said))},
                                     {"secondes", Value{seconds}},
                                     {"retabli", Value{restored}},
                                     {"avant", before_},
                                     {"apres", after},
                                     {"etapes", Value::array(std::exchange(steps_, {}))}});
    static_cast<void>(out_.appendText(juce::String::fromUTF8(domain::json::write(line).c_str()) + "\n"));

    asked_ = false;
    ++next_;
    if (next_ == requests_.size())
        finish(juce::String(static_cast<int>(next_)) + " requests answered");
}

} // namespace daw::app
