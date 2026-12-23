// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Samy B and contributors

#include "GuideView.h"
#include "MixSession.h"
#include "Verification.h"
#include "daw/domain/direction/Direction.h"
#include "daw/domain/serialization/Json.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <numbers>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// --verify-mcp: Claude played without Claude, on the door Proof opens for it (McpDoor.h), with
// the very lines `daw-services mcp` sends. The door is read from its file; a stranger without the token is
// closed; Claude reads and is refused a door of the panel; a group refused applies nothing; a group applied
// is one entry of the history, said « Fait : … » in the panel and in Claude's answer, and one Ctrl+Z takes it
// back; what removes much is asked in Proof's window, and « Ne rien retirer » applies nothing. No model, no
// key, no network: the CI runs it.

namespace daw::app
{
namespace
{

using domain::Value;

// What one scripted Claude asked, and what the door answered: a null answer is a door that closed or was
// silent. Filled on a thread of its own, read by the steps once `done`.
struct Exchange
{
    std::atomic<bool> done{false};
    std::vector<Value> answers;
};

// A junction (no right needed, unlike a symbolic link) from `link` to the folder `target`.
void junction(const juce::File& link, const juce::File& target)
{
    juce::ChildProcess made;
    if (made.start(juce::StringArray{
            "cmd.exe", "/c", "mklink", "/J", link.getFullPathName(), target.getFullPathName()}))
        made.waitForProcessToFinish(10000);
}

// Claude's lines, in order, on a thread: the hello with `token`, then each request, each answer awaited.
// With `gives`, the last request is given up after a second, as the MCP server does after ten minutes.
std::shared_ptr<Exchange>
talk(juce::File file, std::string token, std::vector<std::pair<std::string, Value>> asked, bool gives = false)
{
    auto exchange = std::make_shared<Exchange>();
    std::thread{
        [exchange, file = std::move(file), token = std::move(token), asked = std::move(asked), gives]
        {
            const auto told = domain::json::read(file.loadFileAsString().toStdString());
            const auto port = told ? told.value().intAt("port") : domain::Result<std::int64_t>{0};
            juce::StreamingSocket socket;
            const bool connected = port && socket.connect("127.0.0.1", static_cast<int>(port.value()), 2000);
            const auto write = [&socket](const Value& message)
            {
                auto text = domain::json::write(message);
                text.push_back('\n');
                return socket.write(text.data(), static_cast<int>(text.size())) > 0;
            };
            juce::String incoming;
            std::array<char, 8192> buffer{};
            std::int64_t id = 0;
            if (connected)
                static_cast<void>(
                    write(Value::object({{"jsonrpc", Value{std::string{"2.0"}}},
                                         {"method", Value{std::string{"mcp.hello"}}},
                                         {"params", Value::object({{"token", Value{token}}})}})));
            for (const auto& [method, params] : asked)
            {
                ++id;
                Value answer{};
                if (connected && write(Value::object({{"jsonrpc", Value{std::string{"2.0"}}},
                                                      {"id", Value{id}},
                                                      {"method", Value{method}},
                                                      {"params", params}})))
                {
                    // A box in Proof may wait for its answer: a minute at most.
                    const auto deadline = juce::Time::getMillisecondCounter() + 60000u;
                    const auto cancelAt = juce::Time::getMillisecondCounter() + 1000u;
                    bool waits = gives && id == static_cast<std::int64_t>(asked.size());
                    while (answer.isNull() && juce::Time::getMillisecondCounter() < deadline)
                    {
                        for (auto newline = incoming.indexOfChar('\n'); newline >= 0 && answer.isNull();
                             newline = incoming.indexOfChar('\n'))
                        {
                            const auto line = incoming.substring(0, newline).trim();
                            incoming = incoming.substring(newline + 1);
                            if (auto read = domain::json::read(line.toStdString());
                                read && read.value().intAt("id") && read.value().intAt("id").value() == id)
                                answer = std::move(read).value();
                        }
                        if (!answer.isNull())
                            break;
                        if (waits && juce::Time::getMillisecondCounter() > cancelAt)
                        {
                            waits = false;
                            static_cast<void>(
                                write(Value::object({{"method", Value{std::string{"rpc.cancel"}}},
                                                     {"params", Value::object({{"id", Value{id}}})}})));
                        }
                        const auto ready = socket.waitUntilReady(true, 200);
                        if (ready < 0)
                            break;
                        if (ready == 0)
                            continue;
                        const auto read = socket.read(buffer.data(), static_cast<int>(buffer.size()), false);
                        if (read <= 0)
                            break;
                        incoming += juce::String::fromUTF8(buffer.data(), read);
                    }
                }
                exchange->answers.push_back(std::move(answer));
            }
            socket.close();
            exchange->done = true;
        }}
        .detach();
    return exchange;
}

// The token read when the step runs: the first step of --verify-mcp reads it from the door's file.
std::shared_ptr<Exchange> talk(juce::File file,
                               const std::function<std::string()>& token,
                               std::vector<std::pair<std::string, Value>> asked)
{
    return talk(std::move(file), token(), std::move(asked));
}

Value command(std::string type, Value payload)
{
    return Value::object({{"type", Value{std::move(type)}}, {"payload", std::move(payload)}});
}

Value execute(std::string label, Value::Array commands, std::string confirm = {})
{
    auto params =
        Value::object({{"label", Value{std::move(label)}}, {"commands", Value::array(std::move(commands))}});
    if (!confirm.empty())
        static_cast<void>(params.set("confirm", Value{std::move(confirm)}));
    return params;
}

Value addTrack(const std::string& id, std::string name)
{
    return command(
        "track.add",
        Value::object({{"trackId", Value{id}}, {"name", Value{std::move(name)}}, {"volumeDb", Value{0.0}}}));
}

// The sounds of the drill's kit, written by the check: never a sound of the person.
constexpr double soundRate = 48000.0;

void writeMono(const juce::File& file, const std::vector<float>& samples)
{
    static_cast<void>(file.getParentDirectory().createDirectory());
    static_cast<void>(file.deleteFile());
    juce::AudioBuffer<float> buffer{1, static_cast<int>(samples.size())};
    buffer.copyFrom(0, 0, samples.data(), static_cast<int>(samples.size()));
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(
        stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(soundRate).withNumChannels(1).withBitsPerSample(24));
    if (writer != nullptr)
        static_cast<void>(writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples()));
}

std::vector<float> decaying(double hz, double seconds, double decayDbPerSecond)
{
    std::vector<float> samples(static_cast<std::size_t>(seconds * soundRate));
    for (std::size_t at = 0; at < samples.size(); ++at)
    {
        const auto time = static_cast<double>(at) / soundRate;
        samples[at] = static_cast<float>(0.7 * std::pow(10.0, -decayDbPerSecond * time / 20.0) *
                                         std::sin(2.0 * std::numbers::pi * hz * time));
    }
    return samples;
}

std::vector<float> noise(double seconds, double decayDbPerSecond, unsigned seed)
{
    std::mt19937 draw{seed};
    std::uniform_real_distribution<float> uniform{-1.0f, 1.0f};
    std::vector<float> samples(static_cast<std::size_t>(seconds * soundRate));
    for (std::size_t at = 0; at < samples.size(); ++at)
        samples[at] = static_cast<float>(
            0.6 * std::pow(10.0, -decayDbPerSecond * static_cast<double>(at) / soundRate / 20.0) *
            uniform(draw));
    return samples;
}

std::string errorCode(const Value& answer)
{
    const auto* error = answer.find("error");
    const auto code = error != nullptr ? error->stringAt("code") : domain::Result<std::string>{std::string{}};
    return code ? code.value() : std::string{};
}

} // namespace

