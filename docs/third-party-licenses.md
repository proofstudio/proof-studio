# Third-party software in Proof Studio

What Proof Studio links, ships, or asks your machine to download, with the licence of each piece. "About Proof Studio"
shows this page. Its own code is under the GNU Affero General Public License v3 (`LICENSE`).

A test (`services/tests/test_licences.py`) fails when a submodule, a fetched library, a font or a Python package is
missing here.

## 1. Linked into the application

| Component | Version | Licence | Copyright |
|---|---|---|---|
| JUCE | 8.0.13, `external/JUCE` | AGPL-3.0 (or commercial) | Raw Material Software Limited |
| Tracktion Engine | 3.2.0, `external/tracktion_engine` | GPL-3.0-or-later (or commercial) | Tracktion Corporation |
| VST3 SDK | 3.8.1, `external/vst3sdk` | MIT | 2026 Steinberg Media Technologies GmbH |
| CLAP | 1.2.10, `external/clap` | MIT | 2021 Alexandre BIQUE |
| BLAKE3 | 1.8.7, `external/BLAKE3` | CC0-1.0 (or Apache-2.0) | none claimed |
| libvterm | 0.3.3, `external/libvterm` | MIT | 2008 Paul Evans |
| nlohmann_json | 3.12.0 | MIT | 2013-2025 Niels Lohmann |
| sqlite3 (SQLite) | 3.53.4 | public domain | none claimed |

Combining GPL-3.0 code with AGPL-3.0 code is allowed by section 13 of both licences: the whole is distributed under
the AGPL-3.0, and Tracktion Engine stays under the GPL-3.0.

**Inside JUCE, and compiled:** FLAC (BSD-3-Clause, 2000-2009 Josh Coalson, 2011-2023 Xiph.Org Foundation), Ogg Vorbis
(BSD-3-Clause, 2002-2020 Xiph.org Foundation), zlib (zlib licence, Jean-loup Gailly and Mark Adler), libpng (libpng
licence, the PNG Reference Library Authors), jpeglib (Independent JPEG Group), HarfBuzz (Old MIT, its authors listed
in `COPYING`), SheenBidi (Apache-2.0), and the VST3 SDK. This software is based in part on the work of the Independent
JPEG Group. `external/JUCE/LICENSE.md` gives the path of each licence.

**Inside Tracktion Engine, and compiled:** CHOC (ISC, 2025 Tracktion Corporation), crill (Boost-1.0, 2022 Timur
Doumler and Fabian Renn-Giles), farbot (MIT, Fabian Renn-Giles), expected (CC0-1.0), libsamplerate (BSD-2-Clause,
2002-2021 Erik de Castro Lopo), magic_enum (MIT, 2019-2023 Daniil Goncharov), MPMCQueue (MIT, 2020 Erik Rigtorp),
rpmalloc (public domain, Mattias Jansson), Signalsmith Stretch and Signalsmith Linear (MIT, 2022-2025 Geraint Luff,
Signalsmith Audio Ltd.).

**Not compiled:** ASIO, AAX, Oboe, AudioUnitSDK, SoundTouch, Rubber Band, Elastique, AirWindows, curl, any web browser.

The patches Proof applies to JUCE and Tracktion Engine are in `docs/correctifs/`.

## 2. Fonts, sounds and pictures

| Component | Licence | Where |
|---|---|---|
| Host Grotesk | SIL OFL 1.1, 2023 The Host Grotesk Project Authors | `core/ui/fonts`, licence beside it |
| Instrument Sans (the word "proof" in the logo) | SIL OFL 1.1, 2022 The Instrument Sans Project Authors | same |
| JetBrains Mono | SIL OFL 1.1, 2020 The JetBrains Mono Project Authors | same |
| Grand Piano, Steinway B, from the Versilian Community Sample Library | CC0-1.0, no credit asked, given anyway | `assets/instruments/piano`, trimmed and reduced by `services/tools/piano_reduire.py` |
| The six drum sounds | CC0-1.0, synthesised by `services/tools/sons_libres.py` | `assets/sons-livres` |

