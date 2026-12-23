# services/

The Python side of Proof Studio. Each service is a process of its own, started by the application, and speaks JSON-RPC
2.0 with it on a socket of `127.0.0.1`.

| Package | What it does |
|---|---|
| `rpc` | the transport, the only door to and from `core/` |
| `mcp` | the MCP server: the assistant in Proof's terminal, or another one, drives Proof through it |
| `copilot` | what Proof asks a model itself, with an API key: the mix, a remark, a sentence to read |
| `ia_provider` | the client of the model's API, and a scripted one for the tests |
| `harmony` | keys, chords, scales |
| `conditioning` | what a model is told about the project |
| `stems` | a song split into four stems |
| `transcription` | audio turned into notes |
| `voice` | speech turned into text |
| `notes` | an optional model that continues a line of notes |
| `sons`, `chant` | sounds from a phrase, and singing: optional, with models you install yourself |

```bash
uv sync
uv run pytest
uv run ruff check .
uv run ruff format --check .
```

The tests never reach a paid API and never download a model.

To run `copilot` by hand against an open Proof, set `DAW_IA_ANTHROPIC_API_KEY` in the environment of that one
terminal, never on the command line, where every process can read it. `DAW_IA_MODEL` replaces the default model.
