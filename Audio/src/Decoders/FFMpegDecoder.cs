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

using System.Buffers;
using System.Diagnostics;

namespace Audio.Decoders;

public class FFMpegDecoder : IPcmDecoder
{
  private static readonly HttpClient Http = new();

  private readonly string? _pluginPath;
  private string _configuredPath = string.Empty;
  private bool _preferSystem;
  private string _resolvedBinary = DefaultBinaryName;
  private string _resolvedSource = "system";

  private static string DefaultBinaryName => OperatingSystem.IsWindows() ? "ffmpeg.exe" : "ffmpeg";

  public string ResolvedBinary => _resolvedBinary;
  public string ResolvedSource => _resolvedSource;

  public FFMpegDecoder(string? pluginPath = null, string? configuredPath = null, bool preferSystem = false)
  {
    _pluginPath = pluginPath;
    Configure(configuredPath, preferSystem);
  }

  public void Configure(string? configuredPath, bool preferSystem)
  {
    _configuredPath = configuredPath?.Trim() ?? string.Empty;
    _preferSystem = preferSystem;
    (_resolvedBinary, _resolvedSource) = ResolveBinary(_pluginPath, _configuredPath, _preferSystem);
  }

  public byte[] Decode(byte[] data)
  {
    ArgumentNullException.ThrowIfNull(data);
    if (data.Length == 0)
    {
      return Array.Empty<byte>();
    }

    if (RequiresSeekableInput(data))
    {
      return DecodeBytesViaTempFile(data);
    }

    return RunFFMpegPipeAsync(new MemoryStream(data, writable: false)).GetAwaiter().GetResult();
  }

  public async Task<byte[]> DecodeAsync(byte[] data)
  {
    ArgumentNullException.ThrowIfNull(data);
    if (data.Length == 0)
    {
      return Array.Empty<byte>();
    }

    if (RequiresSeekableInput(data))
    {
      return await DecodeBytesViaTempFileAsync(data).ConfigureAwait(false);
    }

    using var inputStream = new MemoryStream(data, writable: false);
    return await RunFFMpegPipeAsync(inputStream).ConfigureAwait(false);
  }

  public byte[] DecodeFromFile(string path)
  {
    ArgumentException.ThrowIfNullOrEmpty(path);
    return RunFFMpegInputAsync(path).GetAwaiter().GetResult();
  }

  public Task<byte[]> DecodeFromFileAsync(string path)
  {
    ArgumentException.ThrowIfNullOrEmpty(path);
    return RunFFMpegInputAsync(path);
  }

  public byte[] DecodeFromUrl(Uri url)
  {
    ArgumentNullException.ThrowIfNull(url);
    return DecodeFromUrlAsync(url).GetAwaiter().GetResult();
  }

  public async Task<byte[]> DecodeFromUrlAsync(Uri url)
  {
    ArgumentNullException.ThrowIfNull(url);

    if (url.IsFile)
    {
      return await RunFFMpegInputAsync(url.LocalPath).ConfigureAwait(false);
    }

    // Download HTTP/HTTPS via C# HttpClient so bundled network-free ffmpeg works seamlessly
    // with system TLS/CA certificates and supports seekable containers (e.g., non-faststart M4A/MP4).
    if (url.Scheme.Equals(Uri.UriSchemeHttp, StringComparison.OrdinalIgnoreCase) ||
        url.Scheme.Equals(Uri.UriSchemeHttps, StringComparison.OrdinalIgnoreCase))
    {
      string tempPath = CreateTempAudioPath();
      try
      {
        using var response = await Http.GetAsync(url, HttpCompletionOption.ResponseHeadersRead).ConfigureAwait(false);
        response.EnsureSuccessStatusCode();
        await using (var fs = new FileStream(tempPath, FileMode.Create, FileAccess.Write, FileShare.None, 65536, useAsync: true))
        {
          await response.Content.CopyToAsync(fs).ConfigureAwait(false);
        }

        return await RunFFMpegInputAsync(tempPath).ConfigureAwait(false);
      }
      finally
      {
        TryDeleteFile(tempPath);
      }
    }

    // Non-HTTP URI schemes (e.g., rtsp:// when using a full system ffmpeg)
    return await RunFFMpegInputAsync(url.AbsoluteUri).ConfigureAwait(false);
  }

