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

using System.Collections.Concurrent;
using Microsoft.Extensions.Logging;
using SwiftlyS2.Shared;
using SwiftlyS2.Shared.Players;
using SwiftlyS2.Shared.ProtobufDefinitions;

namespace Audio;

public class AudioMainloop : IDisposable
{
  private readonly ILogger<AudioMainloop> _logger;
  private readonly ISwiftlyCore _core;
  private readonly AudioManager _audioManager;
  private readonly Lock _lifecycleLock = new();

  private CancellationTokenSource? _cancellationTokenSource;
  private PeriodicTimer? _timer;
  private Task? _audioTask;
  private uint _sectionNumber;
  private byte[][]? _buffers;
  private readonly ConcurrentQueue<CSVCMsg_VoiceData> _voiceDataQueue = new();
  private bool _managedLoopStarted;
  private bool _disposed;
  private bool _isRunning;

  public bool IsRunning
  {
    get => _isRunning;
    set
    {
      _isRunning = value;
      _audioManager.SetNativeRunning(value);
    }
  }

  /// <summary>
  /// Indicates whether the managed C# OnTick / PeriodicTimer loop has been activated.
  /// Remains <c>false</c> in pure native extension mode (zero managed OnTick overhead).
  /// </summary>
  internal bool IsManagedLoopActive => Volatile.Read(ref _managedLoopStarted);

  public AudioMainloop(ISwiftlyCore Core, ILogger<AudioMainloop> logger, AudioManager audioManager)
  {
    _logger = logger;
    _audioManager = audioManager;
    _core = Core;

    _audioManager.OnManagedFallbackNeeded += EnsureManagedLoopStarted;

    // In pure native mode (audio_native.so attached), skip subscribing OnTick and skip starting PeriodicTimer
    // unless a plugin registers a custom managed IAudioChannel or custom non-AudioSource IAudioSource.
    if (!_audioManager.IsNativeActive)
    {
      EnsureManagedLoopStarted();
    }
  }

  internal void EnsureManagedLoopStarted()
  {
    if (Volatile.Read(ref _managedLoopStarted)) return;

    lock (_lifecycleLock)
    {
      if (_disposed || _managedLoopStarted) return;

      // Round up per-group buffer to 64-byte cache-line multiple to eliminate false sharing across parallel encoders.
      const int alignedBufferSize = (AudioConstants.MainloopBufferSize + 63) & ~63;
      var buffers = new byte[AudioConstants.MaxPlayers][];
      for (int i = 0; i < AudioConstants.MaxPlayers; i++)
      {
        buffers[i] = new byte[alignedBufferSize];
      }
      _buffers = buffers;

      _core.Event.OnTick += SendingLoop;
      _cancellationTokenSource = new CancellationTokenSource();
      _timer = new PeriodicTimer(TimeSpan.FromMilliseconds(AudioConstants.PacketIntervalMilliseconds));
      var token = _cancellationTokenSource.Token;
      _audioTask = Task.Run(async () =>
      {
        try
        {
          await StartAudio(token);
        }
        catch (Exception e)
        {
          _logger.LogError(e, "Error in AudioMainloop");
        }
      });

      Volatile.Write(ref _managedLoopStarted, true);
    }
  }

  public void Dispose()
  {
    CancellationTokenSource? cts;
    PeriodicTimer? timer;
    Task? task;
    bool wasStarted;

    lock (_lifecycleLock)
    {
      if (_disposed) return;
      _disposed = true;
      wasStarted = _managedLoopStarted;
      cts = _cancellationTokenSource;
      timer = _timer;
      task = _audioTask;
      _cancellationTokenSource = null;
      _timer = null;
      _audioTask = null;
    }

    _audioManager.OnManagedFallbackNeeded -= EnsureManagedLoopStarted;
    _audioManager.SetNativeRunning(false);

    if (wasStarted)
    {
      _core.Event.OnTick -= SendingLoop;
      cts?.Cancel();
      timer?.Dispose();

      try
      {
        task?.GetAwaiter().GetResult();
      }
      catch (OperationCanceledException)
      {
      }
      finally
      {
        while (_voiceDataQueue.TryDequeue(out var msg))
        {
          msg.Dispose();
        }
        cts?.Dispose();
        task?.Dispose();
      }
    }
  }

  public async Task StartAudio(CancellationToken cancellationToken)
  {
    var timer = _timer;
    if (timer is null) return;

    try
    {
      while (await timer.WaitForNextTickAsync(cancellationToken))
      {
        if (cancellationToken.IsCancellationRequested)
        {
          return;
        }

        if (!IsRunning) continue;
        ProcessTick();
      }
    }
    catch (OperationCanceledException)
    {
    }
  }

  internal void ProcessTick()
  {
    var buffers = _buffers;
    if (buffers is null || !_audioManager.HasAnyWork())
    {
      return;
    }

    _core.Profiler.StartRecording("AudioMainloop");

    var allPlayers = _core.PlayerManager.GetAllPlayers();
    ulong onlineMask = BuildOnlinePlayerMask(allPlayers);

    var encodedGroups = _audioManager.EncodeTick(onlineMask, buffers);
    if (!encodedGroups.IsEmpty)
    {
      uint section = ++_sectionNumber;

      for (int g = 0; g < encodedGroups.Length; g++)
      {
        ref readonly var group = ref encodedGroups[g];
        int packetCount = group.PacketCount;
        if (packetCount <= 0) continue;

        var msg = _core.NetMessage.Create<CSVCMsg_VoiceData>();
        msg.Entity = -1;

        var audio = msg.Audio;
        audio.SequenceBytes = 0;
        audio.SampleRate = AudioConstants.SampleRate;
        audio.Format = VoiceDataFormat_t.VOICEDATA_FORMAT_OPUS;
        audio.SectionNumber = section;
        audio.NumPackets = (uint)packetCount;

        var packetOffsets = audio.PacketOffsets;
        for (int k = 0; k < packetCount; k++)
        {
          packetOffsets.Add((uint)group.Offsets[k]);
        }

        int totalBytes = group.Offsets[packetCount - 1];
        byte[] payload = GC.AllocateUninitializedArray<byte>(totalBytes);
        Buffer.BlockCopy(buffers[group.BufferIndex], 0, payload, 0, totalBytes);
        audio.VoiceData = payload;

        msg.Recipients.RecipientsMask = group.RecipientsMask;
        _voiceDataQueue.Enqueue(msg);
      }
    }

    _core.Profiler.StopRecording("AudioMainloop");
  }

  private static ulong BuildOnlinePlayerMask(IEnumerable<IPlayer> allPlayers)
  {
    ulong mask = 0;
    if (allPlayers is IPlayer[] playerArray)
    {
      for (int i = 0; i < playerArray.Length; i++)
      {
        int id = playerArray[i].PlayerID;
        if ((uint)id < AudioConstants.MaxPlayers)
        {
          mask |= 1UL << id;
        }
      }
      return mask;
    }

    foreach (var player in allPlayers)
    {
      int id = player.PlayerID;
      if ((uint)id < AudioConstants.MaxPlayers)
      {
        mask |= 1UL << id;
      }
    }
    return mask;
  }

  public void SendingLoop()
  {
    while (_voiceDataQueue.TryDequeue(out var msg))
    {
      try
      {
        msg.Send();
      }
      finally
      {
        msg.Dispose();
      }
    }
  }
}
