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
using System.Runtime.Intrinsics;
using System.Runtime.Intrinsics.X86;

namespace Audio;

/// <summary>
/// Allocation-free SIMD audio mixing kernels (AVX-512 / AVX2+FMA / SSE+NEON / scalar fallback).
/// Optimized for 480-sample frames (exact multiple of 16, 8, and 4 floats).
/// </summary>
internal static class AudioMixer
{
  /// <summary>
  /// dst[i] = src[i] * volume, zero-filling any remaining tail of dst if src is shorter.
  /// </summary>
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  public static void CopyScaled(Span<float> dst, ReadOnlySpan<float> src, float volume)
  {
    int len = Math.Min(dst.Length, src.Length);
    if (volume == 1.0f)
    {
      src.Slice(0, len).CopyTo(dst);
    }
    else if (volume == 0.0f)
    {
      dst.Clear();
      return;
    }
    else
    {
      CopyScaledCore(
        ref MemoryMarshal.GetReference(dst),
        ref MemoryMarshal.GetReference(src),
        len,
        volume);
    }

    if (len < dst.Length)
    {
      dst.Slice(len).Clear();
    }
  }

  /// <summary>
  /// Fused 2-channel mix in a single memory pass: dst[i] = s1[i] * v1 + s2[i] * v2.
  /// </summary>
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  public static void MixTwoScaled(
    Span<float> dst,
    ReadOnlySpan<float> s1, float v1,
    ReadOnlySpan<float> s2, float v2)
  {
    int len = dst.Length;
    if (s1.Length < len || s2.Length < len)
    {
      CopyScaled(dst, s1, v1);
      MixAdd(dst, s2, v2);
      return;
    }

    ref float pDst = ref MemoryMarshal.GetReference(dst);
    ref float pS1 = ref MemoryMarshal.GetReference(s1);
    ref float pS2 = ref MemoryMarshal.GetReference(s2);

    if (v1 == 1.0f && v2 == 1.0f)
    {
      AddTwoCore(ref pDst, ref pS1, ref pS2, len);
    }
    else
    {
      MixTwoScaledCore(ref pDst, ref pS1, v1, ref pS2, v2, len);
    }
  }

  /// <summary>
  /// Accumulates: dst[i] += src[i] * volume.
  /// </summary>
  [MethodImpl(MethodImplOptions.AggressiveInlining)]
  public static void MixAdd(Span<float> dst, ReadOnlySpan<float> src, float volume)
  {
    if (volume == 0.0f) return;
    int len = Math.Min(dst.Length, src.Length);
    if (len <= 0) return;

    ref float pDst = ref MemoryMarshal.GetReference(dst);
    ref float pSrc = ref MemoryMarshal.GetReference(src);

    if (volume == 1.0f)
    {
      AddInPlaceCore(ref pDst, ref pSrc, len);
    }
    else
    {
      MixAddScaledCore(ref pDst, ref pSrc, len, volume);
    }
  }

  private static void CopyScaledCore(ref float dst, ref float src, int len, float volume)
  {
    nuint i = 0;
    nuint n = (nuint)len;

    if (Vector512.IsHardwareAccelerated)
    {
      var vVol = Vector512.Create(volume);
      while (i + 32 <= n)
      {
        var a0 = Vector512.LoadUnsafe(ref src, i);
        var a1 = Vector512.LoadUnsafe(ref src, i + 16);
        (a0 * vVol).StoreUnsafe(ref dst, i);
        (a1 * vVol).StoreUnsafe(ref dst, i + 16);
        i += 32;
      }
      while (i + 16 <= n)
      {
        (Vector512.LoadUnsafe(ref src, i) * vVol).StoreUnsafe(ref dst, i);
        i += 16;
      }
    }
    else if (Vector256.IsHardwareAccelerated)
    {
      var vVol = Vector256.Create(volume);
      while (i + 32 <= n)
      {
        var a0 = Vector256.LoadUnsafe(ref src, i);
        var a1 = Vector256.LoadUnsafe(ref src, i + 8);
        var a2 = Vector256.LoadUnsafe(ref src, i + 16);
        var a3 = Vector256.LoadUnsafe(ref src, i + 24);
        (a0 * vVol).StoreUnsafe(ref dst, i);
        (a1 * vVol).StoreUnsafe(ref dst, i + 8);
        (a2 * vVol).StoreUnsafe(ref dst, i + 16);
        (a3 * vVol).StoreUnsafe(ref dst, i + 24);
        i += 32;
      }
      while (i + 8 <= n)
      {
        (Vector256.LoadUnsafe(ref src, i) * vVol).StoreUnsafe(ref dst, i);
        i += 8;
      }
    }
    else if (Vector128.IsHardwareAccelerated)
    {
      var vVol = Vector128.Create(volume);
      while (i + 16 <= n)
      {
        (Vector128.LoadUnsafe(ref src, i) * vVol).StoreUnsafe(ref dst, i);
        (Vector128.LoadUnsafe(ref src, i + 4) * vVol).StoreUnsafe(ref dst, i + 4);
        (Vector128.LoadUnsafe(ref src, i + 8) * vVol).StoreUnsafe(ref dst, i + 8);
        (Vector128.LoadUnsafe(ref src, i + 12) * vVol).StoreUnsafe(ref dst, i + 12);
        i += 16;
      }
      while (i + 4 <= n)
      {
        (Vector128.LoadUnsafe(ref src, i) * vVol).StoreUnsafe(ref dst, i);
        i += 4;
      }
    }

    while (i < n)
    {
      Unsafe.Add(ref dst, i) = Unsafe.Add(ref src, i) * volume;
      i++;
    }
  }

