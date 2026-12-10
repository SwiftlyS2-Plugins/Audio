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
using Audio.Native;
using Audio.Opus;
using AudioApi;
using Microsoft.Extensions.DependencyInjection;
using Microsoft.Extensions.Logging;
using Microsoft.Extensions.Options;

namespace Audio;

[InlineArray(AudioConstants.MaxPacketCount)]
internal struct PacketOffsetArray
{
  private int _element0;
}

[StructLayout(LayoutKind.Sequential)]
internal struct EncodedGroupResult
{
  public ulong RecipientsMask;
  public int BufferIndex;
  public int PacketCount;
  public PacketOffsetArray Offsets;
#pragma warning disable CS0169
  // Pad to 64-byte cache line boundary to prevent false sharing across parallel encoders.
  private long _pad0, _pad1, _pad2, _pad3;
#pragma warning restore CS0169
}

public class AudioManager : IDisposable
{
  // Parallel encoding threshold: 2+ distinct groups immediately benefit from multi-core parallelism
  // (each group encodes 3 frames = ~55-180 us of native libopus work).
  private const int ParallelGroupThreshold = 2;

  private readonly Lock _channelsLock = new();
  private readonly Lock _encodersLock = new();
  private readonly List<AudioChannel> _channelsList = new();
  private readonly List<IAudioChannel> _customChannelsList = new();
  private volatile AudioChannel[] _channels = [];
  private volatile IAudioChannel[] _customChannels = [];

  // Lazily allocated Opus encoders (up to MaxPlayers).
  // In uniform broadcast mode only 1 encoder (~26 KB) is ever allocated instead of 64 (~1.7 MB).
  private readonly OpusEncoder?[] _encoders = new OpusEncoder?[AudioConstants.MaxPlayers];
  private int _complexity = 10;
  private OpusApplication _application = OpusApplication.OPUS_APPLICATION_RESTRICTED_LOWDELAY;
  private bool _disposed;

  // Optional native C++/ASM extension backend (zero managed OnTick when attached).
  private readonly NativeAudioBackend? _nativeBackend;
  internal bool IsNativeActive => _nativeBackend is not null && _nativeBackend.IsAttached;
  internal event Action? OnManagedFallbackNeeded;

  // Pending lazy Opus reset bits per player slot.
  private ulong _pendingResetMask;

  // Encoder continuity tracking across ticks so group splits/merges/disconnects keep seamless Opus state.
  private readonly int[] _slotLastEncoder = new int[AudioConstants.MaxPlayers];
  private readonly ulong[] _encoderLastTick = new ulong[AudioConstants.MaxPlayers];
  private ulong _tickCounter;

  // Reusable single-slot buffer for public GetFrame(slot) API.
  private readonly float[] _currentFrame = new float[AudioConstants.FrameSize];

  // Reusable per-group scratch mix buffers for batch encoding (allocated once, zero GC per tick).
  private readonly float[][] _groupMixBuffers = new float[AudioConstants.MaxPlayers][];

  // Reusable built-in channel snapshot buffers (grow only if channel count exceeds current capacity).
  private BuiltInChannelSnapshot[] _activeBuiltIn = new BuiltInChannelSnapshot[8];
  private UnpausedChannelRef[] _unpausedBuiltIn = new UnpausedChannelRef[8];
  private int[] _snapCursors = new int[8 * AudioConstants.MaxPlayers];
  private float[] _snapVolumes = new float[8 * AudioConstants.MaxPlayers];

  // Reusable group work descriptors for current tick.
  private readonly GroupWorkItem[] _groupWork = new GroupWorkItem[AudioConstants.MaxPlayers];
  private readonly EncodedGroupResult[] _groupResults = new EncodedGroupResult[AudioConstants.MaxPlayers];
  private int _activeBuiltInCount;
  private byte[][] _activeOutputBuffers = null!;

  // Lazily allocated staging buffers used only when custom IAudioChannel / custom IAudioSource is active.
  private float[][]? _customStageFrames;
  private readonly int[] _customSlotPacketCounts = new int[AudioConstants.MaxPlayers];

  // Zero-allocation work-stealing parallel batch dispatcher (replaces allocating Parallel.For).
  private readonly WorkStealingDispatcher _dispatcher;

  private readonly IDisposable? _configChangeRegistration;
  private IOptionsMonitor<AudioConfig>? Config { get; set; }
  private ILogger<AudioManager> Logger { get; set; }

  private struct BuiltInChannelSnapshot
  {
    public AudioSource Source;
    public int FrameCount;
    public ulong AudibleMask;
    public bool IsUniform;
    public int UniformCursor;
    public float UniformVolume;
    public int SnapshotOffset; // base index into _snapCursors / _snapVolumes when !IsUniform
  }

  private struct UnpausedChannelRef
  {
    public AudioChannel Channel;
    public int FrameCount;
    public int Epoch;
  }

  private struct GroupWorkItem
  {
    public ulong MemberMask;
    public int RepSlot;
    public int EncoderId;
  }

  public AudioManager(IOptionsMonitor<AudioConfig>? config, ILogger<AudioManager> logger)
    : this(config, logger, null)
  {
  }