  /// <summary>
  /// Detects container headers that frequently require seeking (e.g. MP4/M4A/MOV ISO BMFF or CAF)
  /// so they decode reliably via a short-lived temp file rather than a non-seekable pipe.
  /// </summary>
  private static bool RequiresSeekableInput(ReadOnlySpan<byte> data)
  {
    if (data.Length >= 8)
    {
      // ISO BMFF (MP4/M4A/MOV): bytes 4..7 == "ftyp" / "moov" / "mdat" / "wide"
      uint box = (uint)(data[4] << 24 | data[5] << 16 | data[6] << 8 | data[7]);
      if (box is 0x66747970u or 0x6D6F6F76u or 0x6D646174u or 0x77696465u)
      {
        return true;
      }
    }

    if (data.Length >= 4)
    {
      // Apple Core Audio Format: "caff"
      if (data[0] == (byte)'c' && data[1] == (byte)'a' && data[2] == (byte)'f' && data[3] == (byte)'f')
      {
        return true;
      }
    }

    return false;
  }

  private byte[] DecodeBytesViaTempFile(byte[] data)
  {
    string tempPath = CreateTempAudioPath();
    try
    {
      File.WriteAllBytes(tempPath, data);
      return RunFFMpegInputAsync(tempPath).GetAwaiter().GetResult();
    }
    finally
    {
      TryDeleteFile(tempPath);
    }
  }

  private async Task<byte[]> DecodeBytesViaTempFileAsync(byte[] data)
  {
    string tempPath = CreateTempAudioPath();
    try
    {
      await File.WriteAllBytesAsync(tempPath, data).ConfigureAwait(false);
      return await RunFFMpegInputAsync(tempPath).ConfigureAwait(false);
    }
    finally
    {
      TryDeleteFile(tempPath);
    }
  }

  private async Task<byte[]> RunFFMpegInputAsync(string inputArg)
  {
    var psi = CreateStartInfo(_resolvedBinary, usePipeInput: false, inputArg: inputArg);
    using var process = StartProcess(psi);
    using var sink = new PooledBufferSink();

    Task readStdout = sink.ReadFromAsync(process.StandardOutput.BaseStream);
    Task<string> readStderr = process.StandardError.ReadToEndAsync();

    await Task.WhenAll(readStdout, readStderr).ConfigureAwait(false);
    await process.WaitForExitAsync().ConfigureAwait(false);

    if (process.ExitCode != 0)
    {
      string err = readStderr.Result.Trim();
      throw new InvalidOperationException(
        $"FFmpeg exited with code {process.ExitCode} while decoding '{inputArg}' (binary: {_resolvedBinary}).{(string.IsNullOrEmpty(err) ? "" : $" Error: {err}")}");
    }

    return sink.ToArray();
  }

  private async Task<byte[]> RunFFMpegPipeAsync(Stream inputStream)
  {
    var psi = CreateStartInfo(_resolvedBinary, usePipeInput: true, inputArg: "pipe:0");
    using var process = StartProcess(psi);
    using var sink = new PooledBufferSink();

    Task writeStdin = WriteInputAndCloseAsync(inputStream, process.StandardInput.BaseStream);
    Task readStdout = sink.ReadFromAsync(process.StandardOutput.BaseStream);
    Task<string> readStderr = process.StandardError.ReadToEndAsync();

    await Task.WhenAll(writeStdin, readStdout, readStderr).ConfigureAwait(false);
    await process.WaitForExitAsync().ConfigureAwait(false);

    if (process.ExitCode != 0)
    {
      string err = readStderr.Result.Trim();
      throw new InvalidOperationException(
        $"FFmpeg exited with code {process.ExitCode} while decoding piped audio (binary: {_resolvedBinary}).{(string.IsNullOrEmpty(err) ? "" : $" Error: {err}")}");
    }

    return sink.ToArray();
  }

