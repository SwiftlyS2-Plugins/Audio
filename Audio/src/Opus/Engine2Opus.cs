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

using System.Diagnostics.CodeAnalysis;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Audio.Opus;

public static class Engine2Opus
{
  [DllImport("engine2", EntryPoint = "opus_encoder_create", ExactSpelling = true)]
  private static extern OpusSafeHandle opus_encoder_create(int sampleRate, int channels, int application, out int error);

  [DllImport("engine2", EntryPoint = "opus_encoder_destroy", ExactSpelling = true)]
  private static extern void opus_encoder_destroy(IntPtr encoder);

  [DllImport("engine2", EntryPoint = "opus_encode", ExactSpelling = true)]
  private static extern int opus_encode(IntPtr encoder, IntPtr input, int inputLength, IntPtr output, int outputLength);

  [DllImport("engine2", EntryPoint = "opus_encode_float", ExactSpelling = true)]
  private static extern int opus_encode_float(IntPtr encoder, IntPtr input, int inputLength, IntPtr output, int outputLength);

  [DllImport("engine2", EntryPoint = "opus_encoder_ctl", ExactSpelling = true)]
  private static extern int opus_encoder_ctl(IntPtr encoder, int type, nint data);

  [DoesNotReturn]
  [MethodImpl(MethodImplOptions.NoInlining)]
  private static void ThrowOpusError(string functionName, int error)
  {
    throw new OpusException(functionName, error);
  }

  public static OpusSafeHandle Create(int sampleRate, int channels, OpusApplication application)
  {
    var handle = opus_encoder_create(sampleRate, channels, (int)application, out int error);
    if (error < 0) ThrowOpusError("opus_encoder_create", error);
    return handle;
  }

  internal static void Destroy(nint encoder)
  {
    if (encoder != IntPtr.Zero)
    {
      opus_encoder_destroy(encoder);
    }
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal static void SetEncoderCTLRaw(nint encoderHandle, int request, nint data)
  {
    int result = opus_encoder_ctl(encoderHandle, request, data);
    if (result < 0) ThrowOpusError("opus_encoder_ctl", result);
  }

  public static void SetEncoderCTL(OpusSafeHandle encoder, int request, nint data)
  {
    bool releaseHandle = false;
    try
    {
      encoder.DangerousAddRef(ref releaseHandle);
      int result = opus_encoder_ctl(encoder.DangerousGetHandle(), request, data);
      if (result < 0) ThrowOpusError("opus_encoder_ctl", result);
    }
    finally
    {
      if (releaseHandle)
      {
        encoder.DangerousRelease();
      }
    }
  }

  public static void Destroy(OpusSafeHandle encoder)
  {
    encoder.Dispose();
  }

  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  internal static unsafe int EncodeFloatRaw(nint encoderHandle, ReadOnlySpan<float> input, int inputLength, Span<byte> output, int outputLength)
  {
    if ((uint)inputLength > (uint)input.Length)
    {
      throw new ArgumentOutOfRangeException(nameof(inputLength));
    }
    if ((uint)outputLength > (uint)output.Length)
    {
      throw new ArgumentOutOfRangeException(nameof(outputLength));
    }

    fixed (float* inputPtr = &MemoryMarshal.GetReference(input))
    fixed (byte* outputPtr = &MemoryMarshal.GetReference(output))
    {
      int result = opus_encode_float(encoderHandle, (nint)inputPtr, inputLength, (nint)outputPtr, outputLength);
      if (result < 0) ThrowOpusError("opus_encode_float", result);
      return result;
    }
  }

  public static int EncodeFloat(OpusSafeHandle encoder, ReadOnlySpan<float> input, int inputLength, Span<byte> output, int outputLength)
  {
    if ((uint)inputLength > (uint)input.Length)
    {
      throw new ArgumentOutOfRangeException(nameof(inputLength));
    }
    if ((uint)outputLength > (uint)output.Length)
    {
      throw new ArgumentOutOfRangeException(nameof(outputLength));
    }

    bool releaseHandle = false;
    unsafe
    {
      try
      {
        encoder.DangerousAddRef(ref releaseHandle);
        fixed (float* inputPtr = &MemoryMarshal.GetReference(input))
        fixed (byte* outputPtr = &MemoryMarshal.GetReference(output))
        {
          int result = opus_encode_float(encoder.DangerousGetHandle(), (nint)inputPtr, inputLength, (nint)outputPtr, outputLength);
          if (result < 0) ThrowOpusError("opus_encode_float", result);
          return result;
        }
      }
      finally
      {
        if (releaseHandle)
        {
          encoder.DangerousRelease();
        }
      }
    }
  }

  public static int Encode(OpusSafeHandle encoder, ReadOnlySpan<short> input, int inputLength, Span<byte> output, int outputLength)
  {
    if ((uint)inputLength > (uint)input.Length)
    {
      throw new ArgumentOutOfRangeException(nameof(inputLength));
    }
    if ((uint)outputLength > (uint)output.Length)
    {
      throw new ArgumentOutOfRangeException(nameof(outputLength));
    }

    bool releaseHandle = false;
    unsafe
    {
      try
      {
        encoder.DangerousAddRef(ref releaseHandle);
        fixed (short* inputPtr = &MemoryMarshal.GetReference(input))
        fixed (byte* outputPtr = &MemoryMarshal.GetReference(output))
        {
          int result = opus_encode(encoder.DangerousGetHandle(), (nint)inputPtr, inputLength, (nint)outputPtr, outputLength);
          if (result < 0) ThrowOpusError("opus_encode", result);
          return result;
        }
      }
      finally
      {
        if (releaseHandle)
        {
          encoder.DangerousRelease();
        }
      }
    }
  }
}