  private static void AddTwoCore(ref float dst, ref float s1, ref float s2, int len)
  {
    nuint i = 0;
    nuint n = (nuint)len;

    if (Vector512.IsHardwareAccelerated)
    {
      while (i + 32 <= n)
      {
        (Vector512.LoadUnsafe(ref s1, i) + Vector512.LoadUnsafe(ref s2, i)).StoreUnsafe(ref dst, i);
        (Vector512.LoadUnsafe(ref s1, i + 16) + Vector512.LoadUnsafe(ref s2, i + 16)).StoreUnsafe(ref dst, i + 16);
        i += 32;
      }
      while (i + 16 <= n)
      {
        (Vector512.LoadUnsafe(ref s1, i) + Vector512.LoadUnsafe(ref s2, i)).StoreUnsafe(ref dst, i);
        i += 16;
      }
    }
    else if (Vector256.IsHardwareAccelerated)
    {
      while (i + 32 <= n)
      {
        (Vector256.LoadUnsafe(ref s1, i) + Vector256.LoadUnsafe(ref s2, i)).StoreUnsafe(ref dst, i);
        (Vector256.LoadUnsafe(ref s1, i + 8) + Vector256.LoadUnsafe(ref s2, i + 8)).StoreUnsafe(ref dst, i + 8);
        (Vector256.LoadUnsafe(ref s1, i + 16) + Vector256.LoadUnsafe(ref s2, i + 16)).StoreUnsafe(ref dst, i + 16);
        (Vector256.LoadUnsafe(ref s1, i + 24) + Vector256.LoadUnsafe(ref s2, i + 24)).StoreUnsafe(ref dst, i + 24);
        i += 32;
      }
      while (i + 8 <= n)
      {
        (Vector256.LoadUnsafe(ref s1, i) + Vector256.LoadUnsafe(ref s2, i)).StoreUnsafe(ref dst, i);
        i += 8;
      }
    }
    else if (Vector128.IsHardwareAccelerated)
    {
      while (i + 4 <= n)
      {
        (Vector128.LoadUnsafe(ref s1, i) + Vector128.LoadUnsafe(ref s2, i)).StoreUnsafe(ref dst, i);
        i += 4;
      }
    }

    while (i < n)
    {
      Unsafe.Add(ref dst, i) = Unsafe.Add(ref s1, i) + Unsafe.Add(ref s2, i);
      i++;
    }
  }

