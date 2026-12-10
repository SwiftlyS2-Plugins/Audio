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
using System.Text;
using Audio.Opus;
using Microsoft.Extensions.Logging;
using SwiftlyS2.Shared;
using SwiftlyS2.Shared.Extensions;

namespace Audio.Native;

[StructLayout(LayoutKind.Sequential)]
internal struct AudioNativeStats
{
  public ulong AudioTicks;
  public ulong MainTicks;
  public ulong VoiceMsgsBuilt;
  public ulong VoiceMsgsSent;
  public ulong OpusFramesEncoded;
  public ulong TotalOpusBytes;
  public ulong SilkHybridFrames;
  public ulong CeltFrames;
  public ulong OnlineMask;
  public int OpusComplexity;
  public int MixerIsa;
  public int Mode;
  public int OpusBackend;
  public int OpusApplication;
  public int OpusSignal;
  public int OpusPredictionDisabled;
  public int OpusBitrate;
}

[StructLayout(LayoutKind.Sequential)]
internal unsafe struct AudioNativeApiV1
{
  public uint AbiVersion;
  public uint StructSize;

  public delegate* unmanaged[Cdecl]<int, int> SetRunning;
  public delegate* unmanaged[Cdecl]<int, int> SetOpusComplexity;
  public delegate* unmanaged[Cdecl]<int> GetOpusComplexity;
  public delegate* unmanaged[Cdecl]<int, void> OpusReset;

  public delegate* unmanaged[Cdecl]<float*, uint, uint> CreateSourceF32;
  public delegate* unmanaged[Cdecl]<byte*, uint, uint> CreateSourcePcmBytes;
  public delegate* unmanaged[Cdecl]<byte*, uint> CreateSourceFromFile;
  public delegate* unmanaged[Cdecl]<uint, void> DestroySource;
  public delegate* unmanaged[Cdecl]<uint, int> GetSourceFrameCount;

  public delegate* unmanaged[Cdecl]<byte*, uint> UseChannel;
  public delegate* unmanaged[Cdecl]<uint, uint, int> ChannelSetSource;
  public delegate* unmanaged[Cdecl]<uint, int, int> ChannelPlay;
  public delegate* unmanaged[Cdecl]<uint, int> ChannelPlayAll;
  public delegate* unmanaged[Cdecl]<uint, int, int> ChannelStop;
  public delegate* unmanaged[Cdecl]<uint, int> ChannelStopAll;
  public delegate* unmanaged[Cdecl]<uint, int, int> ChannelPause;
  public delegate* unmanaged[Cdecl]<uint, int> ChannelPauseAll;
  public delegate* unmanaged[Cdecl]<uint, int, int> ChannelResume;
  public delegate* unmanaged[Cdecl]<uint, int> ChannelResumeAll;
  public delegate* unmanaged[Cdecl]<uint, int, int> ChannelReset;
  public delegate* unmanaged[Cdecl]<uint, int> ChannelResetAll;
  public delegate* unmanaged[Cdecl]<uint, int, float, int> ChannelSetVolume;
  public delegate* unmanaged[Cdecl]<uint, float, int> ChannelSetVolumeAll;
  public delegate* unmanaged[Cdecl]<uint, int, float> ChannelGetVolume;
  public delegate* unmanaged[Cdecl]<uint, int, int> ChannelMute;
  public delegate* unmanaged[Cdecl]<uint, int, int> ChannelUnmute;
  public delegate* unmanaged[Cdecl]<uint, int> ChannelMuteAll;
  public delegate* unmanaged[Cdecl]<uint, int> ChannelUnmuteAll;

  public delegate* unmanaged[Cdecl]<ulong> GetOnlineMask;
  public delegate* unmanaged[Cdecl]<int, ulong, void> SetOnlineMaskOverride;
  public delegate* unmanaged[Cdecl]<AudioNativeStats*, void> GetStats;
  public delegate* unmanaged[Cdecl]<void> ResetStats;
  public delegate* unmanaged[Cdecl]<byte*, int> DumpStatsJson;

  public delegate* unmanaged[Cdecl]<byte*, byte*, int> BenchLoad;
  public delegate* unmanaged[Cdecl]<byte*, int> BenchStart;
  public delegate* unmanaged[Cdecl]<int> BenchStop;

  public delegate* unmanaged[Cdecl]<int, int> SetMode;
  public delegate* unmanaged[Cdecl]<int, int> SetOpusBackend;
  public delegate* unmanaged[Cdecl]<int, int> SetOpusApplication;
  public delegate* unmanaged[Cdecl]<int, int> SetOpusSignal;
  public delegate* unmanaged[Cdecl]<int, int> SetOpusPredictionDisabled;
  public delegate* unmanaged[Cdecl]<int, int> SetOpusBitrate;
  public delegate* unmanaged[Cdecl]<byte*, byte*, int, byte*, int> BenchMode;
  public delegate* unmanaged[Cdecl]<byte*> GetNativeIsaName;
}

