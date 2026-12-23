# Where Proof Studio talks to the Internet

Every place in the code that can reach an Internet host, and what it sends. Proof makes music without any of them.

**Rule 8 of `scripts/check_hygiene.py` keeps this page true, both ways**: each `http(s)://` address in a string of the
code (`core/` outside the tests, `services/src`), and each `"--no-offline"` given to uv, needs its row here; each row
needs its place in the code. A new call without a row fails the checks. Local sockets (`127.0.0.1`, between Proof and
its own services) are not the Internet.

There is no telemetry, no update check and no crash report sent on its own. JUCE is built without curl and without a
web browser. The installed application runs uv offline, except where the table says `--no-offline`.

| File | Host | When, and what leaves | Without an API key | Check of what arrives |
|---|---|---|---|---|
| `services/src/daw_services/ia_provider/__init__.py` | `api.anthropic.com` | the mix by a model, the remark on your song, your sentence for a whole beat or a sound to replace: your request, the state of the project and measurements, all as text and numbers; never a sound | never: without a key, this service does not start | - |
| `core/app/src/Main.cpp` | `api.anthropic.com` | *File > API key...*: the key you just typed is tried once (`GET /v1/models`) | - | - |
| `core/app/src/SoundService.cpp` | `api.runpod.ai` | sounds made on a computer you rent, for experts: your phrase, the length and a seed; never a sound, a path or the project | only with your own RunPod key, an endpoint you name, and your yes to the first sending | each sound is checked (a WAVE file of 16 MB at most) |
| `core/app/src/StemSinging.cpp` | `api.runpod.ai` | singing on a computer you rent: the notes, their words, the tempo and the name of the voice; never a path or a sound | same, and the setting is off by default | the file is checked, not empty |
| `core/ui/src/model/Assistants.cpp` | `code.claude.com` | *Install Claude Code…* in the terminal, when no assistant is on the machine: opens its maker's page in your browser. Proof downloads and installs nothing; the assistant then talks to its own service, under your account | works | - |
| `core/ui/src/model/Assistants.cpp` | `learn.chatgpt.com` | *Install Codex…* in the terminal (experimental: Codex has not been tried with Proof yet), when no assistant is on the machine: opens its maker's page in your browser. Proof downloads and installs nothing; the assistant then talks to its own service, under your account | works | - |
| `core/ui/src/model/Assistants.cpp` | `antigravity.google` | *Install Antigravity…* in the terminal (experimental: Antigravity has not been tried with Proof yet), when no assistant is on the machine: opens its maker's page in your browser. Proof downloads and installs nothing; the assistant then talks to its own service, under your account | works | - |
| `core/app/src/StemSeparation.cpp` | `pypi.org` | the first separation, or the first "Turn into notes": `uv sync --no-offline`, which also reaches `files.pythonhosted.org` and `download-r2.pytorch.org` | works | sha256 of each package, in `services/uv.lock` |
| `core/app/src/VoiceService.cpp` | `pypi.org` | the first time you hold the talk key: `uv sync --no-offline` | works | same |
| `services/src/daw_services/voice/parakeet.py` | `huggingface.co` | just after, the speech model (641 MB), at a fixed commit | works | sha256 of each file |
| `services/src/daw_services/stems/htdemucs.py` | `dl.fbaipublicfiles.com` | the first separation with Meta's model, only if you allowed research models | works | sha256 |
| `services/src/daw_services/stems/spleeter.py` | `github.com` | the first separation with Spleeter | works | sha256 |
| `services/src/daw_services/transcription/basic_pitch.py` | `raw.githubusercontent.com` | the first melody or bass turned into notes | works | sha256 |

**What the rule cannot see:** an address built outside a string (none today), what third-party libraries of an
optional environment do on their own, and redirections (`github.com` sends its downloads to
`*.githubusercontent.com`).