  private static void MixTwoScaledCore(ref float dst, ref float s1, float v1, ref float s2, float v2, int len)
  {
    nuint i = 0;
    nuint n = (nuint)len;

    if (Vector512.IsHardwareAccelerated)
    {
      var vv1 = Vector512.Create(v1);
      var vv2 = Vector512.Create(v2);
      while (i + 64 <= n)
      {
        Vector512.FusedMultiplyAdd(Vector512.LoadUnsafe(ref s2, i), vv2, Vector512.LoadUnsafe(ref s1, i) * vv1).StoreUnsafe(ref dst, i);
        Vector512.FusedMultiplyAdd(Vector512.LoadUnsafe(ref s2, i + 16), vv2, Vector512.LoadUnsafe(ref s1, i + 16) * vv1).StoreUnsafe(ref dst, i + 16);
        Vector512.FusedMultiplyAdd(Vector512.LoadUnsafe(ref s2, i + 32), vv2, Vector512.LoadUnsafe(ref s1, i + 32) * vv1).StoreUnsafe(ref dst, i + 32);
        Vector512.FusedMultiplyAdd(Vector512.LoadUnsafe(ref s2, i + 48), vv2, Vector512.LoadUnsafe(ref s1, i + 48) * vv1).StoreUnsafe(ref dst, i + 48);
        i += 64;
      }
      while (i + 16 <= n)
      {
        Vector512.FusedMultiplyAdd(Vector512.LoadUnsafe(ref s2, i), vv2, Vector512.LoadUnsafe(ref s1, i) * vv1).StoreUnsafe(ref dst, i);
        i += 16;
      }
    }
    else if (Vector256.IsHardwareAccelerated)
    {
      var vv1 = Vector256.Create(v1);
      var vv2 = Vector256.Create(v2);
      if (Fma.IsSupported)
      {
        while (i + 32 <= n)
        {
          Fma.MultiplyAdd(Vector256.LoadUnsafe(ref s2, i), vv2, Vector256.LoadUnsafe(ref s1, i) * vv1).StoreUnsafe(ref dst, i);
          Fma.MultiplyAdd(Vector256.LoadUnsafe(ref s2, i + 8), vv2, Vector256.LoadUnsafe(ref s1, i + 8) * vv1).StoreUnsafe(ref dst, i + 8);
          Fma.MultiplyAdd(Vector256.LoadUnsafe(ref s2, i + 16), vv2, Vector256.LoadUnsafe(ref s1, i + 16) * vv1).StoreUnsafe(ref dst, i + 16);
          Fma.MultiplyAdd(Vector256.LoadUnsafe(ref s2, i + 24), vv2, Vector256.LoadUnsafe(ref s1, i + 24) * vv1).StoreUnsafe(ref dst, i + 24);
          i += 32;
        }
        while (i + 8 <= n)
        {
          Fma.MultiplyAdd(Vector256.LoadUnsafe(ref s2, i), vv2, Vector256.LoadUnsafe(ref s1, i) * vv1).StoreUnsafe(ref dst, i);
          i += 8;
        }
      }
      else
      {
        while (i + 8 <= n)
        {
          (Vector256.LoadUnsafe(ref s1, i) * vv1 + Vector256.LoadUnsafe(ref s2, i) * vv2).StoreUnsafe(ref dst, i);
          i += 8;
        }
      }
    }
    else if (Vector128.IsHardwareAccelerated)
    {
      var vv1 = Vector128.Create(v1);
      var vv2 = Vector128.Create(v2);
      while (i + 4 <= n)
      {
        Vector128.FusedMultiplyAdd(Vector128.LoadUnsafe(ref s2, i), vv2, Vector128.LoadUnsafe(ref s1, i) * vv1).StoreUnsafe(ref dst, i);
        i += 4;
      }
    }

    while (i < n)
    {
      Unsafe.Add(ref dst, i) = Unsafe.Add(ref s1, i) * v1 + Unsafe.Add(ref s2, i) * v2;
      i++;
    }
  }

  private static void AddInPlaceCore(ref float dst, ref float src, int len)
  {
    nuint i = 0;
    nuint n = (nuint)len;

    if (Vector512.IsHardwareAccelerated)
    {
      while (i + 32 <= n)
      {
        (Vector512.LoadUnsafe(ref dst, i) + Vector512.LoadUnsafe(ref src, i)).StoreUnsafe(ref dst, i);
        (Vector512.LoadUnsafe(ref dst, i + 16) + Vector512.LoadUnsafe(ref src, i + 16)).StoreUnsafe(ref dst, i + 16);
        i += 32;
      }
      while (i + 16 <= n)
      {
        (Vector512.LoadUnsafe(ref dst, i) + Vector512.LoadUnsafe(ref src, i)).StoreUnsafe(ref dst, i);
        i += 16;
      }
    }
    else if (Vector256.IsHardwareAccelerated)
    {
      while (i + 32 <= n)
      {
        (Vector256.LoadUnsafe(ref dst, i) + Vector256.LoadUnsafe(ref src, i)).StoreUnsafe(ref dst, i);
        (Vector256.LoadUnsafe(ref dst, i + 8) + Vector256.LoadUnsafe(ref src, i + 8)).StoreUnsafe(ref dst, i + 8);
        (Vector256.LoadUnsafe(ref dst, i + 16) + Vector256.LoadUnsafe(ref src, i + 16)).StoreUnsafe(ref dst, i + 16);
        (Vector256.LoadUnsafe(ref dst, i + 24) + Vector256.LoadUnsafe(ref src, i + 24)).StoreUnsafe(ref dst, i + 24);
        i += 32;
      }
      while (i + 8 <= n)
      {
        (Vector256.LoadUnsafe(ref dst, i) + Vector256.LoadUnsafe(ref src, i)).StoreUnsafe(ref dst, i);
        i += 8;
      }
    }
    else if (Vector128.IsHardwareAccelerated)
    {
      while (i + 4 <= n)
      {
        (Vector128.LoadUnsafe(ref dst, i) + Vector128.LoadUnsafe(ref src, i)).StoreUnsafe(ref dst, i);
        i += 4;
      }
    }

    while (i < n)
    {
      Unsafe.Add(ref dst, i) += Unsafe.Add(ref src, i);
      i++;
    }
  }

