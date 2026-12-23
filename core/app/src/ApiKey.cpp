// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "ApiKey.h"

#include "daw/domain/Tr.h"

#include <mutex>

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// After windows.h, which it needs: a separate block, so the sorting of
// includes leaves the order alone.
#include <wincred.h>
#pragma comment(lib, "advapi32.lib")
#else
#include <cstdlib>
#endif

#include <vector>

namespace daw::app
{

namespace
{

#if JUCE_WINDOWS
// The environment Windows hands to the processes this one starts.
juce::String environmentValue(const char* name)
{
    const auto wide = juce::String{name};
    const auto length = GetEnvironmentVariableW(wide.toWideCharPointer(), nullptr, 0);
    if (length == 0)
        return {};
    std::vector<wchar_t> buffer(length);
    GetEnvironmentVariableW(wide.toWideCharPointer(), buffer.data(), length);
    return juce::String{buffer.data()};
}
#else
juce::String environmentValue(const char* name)
{
    const auto* value = std::getenv(name);
    return value != nullptr ? juce::String::fromUTF8(value) : juce::String{};
}
#endif

} // namespace

namespace
{
std::mutex heldMutex;
juce::String heldKey;

void clearVariable()
{
#if JUCE_WINDOWS
    SetEnvironmentVariableW(juce::String{ApiKey::variable}.toWideCharPointer(), nullptr);
#else
    unsetenv(ApiKey::variable);
#endif
}
} // namespace

juce::String ApiKey::variableValue(const char* name)
{
    return environmentValue(name);
}

void ApiKey::setVariable(const char* name, const juce::String& value)
{
#if JUCE_WINDOWS
    SetEnvironmentVariableW(juce::String{name}.toWideCharPointer(),
                            value.isEmpty() ? nullptr : value.toWideCharPointer());
#else
    if (value.isEmpty())
        unsetenv(name);
    else
        setenv(name, value.toRawUTF8(), 1);
#endif
}

ApiKey::ApiKey(juce::String target)
    : target_(std::move(target))
{
}

void ApiKey::load(bool readKey)
{
    const auto fromVariable = environmentValue(variable).trim();
    fromEnvironment_ = fromVariable.isNotEmpty();
    clearVariable();
    if (!readKey)
    {
        ignored_ = fromEnvironment_;
        fromEnvironment_ = false;
        source_ = Source::none;
        return;
    }
    if (fromEnvironment_)
    {
        hold(fromVariable);
        source_ = Source::environment;
        return;
    }
    const auto kept = readVault();
    if (kept.isEmpty())
    {
        source_ = Source::none;
        return;
    }
    hold(kept);
    source_ = Source::vault;
}

void ApiKey::forgetEnvironmentForTest()
{
    hold({});
    fromEnvironment_ = false;
    source_ = Source::none;
}

void ApiKey::hold(const juce::String& key)
{
    const std::lock_guard<std::mutex> lock{heldMutex};
    heldKey = key;
}

void ApiKey::lendVariable(bool lend) const
{
    if (source_ != Source::environment)
        return;
#if JUCE_WINDOWS
    const auto key = held();
    SetEnvironmentVariableW(juce::String{variable}.toWideCharPointer(),
                            lend ? key.toWideCharPointer() : nullptr);
#else
    if (lend)
        setenv(variable, held().toRawUTF8(), 1);
    else
        unsetenv(variable);
#endif
}

juce::String ApiKey::held()
{
    const std::lock_guard<std::mutex> lock{heldMutex};
    return heldKey;
}

#if JUCE_WINDOWS

bool ApiKey::store(const juce::String& key, juce::String& error)
{
    const auto trimmed = key.trim();
    if (trimmed.isEmpty())
    {
        error = tr("la clé est vide");
        return false;
    }

    if (!writeVault(target_, trimmed, error))
        return false;

    if (fromEnvironment_)
    {
        error = tr("rangée ; mais la variable {1} passe avant elle tant qu'elle est posée", variable);
        return true;
    }
    hold(trimmed);
    source_ = Source::vault;
    return true;
}

bool ApiKey::remove(juce::String& error)
{
    if (!removeVault(target_, error))
        return false;
    if (!fromEnvironment_)
    {
        hold({});
        source_ = Source::none;
    }
    return true;
}

bool ApiKey::writeVault(const juce::String& target, const juce::String& value, juce::String& error)
{
    const juce::MemoryBlock bytes{value.toRawUTF8(), value.getNumBytesAsUTF8()};
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(target.toWideCharPointer());
    credential.UserName = const_cast<LPWSTR>(L"DAW IA");
    credential.CredentialBlobSize = static_cast<DWORD>(bytes.getSize());
    credential.CredentialBlob = static_cast<LPBYTE>(const_cast<void*>(bytes.getData()));
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    if (CredWriteW(&credential, 0) != FALSE)
        return true;
    error = tr("Windows n'a pas rangé la clé (erreur {1})", static_cast<int>(GetLastError()));
    return false;
}

bool ApiKey::removeVault(const juce::String& target, juce::String& error)
{
    if (CredDeleteW(target.toWideCharPointer(), CRED_TYPE_GENERIC, 0) != FALSE ||
        GetLastError() == ERROR_NOT_FOUND)
        return true;
    error = tr("Windows n'a pas retiré la clé (erreur {1})", static_cast<int>(GetLastError()));
    return false;
}

juce::String ApiKey::readVault(const juce::String& target)
{
    PCREDENTIALW credential = nullptr;
    if (CredReadW(target.toWideCharPointer(), CRED_TYPE_GENERIC, 0, &credential) == FALSE)
        return {};
    const auto key = juce::String::fromUTF8(reinterpret_cast<const char*>(credential->CredentialBlob),
                                            static_cast<int>(credential->CredentialBlobSize));
    SecureZeroMemory(credential->CredentialBlob, credential->CredentialBlobSize);
    CredFree(credential);
    return key;
}

juce::String ApiKey::readVault() const
{
    return readVault(target_);
}

#else

// Windows is the only target: elsewhere, the variable alone.
bool ApiKey::store(const juce::String&, juce::String& error)
{
    error = tr("le coffre de Windows n'existe pas sur ce système");
    return false;
}

bool ApiKey::remove(juce::String&)
{
    return true;
}

juce::String ApiKey::readVault() const
{
    return {};
}

bool ApiKey::writeVault(const juce::String&, const juce::String&, juce::String& error)
{
    error = tr("le coffre de Windows n'existe pas sur ce système");
    return false;
}

bool ApiKey::removeVault(const juce::String&, juce::String&)
{
    return true;
}

juce::String ApiKey::readVault(const juce::String&)
{
    return {};
}

#endif

} // namespace daw::app
