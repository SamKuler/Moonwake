#pragma once

#include <juce_core/juce_core.h>

#include <cstddef>

/** Persisted format name when decoding succeeds and the codec is unknown. */
inline constexpr auto unresolvedAudioFormatName = "Audio";

/** Average encoded rate in decimal kilobits per second, or zero if unknown. */
int estimateAudioBitrateKbps (juce::int64 bytes, double durationSeconds);

/** Normalises JUCE/decoder format strings into concise names and strips generic platform labels. */
juce::String normaliseAudioFormatName (const juce::String& rawFormatName);

/** Returns true for empty, unresolved, or opaque platform-decoder format strings. */
bool isGenericAudioDecoderFormat (const juce::String& formatName);

/** Sniffs audio container/codec names cross-platform from leading file or stream bytes. */
juce::String identifyAudioFormatFromBytes (const void* data, size_t size);

/** Exposes the audio following leading ID3v2 tags to a decoder, preserving the backing stream. */
juce::Result skipLeadingID3Tags (std::unique_ptr<juce::InputStream>& stream);

/** Maps an HTTP or source MIME type to a displayable audio format name. */
juce::String identifyAudioFormatFromMimeType (const juce::String& mimeType);

/** Maps a file path or HTTP URL extension (ignoring query/fragment) to a format name. */
juce::String identifyAudioFormatFromLocation (const juce::String& pathOrUrl);

/** Resolves an audio format name from a seekable stream, MIME type, URL/path hint, and optional reader name. */
juce::String identifyAudioFormatFromStream (juce::InputStream* stream,
                                            const juce::String& mimeType,
                                            const juce::String& locationHint,
                                            const juce::String& readerFormatName);

/** Resolves an audio format name for a local file, falling back to header bytes and extension. */
juce::String identifyAudioFormatFromFile (const juce::File& file,
                                          const juce::String& readerFormatName);

/** Chooses the final persisted format name for a decoded stream, preserving object-audio labels. */
juce::String resolvePlaybackFormatName (const juce::String& readerFormatName,
                                        const juce::String& sniffedFormatName);
