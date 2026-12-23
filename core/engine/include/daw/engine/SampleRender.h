// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#pragma once

#include "daw/domain/sample/SampleEdit.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>

namespace daw::engine
{

// The sound a sample edit gives: the
// part kept, reversed, faded, its pitch and its length changed, normalized
// last. Computed once, offline, on the whole sound: the sampler and the audio
// clip play the result as it is, so what is heard, rendered and verified are
// the same samples.
//
// Resampled, libsamplerate in its best sinc (the pitch follows the speed);
// stretched, the pitch resampled the same way and the length given back by
// Signalsmith Stretch, which keeps the pitch. A cut inside the file gets 1 ms
// of fade where no longer fade is set.
[[nodiscard]] juce::AudioBuffer<float> renderSampleEdit(const juce::AudioBuffer<float>& file,
                                                        double sampleRate,
                                                        const domain::sample::SampleEdit& edit,
                                                        double projectBpm);

// What names a rendered sound: 16 hex digits, the same for the same edit at
// the same speed, and changed with the render's version.
[[nodiscard]] std::string sampleEditKey(const domain::sample::SampleEdit& edit, double projectBpm);

// The file `source` plays with its edit: rendered once beside it, as
// « <its name>-<key>.wav » in 32-bit float, and found there the next time
// (an undo comes back to a sound already rendered). Empty when the source
// cannot be read or the result written.
[[nodiscard]] juce::File renderedSampleFile(juce::AudioFormatManager& formats,
                                            const juce::File& source,
                                            const domain::sample::SampleEdit& edit,
                                            double projectBpm);

// Where renderedSampleFile writes that sound, whether it is there yet or not.
[[nodiscard]] juce::File
renderedSamplePath(const juce::File& source, const domain::sample::SampleEdit& edit, double projectBpm);

// The renders of sample edits off the message thread: a 30 s sample in stereo took 2.5
// to 3.7 s of a held screen, a stretched loop 4.9 s. One thread under the normal priority, one render at a
// time, a sound asked twice rendered once. `ready` is called on the message thread after each one, written or
// not.
class SampleRenders final : private juce::Thread
{
public:
    SampleRenders(juce::AudioFormatManager& formats, std::function<void()> ready);
    ~SampleRenders() override;

    // Message thread. The rendered file when it is there; otherwise it is asked for (`asked` says so), and
    // none is returned. A sound whose render failed is not asked again: none, and not asked.
    [[nodiscard]] juce::File fileOrAsk(const juce::File& source,
                                       const domain::sample::SampleEdit& edit,
                                       double projectBpm,
                                       bool* asked = nullptr);
    // Whether a render is asked or under way. Any thread.
    [[nodiscard]] bool busy() const;

private:
    struct Job
    {
        juce::File source;
        domain::sample::SampleEdit edit;
        double bpm{0.0};
        juce::File target;
    };
    void run() override;

    juce::AudioFormatManager& formats_;
    std::function<void()> ready_;
    std::shared_ptr<std::atomic<bool>> alive_{std::make_shared<std::atomic<bool>>(true)};
    mutable std::mutex lock_;
    std::deque<Job> jobs_;
    std::set<juce::String> asked_;
    std::set<juce::String> failed_;
};

} // namespace daw::engine
