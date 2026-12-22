FFmpeg 9.0.2 © the FFmpeg developers

Moonwake uses modified versions of libavformat, libavcodec and libavutil under the GNU Lesser General Public License, version 2.1 or later. Changes include an E-AC-3 decoder observation interface and support for reading signed Matroska DiscardPadding per block. Shared builds also export the observation interface on macOS.

For static builds, the ObjectAudio-Relink folder on the distribution image contains the corresponding FFmpeg source, patches and relinking materials. See BUILDING.md in the object-audio folder for source and build instructions for both static and shared configurations.

Moonwake uses OpenObjectAudio for object audio playback. OpenObjectAudio is distributed under the Apache License, Version 2.0. Its manifest identifies the SDK, its components and their source revisions.