  [ActivatorUtilitiesConstructor]
  public AudioManager(IOptionsMonitor<AudioConfig>? config, ILogger<AudioManager> logger, NativeAudioBackend? nativeBackend)
  {
    Logger = logger;
    _nativeBackend = (nativeBackend is not null && nativeBackend.IsAttached) ? nativeBackend : null;
    Array.Fill(_slotLastEncoder, -1);

    for (int i = 0; i < AudioConstants.MaxPlayers; i++)
    {
      _groupMixBuffers[i] = new float[AudioConstants.FrameSize];
    }

    _dispatcher = new WorkStealingDispatcher(EncodeBuiltInGroup, EncodeCustomGroup);

    if (config == null)
    {
      ConfigureOpusEncoder(new AudioConfig());
      return;
    }

    Config = config;
    ConfigureOpusEncoder(Config.CurrentValue);
    _configChangeRegistration = Config.OnChange(ConfigureOpusEncoder);
  }

  internal void SetNativeRunning(bool running)
  {
    _nativeBackend?.SetRunning(running);
  }

  private void NotifyManagedFallbackNeeded()
  {
    OnManagedFallbackNeeded?.Invoke();
  }

  public void ConfigureOpusEncoder(AudioConfig config)
  {
    try
    {
      if ((uint)config.OpusComplexity > 10u)
      {
        throw new ArgumentException("OpusComplexity must be between 0 and 10.");
      }

      var app = config.OpusLowDelay
        ? OpusApplication.OPUS_APPLICATION_RESTRICTED_LOWDELAY
        : OpusApplication.OPUS_APPLICATION_AUDIO;

      if (_nativeBackend is not null && _nativeBackend.IsAttached)
      {
        _nativeBackend.ApplyConfig(config, Logger);
      }
      else
      {
        Logger.LogInformation(
          "Configuring Opus encoder: complexity={Complexity}, low_delay={LowDelay}.",
          config.OpusComplexity, config.OpusLowDelay);
      }

      lock (_encodersLock)
      {
        if (_disposed) return;
        Volatile.Write(ref _complexity, config.OpusComplexity);
        _application = app;
        for (int i = 0; i < AudioConstants.MaxPlayers; i++)
        {
          var enc = _encoders[i];
          if (enc is null) continue;
          if (enc.Application != app)
          {
            _encoders[i] = null;
            enc.Dispose();
          }
          else
          {
            enc.SetComplexity(config.OpusComplexity);
          }
        }
      }
    }
    catch (Exception e)
    {
      Logger.LogError(e, "Error configuring Opus encoder.");
    }
  }

