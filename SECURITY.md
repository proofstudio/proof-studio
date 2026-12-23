# Reporting a security problem

Please do not open a public issue for a vulnerability. A plain crash, with nothing read, written or run that should
not be, is an ordinary bug: a public issue is fine, and [docs/first-tasks.md](docs/first-tasks.md) lists known ones.

- On GitHub: the **Security** tab of this repository, then **Report a vulnerability**. Only the maintainers see it.
- By e-mail: contact@proofstudio.fr, with "security" in the subject.

Say what you did, what happened, and the version (*File > About Proof Studio…*, or the commit). A project or
a file that triggers the problem helps a lot. Never send an API key.

You get an answer within a week. We tell you when a fix is published, and we credit you if you wish.

## What matters most

- Proof opening a hostile project, MIDI file, audio file or model file.
- The local servers: the services and the MCP server listen on `127.0.0.1` only, behind a one-time token.
- API keys: they stay in Windows' credential vault and in memory, and never reach a log, a project, a plugin or the
  terminal.
- A command that would change or delete something without the person's agreement.

A plugin you install (VST3, CLAP) runs with your rights, in a process of its own: that isolation protects your session
from a crash, not your computer from a malicious plugin.

## Versions

Only the latest release and the `main` branch receive fixes.
