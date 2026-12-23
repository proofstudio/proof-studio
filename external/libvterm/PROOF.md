# libvterm, in Proof

The reader of escape sequences behind the « Terminal » page.

- Version 0.3.3, by Paul Evans, MIT (`LICENSE`).
- Taken from `https://www.leonerd.org.uk/code/libvterm/libvterm-0.3.3.tar.gz` on 14 December 2026,
  sha256 `09156f43dd2128bd347cbeebe50d9a571d32c64e0cf18d211197946aff7226e0`.
- Copied as it is, not a submodule: `LICENSE`, `include/`, and `src/` with its generated `.inc` tables. Left out:
  `bin/`, `t/`, `Makefile`, `vterm.pc.in`, `CONTRIBUTING`. No line changed.
- Built by `core/ui/CMakeLists.txt` (`daw_vterm`), outside the project's warnings and hygiene rules, which read
  `core/` only.
