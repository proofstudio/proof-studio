// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "ChantProcess.h"

#include "ProcessTree.h"
#include "daw/domain/Tr.h"

#include <array>

namespace daw::app
{

namespace
{
constexpr int readTimeoutMs = 20;
constexpr int acceptTimeoutMs = 30000;
} // namespace

ChantProcess::ChantProcess()
    : juce::Thread("chant")
{
}

ChantProcess::~ChantProcess()
{
    stop();
}

bool ChantProcess::running() const
{
    const std::lock_guard<std::mutex> lock{mutex_};
    return process_ != nullptr && process_->isRunning();
}

void ChantProcess::ensure(const juce::StringArray& command, Heard heard)
{
    stopTimer();
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        // The thread lives while the process starts, runs and talks: it ends when the process is gone.
        if (command_ == command && isThreadRunning())
        {
            heard_ = std::move(heard);
            return;
        }
    }
    stop();
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        command_ = command;
        heard_ = std::move(heard);
        unsent_.clear();
    }
    startThread();
}

void ChantProcess::send(const juce::String& line)
{
    const std::lock_guard<std::mutex> lock{mutex_};
    if (connection_ == nullptr || !connection_->isConnected())
    {
        unsent_.push_back(line);
        return;
    }
    const auto framed = line.toStdString() + "\n";
    connection_->write(framed.data(), static_cast<int>(framed.size()));
}

void ChantProcess::keepFromNow()
{
    startTimer(static_cast<int>(keptLoadedMs));
}

void ChantProcess::timerCallback()
{
    juce::Logger::writeToLog(juce::String::fromUTF8("chant: 5 min sans phrase : le modèle est rendu"));
    stop();
}

void ChantProcess::stop()
{
    stopTimer();
    signalThreadShouldExit();
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        if (connection_ != nullptr)
            connection_->close();
        if (listener_ != nullptr)
            listener_->close();
    }
    stopThread(3000);
    const std::lock_guard<std::mutex> lock{mutex_};
    // The launcher and the Python under it (ProcessTree.h): the model's memory goes with them.
    processes::killTree(processId_);
    processId_ = 0;
    if (process_ != nullptr)
        static_cast<void>(process_->kill());
    output_.reset();
    process_.reset();
    connection_.reset();
    listener_.reset();
    unsent_.clear();
    command_.clear();
}

void ChantProcess::run()
{
    const auto say = [this](const juce::var& event)
    {
        Heard heard;
        {
            const std::lock_guard<std::mutex> lock{mutex_};
            heard = heard_;
        }
        if (heard)
            heard(event);
    };
    const auto ended = [&say](const juce::String& why)
    {
        auto* event = new juce::DynamicObject();
        event->setProperty("event", "error");
        event->setProperty("code", "gone");
        event->setProperty("message", why);
        say(juce::var{event});
    };

    auto listening = std::make_unique<juce::StreamingSocket>();
    if (!listening->createListener(0, "127.0.0.1"))
    {
        ended(tr("Aucun port local libre pour le chanteur."));
        return;
    }
    juce::StringArray command;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        command = command_;
    }
    command.addArray(juce::StringArray{"--port", juce::String{listening->getBoundPort()}});
    auto started = std::make_unique<juce::ChildProcess>();
    const auto before = processes::children();
    if (!started->start(command, juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr))
    {
        ended(tr("Le service du chant ne s'est pas lancé : relance Proof."));
        return;
    }
    juce::StreamingSocket* listener = nullptr;
    juce::ChildProcess* process = nullptr;
    ProcessOutput* output = nullptr;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        listener_ = std::move(listening);
        process_ = std::move(started);
        output_ = std::make_unique<ProcessOutput>(
            *process_,
            [](const juce::String& said)
            { juce::Logger::writeToLog(juce::String::fromUTF8("chant: dit : ") + said); });
        processId_ = processes::startedBetween(before, processes::children());
        listener = listener_.get();
        process = process_.get();
        output = output_.get();
    }
    if (threadShouldExit()) // stopped while it started: stop() kills what is now there, after this thread
        return;
    if (!ProcessOutput::waitForCall(
            *listener, *process, acceptTimeoutMs, [this] { return threadShouldExit(); }))
    {
        if (!threadShouldExit())
            ended(process->isRunning() ? tr("Le service du chant ne s'est pas connecté.")
                                       : output->endedBeforeCall(tr("Le service du chant")));
        return;
    }
    auto* accepted = listener->waitForNextConnection();
    if (accepted == nullptr)
        return;
    juce::StreamingSocket* connection = nullptr;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        connection_.reset(accepted);
        connection = accepted;
        for (const auto& line : unsent_)
        {
            const auto framed = line.toStdString() + "\n";
            connection_->write(framed.data(), static_cast<int>(framed.size()));
        }
        unsent_.clear();
    }
    std::array<char, 8192> buffer{};
    juce::String incoming;
    while (!threadShouldExit() && connection->isConnected())
    {
        const auto ready = connection->waitUntilReady(true, readTimeoutMs);
        if (ready < 0)
            break;
        if (ready == 0)
            continue;
        const auto read = connection->read(buffer.data(), static_cast<int>(buffer.size()), false);
        if (read <= 0)
            break;
        incoming += juce::String::fromUTF8(buffer.data(), read);
        for (auto newline = incoming.indexOfChar('\n'); newline >= 0; newline = incoming.indexOfChar('\n'))
        {
            const auto line = incoming.substring(0, newline).trim();
            incoming = incoming.substring(newline + 1);
            if (line.isNotEmpty())
                say(juce::JSON::parse(line));
        }
    }
    if (!threadShouldExit()) // killed or crashed while a phrase may wait: said
        ended(tr("Le service du chant s'est arrêté : {1}", output->lastLine()));
}

} // namespace daw::app
