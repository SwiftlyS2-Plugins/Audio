<div align="center">
  <img src="https://pan.samyyc.dev/s/VYmMXE" />
  <h2><strong>Audio</strong></h2>
  <h3>A high performance VoIP audio lib for swiftlys2.</h3>
</div>

<p align="center">
  <img src="https://img.shields.io/badge/build-passing-brightgreen" alt="Build Status">
  <img src="https://img.shields.io/github/downloads/SwiftlyS2-Plugins/Audio/total" alt="Downloads">
  <img src="https://img.shields.io/github/stars/SwiftlyS2-Plugins/Audio?style=flat&logo=github" alt="Stars">
  <img src="https://img.shields.io/github/license/SwiftlyS2-Plugins/Audio" alt="License">
</p>

## Get Started

### Download Plugin

Download the plugin from the latest release and install it on your server.

### Include API In Your Project

Add following lines to your `.csproj` file:

```xml
  <PackageReference Include="SwiftlyS2.Plugin.Audio.API" Version="2.0.0" />
```

## Configuration

You can find the configuration file in `addons/swiftlys2/configs/plugins/Audio/config.jsonc` after the plugin has properly started up once.

The configuration keys are as follows.

### `OpusComplexity`

Control the complexity of opus encoder, ranging from 0 to 10 ( `10` by default ).

The higher the complexity is, the better the encoding quality but the slower the encoding speed.

You can try to lower this (e.g. `5`) if you experience audio lag.

### `OpusLowDelay`

Whether to use `OPUS_APPLICATION_RESTRICTED_LOWDELAY` (pure CELT mode) instead of `OPUS_APPLICATION_AUDIO` ( `true` by default ).

Enabling this eliminates SILK/Hybrid CPU spikes on vocal/speech passages and lowers algorithmic latency with virtually transparent quality for >= 48–64 kbps music. Set to `false` only if streaming very low bitrate (<= 24–32 kbps) pure speech.

### `UseNativeExtension`

Whether to automatically load and attach the bundled native C++/SIMD SwiftlyS2 extension (`resources/extensions/audio_native/`) ( `true` by default ).

On both **Linux** (`audio_native.so`) and **Windows** (`audio_native.dll`), the native extension is **bundled directly inside the plugin** and automatically loaded/unloaded by `Audio` via `Core.Extension.LoadFromPath` / `UnloadFromPath` — no manual copy to `addons/swiftlys2/extensions/` is required. The universal SSE2-safe loader detects CPU instruction sets (`CPUID` + `XCR0`) at runtime and loads the optimal backend (`avx2` -> `compat`, both with runtime AVX-512F/AVX2/SSE2/Scalar SIMD mixer dispatch and static hidden `libopus 1.5.2`) with zero symbol conflict against `libengine2.so` / `engine2.dll`. If unavailable or disabled, the plugin automatically falls back to the optimized C# engine.

### `FFMpegPath`

Optional custom path to an `ffmpeg` executable or directory containing `ffmpeg` (empty by default).

Leave empty to automatically use the plugin's bundled pure-audio static `ffmpeg` (`resources/natives/ffmpeg` on Linux / `ffmpeg.exe` on Windows — supports MP3, AAC/M4A/MP4, Opus, Vorbis/OGG, FLAC, ALAC, WAV, AIFF, WebM/MKV, WMA, AC3, DTS, etc., with zero system installation required), falling back to system `PATH` if unavailable.

### `PreferSystemFFMpeg`

When `true`, prefer `ffmpeg` from system `PATH` over the bundled pure-audio `ffmpeg` ( `false` by default ).

Useful if you need exotic video codecs or streaming protocols not enabled in the minimal bundled build.

## API Example

```csharp
public override void UseSharedInterface(IInterfaceManager interfaceManager)
{
  // get api, you can store it in other place, but remember to reset it every time this method is called
  IAudioApi api = interfaceManager.GetSharedInterface<IAudioApi>("audio");

  // get a channel for your plugin
  IAudioChannelController controller = api.UseChannel("test");

  /// decode source from mp3 file
  IAudioSource source = api.DecodeFromFile("E:/p.mp3");

  // assign source to the channel
  controller.SetSource(source);

  // adjust volume
  controller.SetVolumeToAll(0.5f);

  // play
  controller.PlayToAll();
}
```

To see more api, please check [AudioApi](https://github.com/SwiftlyS2-Plugins/Audio/tree/main/AudioApi)