/// <summary>
/// Runtime bridge to the native C++/ASM SwiftlyS2 extension (<c>audio_native.so</c>) registered under
/// <c>"audio.native.v1"</c>. When attached, all high-frequency mixing, Opus 1.5.2 encoding, protobuf
/// serialization, and main-thread <c>GameFrame</c> voice sending run natively with zero managed
/// <c>OnTick</c> hooks and zero GC allocations.
/// </summary>
public sealed unsafe class NativeAudioBackend : IDisposable
{
  private const string SharedKey = "audio.native.v1";
  private const uint ExpectedAbiVersion = 2;

  private AudioNativeApiV1* _api;
  private IExtensionService? _extensionService;
  private string? _loadedExtensionPath;
  private volatile bool _detached;

  public bool IsAttached => !_detached && _api != null;
  public string NativeIsaName { get; private set; } = "none";
  public string MixerIsaName { get; private set; } = "none";

  internal NativeAudioBackend()
  {
    _api = null;
    _detached = true;
  }

  private NativeAudioBackend(AudioNativeApiV1* api, IExtensionService? extensionService = null, string? loadedExtensionPath = null)
  {
    _api = api;
    _extensionService = extensionService;
    _loadedExtensionPath = loadedExtensionPath;
    _detached = false;
    NativeIsaName = ReadNativeIsaName(api);
    AudioNativeStats stats = default;
    if (api->GetStats != null)
    {
      api->GetStats(&stats);
      MixerIsaName = stats.MixerIsa switch
      {
        3 => "avx512f",
        2 => "avx2_fma",
        1 => "sse2",
        _ => "scalar"
      };
    }
  }

  internal static NativeAudioBackend CreateDetached() => new();

  internal static NativeAudioBackend TryAttach(ISwiftlyCore core, bool enabled, ILogger logger)
  {
    if (!enabled)
    {
      logger.LogInformation("Native audio extension disabled by config (UseNativeExtension=false); using optimized C# engine.");
      return CreateDetached();
    }

    try
    {
      var ext = core.Extension;
      if (ext is null)
      {
        logger.LogInformation("SwiftlyS2 Extension service unavailable; using optimized C# audio engine.");
        return CreateDetached();
      }

      nint sharedPtr = ext.GetSharedPointer(SharedKey);
      string? loadedByPluginPath = null;

      if (sharedPtr == nint.Zero)
      {
        string extFile = OperatingSystem.IsWindows() ? "audio_native.dll" : "audio_native.so";
        string bundledPath = Path.GetFullPath(Path.Combine(
          core.PluginPath, "resources", "extensions", "audio_native", extFile));

        if (File.Exists(bundledPath))
        {
          logger.LogInformation("Loading bundled native audio extension from {Path}...", bundledPath);
          if (ext.LoadFromPath(bundledPath))
          {
            loadedByPluginPath = bundledPath;
            sharedPtr = ext.GetSharedPointer(SharedKey);
          }
          else
          {
            logger.LogWarning("Failed to load bundled native audio extension from {Path}; falling back to optimized C# engine.", bundledPath);
          }
        }
      }

      if (sharedPtr == nint.Zero)
      {
        if (loadedByPluginPath is not null)
        {
          TryUnloadExtension(ext, loadedByPluginPath, logger);
        }
        logger.LogInformation("Native extension '{Key}' not available; falling back to optimized C# audio engine.", SharedKey);
        return CreateDetached();
      }

      var api = (AudioNativeApiV1*)sharedPtr;
      if (api->AbiVersion != ExpectedAbiVersion || api->StructSize < (uint)sizeof(AudioNativeApiV1))
      {
        logger.LogWarning(
          "Native extension '{Key}' ABI mismatch (got v{Ver}, size {Size}; expected v{ExpVer}, size >= {ExpSize}). Falling back to optimized C# engine.",
          SharedKey, api->AbiVersion, api->StructSize, ExpectedAbiVersion, sizeof(AudioNativeApiV1));
        if (loadedByPluginPath is not null)
        {
          TryUnloadExtension(ext, loadedByPluginPath, logger);
        }
        return CreateDetached();
      }

      var backend = new NativeAudioBackend(api, ext, loadedByPluginPath);
      logger.LogInformation(
        "Attached native AudioNative extension (ABI v{Abi}, native_isa={NativeIsa}, mixer_isa={MixerIsa}, bundled={Bundled}) — zero managed OnTick path active.",
        api->AbiVersion, backend.NativeIsaName, backend.MixerIsaName, loadedByPluginPath is not null);
      return backend;
    }
    catch (Exception ex)
    {
      logger.LogWarning(ex, "Failed to attach native audio extension; falling back to optimized C# audio engine.");
      return CreateDetached();
    }
  }

  private static void TryUnloadExtension(IExtensionService ext, string path, ILogger? logger)
  {
    try
    {
      ext.UnloadFromPath(path);
    }
    catch (Exception ex)
    {
      logger?.LogWarning(ex, "Error unloading bundled native audio extension from {Path}.", path);
    }
  }

