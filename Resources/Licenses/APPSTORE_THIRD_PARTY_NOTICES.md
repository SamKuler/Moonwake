# Third-Party Notices (Moonwake Commercial / Mac App Store Distribution)

Copyright © 2026 Sam Kuler. All rights reserved.

This official distribution of **Moonwake** is distributed by **Sam Kuler** under commercial terms (and the Apple Standard End User License Agreement where applicable on the Mac App Store), **not** under the GNU Affero General Public License v3.0 (`AGPL-3.0`).

Open-source builds and corresponding source code for Moonwake are published separately on GitHub under `AGPL-3.0-only`.

---

## 1. The JUCE Framework (9.0.6)

This distribution uses the **JUCE Framework** under the commercial **[JUCE 9 End User Licence Agreement](https://juce.com/legal/juce-9-licence/)** (not under AGPLv3).

Original dependency notices from the pinned JUCE 9.0.6 source are included in
`juce-dependencies/`, retaining their upstream directory names and contents:

- **VST3 SDK** — MIT License
- **FLAC** — BSD-style License
- **Ogg Vorbis** — BSD-style License
- **Opus 1.6.1, opusfile and libopusenc** — BSD License
- **jpeglib** — Independent JPEG Group License
- **pnglib** — libpng License
- **LunaSVG 3.5.0 and PlutoVG 1.3.2** — MIT License
- **libwebp 1.6.0** — BSD License and upstream patent grant
- **zlib** — zlib License
- **HarfBuzz** — Old MIT License
- **SheenBidi** — Apache License 2.0
- **pslextensions** — Public Domain

The upstream `JUCE.spdx.json` inventory accompanies these notices.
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

## 3. Optional components

- Local object-audio evaluation builds include OpenObjectAudio (Apache-2.0) and the modified shared FFmpeg 9.0.2 libraries (© the FFmpeg developers, LGPL-2.1-or-later). See `object-audio/manifest.json`, `object-audio/ffmpeg/COPYING.LGPLv2.1`, `object-audio/etsi/NOTICE.md` and `object-audio/NOTICE.md` for exact inputs and notices. The default App Store configuration omits this optional decoder.
- **Moonwake Virtual Audio Device** (customized from **BlackHole**, `GPL-3.0`) — distributed and built separately outside this application bundle.

## CSV Parser

Moonwake uses Alexander Shaduri’s CSV Parser 1.1.0 under the zlib License. The original copyright and license text is included in `ashaduri-csv-parser/LICENSE`.

## Signalsmith Stretch and Linear

Signalsmith Stretch 1.3.0 and Signalsmith Linear 0.1.2 provide pitch-preserving time stretching and spectral transforms. Both are distributed under the MIT License. Complete copyright and license text accompanies this notice in `signalsmith-stretch/LICENSE.txt` and `signalsmith-linear/LICENSE.txt`.

## libmysofa

Moonwake uses the SOFA reader from libmysofa 1.3.5 under the BSD 3-Clause License. The copyright and license text are included in `libmysofa.txt`.
