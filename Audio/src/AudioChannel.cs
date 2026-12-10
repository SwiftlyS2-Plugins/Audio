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

using System.Numerics;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Intrinsics;
using Audio.Native;
using AudioApi;

namespace Audio;

public class AudioChannel : IAudioChannelController, IAudioChannel, IDisposable
{
  private const ulong AllPlayersMask = ulong.MaxValue;

  public string Id { get; set; }
  private IAudioSource? _source;
  internal readonly int[] _cursors = new int[AudioConstants.MaxPlayers];
  public float[] Volume { get; set; } = new float[AudioConstants.MaxPlayers];
  public bool[] IsPaused { get; private set; } = new bool[AudioConstants.MaxPlayers];
  public bool[] IsMuted { get; private set; } = new bool[AudioConstants.MaxPlayers];

  // Optional native extension backing channel (active when audio_native.so is loaded).
  private readonly NativeAudioBackend? _native;
  private readonly uint _nativeHandle;
  private readonly Action? _onManagedFallbackNeeded;
  private bool _usingNativeSource;

  // Bit i = 1 iff slot i is NOT paused / NOT muted (for managed playback path).
  // Kept at 0 when _usingNativeSource is true so managed AudioManager has zero work in pure native mode.
  private ulong _unpausedMask;
  private ulong _unmutedMask = AllPlayersMask;

  // Monotonically incremented whenever Source or Cursors are externally mutated (Reset/SetSource)
  // so batch cursor advance never clobbers a concurrent reset from the game thread.
  private int _stateEpoch;
  private bool _uniformCursor = true;
  private bool _disposed;

  public event Action<int>? OnOpusResetRequested;

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  private void ThrowIfDisposed()
  {
    if (_disposed)
    {
      ThrowDisposed();
    }
  }

  [MethodImpl(MethodImplOptions.NoInlining)]
  private static void ThrowDisposed() => throw new ObjectDisposedException(nameof(AudioChannel));

  public AudioChannel(string id) : this(id, null, null)
  {
  }

  internal AudioChannel(string id, NativeAudioBackend? native, Action? onManagedFallbackNeeded)
  {
    Id = id;
    Array.Fill(Volume, 1.0f);
    Array.Fill(IsPaused, true);

    if (native is not null && native.IsAttached)
    {
      _native = native;
      _nativeHandle = native.UseChannel(id);
      _onManagedFallbackNeeded = onManagedFallbackNeeded;
    }
  }