  private static async Task WriteInputAndCloseAsync(Stream source, Stream stdin)
  {
    try
    {
      await source.CopyToAsync(stdin, 65536).ConfigureAwait(false);
      await stdin.FlushAsync().ConfigureAwait(false);
    }
    catch (IOException)
    {
      // FFmpeg may close stdin early on invalid input or after reaching stream end;
      // the actual error is reported via process.ExitCode and stderr.
    }
    finally
    {
      try
      {
        stdin.Close();
      }
      catch
      {
        // Ignore close errors after early process exit.
      }
    }
  }

  private static ProcessStartInfo CreateStartInfo(string binary, bool usePipeInput, string inputArg)
  {
    var psi = new ProcessStartInfo
    {
      FileName = binary,
      UseShellExecute = false,
      CreateNoWindow = true,
      RedirectStandardInput = usePipeInput,
      RedirectStandardOutput = true,
      RedirectStandardError = true,
    };

    psi.ArgumentList.Add("-hide_banner");
    psi.ArgumentList.Add("-loglevel");
    psi.ArgumentList.Add("error");
    if (!usePipeInput)
    {
      psi.ArgumentList.Add("-nostdin");
    }

    psi.ArgumentList.Add("-i");
    psi.ArgumentList.Add(inputArg);
    psi.ArgumentList.Add("-vn");
    psi.ArgumentList.Add("-sn");
    psi.ArgumentList.Add("-dn");
    psi.ArgumentList.Add("-ac");
    psi.ArgumentList.Add("1");
    psi.ArgumentList.Add("-ar");
    psi.ArgumentList.Add(AudioConstants.SampleRate.ToString());
    psi.ArgumentList.Add("-f");
    psi.ArgumentList.Add("f32le");
    psi.ArgumentList.Add("-acodec");
    psi.ArgumentList.Add("pcm_f32le");
    psi.ArgumentList.Add("pipe:1");
    return psi;
  }

  private static Process StartProcess(ProcessStartInfo psi)
  {
    try
    {
      var process = Process.Start(psi);
      if (process is null)
      {
        throw new InvalidOperationException($"Failed to start FFmpeg process '{psi.FileName}'.");
      }

      return process;
    }
    catch (Exception ex) when (ex is not InvalidOperationException)
    {
      throw new InvalidOperationException(
        $"Failed to start FFmpeg executable '{psi.FileName}'. Ensure the bundled binary is present or ffmpeg is installed in PATH.",
        ex);
    }
  }

  private static (string Binary, string Source) ResolveBinary(string? pluginPath, string configuredPath, bool preferSystem)
  {
    // 1. Explicit user-configured path (file or directory)
    if (!string.IsNullOrEmpty(configuredPath))
    {
      string candidate = Directory.Exists(configuredPath)
        ? Path.Combine(configuredPath, DefaultBinaryName)
        : configuredPath;

      if (File.Exists(candidate))
      {
        EnsureExecutableOnUnix(candidate);
        return (Path.GetFullPath(candidate), "custom");
      }

      return (candidate, "custom");
    }

    // 2. System PATH first if requested
    if (preferSystem)
    {
      string? sys = FindInPath(DefaultBinaryName);
      if (sys is not null)
      {
        return (sys, "system");
      }
    }

    // 3. Bundled pure-audio static ffmpeg in plugin resources/natives/
    string? bundled = FindBundledBinary(pluginPath);
    if (bundled is not null)
    {
      EnsureExecutableOnUnix(bundled);
      return (bundled, "bundled");
    }

    // 4. Fallback to system PATH
    string? fallbackSys = FindInPath(DefaultBinaryName);
    if (fallbackSys is not null)
    {
      return (fallbackSys, "system");
    }

    return (DefaultBinaryName, "system-path");
  }

