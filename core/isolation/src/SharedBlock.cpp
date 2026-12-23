// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "daw/isolation/SharedBlock.h"

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <new>

namespace daw::isolation
{

#if JUCE_WINDOWS

namespace
{

std::wstring local(const juce::String& name, const char* suffix)
{
    return (juce::String("Local\\") + name + suffix).toWideCharPointer();
}

} // namespace

SharedBlock::SharedBlock(juce::String name, void* mapping, Block* block, void* request, void* answer)
    : name_(std::move(name))
    , mapping_(mapping)
    , block_(block)
    , request_(request)
    , answer_(answer)
{
}

std::unique_ptr<SharedBlock> SharedBlock::create(const juce::String& name)
{
    const auto size = sizeof(Block);
    auto mapping = CreateFileMappingW(INVALID_HANDLE_VALUE,
                                      nullptr,
                                      PAGE_READWRITE,
                                      static_cast<DWORD>(static_cast<std::uint64_t>(size) >> 32),
                                      static_cast<DWORD>(size & 0xFFFFFFFFu),
                                      local(name, "-bloc").c_str());
    if (mapping == nullptr)
        return nullptr;
    auto* view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, size);
    // Auto-reset: one wake per block, and a wake that arrives late is told
    // apart by the block numbers, never by the event.
    auto request = CreateEventW(nullptr, FALSE, FALSE, local(name, "-demande").c_str());
    auto answer = CreateEventW(nullptr, FALSE, FALSE, local(name, "-reponse").c_str());
    if (view == nullptr || request == nullptr || answer == nullptr)
    {
        if (view != nullptr)
            UnmapViewOfFile(view);
        for (auto handle : {mapping, request, answer})
            if (handle != nullptr)
                CloseHandle(handle);
        return nullptr;
    }
    auto* block = new (view) Block{};
    block->layoutVersion = version;
    return std::unique_ptr<SharedBlock>(new SharedBlock(name, mapping, block, request, answer));
}

std::unique_ptr<SharedBlock> SharedBlock::open(const juce::String& name)
{
    auto mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, local(name, "-bloc").c_str());
    if (mapping == nullptr)
        return nullptr;
    auto* view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Block));
    auto request = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, local(name, "-demande").c_str());
    auto answer = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, local(name, "-reponse").c_str());
    if (view == nullptr || request == nullptr || answer == nullptr ||
        static_cast<Block*>(view)->layoutVersion != version)
    {
        if (view != nullptr)
            UnmapViewOfFile(view);
        for (auto handle : {mapping, request, answer})
            if (handle != nullptr)
                CloseHandle(handle);
        return nullptr;
    }
    return std::unique_ptr<SharedBlock>(
        new SharedBlock(name, mapping, static_cast<Block*>(view), request, answer));
}

SharedBlock::~SharedBlock()
{
    UnmapViewOfFile(block_);
    for (auto handle : {mapping_, request_, answer_})
        CloseHandle(static_cast<HANDLE>(handle));
}

void SharedBlock::wakeHost() noexcept
{
    SetEvent(static_cast<HANDLE>(request_));
}

bool SharedBlock::waitForRequest(int milliseconds) noexcept
{
    return WaitForSingleObject(static_cast<HANDLE>(request_), static_cast<DWORD>(milliseconds)) ==
           WAIT_OBJECT_0;
}

void SharedBlock::wakeProof() noexcept
{
    SetEvent(static_cast<HANDLE>(answer_));
}

#else

SharedBlock::SharedBlock(juce::String name, void* mapping, Block* block, void* request, void* answer)
    : name_(std::move(name))
    , mapping_(mapping)
    , block_(block)
    , request_(request)
    , answer_(answer)
{
}

std::unique_ptr<SharedBlock> SharedBlock::create(const juce::String&)
{
    return nullptr;
}

std::unique_ptr<SharedBlock> SharedBlock::open(const juce::String&)
{
    return nullptr;
}

SharedBlock::~SharedBlock() = default;
void SharedBlock::wakeHost() noexcept {}
bool SharedBlock::waitForRequest(int) noexcept
{
    return false;
}
void SharedBlock::wakeProof() noexcept {}

#endif

} // namespace daw::isolation
