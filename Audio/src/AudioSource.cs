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
using System.Runtime.InteropServices;
using Audio.Native;
using AudioApi;

namespace Audio;

public class AudioSource : IAudioSource, IDisposable
{
  private readonly byte[] _pcmData;
  private readonly Lock _nativeLock = new();
  private NativeAudioBackend? _nativeBackend;
  private uint _nativeHandle;
  internal readonly int FrameCount;

  public AudioSource(byte[] pcmData)
  {
    ArgumentNullException.ThrowIfNull(pcmData);
    _pcmData = pcmData;
    FrameCount = pcmData.Length / AudioConstants.FrameSizeInBytes;
  }

  ~AudioSource()
  {
    ReleaseNativeHandle();
  }

  /// <summary>
  /// Lazily uploads the decoded F32LE PCM buffer once to the attached native extension and caches its handle.
  /// Subsequent assignments or replays reuse the native handle with zero extra copies.
  /// </summary>
  internal uint EnsureNativeHandle(NativeAudioBackend native)
  {
    if (!native.IsAttached) return 0;

    lock (_nativeLock)
    {
      if (_nativeHandle != 0 && ReferenceEquals(_nativeBackend, native))
      {
        return _nativeHandle;
      }

      if (_nativeHandle != 0 && _nativeBackend is not null)
      {
        _nativeBackend.DestroySource(_nativeHandle);
        _nativeHandle = 0;
      }

      uint handle = native.CreateSourceFromPcmBytes(_pcmData);
      if (handle != 0)
      {
        _nativeBackend = native;
        _nativeHandle = handle;
      }
      return handle;
    }
  }

  private void ReleaseNativeHandle()
  {
    lock (_nativeLock)
    {
      if (_nativeHandle != 0)
      {
        _nativeBackend?.DestroySource(_nativeHandle);
        _nativeHandle = 0;
        _nativeBackend = null;
      }
    }
  }

  public void Dispose()
  {
    ReleaseNativeHandle();
    GC.SuppressFinalize(this);
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  public bool HasFrame(int cursor)
  {
    return (uint)cursor < (uint)FrameCount;
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  public ReadOnlySpan<float> GetFrame(int cursor)
  {
    if ((uint)cursor >= (uint)FrameCount)
    {
      return ReadOnlySpan<float>.Empty;
    }

    return GetFrameUnchecked(cursor);
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal ReadOnlySpan<float> GetFrameUnchecked(int cursor)
  {
    ref byte byteRef = ref Unsafe.Add(
      ref MemoryMarshal.GetArrayDataReference(_pcmData),
      (nuint)(uint)cursor * AudioConstants.FrameSizeInBytes);
    return MemoryMarshal.CreateReadOnlySpan(
      ref Unsafe.As<byte, float>(ref byteRef),
      AudioConstants.FrameSize);
  }
}