  private static void MixAddScaledCore(ref float dst, ref float src, int len, float volume)
  {
    nuint i = 0;
    nuint n = (nuint)len;

    if (Vector512.IsHardwareAccelerated)
    {
      var vVol = Vector512.Create(volume);
      while (i + 64 <= n)
      {
        Vector512.FusedMultiplyAdd(Vector512.LoadUnsafe(ref src, i), vVol, Vector512.LoadUnsafe(ref dst, i)).StoreUnsafe(ref dst, i);
        Vector512.FusedMultiplyAdd(Vector512.LoadUnsafe(ref src, i + 16), vVol, Vector512.LoadUnsafe(ref dst, i + 16)).StoreUnsafe(ref dst, i + 16);
        Vector512.FusedMultiplyAdd(Vector512.LoadUnsafe(ref src, i + 32), vVol, Vector512.LoadUnsafe(ref dst, i + 32)).StoreUnsafe(ref dst, i + 32);
        Vector512.FusedMultiplyAdd(Vector512.LoadUnsafe(ref src, i + 48), vVol, Vector512.LoadUnsafe(ref dst, i + 48)).StoreUnsafe(ref dst, i + 48);
        i += 64;
      }
      while (i + 16 <= n)
      {
        Vector512.FusedMultiplyAdd(Vector512.LoadUnsafe(ref src, i), vVol, Vector512.LoadUnsafe(ref dst, i)).StoreUnsafe(ref dst, i);
        i += 16;
      }
    }
    else if (Vector256.IsHardwareAccelerated)
    {
      var vVol = Vector256.Create(volume);
      if (Fma.IsSupported)
      {
        while (i + 32 <= n)
        {
          Fma.MultiplyAdd(Vector256.LoadUnsafe(ref src, i), vVol, Vector256.LoadUnsafe(ref dst, i)).StoreUnsafe(ref dst, i);
          Fma.MultiplyAdd(Vector256.LoadUnsafe(ref src, i + 8), vVol, Vector256.LoadUnsafe(ref dst, i + 8)).StoreUnsafe(ref dst, i + 8);
          Fma.MultiplyAdd(Vector256.LoadUnsafe(ref src, i + 16), vVol, Vector256.LoadUnsafe(ref dst, i + 16)).StoreUnsafe(ref dst, i + 16);
          Fma.MultiplyAdd(Vector256.LoadUnsafe(ref src, i + 24), vVol, Vector256.LoadUnsafe(ref dst, i + 24)).StoreUnsafe(ref dst, i + 24);
          i += 32;
        }
        while (i + 8 <= n)
        {
          Fma.MultiplyAdd(Vector256.LoadUnsafe(ref src, i), vVol, Vector256.LoadUnsafe(ref dst, i)).StoreUnsafe(ref dst, i);
          i += 8;
        }
      }
      else
      {
        while (i + 8 <= n)
        {
          (Vector256.LoadUnsafe(ref dst, i) + Vector256.LoadUnsafe(ref src, i) * vVol).StoreUnsafe(ref dst, i);
          i += 8;
        }
      }
    }
    else if (Vector128.IsHardwareAccelerated)
    {
      var vVol = Vector128.Create(volume);
      while (i + 4 <= n)
      {
        Vector128.FusedMultiplyAdd(Vector128.LoadUnsafe(ref src, i), vVol, Vector128.LoadUnsafe(ref dst, i)).StoreUnsafe(ref dst, i);
        i += 4;
      }
    }

    while (i < n)
    {
      Unsafe.Add(ref dst, i) += Unsafe.Add(ref src, i) * volume;
      i++;
    }
  }
}