void Verification::buildMcp()
{
    struct Shared
    {
        std::string token;
        std::shared_ptr<Exchange> exchange;
        std::size_t depth{0};
        std::string before;
        std::string bass;
        std::array<std::string, 2> pair;
    };
    auto shared = std::make_shared<Shared>();
    const auto ended = [shared] { return shared->exchange != nullptr && shared->exchange->done.load(); };
    const auto hasTrack = [this](const std::string& id)
    {
        auto parsed = domain::TrackId::parse(id);
        return parsed && state_.findTrack(parsed.value()) != nullptr;
    };

    add("la porte de Claude : son fichier dit un port et un jeton de 128 bits",
        [this, shared]
        {
            const auto file = mcpFile_ ? mcpFile_() : juce::File{};
            const auto told = domain::json::read(file.loadFileAsString().toStdString());
            const auto port = told ? told.value().intAt("port") : domain::Result<std::int64_t>{0};
            const auto token =
                told ? told.value().stringAt("token") : domain::Result<std::string>{std::string{}};
            check(file.existsAsFile(), "le fichier : " + file.getFullPathName().toStdString());
            check(port && port.value() > 0, "un port");
            check(token && token.value().size() == 32, "un jeton de 32 chiffres hexadécimaux");
            shared->token = token ? token.value() : std::string{};
        });

    add(
        "un inconnu sans le jeton : la porte ferme, sans rien lire",
        [this, shared]
        {
            shared->exchange =
                talk(mcpFile_(), "0123456789abcdef0123456789abcdef", {{"state.get", Value::object({})}});
        },
        ended,
        15000.0);
    add("rien n'a été répondu à l'inconnu",
        [this, shared] { check(shared->exchange->answers.at(0).isNull(), "aucune réponse"); });

    add(
        "Claude lit le projet, et une porte du panneau lui est refusée",
        [this, shared]
        {
            shared->exchange = talk(mcpFile_(),
                                    shared->token,
                                    {{"state.get", Value::object({})},
                                     {"tools.list", Value::object({})},
                                     {"mix.start", Value::object({})}});
        },
        ended,
        15000.0);
    add("l'état, la table des commandes, et mix.start refusé",
        [this, shared]
        {
            const auto& answers = shared->exchange->answers;
            const auto* state = answers.at(0).find("result");
            check(state != nullptr && state->contains("tracks"), "state.get donne les pistes");
            const auto* tools = answers.at(1).find("result");
            check(tools != nullptr && tools->asArray() != nullptr && !tools->asArray()->empty(),
                  "tools.list donne la table");
            check(errorCode(answers.at(2)) == "unknownMethod",
                  "mix.start : « " + errorCode(answers.at(2)) + " »");
        });

    add(
        "un groupe refusé : rien n'est appliqué",
        [this, shared]
        {
            shared->depth = depth();
            shared->before = domain::json::write(state_.toValue());
            shared->exchange =
                talk(mcpFile_(),
                     shared->token,
                     {{"commands.execute",
                       execute("Claude : une piste sans nom",
                               {command("track.add",
                                        Value::object({{"trackId", Value{std::string{"pas un id"}}}}))})}});
        },
        ended,
        15000.0);
    add("le refus est dit à Claude, le projet à l'octet",
        [this, shared]
        {
            check(errorCode(shared->exchange->answers.at(0)) == "refused",
                  "refusé : « " + errorCode(shared->exchange->answers.at(0)) + " »");
            check(depth() == shared->depth, "l'historique n'a pas bougé");
            check(domain::json::write(state_.toValue()) == shared->before, "le projet à l'octet");
        });

    add(
        "Claude applique une demande de deux commandes",
        [this, shared]
        {
            shared->depth = depth();
            shared->before = domain::json::write(state_.toValue());
            shared->bass = domain::TrackId::generate().toString();
            shared->exchange = talk(mcpFile_(),
                                    shared->token,
                                    {{"commands.execute",
                                      execute("Claude : ajoute une basse à -6 dB",
                                              {addTrack(shared->bass, "Basse de Claude"),
                                               command("track.set_volume",
                                                       Value::object({{"trackId", Value{shared->bass}},
                                                                      {"volumeDb", Value{-6.0}}}))})}});
        },
        ended,
        15000.0);
    add("un seul groupe, « Fait : … » dans le panneau et dans la réponse de Claude",
        [this, shared, hasTrack]
        {
            const auto* result = shared->exchange->answers.at(0).find("result");
            const auto said =
                result != nullptr ? result->stringAt("said") : domain::Result<std::string>{std::string{}};
            check(hasTrack(shared->bass), "la piste « Basse de Claude » est là");
            check(depth() == shared->depth + 1, "une seule entrée de plus dans l'historique");
            check(said && said.value().rfind("Fait : ", 0) == 0,
                  "Claude lit « " + (said ? said.value() : "") + " »");
            const auto lines = copilot_.transcript();
            check(lines.size() >= 2 && lines[lines.size() - 2].text == "Claude : ajoute une basse à -6 dB",
                  "le panneau dit la demande de Claude");
            check(!lines.empty() && said && lines.back().text == said.value(),
                  "le panneau dit le même « Fait »");
        });

    add(
        "un Ctrl+Z défait toute la demande",
        [this] { key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0}); },
        [this, shared, hasTrack] { return !hasTrack(shared->bass); });
    add("le projet est revenu à l'octet",
        [this, shared]
        {
            check(depth() == shared->depth, "l'historique est revenu");
            check(domain::json::write(state_.toValue()) == shared->before, "le projet à l'octet");
        });

    add(
        "deux pistes de Claude, puis une demande qui les retire toutes les deux",
        [this, shared]
        {
            shared->pair = {domain::TrackId::generate().toString(), domain::TrackId::generate().toString()};
            shared->exchange = talk(
                mcpFile_(),
                shared->token,
                {{"commands.execute",
                  execute("Claude : deux pistes",
                          {addTrack(shared->pair[0], "Un"), addTrack(shared->pair[1], "Deux")})},
                 {"commands.execute",
                  execute("Claude : supprime tout",
                          {command("track.remove", Value::object({{"trackId", Value{shared->pair[0]}}})),
                           command("track.remove", Value::object({{"trackId", Value{shared->pair[1]}}}))},
                          "Ça retire 2 pistes.")}});
        },
        [] { return alertSaying(juce::String::fromUTF8("Claude veut retirer")) != nullptr; },
        15000.0);
    add(
        "Proof le demande dans sa fenêtre : « Ne rien retirer »",
        [this]
        {
            auto* box = alertSaying(juce::String::fromUTF8("Claude veut retirer"));
            check(box != nullptr, "la boîte « Claude veut retirer »");
            if (box != nullptr)
                box->exitModalState(0);
        },
        ended,
        15000.0);
    add("rien n'est retiré, et Claude le lit",
        [this, shared, hasTrack]
        {
            const auto& answers = shared->exchange->answers;
            check(answers.at(0).find("result") != nullptr, "les deux pistes posées");
            check(errorCode(answers.at(1)) == "refused", "le refus de la personne dit à Claude");
            check(hasTrack(shared->pair[0]) && hasTrack(shared->pair[1]), "les deux pistes sont encore là");
        });

    add(
        "la même demande, mais Claude cesse d'attendre : il lit que rien n'est fait",
        [this, shared]
        {
            shared->exchange = talk(
                mcpFile_(),
                shared->token,
                {{"commands.execute",
                  execute("Claude : supprime tout",
                          {command("track.remove", Value::object({{"trackId", Value{shared->pair[0]}}})),
                           command("track.remove", Value::object({{"trackId", Value{shared->pair[1]}}}))},
                          "Ça retire 2 pistes.")}},
                true);
        },
        ended,
        15000.0);
    add("« Retirer », cliqué trop tard, ne retire rien, et Proof le dit",
        [this, shared]
        {
            check(shared->exchange->done && errorCode(shared->exchange->answers.front()) == "abandoned",
                  "Claude lit l'abandon");
            auto* box = alertSaying(juce::String::fromUTF8("Claude veut retirer"));
            check(box != nullptr, "la boîte est encore là");
            if (box != nullptr)
                box->exitModalState(1);
        });
    add("les deux pistes sont encore là",
        [this, shared, hasTrack]
        {
            check(alertSaying(juce::String::fromUTF8("Claude veut retirer")) == nullptr, "la boîte partie");
            check(hasTrack(shared->pair[0]) && hasTrack(shared->pair[1]), "les deux pistes sont encore là");
            const auto lines = copilot_.transcript();
            check(!lines.empty() && lines.back().text.find("trop tard") != std::string::npos,
                  "Proof dit que la réponse est venue trop tard");
        });

    // « Montre-moi » on the screen: the person's hand, none of the door's.
    add(
        "un guide à l'écran : Claude demande d'appliquer, d'arranger, de faire un beat",
        [this, shared]
        {
            check(copilot_.showWritten("ton premier beat"), "le guide est à l'écran");
            shared->before = domain::json::write(state_.toValue());
            shared->exchange =
                talk(mcpFile_(),
                     shared->token,
                     {{"commands.execute",
                       execute("Claude : une piste",
                               {addTrack(domain::TrackId::generate().toString(), "Pendant le guide")})},
                      {"arrangement.reference", Value::object({})},
                      {"beat.make", Value::object({{"sentence", Value{std::string{"un beat"}}}})}});
        },
        ended,
        15000.0);
    add("les trois refusés, le projet à l'octet ; Échap ferme le guide",
        [this, shared]
        {
            for (const auto& answer : shared->exchange->answers)
                check(errorCode(answer) == "conflict", domain::json::write(answer));
            check(domain::json::write(state_.toValue()) == shared->before, "le projet à l'octet");
            static_cast<void>(handKey(juce::KeyPress{juce::KeyPress::escapeKey}));
            check(guide_ != nullptr && !guide_->running(), "le guide est parti");
        });

    buildMcpProd([shared] { return shared->token; });
}