  public void OpusReset(int slot)
  {
    _nativeBackend?.OpusReset(slot);

    if (slot == -1)
    {
      Interlocked.Or(ref _pendingResetMask, ulong.MaxValue);
      for (int i = 0; i < AudioConstants.MaxPlayers; i++)
      {
        Volatile.Read(ref _encoders[i])?.MarkPendingReset();
      }
      return;
    }

    if ((uint)slot < AudioConstants.MaxPlayers)
    {
      Interlocked.Or(ref _pendingResetMask, 1UL << slot);
      Volatile.Read(ref _encoders[slot])?.MarkPendingReset();
    }
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  private OpusEncoder GetOrCreateEncoder(int encoderId)
  {
    var enc = Volatile.Read(ref _encoders[encoderId]);
    if (enc is not null && enc.Application == _application)
    {
      enc.EnsureComplexity(Volatile.Read(ref _complexity));
      return enc;
    }
    return CreateEncoderSlow(encoderId);
  }

  [MethodImpl(MethodImplOptions.NoInlining)]
  private OpusEncoder CreateEncoderSlow(int encoderId)
  {
    lock (_encodersLock)
    {
      ObjectDisposedException.ThrowIf(_disposed, this);
      var app = _application;
      int complexity = Volatile.Read(ref _complexity);
      var enc = _encoders[encoderId];
      if (enc is not null && enc.Application != app)
      {
        _encoders[encoderId] = null;
        enc.Dispose();
        enc = null;
      }
      if (enc is null)
      {
        enc = new OpusEncoder(AudioConstants.SampleRate, AudioConstants.Channels, app);
        enc.SetComplexity(complexity);
        Volatile.Write(ref _encoders[encoderId], enc);
      }
      else
      {
        enc.EnsureComplexity(complexity);
      }
      return enc;
    }
  }

  public void Dispose()
  {
    _configChangeRegistration?.Dispose();
    _dispatcher.Dispose();

    AudioChannel[] channels;
    IAudioChannel[] customChannels;
    lock (_channelsLock)
    {
      channels = _channels;
      customChannels = _customChannels;
      _channelsList.Clear();
      _customChannelsList.Clear();
      _channels = [];
      _customChannels = [];
    }

    lock (_encodersLock)
    {
      _disposed = true;
      for (int i = 0; i < AudioConstants.MaxPlayers; i++)
      {
        var enc = _encoders[i];
        if (enc is not null)
        {
          _encoders[i] = null;
          enc.Dispose();
        }
      }
    }

    for (int i = 0; i < channels.Length; i++)
    {
      channels[i].Dispose();
    }
    for (int i = 0; i < customChannels.Length; i++)
    {
      customChannels[i].Dispose();
    }
  }

  public AudioChannel UseChannel(string id)
  {
    lock (_channelsLock)
    {
      for (int i = 0; i < _channelsList.Count; i++)
      {
        if (_channelsList[i].Id == id) return _channelsList[i];
      }
      var newChannel = new AudioChannel(id, _nativeBackend, NotifyManagedFallbackNeeded);
      _channelsList.Add(newChannel);
      _channels = [.. _channelsList];
      newChannel.OnOpusResetRequested += OpusReset;
      return newChannel;
    }
  }

  public void AddCustomChannel(IAudioChannel channel)
  {
    lock (_channelsLock)
    {
      _customChannelsList.Add(channel);
      _customChannels = [.. _customChannelsList];
    }
    channel.OnOpusResetRequested += OpusReset;
    NotifyManagedFallbackNeeded();
  }

  public void RemoveCustomChannel(IAudioChannel channel)
  {
    channel.OnOpusResetRequested -= OpusReset;
    lock (_channelsLock)
    {
      _customChannelsList.Remove(channel);
      _customChannels = [.. _customChannelsList];
    }
  }

  /// <summary>
  /// O(channels) zero-allocation check indicating whether any channel has active playback or custom work.
  /// Allows AudioMainloop to skip idle ticks completely without enumerating players.
  /// </summary>
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal bool HasAnyWork()
  {
    if (_customChannels.Length > 0) return true;
    var channels = _channels;
    for (int i = 0; i < channels.Length; i++)
    {
      var ch = channels[i];
      if (ch.GetUnpausedMask() != 0 && ch.GetSourceSnapshot() is not null)
        return true;
    }
    return false;
  }

  public bool HasFrame(int slot)
  {
    var channels = _channels;
    for (int i = 0; i < channels.Length; i++)
    {
      if (channels[i].HasFrame(slot)) return true;
    }
    var customChannels = _customChannels;
    for (int i = 0; i < customChannels.Length; i++)
    {
      if (customChannels[i].HasFrame(slot)) return true;
    }
    return false;
  }

  public void NextFrame()
  {
    var channels = _channels;
    for (int i = 0; i < channels.Length; i++)
    {
      channels[i].NextFrame();
    }
    var customChannels = _customChannels;
    for (int i = 0; i < customChannels.Length; i++)
    {
      customChannels[i].NextFrame();
    }
  }

  public ReadOnlySpan<float> GetFrame(int slot)
  {
    var channels = _channels;
    var customChannels = _customChannels;
    Span<float> target = _currentFrame;

    // Track first frame lazily so 1 active channel @ volume 1.0f is completely zero-copy!
    ReadOnlySpan<float> firstFrame = default;
    float firstVol = 0f;
    int mixedCount = 0;

    for (int i = 0; i < channels.Length; i++)
    {
      if (!channels[i].TryGetFrameAndVolume(slot, out var frame, out float vol)) continue;

      if (mixedCount == 0)
      {
        firstFrame = frame;
        firstVol = vol;
        mixedCount = 1;
      }
      else if (mixedCount == 1)
      {
        AudioMixer.MixTwoScaled(target, firstFrame, firstVol, frame, vol);
        mixedCount = 2;
      }
      else
      {
        AudioMixer.MixAdd(target, frame, vol);
        mixedCount++;
      }
    }

    for (int i = 0; i < customChannels.Length; i++)
    {
      var ch = customChannels[i];
      if (!ch.HasFrame(slot)) continue;
      var frame = ch.GetFrame(slot);
      if (frame.IsEmpty) continue;

      if (mixedCount == 0)
      {
        firstFrame = frame;
        firstVol = 1.0f;
        mixedCount = 1;
      }
      else if (mixedCount == 1)
      {
        AudioMixer.MixTwoScaled(target, firstFrame, firstVol, frame, 1.0f);
        mixedCount = 2;
      }
      else
      {
        AudioMixer.MixAdd(target, frame, 1.0f);
        mixedCount++;
      }
    }

    if (mixedCount == 0)
    {
      target.Clear();
      return target;
    }

    if (mixedCount == 1)
    {
      if (firstVol == 1.0f && firstFrame.Length == AudioConstants.FrameSize)
      {
        return firstFrame;
      }
      AudioMixer.CopyScaled(target, firstFrame, firstVol);
    }

    return target;
  }

  public int GetFrameAsOpus(int slot, Span<byte> outBuffer)
  {
    var frame = GetFrame(slot);
    return GetOrCreateEncoder(slot).Encode(frame, AudioConstants.FrameSize, outBuffer, outBuffer.Length);
  }

  /// <summary>
  /// Processes an entire 30ms tick (up to <see cref="AudioConstants.MaxPacketCount"/> frames) across all online players:
  /// deduplicates identical mixes into recipient groups, encodes each group's 3 frames back-to-back in L1d cache
  /// (in parallel across CPU cores when multiple distinct groups exist), and returns the encoded group descriptors.
  /// </summary>
  internal ReadOnlySpan<EncodedGroupResult> EncodeTick(ulong onlineMask, byte[][] outputBuffers)
  {
    var channels = _channels;
    var customChannels = _customChannels;

    if (channels.Length == 0 && customChannels.Length == 0)
    {
      return ReadOnlySpan<EncodedGroupResult>.Empty;
    }

    // Check if we can run the ultra-fast pure built-in AudioSource path.
    bool canUseBuiltInFastPath = customChannels.Length == 0;
    if (canUseBuiltInFastPath)
    {
      for (int i = 0; i < channels.Length; i++)
      {
        var ch = channels[i];
        if (ch.GetUnpausedMask() == 0) continue;
        var src = ch.GetSourceSnapshot();
        if (src is not null && src.GetType() != typeof(AudioSource))
        {
          canUseBuiltInFastPath = false;
          break;
        }
      }
    }

    _tickCounter++;
    _activeOutputBuffers = outputBuffers;

    if (canUseBuiltInFastPath)
    {
      return EncodeTickBuiltIn(channels, onlineMask);
    }

    return EncodeTickCustom(channels, customChannels, onlineMask);
  }

  private ReadOnlySpan<EncodedGroupResult> EncodeTickBuiltIn(AudioChannel[] channels, ulong onlineMask)
  {
    int chLen = channels.Length;
    EnsureBuiltInSnapshotCapacity(chLen);

    int unpausedCount = 0;
    int activeCount = 0;
    bool allUniform = true;
    ulong unionAudibleMask = 0;
    ulong firstAudibleMask = 0;
    bool sameAudibleMask = true;

    for (int i = 0; i < chLen; i++)
    {
      var ch = channels[i];
      ulong unpaused = ch.GetUnpausedMask();
      if (unpaused == 0) continue;

      var srcObj = ch.GetSourceSnapshot();
      if (srcObj is null) continue;

      var src = (AudioSource)srcObj;
      int frameCount = src.FrameCount;
      int epoch = ch.GetStateEpoch();

      _unpausedBuiltIn[unpausedCount++] = new UnpausedChannelRef
      {
        Channel = ch,
        FrameCount = frameCount,
        Epoch = epoch
      };

      if (frameCount == 0 || onlineMask == 0) continue;

      ulong audible = ch.GetAudibleMask() & onlineMask;
      if (audible == 0) continue;

      if (ch.TryGetUniformState(audible, out int uniCursor, out float uniVol))
      {
        if ((uint)uniCursor >= (uint)frameCount) continue;

        _activeBuiltIn[activeCount++] = new BuiltInChannelSnapshot
        {
          Source = src,
          FrameCount = frameCount,
          AudibleMask = audible,
          IsUniform = true,
          UniformCursor = uniCursor,
          UniformVolume = uniVol,
          SnapshotOffset = 0
        };
      }
      else
      {
        allUniform = false;
        int baseOff = activeCount * AudioConstants.MaxPlayers;
        Buffer.BlockCopy(ch._cursors, 0, _snapCursors, baseOff * sizeof(int), AudioConstants.MaxPlayers * sizeof(int));
        var volArr = ch.Volume;
        int volCopyCount = Math.Min(volArr.Length, AudioConstants.MaxPlayers);
        Buffer.BlockCopy(volArr, 0, _snapVolumes, baseOff * sizeof(float), volCopyCount * sizeof(float));

        // Filter audible mask to slots that actually have at least 1 frame left.
        ulong validMask = 0;
        ulong m = audible;
        while (m != 0)
        {
          int slot = BitOperations.TrailingZeroCount(m);
          m &= m - 1;
          if ((uint)_snapCursors[baseOff + slot] < (uint)frameCount)
          {
            validMask |= 1UL << slot;
          }
        }

        if (validMask == 0) continue;
        audible = validMask;

        _activeBuiltIn[activeCount++] = new BuiltInChannelSnapshot
        {
          Source = src,
          FrameCount = frameCount,
          AudibleMask = audible,
          IsUniform = false,
          UniformCursor = 0,
          UniformVolume = 0f,
          SnapshotOffset = baseOff
        };
      }

      if (activeCount == 1)
      {
        firstAudibleMask = audible;
      }
      else if (audible != firstAudibleMask)
      {
        sameAudibleMask = false;
      }
      unionAudibleMask |= audible;
    }

    if (activeCount == 0 || unionAudibleMask == 0)
    {
      AdvanceUnpausedBuiltIn(unpausedCount);
      return ReadOnlySpan<EncodedGroupResult>.Empty;
    }

    _activeBuiltInCount = activeCount;
    int groupCount;

    // Fast Path A: All active channels are uniform and share the exact same audible player mask -> 1 single group!
    if (allUniform && sameAudibleMask)
    {
      groupCount = 1;
      _groupWork[0] = new GroupWorkItem
      {
        MemberMask = firstAudibleMask,
        RepSlot = BitOperations.TrailingZeroCount(firstAudibleMask),
        EncoderId = 0
      };
    }
    else
    {
      groupCount = BuildBuiltInGroups(activeCount, unionAudibleMask);
    }

    AssignEncoders(groupCount);

    if (groupCount < ParallelGroupThreshold)
    {
      for (int g = 0; g < groupCount; g++)
      {
        EncodeBuiltInGroup(g);
      }
    }
    else
    {
      _dispatcher.RunBuiltIn(groupCount);
    }

    AdvanceUnpausedBuiltIn(unpausedCount);
    return _groupResults.AsSpan(0, groupCount);
  }

  private void EnsureBuiltInSnapshotCapacity(int chLen)
  {
    if (chLen <= _activeBuiltIn.Length) return;
    int newCap = Math.Max(chLen, _activeBuiltIn.Length * 2);
    _activeBuiltIn = new BuiltInChannelSnapshot[newCap];
    _unpausedBuiltIn = new UnpausedChannelRef[newCap];
    _snapCursors = new int[newCap * AudioConstants.MaxPlayers];
    _snapVolumes = new float[newCap * AudioConstants.MaxPlayers];
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  private void AdvanceUnpausedBuiltIn(int unpausedCount)
  {
    for (int i = 0; i < unpausedCount; i++)
    {
      ref var r = ref _unpausedBuiltIn[i];
      r.Channel.AdvanceBuiltInFrames(AudioConstants.MaxPacketCount, r.FrameCount, r.Epoch);
    }
  }

  private int BuildBuiltInGroups(int activeCount, ulong unionAudibleMask)
  {
    // Stack-allocated 128-slot open-addressed hash table (zero heap allocations).
    Span<int> table = stackalloc int[128];
    table.Fill(-1);
    Span<ulong> groupHashes = stackalloc ulong[AudioConstants.MaxPlayers];

    int groupCount = 0;
    ulong m = unionAudibleMask;

    while (m != 0)
    {
      int slot = BitOperations.TrailingZeroCount(m);
      m &= m - 1;
      ulong slotBit = 1UL << slot;

      // Compute exact mix signature hash across all active channels for this slot.
      ulong hash = 0xCBF29CE484222325UL;
      for (int c = 0; c < activeCount; c++)
      {
        ref var ch = ref _activeBuiltIn[c];
        if ((ch.AudibleMask & slotBit) == 0) continue;

        int cursor;
        uint volBits;
        if (ch.IsUniform)
        {
          cursor = ch.UniformCursor;
          volBits = AudioChannel.NormalizeFloatBits(ch.UniformVolume);
        }
        else
        {
          int idx = ch.SnapshotOffset + slot;
          cursor = _snapCursors[idx];
          volBits = AudioChannel.NormalizeFloatBits(_snapVolumes[idx]);
        }

        ulong entry = ((ulong)(uint)c << 48) ^ ((ulong)(uint)cursor << 16) ^ volBits;
        hash ^= entry;
        hash *= 0x100000001B3UL;
      }

      // Avalanche mix for better lower-bit entropy.
      hash ^= hash >> 33;
      int bucket = (int)(hash & 127);

      int matchedGroup = -1;
      while (true)
      {
        int g = table[bucket];
        if (g == -1) break;

        if (groupHashes[g] == hash && AreBuiltInSlotsEqual(activeCount, _groupWork[g].RepSlot, slot))
        {
          matchedGroup = g;
          break;
        }
        bucket = (bucket + 1) & 127;
      }

      if (matchedGroup >= 0)
      {
        _groupWork[matchedGroup].MemberMask |= slotBit;
      }
      else
      {
        int g = groupCount++;
        table[bucket] = g;
        groupHashes[g] = hash;
        _groupWork[g] = new GroupWorkItem
        {
          MemberMask = slotBit,
          RepSlot = slot,
          EncoderId = 0
        };
      }
    }

    return groupCount;
  }

  private bool AreBuiltInSlotsEqual(int activeCount, int slotA, int slotB)
  {
    ulong bitA = 1UL << slotA;
    ulong bitB = 1UL << slotB;

    for (int c = 0; c < activeCount; c++)
    {
      ref var ch = ref _activeBuiltIn[c];
      bool inA = (ch.AudibleMask & bitA) != 0;
      bool inB = (ch.AudibleMask & bitB) != 0;
      if (inA != inB) return false;
      if (!inA) continue;
      if (ch.IsUniform) continue;

      int off = ch.SnapshotOffset;
      if (_snapCursors[off + slotA] != _snapCursors[off + slotB]) return false;
      if (AudioChannel.NormalizeFloatBits(_snapVolumes[off + slotA]) !=
          AudioChannel.NormalizeFloatBits(_snapVolumes[off + slotB]))
      {
        return false;
      }
    }
    return true;
  }

  private void EncodeBuiltInGroup(int g)
  {
    ref var work = ref _groupWork[g];
    int rep = work.RepSlot;
    ulong repBit = 1UL << rep;
    int activeCount = _activeBuiltInCount;

    var encoder = GetOrCreateEncoder(work.EncoderId);
    byte[] outArr = _activeOutputBuffers[g];
    Span<byte> outSpan = outArr;
    Span<float> mixBuf = _groupMixBuffers[g];

    var res = new EncodedGroupResult
    {
      RecipientsMask = work.MemberMask,
      BufferIndex = g,
      PacketCount = 0
    };

    int offset = 0;
    for (int j = 0; j < AudioConstants.MaxPacketCount; j++)
    {
      ReadOnlySpan<float> firstFrame = default;
      float firstVol = 0f;
      int mixedCount = 0;

      for (int c = 0; c < activeCount; c++)
      {
        ref var ch = ref _activeBuiltIn[c];
        if ((ch.AudibleMask & repBit) == 0) continue;

        int cursor;
        float vol;
        if (ch.IsUniform)
        {
          cursor = ch.UniformCursor + j;
          vol = ch.UniformVolume;
        }
        else
        {
          int idx = ch.SnapshotOffset + rep;
          cursor = _snapCursors[idx] + j;
          vol = _snapVolumes[idx];
        }

        if ((uint)cursor >= (uint)ch.FrameCount) continue;

        var frame = ch.Source.GetFrameUnchecked(cursor);
        if (mixedCount == 0)
        {
          firstFrame = frame;
          firstVol = vol;
          mixedCount = 1;
        }
        else if (mixedCount == 1)
        {
          AudioMixer.MixTwoScaled(mixBuf, firstFrame, firstVol, frame, vol);
          mixedCount = 2;
        }
        else
        {
          AudioMixer.MixAdd(mixBuf, frame, vol);
          mixedCount++;
        }
      }

      if (mixedCount == 0) break;

      ReadOnlySpan<float> pcm;
      if (mixedCount == 1)
      {
        if (firstVol == 1.0f)
        {
          pcm = firstFrame; // ZERO-COPY straight from AudioSource into opus_encode_float!
        }
        else
        {
          AudioMixer.CopyScaled(mixBuf, firstFrame, firstVol);
          pcm = mixBuf;
        }
      }
      else
      {
        pcm = mixBuf;
      }

      int remaining = outSpan.Length - offset;
      if (remaining <= 0)
      {
        throw new InvalidOperationException($"No remaining Opus buffer space for group {g} (rep player {rep}).");
      }

      int len = encoder.Encode(pcm, AudioConstants.FrameSize, outSpan.Slice(offset, remaining), remaining);
      offset += len;
      res.Offsets[res.PacketCount] = offset;
      res.PacketCount++;
    }

    _groupResults[g] = res;
  }

  private ReadOnlySpan<EncodedGroupResult> EncodeTickCustom(AudioChannel[] channels, IAudioChannel[] customChannels, ulong onlineMask)
  {
    if (onlineMask == 0)
    {
      for (int j = 0; j < AudioConstants.MaxPacketCount; j++)
      {
        NextFrameOnSnapshots(channels, customChannels);
      }
      return ReadOnlySpan<EncodedGroupResult>.Empty;
    }

    var stage = _customStageFrames;
    if (stage is null)
    {
      stage = new float[AudioConstants.MaxPlayers][];
      for (int i = 0; i < AudioConstants.MaxPlayers; i++)
      {
        stage[i] = new float[AudioConstants.MaxPacketCount * AudioConstants.FrameSize];
      }
      _customStageFrames = stage;
    }

    Array.Clear(_customSlotPacketCounts);
    ulong activeSlotsMask = 0;

    // Frame-major gather preserves strict HasFrame -> GetFrame -> NextFrame ordering for live-stream custom channels/sources.
    for (int j = 0; j < AudioConstants.MaxPacketCount; j++)
    {
      ulong m = onlineMask;
      while (m != 0)
      {
        int slot = BitOperations.TrailingZeroCount(m);
        m &= m - 1;

        int pktIdx = _customSlotPacketCounts[slot];
        Span<float> dst = stage[slot].AsSpan(pktIdx * AudioConstants.FrameSize, AudioConstants.FrameSize);

        ReadOnlySpan<float> firstFrame = default;
        float firstVol = 0f;
        int mixedCount = 0;

        for (int i = 0; i < channels.Length; i++)
        {
          var ch = channels[i];
          if (!ch.HasFrame(slot)) continue;
          var frame = ch.GetFrame(slot);
          if (frame.IsEmpty) continue;
          float vol = ch.GetVolume(slot);

          if (mixedCount == 0) { firstFrame = frame; firstVol = vol; mixedCount = 1; }
          else if (mixedCount == 1) { AudioMixer.MixTwoScaled(dst, firstFrame, firstVol, frame, vol); mixedCount = 2; }
          else { AudioMixer.MixAdd(dst, frame, vol); mixedCount++; }
        }

        for (int i = 0; i < customChannels.Length; i++)
        {
          var ch = customChannels[i];
          if (!ch.HasFrame(slot)) continue;
          var frame = ch.GetFrame(slot);
          if (frame.IsEmpty) continue;

          if (mixedCount == 0) { firstFrame = frame; firstVol = 1.0f; mixedCount = 1; }
          else if (mixedCount == 1) { AudioMixer.MixTwoScaled(dst, firstFrame, firstVol, frame, 1.0f); mixedCount = 2; }
          else { AudioMixer.MixAdd(dst, frame, 1.0f); mixedCount++; }
        }

        if (mixedCount > 0)
        {
          if (mixedCount == 1)
          {
            AudioMixer.CopyScaled(dst, firstFrame, firstVol);
          }
          _customSlotPacketCounts[slot] = pktIdx + 1;
          activeSlotsMask |= 1UL << slot;
        }
      }

      NextFrameOnSnapshots(channels, customChannels);
    }

    if (activeSlotsMask == 0)
    {
      return ReadOnlySpan<EncodedGroupResult>.Empty;
    }

    // Deduplicate identical mixed PCM sequences across players (even custom broadcast streams get 64x speedup!).
    int groupCount = BuildCustomGroups(stage, activeSlotsMask);
    AssignEncoders(groupCount);

    if (groupCount < ParallelGroupThreshold)
    {
      for (int g = 0; g < groupCount; g++)
      {
        EncodeCustomGroup(g);
      }
    }
    else
    {
      _dispatcher.RunCustom(groupCount);
    }

    return _groupResults.AsSpan(0, groupCount);
  }

  private int BuildCustomGroups(float[][] stage, ulong activeSlotsMask)
  {
    Span<int> table = stackalloc int[128];
    table.Fill(-1);
    Span<ulong> groupHashes = stackalloc ulong[AudioConstants.MaxPlayers];

    int groupCount = 0;
    ulong m = activeSlotsMask;

    while (m != 0)
    {
      int slot = BitOperations.TrailingZeroCount(m);
      m &= m - 1;
      ulong slotBit = 1UL << slot;

      int pktCount = _customSlotPacketCounts[slot];
      int totalFloats = pktCount * AudioConstants.FrameSize;
      ReadOnlySpan<float> data = stage[slot].AsSpan(0, totalFloats);

      // Fast strided fingerprint + exact vectorized SequenceEqual verification on collision.
      ulong hash = 0xCBF29CE484222325UL ^ (ulong)(uint)pktCount;
      ref uint u32 = ref Unsafe.As<float, uint>(ref MemoryMarshal.GetReference(data));
      for (int idx = 0; idx < totalFloats; idx += 31)
      {
        hash ^= Unsafe.Add(ref u32, idx);
        hash *= 0x100000001B3UL;
      }
      hash ^= hash >> 33;

      int bucket = (int)(hash & 127);
      int matchedGroup = -1;

      while (true)
      {
        int g = table[bucket];
        if (g == -1) break;

        if (groupHashes[g] == hash)
        {
          int rep = _groupWork[g].RepSlot;
          if (_customSlotPacketCounts[rep] == pktCount &&
              stage[rep].AsSpan(0, totalFloats).SequenceEqual(data))
          {
            matchedGroup = g;
            break;
          }
        }
        bucket = (bucket + 1) & 127;
      }

      if (matchedGroup >= 0)
      {
        _groupWork[matchedGroup].MemberMask |= slotBit;
      }
      else
      {
        int g = groupCount++;
        table[bucket] = g;
        groupHashes[g] = hash;
        _groupWork[g] = new GroupWorkItem
        {
          MemberMask = slotBit,
          RepSlot = slot,
          EncoderId = 0
        };
      }
    }

    return groupCount;
  }

  private void EncodeCustomGroup(int g)
  {
    ref var work = ref _groupWork[g];
    int rep = work.RepSlot;
    int pktCount = _customSlotPacketCounts[rep];
    float[] stageBuf = _customStageFrames![rep];

    var encoder = GetOrCreateEncoder(work.EncoderId);
    byte[] outArr = _activeOutputBuffers[g];
    Span<byte> outSpan = outArr;

    var res = new EncodedGroupResult
    {
      RecipientsMask = work.MemberMask,
      BufferIndex = g,
      PacketCount = 0
    };

    int offset = 0;
    for (int j = 0; j < pktCount; j++)
    {
      ReadOnlySpan<float> pcm = stageBuf.AsSpan(j * AudioConstants.FrameSize, AudioConstants.FrameSize);
      int remaining = outSpan.Length - offset;
      if (remaining <= 0)
      {
        throw new InvalidOperationException($"No remaining Opus buffer space for custom group {g} (rep player {rep}).");
      }

      int len = encoder.Encode(pcm, AudioConstants.FrameSize, outSpan.Slice(offset, remaining), remaining);
      offset += len;
      res.Offsets[res.PacketCount] = offset;
      res.PacketCount++;
    }

    _groupResults[g] = res;
  }

  private static void NextFrameOnSnapshots(AudioChannel[] channels, IAudioChannel[] customChannels)
  {
    for (int i = 0; i < channels.Length; i++) channels[i].NextFrame();
    for (int i = 0; i < customChannels.Length; i++) customChannels[i].NextFrame();
  }

  /// <summary>
  /// Assigns a dedicated Opus encoder ID (0..63) to each active group while preserving
  /// encoder state continuity across ticks even if players join, leave, mute, or split groups.
  /// </summary>
  private void AssignEncoders(int groupCount)
  {
    ulong pendingResets = Interlocked.Exchange(ref _pendingResetMask, 0UL);
    ulong prevTick = _tickCounter - 1;

    if (groupCount == 1)
    {
      ref var w = ref _groupWork[0];
      int encId = _slotLastEncoder[w.RepSlot];
      bool continuous = (uint)encId < AudioConstants.MaxPlayers && _encoderLastTick[encId] == prevTick;
      if ((uint)encId >= AudioConstants.MaxPlayers)
      {
        encId = w.RepSlot;
      }

      w.EncoderId = encId;
      if (!continuous || (w.MemberMask & pendingResets) != 0)
      {
        Volatile.Read(ref _encoders[encId])?.MarkPendingReset();
      }

      _encoderLastTick[encId] = _tickCounter;
      ulong m = w.MemberMask;
      if (m == ulong.MaxValue)
      {
        Array.Fill(_slotLastEncoder, encId);
      }
      else
      {
        while (m != 0)
        {
          int slot = BitOperations.TrailingZeroCount(m);
          m &= m - 1;
          _slotLastEncoder[slot] = encId;
        }
      }
      return;
    }

    // Multi-group continuity assignment: when two groups prefer the same previous encoder,
    // the group with more members wins it so the majority keeps seamless Opus state.
    Span<int> bestGroupForEncoder = stackalloc int[AudioConstants.MaxPlayers];
    Span<int> bestPopForEncoder = stackalloc int[AudioConstants.MaxPlayers];
    bestGroupForEncoder.Fill(-1);
    bestPopForEncoder.Clear();

    for (int g = 0; g < groupCount; g++)
    {
      int pref = _slotLastEncoder[_groupWork[g].RepSlot];
      if ((uint)pref < AudioConstants.MaxPlayers && _encoderLastTick[pref] == prevTick)
      {
        int pop = BitOperations.PopCount(_groupWork[g].MemberMask);
        if (pop > bestPopForEncoder[pref])
        {
          bestPopForEncoder[pref] = pop;
          bestGroupForEncoder[pref] = g;
        }
      }
    }

    ulong claimedEncoders = 0;
    Span<int> assigned = stackalloc int[groupCount];
    assigned.Fill(-1);

    for (int g = 0; g < groupCount; g++)
    {
      int pref = _slotLastEncoder[_groupWork[g].RepSlot];
      if ((uint)pref < AudioConstants.MaxPlayers && bestGroupForEncoder[pref] == g)
      {
        assigned[g] = pref;
        claimedEncoders |= 1UL << pref;
      }
    }

    // Allocate free encoders for remaining groups (preferring their own RepSlot if free).
    for (int g = 0; g < groupCount; g++)
    {
      ref var w = ref _groupWork[g];
      int encId = assigned[g];
      bool continuous = encId >= 0;

      if (!continuous)
      {
        int rep = w.RepSlot;
        if ((claimedEncoders & (1UL << rep)) == 0)
        {
          encId = rep;
        }
        else
        {
          encId = BitOperations.TrailingZeroCount(~claimedEncoders);
        }
        claimedEncoders |= 1UL << encId;
      }

      w.EncoderId = encId;
      if (!continuous || (w.MemberMask & pendingResets) != 0)
      {
        Volatile.Read(ref _encoders[encId])?.MarkPendingReset();
      }

      _encoderLastTick[encId] = _tickCounter;
      ulong m = w.MemberMask;
      while (m != 0)
      {
        int slot = BitOperations.TrailingZeroCount(m);
        m &= m - 1;
        _slotLastEncoder[slot] = encId;
      }
    }
  }

  /// <summary>
  /// Zero-allocation dynamic work-stealing batch dispatcher backed by pre-allocated IThreadPoolWorkItem instances.
  /// Eliminates per-tick Task/RangeManager allocations and prevents ThreadPool oversubscription jitter.
  /// </summary>
  private sealed class WorkStealingDispatcher : IDisposable
  {
    private static readonly int MaxHelpers = Math.Clamp(Environment.ProcessorCount - 1, 0, 15);

    private readonly Action<int> _builtInAction;
    private readonly Action<int> _customAction;
    private readonly HelperWorkItem[] _helpers;
    private readonly ManualResetEventSlim _doneEvent = new(false, spinCount: 200);

    private int _nextIndex;
    private int _itemCount;
    private int _remainingWorkers;
    private bool _isCustom;
    private Exception? _firstException;

    public WorkStealingDispatcher(Action<int> builtInAction, Action<int> customAction)
    {
      _builtInAction = builtInAction;
      _customAction = customAction;
      _helpers = new HelperWorkItem[MaxHelpers];
      for (int i = 0; i < MaxHelpers; i++)
      {
        _helpers[i] = new HelperWorkItem(this);
      }
    }

    public void RunBuiltIn(int count) => Run(count, isCustom: false);
    public void RunCustom(int count) => Run(count, isCustom: true);

    private void Run(int count, bool isCustom)
    {
      if (MaxHelpers == 0 || count <= 1)
      {
        var act = isCustom ? _customAction : _builtInAction;
        for (int i = 0; i < count; i++) act(i);
        return;
      }

      // Launch at most min(MaxHelpers, count - 1) helpers; caller participates as worker #0.
      // For <= 8 groups, launch 1 helper per group; for larger counts cap at MaxHelpers (<= 15)
      // to keep ~4+ groups per worker and avoid thread wake-up oversubscription.
      int helpersToLaunch = Math.Min(MaxHelpers, count - 1);

      _nextIndex = 0;
      _itemCount = count;
      _isCustom = isCustom;
      _firstException = null;
      _remainingWorkers = helpersToLaunch + 1;
      _doneEvent.Reset();

      for (int i = 0; i < helpersToLaunch; i++)
      {
        ThreadPool.UnsafeQueueUserWorkItem(_helpers[i], preferLocal: false);
      }

      ExecuteWorker();

      if (Volatile.Read(ref _remainingWorkers) != 0)
      {
        _doneEvent.Wait();
      }

      if (_firstException is not null)
      {
        throw new AggregateException(_firstException);
      }
    }

    private void ExecuteWorker()
    {
      var act = _isCustom ? _customAction : _builtInAction;
      int count = _itemCount;
      try
      {
        while (true)
        {
          int idx = Interlocked.Increment(ref _nextIndex) - 1;
          if (idx >= count) break;
          act(idx);
        }
      }
      catch (Exception ex)
      {
        Interlocked.CompareExchange(ref _firstException, ex, null);
      }
      finally
      {
        if (Interlocked.Decrement(ref _remainingWorkers) == 0)
        {
          _doneEvent.Set();
        }
      }
    }

    public void Dispose()
    {
      _doneEvent.Dispose();
    }

    private sealed class HelperWorkItem(WorkStealingDispatcher owner) : IThreadPoolWorkItem
    {
      public void Execute() => owner.ExecuteWorker();
    }
  }
}