  internal static NativeAudioBackend AttachForTesting(nint sharedPtr)
  {
    if (sharedPtr == nint.Zero) return CreateDetached();
    var api = (AudioNativeApiV1*)sharedPtr;
    if (api->AbiVersion != ExpectedAbiVersion || api->StructSize < (uint)sizeof(AudioNativeApiV1))
      throw new InvalidOperationException($"Unsupported native audio ABI v{api->AbiVersion} (size={api->StructSize}).");
    return new NativeAudioBackend(api);
  }

  private static string ReadNativeIsaName(AudioNativeApiV1* api)
  {
    if (api->GetNativeIsaName == null) return "unknown";
    byte* ptr = api->GetNativeIsaName();
    return ptr != null ? (Marshal.PtrToStringUTF8((nint)ptr) ?? "unknown") : "unknown";
  }

  internal void ApplyConfig(AudioConfig config, ILogger logger)
  {
    var api = _api;
    if (_detached || api == null) return;

    int complexity = Math.Clamp(config.OpusComplexity, 0, 10);
    int application = config.OpusLowDelay
      ? (int)OpusApplication.OPUS_APPLICATION_RESTRICTED_LOWDELAY
      : (int)OpusApplication.OPUS_APPLICATION_AUDIO;

    api->SetOpusBackend(0); // static hidden libopus 1.5.2
    api->SetOpusApplication(application);
    api->SetOpusComplexity(complexity);
    api->SetOpusSignal((int)OpusApplication.OPUS_AUTO);
    api->SetOpusPredictionDisabled(0);
    api->SetOpusBitrate(0);

    logger.LogInformation(
      "Configured native audio engine: complexity={Complexity}, low_delay={LowDelay}, native_isa={NativeIsa}, mixer_isa={MixerIsa}.",
      complexity, config.OpusLowDelay, NativeIsaName, MixerIsaName);
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void SetRunning(bool running)
  {
    var api = _api;
    if (_detached || api == null) return;
    api->SetRunning(running ? 1 : 0);
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void OpusReset(int slot)
  {
    var api = _api;
    if (_detached || api == null) return;
    api->OpusReset(slot);
  }

  internal uint CreateSourceFromPcmBytes(byte[] pcmBytes)
  {
    var api = _api;
    if (_detached || api == null || pcmBytes.Length == 0) return 0;
    fixed (byte* ptr = pcmBytes)
    {
      return api->CreateSourcePcmBytes(ptr, (uint)pcmBytes.Length);
    }
  }

  internal void DestroySource(uint handle)
  {
    var api = _api;
    if (_detached || api == null || handle == 0) return;
    api->DestroySource(handle);
  }

  internal uint UseChannel(string id)
  {
    var api = _api;
    if (_detached || api == null) return 0;

    int maxBytes = Encoding.UTF8.GetMaxByteCount(id.Length) + 1;
    if (maxBytes <= 256)
    {
      Span<byte> buf = stackalloc byte[maxBytes];
      int written = Encoding.UTF8.GetBytes(id, buf);
      buf[written] = 0;
      fixed (byte* ptr = buf)
      {
        return api->UseChannel(ptr);
      }
    }

    byte[] heapBuf = new byte[maxBytes];
    int n = Encoding.UTF8.GetBytes(id, heapBuf);
    heapBuf[n] = 0;
    fixed (byte* ptr = heapBuf)
    {
      return api->UseChannel(ptr);
    }
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelSetSource(uint ch, uint src) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelSetSource(ch, src); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelPlay(uint ch, int slot) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelPlay(ch, slot); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelPlayAll(uint ch) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelPlayAll(ch); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelStop(uint ch, int slot) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelStop(ch, slot); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelStopAll(uint ch) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelStopAll(ch); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelPause(uint ch, int slot) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelPause(ch, slot); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelPauseAll(uint ch) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelPauseAll(ch); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelResume(uint ch, int slot) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelResume(ch, slot); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelResumeAll(uint ch) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelResumeAll(ch); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelReset(uint ch, int slot) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelReset(ch, slot); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelResetAll(uint ch) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelResetAll(ch); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelSetVolume(uint ch, int slot, float volume) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelSetVolume(ch, slot, volume); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelSetVolumeAll(uint ch, float volume) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelSetVolumeAll(ch, volume); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelMute(uint ch, int slot) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelMute(ch, slot); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelUnmute(uint ch, int slot) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelUnmute(ch, slot); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelMuteAll(uint ch) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelMuteAll(ch); }
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal void ChannelUnmuteAll(uint ch) { var a = _api; if (!_detached && a != null && ch != 0) a->ChannelUnmuteAll(ch); }

  internal AudioNativeStats GetStats()
  {
    AudioNativeStats stats = default;
    var a = _api;
    if (!_detached && a != null && a->GetStats != null)
    {
      a->GetStats(&stats);
    }
    return stats;
  }

  public void Dispose()
  {
    _detached = true;
    _api = null;

    var ext = _extensionService;
    var path = _loadedExtensionPath;
    _extensionService = null;
    _loadedExtensionPath = null;

    if (ext is not null && path is not null)
    {
      TryUnloadExtension(ext, path, null);
    }
  }
}
