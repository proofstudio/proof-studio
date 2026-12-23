# Roadmap

What we want Proof Studio to become, in the order we care about. No dates: a feature ships when it is good. Open an
issue to discuss one, or to say what you miss.

## Now: a beta people can trust

- **Stability and speed on modest laptops.** Plugins that misbehave, sound cards that disappear, long sessions.
- **A signed installer,** so that Windows stops warning.
- **A shorter first build** for contributors.

## Next: better music tools

- **Drums to notes**, with a model whose licence allows everyone to use it.
- **Better continuations.** The grey suggestions are written by a small statistical model. We look for a neural one
  that is really better to the ear and runs on a laptop without a graphics card.
- **Better transcription** of hummed melodies and bass lines.
- **More for the mix**: clearer reasons, finer comparison with a reference song.
- **MIDI export that carries everything** Proof plays, glides included.

## Later

- **Sounds made from a phrase, and singing**: both exist behind a setting that is off, and need models you install
  yourself. They come out when a model can be offered to everyone.
- **Other languages** for the interface.
- **macOS and Linux.** The core already builds on Linux; the application does not. A serious porting effort is
  welcome: open an issue first.

## What will not change

- Every action of the AI goes through the command bus, is visible, and undoes with one Ctrl+Z.
- Proof makes music without an account, without a key and without the Internet.
- Your audio never goes to a language model.
