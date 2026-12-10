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

using System.Runtime.CompilerServices;

namespace Audio.Opus;

/// <summary>
/// A wrapper for the Opus encoder.
/// </summary>
public class OpusEncoder : IDisposable
{
  private readonly OpusSafeHandle _handle;
  private readonly Lock _lock = new();
  private nint _rawHandle;
  private int _pendingReset;
  private int _appliedComplexity = -1;

  internal OpusApplication Application { get; }

#pragma warning disable CS0169
  // Cache-line padding to prevent false sharing when multiple OpusEncoders encode concurrently.
  private long _pad0, _pad1, _pad2, _pad3;
#pragma warning restore CS0169

  [MethodImpl(MethodImplOptions.NoInlining)]
  private static void ThrowDisposed() => throw new ObjectDisposedException(nameof(OpusEncoder));

  /// <summary>
  /// Creates a new Opus encoder.
  /// </summary>
  public OpusEncoder(int sampleRate, int channels, OpusApplication application)
  {
    Application = application;
    _handle = Engine2Opus.Create(sampleRate, channels, application);
    _rawHandle = _handle.DangerousGetHandle();
  }

  /// <summary>
  /// Marks the encoder to be lazily reset before its next encode call (zero P/Invoke cost if idle).
  /// </summary>
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void MarkPendingReset()
  {
    Volatile.Write(ref _pendingReset, 1);
  }

  /// <summary>
  /// Encodes a frame of audio.
  /// </summary>
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  public int Encode(ReadOnlySpan<float> input, int inputLength, Span<byte> output, int outputLength)
  {
    lock (_lock)
    {
      nint raw = _rawHandle;
      if (raw == 0) ThrowDisposed();

      if (Volatile.Read(ref _pendingReset) != 0 && Interlocked.Exchange(ref _pendingReset, 0) != 0)
      {
        Engine2Opus.SetEncoderCTLRaw(raw, (int)OpusCtlRequest.OPUS_RESET_STATE, 0);
      }

      int result = Engine2Opus.EncodeFloatRaw(raw, input, inputLength, output, outputLength);
      GC.KeepAlive(_handle);
      return result;
    }
  }

  /// <summary>
  /// Ensures the encoder has the desired complexity configured, skipping redundant CTL calls.
  /// </summary>
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void EnsureComplexity(int complexity)
  {
    if (Volatile.Read(ref _appliedComplexity) == complexity) return;
    SetComplexity(complexity);
  }

  /// <summary>
  /// Sets the complexity of the encoder.
  /// </summary>
  public void SetComplexity(int complexity)
  {
    if ((uint)complexity > 10u)
    {
      throw new ArgumentException("OpusComplexity must be between 0 and 10.");
    }
    lock (_lock)
    {
      nint raw = _rawHandle;
      if (raw == 0) ThrowDisposed();
      Engine2Opus.SetEncoderCTLRaw(raw, (int)OpusCtlRequest.OPUS_SET_COMPLEXITY_REQUEST, complexity);
      Volatile.Write(ref _appliedComplexity, complexity);
      GC.KeepAlive(_handle);
    }
  }

  /// <summary>
  /// Resets the encoder.
  /// </summary>
  public void Reset()
  {
    lock (_lock)
    {
      nint raw = _rawHandle;
      if (raw == 0) ThrowDisposed();
      Volatile.Write(ref _pendingReset, 0);
      Engine2Opus.SetEncoderCTLRaw(raw, (int)OpusCtlRequest.OPUS_RESET_STATE, 0);
      GC.KeepAlive(_handle);
    }
  }

  public void Dispose()
  {
    lock (_lock)
    {
      if (_rawHandle == 0) return;
      _rawHandle = 0;
      _handle.Dispose();
    }
  }
}
