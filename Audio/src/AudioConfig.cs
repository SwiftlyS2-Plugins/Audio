/*
 * Audio - A swiftlys2 plugin to control counter-strike 2 in-game VoIP audio stream.
 * Copyright (C) 2025  samyyc
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

namespace Audio;

public class AudioConfig
{
  /// <summary>
  /// The complexity of the Opus encoder.
  /// 0 is the lowest complexity and 10 is the highest.
  /// The higher the complexity, the higher the quality of the audio, and the slower the encoding speed.
  /// The lower the complexity, the lower the quality of the audio, and the faster the encoding speed.
  /// The default is 10.
  /// </summary>
  public int OpusComplexity { get; set; } = 10;

  /// <summary>
  /// Whether to use OPUS_APPLICATION_RESTRICTED_LOWDELAY (pure CELT mode) instead of OPUS_APPLICATION_AUDIO.
  /// Enabling this eliminates SILK/Hybrid CPU spikes on vocal/speech passages and lowers algorithmic latency,
  /// with virtually transparent quality at >= 48-64 kbps music playback.
  /// Disable if streaming very low bitrate (&lt;= 24-32 kbps) pure speech.
  /// The default is true.
  /// </summary>
  public bool OpusLowDelay { get; set; } = true;

  /// <summary>
  /// Whether to load and attach the bundled native C++/ASM SwiftlyS2 extension (audio_native.so).
  /// Automatically falls back to the optimized C# audio engine on unsupported platforms (e.g. Windows).
  /// The default is true.
  /// </summary>
  public bool UseNativeExtension { get; set; } = true;

  /// <summary>
  /// Optional custom path to an ffmpeg executable or directory containing ffmpeg.
  /// Leave empty to automatically use the bundled pure-audio ffmpeg (falling back to system PATH).
  /// </summary>
  public string FFMpegPath { get; set; } = string.Empty;

  /// <summary>
  /// When true, prefer ffmpeg from system PATH over the bundled pure-audio ffmpeg.
  /// Useful if you need extra video/streaming formats not included in the minimal bundled build.
  /// The default is false.
  /// </summary>
  public bool PreferSystemFFMpeg { get; set; } = false;
}