// A whole drill at 142 BPM in C# minor, by the door alone, on a kit of sounds written here
// (never the person's): the folder asked in Proof's window, the sounds searched, the kit laid, the 808 tuned
// on the tonic, the drums of a style, the 808's notes, humanised, placed; one group, heard, one Ctrl+Z.
void Verification::buildMcpProd(const std::function<std::string()>& token)
{
    struct Prod
    {
        // The kit lives in the system's temporary folder: a junction needs NTFS, and the verification's own
        // folder may sit on a volume without it (the runner's, on exFAT).
        juce::File root;
        juce::File sounds;
        std::shared_ptr<Exchange> exchange;
        double since{0.0};
        std::map<std::string, std::string> found; // file name, path as the search gave it
        std::size_t depth{0};
        std::string before;
        std::string pattern;
        std::map<std::string, std::pair<std::string, std::string>> channels; // role, {trackId, clipId}

        Prod() = default;
        Prod(const Prod&) = delete;
        Prod& operator=(const Prod&) = delete;
        // The junction is removed as a link, never followed.
        ~Prod() { root.deleteRecursively(false); }
    };
    auto prod = std::make_shared<Prod>();
    const auto ended = [prod] { return prod->exchange != nullptr && prod->exchange->done.load(); };
    const juce::String folderAsked = juce::String::fromUTF8("Claude veut ajouter un dossier");

    add(
        "un kit écrit ici, et Claude demande son dossier dans la fenêtre de Proof",
        [this, prod, token]
        {
            prod->root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getNonexistentChildFile("proof-verify-mcp", "", false);
            prod->sounds = prod->root.getChildFile("sons-de-la-porte");
            writeMono(prod->sounds.getChildFile("Kick Drill.wav"), decaying(60.0, 0.35, 60.0));
            writeMono(prod->sounds.getChildFile("Snare Drill.wav"), noise(0.25, 50.0, 1));
            writeMono(prod->sounds.getChildFile("Hat Closed.wav"), noise(0.08, 200.0, 2));
            // An A (55 Hz): tuned on C#, the tonic, it is moved.
            writeMono(prod->sounds.getChildFile("808 Long.wav"), decaying(55.0, 2.0, 6.0));
            // A folder of the person's reached by a junction in the kit: its sound is hers.
            const auto elsewhere = prod->root.getChildFile("sons-a-cote");
            writeMono(elsewhere.getChildFile("Perc Joint.wav"), noise(0.1, 120.0, 3));
            const auto link = prod->sounds.getChildFile("par-jonction");
            junction(link, elsewhere);
            check(link.getChildFile("Perc Joint.wav").existsAsFile(),
                  "la jonction vers un autre dossier : " + link.getFullPathName().toStdString());
            prod->exchange =
                talk(mcpFile_(),
                     token,
                     {{"samples.add_folder",
                       Value::object({{"folder", Value{prod->sounds.getFullPathName().toStdString()}},
                                      {"who", Value{std::string{"Claude"}}}})}});
        },
        [folderAsked] { return alertSaying(folderAsked) != nullptr; },
        15000.0);
    add(
        "la personne répond « Ajouter »",
        [folderAsked]
        {
            if (auto* box = alertSaying(folderAsked); box != nullptr)
                box->exitModalState(1);
        },
        ended,
        15000.0);
    add(
        "le dossier est ajouté, et Claude le lit",
        [this, prod]
        {
            const auto* result = prod->exchange->answers.at(0).find("result");
            check(result != nullptr && result->contains("ajoute"), "« ajoute » rendu à Claude");
        },
        // The index lists the folder on a pool: the kit and the sound behind the junction, all five.
        [this, prod]
        {
            const auto entries = samples_.searchIndex();
            const auto inKit =
                entries == nullptr
                    ? 0
                    : std::count_if(
                          entries->begin(),
                          entries->end(),
                          [prod](const ui::SearchEntry& entry) {
                              return juce::File{juce::String::fromUTF8(entry.path.c_str())}.isAChildOf(
                                  prod->sounds);
                          });
            return inKit >= 5;
        },
        30000.0);

    add(
        "Claude cherche les sons du kit",
        [this, prod, token]
        {
            prod->exchange =
                talk(mcpFile_(),
                     token,
                     {{"samples.search",
                       Value::object(
                           {{"query", Value{std::string{"drill"}}}, {"limit", Value{std::int64_t{50}}}})},
                      {"samples.search", Value::object({{"query", Value{std::string{"808"}}}})},
                      {"samples.search", Value::object({{"query", Value{std::string{"hat"}}}})},
                      {"samples.search", Value::object({{"query", Value{std::string{"perc"}}}})}});
        },
        ended,
        15000.0);
    add("chaque son est trouvé par son chemin, dans le dossier ajouté",
        [this, prod]
        {
            for (const auto& answer : prod->exchange->answers)
                if (const auto* result = answer.find("result"); result != nullptr)
                    if (const auto* sounds = result->find("sons"); sounds != nullptr && sounds->asArray())
                        for (const auto& sound : *sounds->asArray())
                            if (const auto path = sound.stringAt("sample"); path)
                                prod->found[juce::File{juce::String::fromUTF8(path.value().c_str())}
                                                .getFileName()
                                                .toStdString()] = path.value();
            for (const auto* name :
                 {"Kick Drill.wav", "Snare Drill.wav", "Hat Closed.wav", "808 Long.wav", "Perc Joint.wav"})
                check(prod->found.count(name) == 1 &&
                          juce::File{juce::String::fromUTF8(prod->found[name].c_str())}.isAChildOf(
                              prod->sounds),
                      std::string{"trouvé : "} + name);
        });

    add(
        "Claude essaie un son hors des dossiers : refusé",
        [this, prod, token]
        {
            prod->depth = depth();
            // A sound that is there, beside the folder given; and the same reached from inside it by « .. ».
            const auto outside = prod->root.getChildFile("ailleurs.wav");
            writeMono(outside, decaying(60.0, 0.2, 60.0));
            const auto checkOf = [](const std::string& path)
            {
                return std::pair<std::string, Value>{
                    "commands.check",
                    Value::object(
                        {{"commands",
                          Value::array({command(
                              "sampler.add",
                              Value::object({{"trackId", Value{domain::TrackId::generate().toString()}},
                                             {"sample", Value{path}}}))})}})};
            };
            prod->exchange =
                talk(mcpFile_(),
                     token,
                     {checkOf(outside.getFullPathName().toStdString()),
                      checkOf(prod->sounds.getFullPathName().toStdString() + "\\..\\ailleurs.wav"),
                      checkOf(prod->found["Perc Joint.wav"])});
        },
        ended,
        15000.0);
    add("les deux refusés par la règle des dossiers, le son derrière la jonction accepté, rien n'est "
        "appliqué",
        [this, prod]
        {
            const auto* joint =
                prod->exchange->answers.size() == 3 ? prod->exchange->answers[2].find("result") : nullptr;
            const auto jointOk = joint != nullptr ? joint->find("ok") : nullptr;
            check(jointOk != nullptr && jointOk->asBool() && jointOk->asBool().value(),
                  "le son derrière la jonction : " + (prod->exchange->answers.size() == 3
                                                          ? domain::json::write(prod->exchange->answers[2])
                                                          : std::string{"pas de réponse"}));
            for (std::size_t index = 0; index < 2 && index < prod->exchange->answers.size(); ++index)
            {
                const auto& answer = prod->exchange->answers[index];
                const auto* result = answer.find("result");
                const auto ok = result != nullptr ? result->find("ok") : nullptr;
                const auto message = result != nullptr ? result->stringAt("message")
                                                       : domain::Result<std::string>{std::string{}};
                check(ok != nullptr && ok->asBool() && !ok->asBool().value() && message &&
                          message.value().find("aucun dossier") != std::string::npos,
                      "refusé : « " + (message ? message.value() : domain::json::write(answer)) + " »");
            }
            check(depth() == prod->depth, "l'historique n'a pas bougé");
        });

    add(
        "Claude fait une drill à 142 BPM en do dièse mineur, en une demande",
        [this, prod, token]
        {
            prod->depth = depth();
            prod->before = domain::json::write(state_.toValue());
            prod->pattern = domain::PatternId::generate().toString();
            Value::Array commands;
            commands.push_back(
                command("tempo.set_bpm",
                        Value::object({{"pointId", Value{state_.tempoPoints().front().id.toString()}},
                                       {"beatsPerMinute", Value{142.0}}})));
            domain::direction::Direction direction = state_.direction();
            direction.corrections.key = domain::generation::Key{1, domain::generation::Mode::minor};
            commands.push_back(command("direction.set", Value::object({{"direction", direction.toValue()}})));
            commands.push_back(command("pattern.create",
                                       Value::object({{"patternId", Value{prod->pattern}},
                                                      {"name", Value{std::string{"Drill"}}},
                                                      {"lengthBeats", Value{4.0}}})));
            const std::array<std::pair<const char*, const char*>, 4> kit{{{"kick", "Kick Drill.wav"},
                                                                          {"snare", "Snare Drill.wav"},
                                                                          {"hats", "Hat Closed.wav"},
                                                                          {"808", "808 Long.wav"}}};
            for (const auto& [role, name] : kit)
            {
                const auto track = domain::TrackId::generate().toString();
                const auto clip = domain::ClipId::generate().toString();
                prod->channels[role] = {track, clip};
                commands.push_back(command("sampler.add",
                                           Value::object({{"trackId", Value{track}},
                                                          {"sample", Value{prod->found[name]}},
                                                          {"role", Value{std::string{role}}}})));
                commands.push_back(command("pattern.add_track",
                                           Value::object({{"patternId", Value{prod->pattern}},
                                                          {"clipId", Value{clip}},
                                                          {"trackId", Value{track}}})));
            }
            commands.push_back(command("sample.tune",
                                       Value::object({{"trackId", Value{prod->channels["808"].first}},
                                                      {"target", Value{std::string{"tonique"}}}})));
            commands.push_back(command("drums.style",
                                       Value::object({{"patternId", Value{prod->pattern}},
                                                      {"style", Value{std::string{"drill uk"}}}})));
            Value::Array bassLine;
            for (const auto& [start, length] :
                 std::array<std::pair<double, double>, 3>{{{0.0, 1.5}, {1.5, 1.0}, {3.0, 1.0}}})
                bassLine.push_back(Value::array(
                    {Value{start}, Value{length}, Value{std::int64_t{60}}, Value{std::int64_t{110}}}));
            commands.push_back(command("notes.write",
                                       Value::object({{"clipId", Value{prod->channels["808"].second}},
                                                      {"role", Value{std::string{"bass"}}},
                                                      {"notes", Value::array(std::move(bassLine))}})));
            commands.push_back(
                command("notes.humanize", Value::object({{"clipId", Value{prod->channels["hats"].second}}})));
            commands.push_back(
                command("pattern.place",
                        Value::object({{"placementId", Value{domain::PlacementId::generate().toString()}},
                                       {"patternId", Value{prod->pattern}},
                                       {"startBeats", Value{0.0}}})));
            prod->exchange =
                talk(mcpFile_(),
                     token,
                     {{"commands.execute",
                       execute("Claude : une drill à 142 BPM en do dièse mineur", std::move(commands))}});
        },
        ended,
        30000.0);
    add("une seule entrée, le kit posé, la 808 accordée, la batterie et la basse écrites",
        [this, prod]
        {
            const auto& answer = prod->exchange->answers.at(0);
            const auto* result = answer.find("result");
            const auto said =
                result != nullptr ? result->stringAt("said") : domain::Result<std::string>{std::string{}};
            check(said && said.value().rfind("Fait : ", 0) == 0,
                  "Claude lit « " + (said ? said.value() : domain::json::write(answer)) + " »");
            check(said && said.value().find("accord\xC3\xA9 :") != std::string::npos,
                  "la note de la 808 dite");
            check(depth() == prod->depth + 1, "une seule entrée de plus dans l'historique");
            check(std::abs(state_.tempoAt(0.0) - 142.0) < 1e-9, "142 BPM");
            for (const auto& [role, ids] : prod->channels)
            {
                const auto track = domain::TrackId::parse(ids.first);
                const auto* channel = track ? state_.findTrack(track.value()) : nullptr;
                check(channel != nullptr && channel->sample.has_value(), role + " : un canal sampler");
                const auto clip = domain::ClipId::parse(ids.second);
                const auto* row = clip ? state_.findClip(clip.value()) : nullptr;
                check(row != nullptr && !row->notes.empty(), role + " : des notes");
            }
            const auto bass = domain::TrackId::parse(prod->channels["808"].first);
            const auto* bassTrack = bass ? state_.findTrack(bass.value()) : nullptr;
            // A (55 Hz) to C#: four semitones, give or take an octave.
            const auto cents = bassTrack != nullptr && bassTrack->sample && bassTrack->sample->edit
                                   ? bassTrack->sample->edit->pitchCents
                                   : 0.0;
            const auto inOctave = std::fmod(std::fmod(cents, 1200.0) + 1200.0, 1200.0);
            check(std::abs(inOctave - 400.0) < 15.0,
                  "la 808 sur do dièse : " + std::to_string(cents) + " cents");
        });
    add("le morceau s'entend : la batterie a ses attaques",
        [this]
        {
            const auto heard = listen("porte-drill", 142.0);
            check(heard.onsets.size() >= 4, "attaques entendues : " + std::to_string(heard.onsets.size()));
        });

    // The mix by the door: Proof measures, the AI proposes on numbers, the guards refuse, the
    // trial renders it, the person keeps it. One Ctrl+Z, to the byte.
    struct Mix
    {
        std::shared_ptr<Exchange> exchange;
        std::string track;
        double volumeDb{0.0};
        double peak{0.0};
        std::size_t depth{0};
        std::string before;
    };
    auto mix = std::make_shared<Mix>();
    // Asked again until `until` reads its answer as the last one, as the MCP server does.
    const auto askUntil =
        [this, mix, token](const std::string& method, std::function<bool(const Value&)> until)
    {
        return [this, mix, token, method, until = std::move(until)]
        {
            if (mix->exchange != nullptr && !mix->exchange->done.load())
                return false;
            if (mix->exchange != nullptr)
                if (const auto* result = mix->exchange->answers.at(0).find("result");
                    result != nullptr && until(*result))
                    return true;
            mix->exchange = talk(mcpFile_(), token(), {{method, Value::object({})}});
            return false;
        };
    };
    const auto propose = [this, mix, token](double volumeDb)
    {
        const auto cited = juce::String{mix->peak, 1};
        const auto change = Value::object(
            {{"trackId", Value{mix->track}},
             {"kind", Value{std::string{"volume"}}},
             {"value", Value{volumeDb}},
             {"sentence",
              Value{("Sa crête est à " + cited.replaceCharacter('.', ',') + " dB.").toStdString()}},
             {"evidence",
              Value::array({Value::object({{"measure", Value{std::string{"peak10ms"}}},
                                           {"value", Value{cited.getDoubleValue()}}})})}});
        mix->exchange = talk(
            mcpFile_(),
            token(),
            {{"mix.propose",
              Value::object({{"who", Value{std::string{"Claude"}}}, {"changes", Value::array({change})}})}});
    };
    const auto told = [mix] { return mix->exchange != nullptr && mix->exchange->done.load(); };
    const auto accepted = [mix]
    {
        const auto* result = mix->exchange->answers.at(0).find("result");
        const auto said = result != nullptr ? result->boolAt("accepted") : domain::Result<bool>{false};
        return said && said.value();
    };
    add(
        "Claude demande les mesures du mixage : Proof mesure, des nombres seulement",
        [this, mix]
        {
            mix->depth = depth();
            mix->before = domain::json::write(state_.toValue());
        },
        askUntil("mix.measure",
                 [](const Value& result)
                 {
                     const auto ready = result.boolAt("ready");
                     return ready && ready.value();
                 }),
        120000.0);
    add(
        "un volume poussé de 12 dB : refusé par les garde-fous",
        [this, mix, propose]
        {
            const auto* brief = mix->exchange->answers.at(0).find("result")->find("brief");
            const auto* tracks = brief != nullptr ? brief->find("tracks") : nullptr;
            const auto* strip =
                tracks != nullptr && tracks->asArray() != nullptr && !tracks->asArray()->empty()
                    ? &tracks->asArray()->front()
                    : nullptr;
            check(strip != nullptr && strip->stringAt("trackId") && strip->doubleAt("peak10ms"),
                  "une tranche mesurée");
            if (strip == nullptr)
                return;
            mix->track = strip->stringAt("trackId").value();
            mix->volumeDb = strip->doubleAt("volumeDb").value();
            mix->peak = strip->doubleAt("peak10ms").value();
            propose(mix->volumeDb + 12.0);
        },
        told,
        30000.0);
    add(
        "rien n'est essayé ; la même idée à -2 dB est acceptée",
        [this, mix, accepted, propose]
        {
            const auto* result = mix->exchange->answers.at(0).find("result");
            const auto* refusals = result != nullptr ? result->find("refusals") : nullptr;
            check(!accepted() && refusals != nullptr && refusals->asArray() != nullptr &&
                      !refusals->asArray()->empty(),
                  "refusé : " + domain::json::write(mix->exchange->answers.at(0)));
            check(domain::json::write(state_.toValue()) == mix->before, "le projet à l'octet");
            propose(mix->volumeDb - 2.0);
        },
        told,
        30000.0);
    add(
        "l'essai à blanc rendu : la proposition attend « Garder »",
        [this, mix, accepted]
        {
            check(accepted(), domain::json::write(mix->exchange->answers.at(0)));
            mix->exchange = nullptr;
        },
        askUntil("mix.progress",
                 [](const Value& result)
                 {
                     const auto ready = result.boolAt("ready");
                     return ready && ready.value();
                 }),
        120000.0);
    add("« Garder » l'applique en une action, au nom de Claude",
        [this, mix]
        {
            check(domain::json::write(state_.toValue()) == mix->before, "rien d'écrit avant « Garder »");
            check(mix_ != nullptr && mix_->status().find("par Claude") != std::string::npos,
                  "« " + (mix_ != nullptr ? mix_->status() : std::string{}) + " »");
            if (mix_ != nullptr)
                mix_->accept();
            check(depth() == mix->depth + 1, "une seule entrée de plus dans l'historique");
            check(domain::json::write(state_.toValue()) != mix->before, "le mixage est appliqué");
        });
    add(
        "un Ctrl+Z défait tout le mixage",
        [this] { key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0}); },
        [this, mix] { return depth() == mix->depth; });
    add("le projet d'avant le mixage, à l'octet",
        [this, mix] { check(domain::json::write(state_.toValue()) == mix->before, "le projet à l'octet"); });

    add(
        "un Ctrl+Z défait toute la prod",
        [this] { key(juce::KeyPress{'z', juce::ModifierKeys::ctrlModifier, 0}); },
        [this, prod] { return depth() == prod->depth; });
    add("le projet est revenu à l'octet",
        [this, prod]
        { check(domain::json::write(state_.toValue()) == prod->before, "le projet à l'octet"); });
}

} // namespace daw::app