The Proof Studio name, logo and icon are not under the AGPL: see `TRADEMARK.md`.

## 3. Shipped by the installer beside the application

| Component | Version | Licence |
|---|---|---|
| CPython (python-build-standalone) | 3.12 | PSF-2.0; it carries OpenSSL 3 (Apache-2.0), libffi (MIT), SQLite (public domain), Tcl/Tk (BSD-style) and Microsoft's redistributable runtime |
| uv | 0.12 | MIT or Apache-2.0 |
| numpy | 2.5.3 | BSD-3-Clause; it carries OpenBLAS (BSD-3-Clause), LAPACK (BSD-3-Clause) and GCC's runtime (GPL-3.0 with the GCC runtime exception) |
| truststore | 0.10.5 | MIT |
| hatchling, pluggy, tomlkit, editables | build of the services | MIT |
| pathspec | build of the services | MPL-2.0, not modified |
| packaging, trove-classifiers | build of the services | Apache-2.0 or BSD-2-Clause; Apache-2.0 |

Each Python package keeps its own licence file in the environment it is installed in.

## 4. Downloaded by your machine, the first time you use the feature

Nothing in this section is in this repository or in the installer. Each file comes from its official source and is
checked against a sha256 written in the code.

| Feature | Component | Licence |
|---|---|---|
| Voice | sherpa-onnx, sherpa-onnx-core | Apache-2.0 |
| Voice | Parakeet TDT 0.6B v3 by NVIDIA, int8 copy made by sherpa-onnx | CC-BY-4.0 |
| Stems | torch, torchaudio | BSD-3-Clause |
| Stems | soundfile, with libsndfile | BSD-3-Clause; LGPL-2.1 |
| Stems | Spleeter 4 stems by Deezer, the weights | MIT, as its authors state in their article |
| Stems, only after you allow it | HTDemucs by Meta, the weights | given by their author for research only |
| Audio to notes | Basic Pitch by Spotify, the model | Apache-2.0 |
| Audio to notes | onnxruntime | MIT |
| Lyrics | pyphen | GPL-2.0+, LGPL-2.1+ or MPL-1.1 |

What these packages pull with them, each with its licence file: cffi, filelock, flatbuffers, fsspec, jinja2, markupsafe,
mpmath, networkx, protobuf, pycparser, setuptools, sympy, typing-extensions (MIT, MIT-0, BSD, Apache-2.0, PSF-2.0 or
Unlicense).

**The drums of a song are not turned into notes in this version.** The model Proof was tried with, ADTOF, is given by
its authors for non-commercial use only: it will come back if they agree.

## 5. Code rewritten from someone else's

These networks are rewritten in this repository from the published code of their authors:

