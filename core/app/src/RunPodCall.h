// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include <juce_core/juce_core.h>

namespace daw::app::runpod
{

// One call to a RunPod serverless endpoint (the singer's, the sounds'), on the caller's
// thread; `body` empty: a GET. The key goes in a header, never in the address, and never follows a
// redirection elsewhere. The address is the caller's: each feature keeps its own, with its row in
// docs/reseau.md.
struct Answer
{
    int status{0}; // 0: nothing came back
    juce::var json;
};

inline Answer
call(const juce::String& key, const juce::String& url, const juce::String& body, int timeoutMs = 5000)
{
    int status = 0;
    const auto handling =
        body.isEmpty() ? juce::URL::ParameterHandling::inAddress : juce::URL::ParameterHandling::inPostData;
    const auto options =
        juce::URL::InputStreamOptions{handling}
            .withExtraHeaders("Authorization: Bearer " + key +
                              "\r\nContent-Type: application/json\r\nUser-Agent: proof-studio")
            .withConnectionTimeoutMs(timeoutMs)
            .withNumRedirectsToFollow(0)
            .withStatusCode(&status);
    const auto target = body.isEmpty() ? juce::URL{url} : juce::URL{url}.withPOSTData(body);
    const auto stream = target.createInputStream(options);
    if (stream == nullptr)
        return {};
    return {status, juce::JSON::parse(stream->readEntireStreamAsString())};
}

// No machine running, starting or kept for the endpoint: the queue waits for a card RunPod does not have
// (or « Max workers » is 0, which RunPod itself sets after a week without a request).
inline bool noMachine(const juce::String& key, const juce::String& base)
{
    const auto workers = call(key, base + "health", {}).json.getProperty("workers", {});
    int count = 0;
    for (const auto* name : {"running", "initializing", "idle", "ready"})
        count += static_cast<int>(workers.getProperty(name, 0));
    return count == 0;
}

} // namespace daw::app::runpod