  public void Dispose()
  {
    if (_native is not null && _nativeHandle != 0)
    {
      _native.ChannelStopAll(_nativeHandle);
      _native.ChannelSetSource(_nativeHandle, 0);
    }
    Volatile.Write(ref _source, null);
    Volatile.Write(ref _unpausedMask, 0UL);
    _usingNativeSource = false;
    _disposed = true;
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal IAudioSource? GetSourceSnapshot() => Volatile.Read(ref _source);

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal ulong GetUnpausedMask() => Volatile.Read(ref _unpausedMask);

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal ulong GetAudibleMask() => Volatile.Read(ref _unpausedMask) & Volatile.Read(ref _unmutedMask);

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal int GetStateEpoch() => Volatile.Read(ref _stateEpoch);

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal bool IsCursorUniform() => Volatile.Read(ref _uniformCursor);

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal bool TryGetUniformState(ulong mask, out int cursor, out float volume)
  {
    int first = BitOperations.TrailingZeroCount(mask);
    cursor = _cursors[first];
    volume = Volume[first];

    if ((mask & (mask - 1)) == 0)
    {
      return true;
    }

    if (!Volatile.Read(ref _uniformCursor))
    {
      if (!AreCursorsUniformOverMask(mask, cursor))
        return false;
    }

    return AreVolumesUniformOverMask(mask, volume);
  }

  private bool AreCursorsUniformOverMask(ulong mask, int expected)
  {
    if (mask == AllPlayersMask)
    {
      ref int r = ref MemoryMarshal.GetArrayDataReference(_cursors);
      if (Vector512.IsHardwareAccelerated)
      {
        var vExp = Vector512.Create(expected);
        for (int i = 0; i < AudioConstants.MaxPlayers; i += 16)
        {
          if (!Vector512.EqualsAll(Vector512.LoadUnsafe(ref r, (nuint)i), vExp))
            return false;
        }
        return true;
      }
      if (Vector256.IsHardwareAccelerated)
      {
        var vExp = Vector256.Create(expected);
        for (int i = 0; i < AudioConstants.MaxPlayers; i += 8)
        {
          if (!Vector256.EqualsAll(Vector256.LoadUnsafe(ref r, (nuint)i), vExp))
            return false;
        }
        return true;
      }
    }

    ulong m = mask;
    while (m != 0)
    {
      int slot = BitOperations.TrailingZeroCount(m);
      m &= m - 1;
      if (_cursors[slot] != expected) return false;
    }
    return true;
  }

  private bool AreVolumesUniformOverMask(ulong mask, float expected)
  {
    var vol = Volume;
    if (vol.Length >= AudioConstants.MaxPlayers)
    {
      ref float r = ref MemoryMarshal.GetArrayDataReference(vol);
      if (Vector512.IsHardwareAccelerated)
      {
        var vExp = Vector512.Create(expected);
        if (Vector512.EqualsAll(Vector512.LoadUnsafe(ref r, 0), vExp) &&
            Vector512.EqualsAll(Vector512.LoadUnsafe(ref r, 16), vExp) &&
            Vector512.EqualsAll(Vector512.LoadUnsafe(ref r, 32), vExp) &&
            Vector512.EqualsAll(Vector512.LoadUnsafe(ref r, 48), vExp))
        {
          return true;
        }
        if (mask == AllPlayersMask) return false;
      }
      else if (Vector256.IsHardwareAccelerated)
      {
        var vExp = Vector256.Create(expected);
        bool allEq = true;
        for (int i = 0; i < AudioConstants.MaxPlayers; i += 8)
        {
          if (!Vector256.EqualsAll(Vector256.LoadUnsafe(ref r, (nuint)i), vExp))
          {
            allEq = false;
            break;
          }
        }
        if (allEq) return true;
        if (mask == AllPlayersMask) return false;
      }
    }

    uint expBits = NormalizeFloatBits(expected);
    ulong m = mask;
    while (m != 0)
    {
      int slot = BitOperations.TrailingZeroCount(m);
      m &= m - 1;
      if (NormalizeFloatBits(vol[slot]) != expBits) return false;
    }
    return true;
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal static uint NormalizeFloatBits(float v)
  {
    uint bits = BitConverter.SingleToUInt32Bits(v);
    return bits == 0x80000000u ? 0u : bits;
  }

  private ulong RebuildUnpausedMaskFromFlags()
  {
    ulong mask = 0;
    for (int i = 0; i < AudioConstants.MaxPlayers; i++)
    {
      if (!IsPaused[i]) mask |= 1UL << i;
    }
    return mask;
  }

  public void SetSource(IAudioSource source)
  {
    ThrowIfDisposed();
    Volatile.Write(ref _source, source);
    Interlocked.Increment(ref _stateEpoch);

    if (_native is not null && _nativeHandle != 0 && _native.IsAttached)
    {
      if (source is AudioSource builtIn)
      {
        if (builtIn.FrameCount == 0)
        {
          _usingNativeSource = true;
          Volatile.Write(ref _unpausedMask, 0UL);
          _native.ChannelSetSource(_nativeHandle, 0);
          return;
        }

        uint srcHandle = builtIn.EnsureNativeHandle(_native);
        if (srcHandle != 0)
        {
          _usingNativeSource = true;
          Volatile.Write(ref _unpausedMask, 0UL);
          _native.ChannelSetSource(_nativeHandle, srcHandle);
          return;
        }
      }

      // Custom IAudioSource (e.g. live streaming/procedural generator): detach native source and lazily engage managed fallback.
      _usingNativeSource = false;
      _native.ChannelSetSource(_nativeHandle, 0);
      Volatile.Write(ref _unpausedMask, RebuildUnpausedMaskFromFlags());
      _onManagedFallbackNeeded?.Invoke();
    }

    OnOpusResetRequested?.Invoke(-1);
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  public bool HasFrame(int slot)
  {
    ThrowIfDisposed();
    if (_usingNativeSource) return false;
    var source = Volatile.Read(ref _source);
    if (source is null) return false;
    ulong bit = 1UL << slot;
    if ((Volatile.Read(ref _unpausedMask) & Volatile.Read(ref _unmutedMask) & bit) == 0)
      return false;
    if (source.GetType() == typeof(AudioSource))
      return (uint)_cursors[slot] < (uint)((AudioSource)source).FrameCount;
    return source.HasFrame(_cursors[slot]);
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  public ReadOnlySpan<float> GetFrame(int slot)
  {
    ThrowIfDisposed();
    var source = Volatile.Read(ref _source);
    if (source is null) return ReadOnlySpan<float>.Empty;
    if (source.GetType() == typeof(AudioSource))
      return ((AudioSource)source).GetFrame(_cursors[slot]);
    return source.GetFrame(_cursors[slot]);
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal bool TryGetFrameAndVolume(int slot, out ReadOnlySpan<float> frame, out float volume)
  {
    ThrowIfDisposed();
    if (_usingNativeSource)
    {
      frame = default;
      volume = 0f;
      return false;
    }

    var source = Volatile.Read(ref _source);
    if (source is null || ((Volatile.Read(ref _unpausedMask) & Volatile.Read(ref _unmutedMask)) & (1UL << slot)) == 0)
    {
      frame = default;
      volume = 0f;
      return false;
    }

    int cursor = _cursors[slot];
    if (source.GetType() == typeof(AudioSource))
    {
      var fast = (AudioSource)source;
      if ((uint)cursor >= (uint)fast.FrameCount)
      {
        frame = default;
        volume = 0f;
        return false;
      }
      frame = fast.GetFrameUnchecked(cursor);
      volume = Volume[slot];
      return true;
    }

    if (!source.HasFrame(cursor))
    {
      frame = default;
      volume = 0f;
      return false;
    }

    frame = source.GetFrame(cursor);
    if (frame.IsEmpty)
    {
      volume = 0f;
      return false;
    }

    volume = Volume[slot];
    return true;
  }

  public void NextFrame()
  {
    ThrowIfDisposed();
    if (_usingNativeSource) return;

    var source = Volatile.Read(ref _source);
    if (source is null) return;

    ulong mask = Volatile.Read(ref _unpausedMask);
    if (mask == 0) return;

    if (source.GetType() == typeof(AudioSource))
    {
      int frameCount = ((AudioSource)source).FrameCount;
      if (Volatile.Read(ref _uniformCursor) && mask == AllPlayersMask)
      {
        int c = _cursors[0];
        if ((uint)c < (uint)frameCount)
        {
          Array.Fill(_cursors, c + 1);
        }
        return;
      }

      while (mask != 0)
      {
        int i = BitOperations.TrailingZeroCount(mask);
        mask &= mask - 1;
        int c = _cursors[i];
        if ((uint)c < (uint)frameCount)
        {
          _cursors[i] = c + 1;
        }
      }
      return;
    }

    while (mask != 0)
    {
      int i = BitOperations.TrailingZeroCount(mask);
      mask &= mask - 1;
      int c = _cursors[i];
      if (source.HasFrame(c))
      {
        _cursors[i] = c + 1;
      }
    }
  }

  internal void AdvanceBuiltInFrames(int steps, int frameCount, int expectedEpoch)
  {
    if (_usingNativeSource) return;
    if (Volatile.Read(ref _stateEpoch) != expectedEpoch) return;
    ulong mask = Volatile.Read(ref _unpausedMask);
    if (mask == 0) return;

    if (Volatile.Read(ref _uniformCursor) && mask == AllPlayersMask)
    {
      int c = _cursors[0];
      if ((uint)c < (uint)frameCount)
      {
        int next = c + steps;
        if (next > frameCount) next = frameCount;
        Array.Fill(_cursors, next);
      }
      return;
    }

    while (mask != 0)
    {
      int i = BitOperations.TrailingZeroCount(mask);
      mask &= mask - 1;
      int c = _cursors[i];
      if ((uint)c < (uint)frameCount)
      {
        int next = c + steps;
        if (next > frameCount) next = frameCount;
        _cursors[i] = next;
      }
    }
  }

  public void Play(int slot)
  {
    ThrowIfDisposed();
    if (_native is not null && _nativeHandle != 0)
    {
      _cursors[slot] = 0;
      IsPaused[slot] = false;
      Volatile.Write(ref _uniformCursor, false);
      Interlocked.Increment(ref _stateEpoch);
      if (!_usingNativeSource)
      {
        Interlocked.Or(ref _unpausedMask, 1UL << slot);
        OnOpusResetRequested?.Invoke(slot);
      }
      _native.ChannelPlay(_nativeHandle, slot);
      return;
    }
    Reset(slot);
    Resume(slot);
  }

  public void PlayToAll()
  {
    ThrowIfDisposed();
    if (_native is not null && _nativeHandle != 0)
    {
      Array.Clear(_cursors);
      Array.Fill(IsPaused, false);
      Volatile.Write(ref _uniformCursor, true);
      Interlocked.Increment(ref _stateEpoch);
      if (!_usingNativeSource)
      {
        Volatile.Write(ref _unpausedMask, AllPlayersMask);
        OnOpusResetRequested?.Invoke(-1);
      }
      _native.ChannelPlayAll(_nativeHandle);
      return;
    }
    ResetAll();
    ResumeAll();
  }

  public void Stop(int slot)
  {
    ThrowIfDisposed();
    if (_native is not null && _nativeHandle != 0)
    {
      IsPaused[slot] = true;
      _cursors[slot] = 0;
      Volatile.Write(ref _uniformCursor, false);
      Interlocked.Increment(ref _stateEpoch);
      if (!_usingNativeSource)
      {
        Interlocked.And(ref _unpausedMask, ~(1UL << slot));
        OnOpusResetRequested?.Invoke(slot);
      }
      _native.ChannelStop(_nativeHandle, slot);
      return;
    }
    Pause(slot);
    Reset(slot);
  }

  public void StopAll()
  {
    ThrowIfDisposed();
    if (_native is not null && _nativeHandle != 0)
    {
      Array.Fill(IsPaused, true);
      Array.Clear(_cursors);
      Volatile.Write(ref _uniformCursor, true);
      Interlocked.Increment(ref _stateEpoch);
      Volatile.Write(ref _unpausedMask, 0UL);
      if (!_usingNativeSource)
      {
        OnOpusResetRequested?.Invoke(-1);
      }
      _native.ChannelStopAll(_nativeHandle);
      return;
    }
    PauseAll();
    ResetAll();
  }

  public void Pause(int slot)
  {
    ThrowIfDisposed();
    IsPaused[slot] = true;
    Volatile.Write(ref _uniformCursor, false);
    if (!_usingNativeSource)
    {
      Interlocked.And(ref _unpausedMask, ~(1UL << slot));
    }
    _native?.ChannelPause(_nativeHandle, slot);
  }

  public void Resume(int slot)
  {
    ThrowIfDisposed();
    IsPaused[slot] = false;
    Volatile.Write(ref _uniformCursor, false);
    if (!_usingNativeSource)
    {
      Interlocked.Or(ref _unpausedMask, 1UL << slot);
    }
    _native?.ChannelResume(_nativeHandle, slot);
  }

  public void ResumeAll()
  {
    ThrowIfDisposed();
    Array.Fill(IsPaused, false);
    if (!_usingNativeSource)
    {
      Volatile.Write(ref _unpausedMask, AllPlayersMask);
    }
    _native?.ChannelResumeAll(_nativeHandle);
  }

  public void PauseAll()
  {
    ThrowIfDisposed();
    Array.Fill(IsPaused, true);
    Volatile.Write(ref _unpausedMask, 0UL);
    _native?.ChannelPauseAll(_nativeHandle);
  }

  public void Reset(int slot)
  {
    ThrowIfDisposed();
    _cursors[slot] = 0;
    Volatile.Write(ref _uniformCursor, false);
    Interlocked.Increment(ref _stateEpoch);
    if (!_usingNativeSource)
    {
      OnOpusResetRequested?.Invoke(slot);
    }
    _native?.ChannelReset(_nativeHandle, slot);
  }

  public void ResetAll()
  {
    ThrowIfDisposed();
    Array.Clear(_cursors);
    Volatile.Write(ref _uniformCursor, true);
    Interlocked.Increment(ref _stateEpoch);
    if (!_usingNativeSource)
    {
      OnOpusResetRequested?.Invoke(-1);
    }
    _native?.ChannelResetAll(_nativeHandle);
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  public float GetVolume(int playerId)
  {
    ThrowIfDisposed();
    return Volume[playerId];
  }

  public void SetVolume(int playerId, float volume)
  {
    ThrowIfDisposed();
    Volume[playerId] = volume;
    _native?.ChannelSetVolume(_nativeHandle, playerId, volume);
  }

  public void SetVolumeToAll(float volume)
  {
    ThrowIfDisposed();
    Array.Fill(Volume, volume);
    _native?.ChannelSetVolumeAll(_nativeHandle, volume);
  }

  public void Mute(int playerId)
  {
    ThrowIfDisposed();
    IsMuted[playerId] = true;
    Interlocked.And(ref _unmutedMask, ~(1UL << playerId));
    _native?.ChannelMute(_nativeHandle, playerId);
  }

  public void Unmute(int playerId)
  {
    ThrowIfDisposed();
    IsMuted[playerId] = false;
    Interlocked.Or(ref _unmutedMask, 1UL << playerId);
    _native?.ChannelUnmute(_nativeHandle, playerId);
  }

  public void MuteAll()
  {
    ThrowIfDisposed();
    Array.Fill(IsMuted, true);
    Volatile.Write(ref _unmutedMask, 0UL);
    _native?.ChannelMuteAll(_nativeHandle);
  }

  public void UnmuteAll()
  {
    ThrowIfDisposed();
    Array.Fill(IsMuted, false);
    Volatile.Write(ref _unmutedMask, AllPlayersMask);
    _native?.ChannelUnmuteAll(_nativeHandle);
  }
}
