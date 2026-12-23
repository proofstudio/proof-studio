// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/engine/AudioService.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#if defined(_WIN32)
// clang-format off
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
// clang-format on
#endif

namespace daw::engine
{

using Clock = std::chrono::steady_clock;

// An answer stays true this long: a keeper looking every second asks once a
// look, not once per call.
constexpr auto freshFor = std::chrono::seconds(1);

std::mutex defaultLock;
std::string defaultName;

struct AudioService::State
{
    std::mutex mutex;
    std::condition_variable answered;
    bool waiting{false};
    bool everAnswered{false};
    Clock::time_point lastAnswer{};
    int asked{0};
};

AudioService::AudioService(Question question)
    : question_(std::move(question))
    , state_(std::make_shared<State>())
{
}

bool AudioService::answers(int waitMs)
{
    std::unique_lock lock{state_->mutex};
    if (!state_->waiting && state_->everAnswered && Clock::now() - state_->lastAnswer < freshFor)
        return true;
    if (!state_->waiting)
    {
        state_->waiting = true;
        ++state_->asked;
        // Detached: a question that never returns must not hold whoever asked
        // it, nor the application's quitting.
        std::thread(
            [state = state_, question = question_]
            {
                question();
                const std::lock_guard done{state->mutex};
                state->waiting = false;
                state->everAnswered = true;
                state->lastAnswer = Clock::now();
                state->answered.notify_all();
            })
            .detach();
    }
    return state_->answered.wait_for(
        lock, std::chrono::milliseconds(waitMs), [this] { return !state_->waiting; });
}

int AudioService::asked() const
{
    const std::lock_guard lock{state_->mutex};
    return state_->asked;
}

std::string AudioService::defaultOutput()
{
    const std::lock_guard lock{defaultLock};
    return defaultName;
}

void AudioService::ask()
{
#if defined(_WIN32)
    const auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* devices = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator),
                                   nullptr,
                                   CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator),
                                   reinterpret_cast<void**>(&devices))))
    {
        // Every card and its name, as JUCE's scan reads them:
        // The question passed and that scan then waited 40 s in the registry.
        IMMDeviceCollection* all = nullptr;
        UINT count = 0;
        if (SUCCEEDED(devices->EnumAudioEndpoints(eAll, DEVICE_STATE_ACTIVE, &all)) &&
            SUCCEEDED(all->GetCount(&count)))
        {
            for (UINT index = 0; index < count; ++index)
            {
                IMMDevice* card = nullptr;
                if (FAILED(all->Item(index, &card)))
                    continue;
                IPropertyStore* properties = nullptr;
                if (SUCCEEDED(card->OpenPropertyStore(STGM_READ, &properties)))
                {
                    // PKEY_Device_FriendlyName, as JUCE spells it.
                    const PROPERTYKEY friendlyName{
                        {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
                    PROPVARIANT value;
                    PropVariantInit(&value);
                    static_cast<void>(properties->GetValue(friendlyName, &value));
                    PropVariantClear(&value);
                    properties->Release();
                }
                card->Release();
            }
        }
        if (all != nullptr)
            all->Release();

        IMMDevice* device = nullptr;
        if (SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)))
        {
            IPropertyStore* properties = nullptr;
            if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties)))
            {
                const PROPERTYKEY friendlyName{
                    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
                PROPVARIANT value;
                PropVariantInit(&value);
                if (SUCCEEDED(properties->GetValue(friendlyName, &value)) && value.vt == VT_LPWSTR)
                {
                    const auto length =
                        WideCharToMultiByte(CP_UTF8, 0, value.pwszVal, -1, nullptr, 0, nullptr, nullptr);
                    std::string name(static_cast<std::size_t>(std::max(0, length - 1)), '\0');
                    if (length > 1)
                        WideCharToMultiByte(
                            CP_UTF8, 0, value.pwszVal, -1, name.data(), length, nullptr, nullptr);
                    const std::lock_guard lock{defaultLock};
                    defaultName = std::move(name);
                }
                PropVariantClear(&value);
                properties->Release();
            }

            IAudioClient* client = nullptr;
            if (SUCCEEDED(device->Activate(
                    __uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client))))
            {
                WAVEFORMATEX* mix = nullptr;
                if (SUCCEEDED(client->GetMixFormat(&mix)))
                {
                    WAVEFORMATEX* closest = nullptr;
                    static_cast<void>(client->IsFormatSupported(AUDCLNT_SHAREMODE_SHARED, mix, &closest));
                    CoTaskMemFree(closest);
                    CoTaskMemFree(mix);
                }
                client->Release();
            }
            device->Release();
        }
        devices->Release();
    }
    if (SUCCEEDED(com))
        CoUninitialize();
#endif
}

} // namespace daw::engine