  private static string? FindBundledBinary(string? pluginPath)
  {
    if (!string.IsNullOrEmpty(pluginPath))
    {
      string candidate = Path.GetFullPath(Path.Combine(pluginPath, "resources", "natives", DefaultBinaryName));
      if (File.Exists(candidate))
      {
        return candidate;
      }
    }

    string asmDir = AppContext.BaseDirectory;
    if (!string.IsNullOrEmpty(asmDir))
    {
      string candidate = Path.GetFullPath(Path.Combine(asmDir, "resources", "natives", DefaultBinaryName));
      if (File.Exists(candidate))
      {
        return candidate;
      }
    }

    return null;
  }

  private static string? FindInPath(string fileName)
  {
    string? pathEnv = Environment.GetEnvironmentVariable("PATH");
    if (string.IsNullOrEmpty(pathEnv))
    {
      return null;
    }

    foreach (string dir in pathEnv.Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries))
    {
      try
      {
        string candidate = Path.Combine(dir.Trim(), fileName);
        if (File.Exists(candidate))
        {
          return candidate;
        }
      }
      catch
      {
        // Ignore invalid PATH segments.
      }
    }

    return null;
  }

  private static void EnsureExecutableOnUnix(string path)
  {
    if (OperatingSystem.IsWindows())
    {
      return;
    }

    try
    {
      UnixFileMode mode = File.GetUnixFileMode(path);
      if ((mode & UnixFileMode.UserExecute) == 0)
      {
        File.SetUnixFileMode(path, mode | UnixFileMode.UserExecute | UnixFileMode.GroupExecute | UnixFileMode.OtherExecute);
      }
    }
    catch
    {
      // Best-effort permission repair after zip extraction.
    }
  }

  private static string CreateTempAudioPath()
  {
    return Path.Combine(Path.GetTempPath(), $"sw2_audio_{Guid.NewGuid():N}.tmp");
  }

  private static void TryDeleteFile(string path)
  {
    try
    {
      if (File.Exists(path))
      {
        File.Delete(path);
      }
    }
    catch
    {
      // Best-effort temp cleanup.
    }
  }

  /// <summary>
  /// Streams FFmpeg stdout directly into pooled 128 KB chunks (avoiding LOH MemoryStream doubling
  /// and ToArray double-copying), then copies once into an exact-size uninitialized byte[].
  /// </summary>
  private sealed class PooledBufferSink : IDisposable
  {
    private const int ChunkSize = 131072;
    private readonly List<(byte[] Buffer, int Count)> _chunks = new(64);
    private int _totalBytes;

    public async Task ReadFromAsync(Stream inputStream)
    {
      while (true)
      {
        byte[] buffer = ArrayPool<byte>.Shared.Rent(ChunkSize);
        int filled = 0;
        try
        {
          while (filled < ChunkSize)
          {
            int read = await inputStream.ReadAsync(buffer.AsMemory(filled, ChunkSize - filled)).ConfigureAwait(false);
            if (read == 0)
            {
              break;
            }

            filled += read;
          }
        }
        catch
        {
          ArrayPool<byte>.Shared.Return(buffer);
          throw;
        }

        if (filled == 0)
        {
          ArrayPool<byte>.Shared.Return(buffer);
          break;
        }

        _chunks.Add((buffer, filled));
        _totalBytes += filled;

        if (filled < ChunkSize)
        {
          break;
        }
      }
    }

    public byte[] ToArray()
    {
      if (_totalBytes == 0)
      {
        return Array.Empty<byte>();
      }

      byte[] result = GC.AllocateUninitializedArray<byte>(_totalBytes);
      int offset = 0;
      for (int i = 0; i < _chunks.Count; i++)
      {
        var (buf, count) = _chunks[i];
        Buffer.BlockCopy(buf, 0, result, offset, count);
        offset += count;
      }

      return result;
    }

    public void Dispose()
    {
      for (int i = 0; i < _chunks.Count; i++)
      {
        ArrayPool<byte>.Shared.Return(_chunks[i].Buffer);
      }

      _chunks.Clear();
      _totalBytes = 0;
    }
  }
}
