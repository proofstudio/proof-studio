# Contributing to Proof Studio

Thank you for wanting to help. You do not need to know audio programming to begin: bug reports, documentation, Python,
and pure C++ logic are all useful.

## Where to start

- **You found a bug.** Open an issue with the bug form. *File > Report a problem…* in Proof prepares a report; read it
  before you attach it.
- **You want to code.** Read [docs/architecture.md](docs/architecture.md), pick one of the
  [first tasks](docs/first-tasks.md), and say in its issue that you are on it.
- **You have an idea.** Open an issue before you write a large change, so that we agree on the approach.

The interface speaks French and English. A text of the screen is written `tr("French")` in the code, with its English in
`core/domain/anglais.txt`: a check fails if one is missing. Many test names are in French. Issues, code and pull
requests are in English; French is fine too if you are more at ease with it.

## The fast way to build

Most of the logic lives in `core/domain` and in the view models, which need neither JUCE nor the submodules:

```powershell
scripts\build.cmd domain-only
ctest --preset domain-only
```

On Linux: `cmake --preset domain-only && cmake --build --preset domain-only && ctest --preset domain-only`.
[BUILDING.md](BUILDING.md) covers the whole application.

## The rules the code keeps

`scripts/check_hygiene.py` and `cmake/DawGuards.cmake` check these:

1. **No hard-coded visual value.** Colours, spacing, sizes, radii and fonts come from `core/ui/tokens/tokens.json`.
2. **No panel knows its position or size.** Only layout hosts (`*View`, `*Layout*`, windows) place.
3. **The domain stays pure.** `daw_domain` links and includes neither JUCE, nor Tracktion, nor the interface.
4. **Every source file opens with its licence.** `python scripts/check_hygiene.py --headers` writes the two lines.

And these by design:

- **Every change to the project goes through a serialisable command** on the Command Bus. A command never makes an
  identifier in `apply()`: the caller does.
- **A new command or a tighter validation raises `ProjectStore::schemaVersion`**, with a project of that schema in
  `core/persistence/tests/corpus`.
- **The AI measures with local code and decides from numbers only**, never audio.

## Tests

- C++: doctest. Test names stay in ASCII, without a semicolon.
- Python: `cd services`, then `uv run pytest`.
- Break a new test once on purpose: change the code it checks, see it fail, put the code back. A test that never failed
  proves nothing.

Before each commit, from Git Bash or Linux: `./scripts/check-all.sh`.

## Pull requests

- One change per commit, with a message that says what and why. One subject per pull request.
- The checks must be green. The complete Windows build runs when a maintainer asks for it.
- You may use an AI assistant. You are responsible for what you send: read it, test it, and be able to explain it.
- Never commit model weights, datasets, audio you do not own, or a key.

## Licence of your contribution

Contributions will need the [contributor licence agreement](CLA.md): you keep your copyright, and the project may
also use your work under another licence. The agreement is still a draft. **Until it is final, we discuss and review
pull requests, but do not merge them.**

By taking part you accept the [code of conduct](CODE_OF_CONDUCT.md). For a security problem, follow
[SECURITY.md](SECURITY.md) instead of opening an issue.
