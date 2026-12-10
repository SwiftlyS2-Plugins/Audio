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

using SwiftlyS2.Shared.Plugins;
using SwiftlyS2.Shared;
using SwiftlyS2.Shared.Events;
using Microsoft.Extensions.DependencyInjection;
using Microsoft.Extensions.Logging;
using Microsoft.Extensions.Options;
using AudioApi;
using Audio.Native;
using Microsoft.Extensions.Configuration;

namespace Audio;

[PluginMetadata(
  Id = "Audio",
  Version = "2.0.0",
  Name = "Audio",
  Author = "samyyc",
  Description = "A high performance VoIP audio lib for swiftlys2."
)]
public partial class Audio(ISwiftlyCore core) : BasePlugin(core)
{
  private ServiceProvider? ServiceProvider { get; set; }
  private AudioMainloop? _mainloop;

  public override void Load(bool hotReload)
  {
    Core.Configuration
      .InitializeJsonWithModel<AudioConfig>("config.jsonc", "Main")
      .Configure(builder =>
      {
        builder.AddJsonFile("config.jsonc", false, true);
      });

    var collection = new ServiceCollection();
    collection
      .AddSwiftly(Core)
      .AddSingleton<NativeAudioBackend>(sp =>
      {
        var cfg = sp.GetRequiredService<IOptionsMonitor<AudioConfig>>().CurrentValue;
        var logger = sp.GetRequiredService<ILogger<NativeAudioBackend>>();
        return NativeAudioBackend.TryAttach(Core, cfg.UseNativeExtension, logger);
      })
      .AddSingleton<AudioManager>()
      .AddSingleton<AudioApi>()
      .AddSingleton<AudioMainloop>();

    collection
      .AddOptions<AudioConfig>()
      .BindConfiguration("Main");

    ServiceProvider = collection.BuildServiceProvider();

    _mainloop = ServiceProvider.GetRequiredService<AudioMainloop>();

    if (hotReload)
    {
      _mainloop.IsRunning = true;
    }

    Core.Event.OnMapLoad += OnMapLoad;
    Core.Event.OnMapUnload += OnMapUnload;
  }

  private void OnMapLoad(IOnMapLoadEvent @event)
  {
    if (_mainloop is not null)
    {
      _mainloop.IsRunning = true;
    }
  }

  private void OnMapUnload(IOnMapUnloadEvent @event)
  {
    if (_mainloop is not null)
    {
      _mainloop.IsRunning = false;
    }
  }

  public override void Unload()
  {
    Core.Event.OnMapLoad -= OnMapLoad;
    Core.Event.OnMapUnload -= OnMapUnload;
    _mainloop = null;
    ServiceProvider?.Dispose();
    ServiceProvider = null;
  }

  public override void ConfigureSharedInterface(IInterfaceManager interfaceManager)
  {
    interfaceManager.AddSharedInterface<IAudioApi, AudioApi>("audio", ServiceProvider!.GetRequiredService<AudioApi>());
  }
}