- `services/src/daw_services/stems/htdemucs.py`: demucs 4.0, MIT, Copyright (c) Meta Platforms, Inc. and affiliates.
- `services/src/daw_services/stems/spleeter.py`: Spleeter, MIT, Copyright (c) 2019-present, Deezer SA.
- `services/src/daw_services/transcription/basic_pitch.py`: [Basic Pitch](https://github.com/spotify/basic-pitch) 0.4.0, Apache-2.0, Copyright 2022 Spotify AB;
  changed: no pitch bends, resampled by torchaudio.
- `services/src/daw_services/notes/amt.py`: the vocabulary and the decoding of the
  [Anticipatory Music Transformer](https://github.com/jthickstun/anticipation),
  Apache-2.0, Stanford CRFM; rewritten for numpy and ONNX Runtime.

## 6. Optional parts that need files Proof does not provide

Making sounds from a phrase (Stable Audio 3 Small, Stability AI Community License and Gemma terms), singing
(SoulX-Singer, Apache-2.0) and a notes model (AMT, Apache-2.0) run only when you point Proof to a folder of your own
that holds them. They are off by default, and their terms are yours to read.

Making sounds also asks for a small adaptation for drums, which is not distributed: from this repository alone, that part
cannot run yet.

## 7. Online services

The mixing by a model, and the few sentences Proof has a model read, call the Anthropic API with your own key, under
Anthropic's Commercial Terms. Without a key, nothing is sent there. The assistant you start in Proof's terminal is your
own program, under your own agreement with its maker; Proof ships none. `docs/reseau.md` lists every host the code can reach.

## 8. Tools that are never shipped

doctest (MIT, 2016-2023 Viktor Kirilov), pytest, iniconfig and ruff (MIT), pygments, colorama, click, jiwer, rapidfuzz,
text2num and scipy (MIT, BSD or Apache-2.0), Inno Setup 6 (its own free licence).

## 9. The MIT licence

It covers every component marked MIT above, each with its own copyright line:

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
persons to whom the Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

## 10. The Apache License, Version 2.0

It covers every component marked Apache-2.0 above, each with its own copyright line.

```text
                                 Apache License
                           Version 2.0, January 2004
                        http://www.apache.org/licenses/

   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

   1. Definitions.

      "License" shall mean the terms and conditions for use, reproduction,
      and distribution as defined by Sections 1 through 9 of this document.

      "Licensor" shall mean the copyright owner or entity authorized by
      the copyright owner that is granting the License.

      "Legal Entity" shall mean the union of the acting entity and all
      other entities that control, are controlled by, or are under common
      control with that entity. For the purposes of this definition,
      "control" means (i) the power, direct or indirect, to cause the
      direction or management of such entity, whether by contract or
      otherwise, or (ii) ownership of fifty percent (50%) or more of the
      outstanding shares, or (iii) beneficial ownership of such entity.

      "You" (or "Your") shall mean an individual or Legal Entity
      exercising permissions granted by this License.

      "Source" form shall mean the preferred form for making modifications,
      including but not limited to software source code, documentation
      source, and configuration files.

      "Object" form shall mean any form resulting from mechanical
      transformation or translation of a Source form, including but
      not limited to compiled object code, generated documentation,
      and conversions to other media types.

      "Work" shall mean the work of authorship, whether in Source or
      Object form, made available under the License, as indicated by a
      copyright notice that is included in or attached to the work
      (an example is provided in the Appendix below).

      "Derivative Works" shall mean any work, whether in Source or Object
      form, that is based on (or derived from) the Work and for which the
      editorial revisions, annotations, elaborations, or other modifications
      represent, as a whole, an original work of authorship. For the purposes
      of this License, Derivative Works shall not include works that remain
      separable from, or merely link (or bind by name) to the interfaces of,
      the Work and Derivative Works thereof.

      "Contribution" shall mean any work of authorship, including
      the original version of the Work and any modifications or additions
      to that Work or Derivative Works thereof, that is intentionally
      submitted to Licensor for inclusion in the Work by the copyright owner
      or by an individual or Legal Entity authorized to submit on behalf of
      the copyright owner. For the purposes of this definition, "submitted"
      means any form of electronic, verbal, or written communication sent
      to the Licensor or its representatives, including but not limited to
      communication on electronic mailing lists, source code control systems,
      and issue tracking systems that are managed by, or on behalf of, the
      Licensor for the purpose of discussing and improving the Work, but
      excluding communication that is conspicuously marked or otherwise
      designated in writing by the copyright owner as "Not a Contribution."

      "Contributor" shall mean Licensor and any individual or Legal Entity
      on behalf of whom a Contribution has been received by Licensor and
      subsequently incorporated within the Work.

   2. Grant of Copyright License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      copyright license to reproduce, prepare Derivative Works of,
      publicly display, publicly perform, sublicense, and distribute the
      Work and such Derivative Works in Source or Object form.

   3. Grant of Patent License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      (except as stated in this section) patent license to make, have made,
      use, offer to sell, sell, import, and otherwise transfer the Work,
      where such license applies only to those patent claims licensable
      by such Contributor that are necessarily infringed by their
      Contribution(s) alone or by combination of their Contribution(s)
      with the Work to which such Contribution(s) was submitted. If You
      institute patent litigation against any entity (including a
      cross-claim or counterclaim in a lawsuit) alleging that the Work
      or a Contribution incorporated within the Work constitutes direct
      or contributory patent infringement, then any patent licenses
      granted to You under this License for that Work shall terminate
      as of the date such litigation is filed.

   4. Redistribution. You may reproduce and distribute copies of the
      Work or Derivative Works thereof in any medium, with or without
      modifications, and in Source or Object form, provided that You
      meet the following conditions:

      (a) You must give any other recipients of the Work or
          Derivative Works a copy of this License; and

      (b) You must cause any modified files to carry prominent notices
          stating that You changed the files; and

      (c) You must retain, in the Source form of any Derivative Works
          that You distribute, all copyright, patent, trademark, and
          attribution notices from the Source form of the Work,
          excluding those notices that do not pertain to any part of
          the Derivative Works; and

      (d) If the Work includes a "NOTICE" text file as part of its
          distribution, then any Derivative Works that You distribute must
          include a readable copy of the attribution notices contained
          within such NOTICE file, excluding those notices that do not
          pertain to any part of the Derivative Works, in at least one
          of the following places: within a NOTICE text file distributed
          as part of the Derivative Works; within the Source form or
          documentation, if provided along with the Derivative Works; or,
          within a display generated by the Derivative Works, if and
          wherever such third-party notices normally appear. The contents
          of the NOTICE file are for informational purposes only and
          do not modify the License. You may add Your own attribution
          notices within Derivative Works that You distribute, alongside
          or as an addendum to the NOTICE text from the Work, provided
          that such additional attribution notices cannot be construed
          as modifying the License.

      You may add Your own copyright statement to Your modifications and
      may provide additional or different license terms and conditions
      for use, reproduction, or distribution of Your modifications, or
      for any such Derivative Works as a whole, provided Your use,
      reproduction, and distribution of the Work otherwise complies with
      the conditions stated in this License.

   5. Submission of Contributions. Unless You explicitly state otherwise,
      any Contribution intentionally submitted for inclusion in the Work
      by You to the Licensor shall be under the terms and conditions of
      this License, without any additional terms or conditions.
      Notwithstanding the above, nothing herein shall supersede or modify
      the terms of any separate license agreement you may have executed
      with Licensor regarding such Contributions.

   6. Trademarks. This License does not grant permission to use the trade
      names, trademarks, service marks, or product names of the Licensor,
      except as required for reasonable and customary use in describing the
      origin of the Work and reproducing the content of the NOTICE file.

   7. Disclaimer of Warranty. Unless required by applicable law or
      agreed to in writing, Licensor provides the Work (and each
      Contributor provides its Contributions) on an "AS IS" BASIS,
      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
      implied, including, without limitation, any warranties or conditions
      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
      PARTICULAR PURPOSE. You are solely responsible for determining the
      appropriateness of using or redistributing the Work and assume any
      risks associated with Your exercise of permissions under this License.

   8. Limitation of Liability. In no event and under no legal theory,
      whether in tort (including negligence), contract, or otherwise,
      unless required by applicable law (such as deliberate and grossly
      negligent acts) or agreed to in writing, shall any Contributor be
      liable to You for damages, including any direct, indirect, special,
      incidental, or consequential damages of any character arising as a
      result of this License or out of the use or inability to use the
      Work (including but not limited to damages for loss of goodwill,
      work stoppage, computer failure or malfunction, or any and all
      other commercial damages or losses), even if such Contributor
      has been advised of the possibility of such damages.

   9. Accepting Warranty or Additional Liability. While redistributing
      the Work or Derivative Works thereof, You may choose to offer,
      and charge a fee for, acceptance of support, warranty, indemnity,
      or other liability obligations and/or rights consistent with this
      License. However, in accepting such obligations, You may act only
      on Your own behalf and on Your sole responsibility, not on behalf
      of any other Contributor, and only if You agree to indemnify,
      defend, and hold each Contributor harmless for any liability
      incurred by, or claims asserted against, such Contributor by reason
      of your accepting any such warranty or additional liability.

   END OF TERMS AND CONDITIONS
```
