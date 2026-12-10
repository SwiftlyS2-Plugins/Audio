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

using Audio.Decoders;
using AudioApi;
using Microsoft.Extensions.Logging;
using Microsoft.Extensions.Options;
using SwiftlyS2.Shared;

namespace Audio;

public class AudioApi : IAudioApi, IDisposable
{
  private readonly AudioManager _audioManager;
  private readonly IOptionsMonitor<AudioConfig> _config;
  private readonly ILogger<AudioApi> _logger;
  private readonly FFMpegDecoder _ffmpegDecoder;
  private readonly IDisposable? _configChangeRegistration;
  private bool _disposed;

  private void ThrowIfDisposed()
  {
    if (_disposed)
    {
      throw new ObjectDisposedException(nameof(AudioApi));
    }
  }

  public AudioApi(ISwiftlyCore core, AudioManager audioManager, IOptionsMonitor<AudioConfig> config, ILogger<AudioApi> logger)
  {
    _logger = logger;
    _audioManager = audioManager;
    _config = config;

    var initial = _config.CurrentValue;
    _ffmpegDecoder = new FFMpegDecoder(core.PluginPath, initial.FFMpegPath, initial.PreferSystemFFMpeg);
    _logger.LogInformation("Using FFmpeg decoder ({Source}: {Binary}).", _ffmpegDecoder.ResolvedSource, _ffmpegDecoder.ResolvedBinary);

    _configChangeRegistration = _config.OnChange(cfg =>
    {
      _ffmpegDecoder.Configure(cfg.FFMpegPath, cfg.PreferSystemFFMpeg);
      _logger.LogInformation("Updated FFmpeg decoder ({Source}: {Binary}).", _ffmpegDecoder.ResolvedSource, _ffmpegDecoder.ResolvedBinary);
    });
  }

  public void Dispose()
  {
    _configChangeRegistration?.Dispose();
    _disposed = true;
  }

  public IAudioChannelController UseChannel(string id)
  {
    ThrowIfDisposed();
    return _audioManager.UseChannel(id);
  }

  public void AddCustomChannel(IAudioChannel channel)
  {
    ThrowIfDisposed();
    _audioManager.AddCustomChannel(channel);
  }

  public void RemoveCustomChannel(IAudioChannel channel)
  {
    ThrowIfDisposed();
    _audioManager.RemoveCustomChannel(channel);
  }

  public IAudioSource Decode(byte[] data)
  {
    ThrowIfDisposed();
    return new AudioSource(_ffmpegDecoder.Decode(data));
  }

  public async Task<IAudioSource> DecodeAsync(byte[] data)
  {
    ThrowIfDisposed();
    return new AudioSource(await _ffmpegDecoder.DecodeAsync(data).ConfigureAwait(false));
  }

  public IAudioSource DecodeFromFile(string path)
  {
    ThrowIfDisposed();
    return new AudioSource(_ffmpegDecoder.DecodeFromFile(path));
  }

  public async Task<IAudioSource> DecodeFromFileAsync(string path)
  {
    ThrowIfDisposed();
    return new AudioSource(await _ffmpegDecoder.DecodeFromFileAsync(path).ConfigureAwait(false));
  }

  public IAudioSource DecodeFromUrl(Uri url)
  {
    ThrowIfDisposed();
    return new AudioSource(_ffmpegDecoder.DecodeFromUrl(url));
  }

  public async Task<IAudioSource> DecodeFromUrlAsync(Uri url)
  {
    ThrowIfDisposed();
    return new AudioSource(await _ffmpegDecoder.DecodeFromUrlAsync(url).ConfigureAwait(false));
  }
}
