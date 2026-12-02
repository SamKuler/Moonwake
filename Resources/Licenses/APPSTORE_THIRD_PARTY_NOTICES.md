# Third-Party Notices (Moonwake Commercial / Mac App Store Distribution)

Copyright © 2026 Sam Kuler. All rights reserved.

This official distribution of **Moonwake** is distributed by **Sam Kuler** under commercial terms (and the Apple Standard End User License Agreement where applicable on the Mac App Store), **not** under the GNU Affero General Public License v3.0 (`AGPL-3.0`).

Open-source builds and corresponding source code for Moonwake are published separately on GitHub under `AGPL-3.0-only`.

---

## 1. The JUCE Framework (8.0.12)

This distribution uses the **JUCE Framework** under the commercial **[JUCE 8 End User Licence Agreement](https://juce.com/legal/juce-8-licence/)** (not under AGPLv3).

Original dependency notices from the pinned JUCE 8.0.12 source are included in
`juce-dependencies/`, retaining their upstream directory names and contents:

- **VST3 SDK** — MIT License
- **FLAC** — BSD-style License
- **Ogg Vorbis** — BSD-style License
- **jpeglib** — Independent JPEG Group License
- **pnglib** — zlib License
- **zlib** — zlib License
- **HarfBuzz** — Old MIT License
- **SheenBidi** — Apache License 2.0
- **pslextensions** — Public Domain

The copied files include each listed component's license or notice, the VST3
subcomponent licenses, and upstream copyright-bearing headers for SheenBidi and
pslextensions. The complete file list is maintained in
`cmake/BundleDistributionNotices.cmake` in the corresponding source release.

This software is based in part on the work of the Independent JPEG Group.

Moonwake's build configuration excludes ASIO, AAX, Box2D, CHOC/QuickJS, and LV2.

---

## 2. libebur128

Moonwake uses **libebur128** for EBU R128 loudness measurement under the **MIT License**.

The full copyright and license text is included alongside this notice in `libebur128/COPYING`.

---

## 3. Excluded Copyleft / Optional Components

The following optional or external components are **not** included in this commercial / Mac App Store distribution:

- **OpenObjectAudio** / **FFmpeg** (`LGPL-2.1-or-later`) — excluded (`MOONWAKE_OBJECT_AUDIO=OFF`).
- **Moonwake Virtual Audio Device** (customized from **BlackHole**, `GPL-3.0`) — distributed and built separately outside this application bundle.
- **mediaremote-adapter** (`BSD-3-Clause`) — excluded when `MOONWAKE_BUNDLE_MEDIAREMOTE_ADAPTER` is disabled for sandboxed / App Store builds; if explicitly bundled in a commercial build, its license notice is included in `mediaremote-adapter/LICENSE`.
