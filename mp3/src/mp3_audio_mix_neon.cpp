// mp3-nx - the XAudio2 mixer's hottest loop as native NEON code.
//
// Run 27 (stock clocks, CPU 1020 MHz) had the XAudio2 processing thread at ~82 % of a core, more than core 3 can give
// it next to the XMA decoder: the rest ran on the game's cores. Its busiest function, sub_8301B028 (13.5 % of a core),
// mixes one mono voice into a 5.1 bus with a per-channel gain ramp; the generated code runs its VMX128 vectors through
// per-instruction helpers. Here it is the same arithmetic on NEON.
//
// sub_8301B028 (r3 = a job of guest words):
//   +0  the input: n mono floats            +4  the output: n frames of 6 floats (interleaved 5.1)
//   +8  the 6 starting gains                +12 the 6 gain steps per frame (0: no ramp, the gains stay)
//   +20 n                                   +32 non-zero: add to what the output holds, else overwrite it
// Each output channel is input * gain, optionally accumulated into the bus. The native Switch build contracts the
// multiply and accumulation into FMLA. Each frame advances its gains by one float addition. The gains are local.

#include "mp3_pch.h"

#include <rex/cvar.h>

#include <atomic>
#include <cstdint>
#include <cstring>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

REXCVAR_DEFINE_BOOL(mp3_mezcla_neon, true, "MP3",
                    "La mezcla de una voz mono a 5.1 de XAudio2 (sub_8301B028) en NEON en vez del codigo generado");

namespace {

inline float LeerF(const uint8_t* p) {
  uint32_t u;
  std::memcpy(&u, p, 4);
  u = __builtin_bswap32(u);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}

#if defined(__aarch64__)
// Four big-endian guest floats to host order and back.
inline float32x4_t Cargar4(const uint8_t* p) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))); }
inline void Guardar4(uint8_t* p, float32x4_t v) { vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(v))); }
inline float32x2_t Cargar2(const uint8_t* p) { return vreinterpret_f32_u8(vrev32_u8(vld1_u8(p))); }
inline void Guardar2(uint8_t* p, float32x2_t v) { vst1_u8(p, vrev32_u8(vreinterpret_u8_f32(v))); }

// Two interleaved 5.1 frames span three complete NEON vectors.
template <bool ramp>
inline void MixPairs(const uint8_t* input, uint8_t* output, uint32_t frames,
                     float32x4_t g03, float32x2_t g45, float32x4_t d03, float32x2_t d45, bool add) {
  const float32x4_t next03 = ramp ? vaddq_f32(g03, d03) : g03;
  const float32x2_t next45 = ramp ? vadd_f32(g45, d45) : g45;
  // [0..3], [4,5,0',1'], [2'..5']; primes are the next frame's gains.
  float32x4_t a = g03;
  float32x4_t b = vcombine_f32(g45, vget_low_f32(next03));
  float32x4_t c = vcombine_f32(vget_high_f32(next03), next45);
  const float32x4_t db = vcombine_f32(d45, vget_low_f32(d03));
  const float32x4_t dc = vcombine_f32(vget_high_f32(d03), d45);
  for (uint32_t f = 0; f < frames / 2; ++f, input += 8, output += 48) {
    const float32x2_t x = Cargar2(input);
    const float32x4_t both = vcombine_f32(vdup_lane_f32(x, 0), vdup_lane_f32(x, 1));
    float32x4_t left = vmulq_lane_f32(a, x, 0);
    float32x4_t middle = vmulq_f32(b, both);
    float32x4_t right = vmulq_lane_f32(c, x, 1);
    if (add) {
      left = vaddq_f32(left, Cargar4(output));
      middle = vaddq_f32(middle, Cargar4(output + 16));
      right = vaddq_f32(right, Cargar4(output + 32));
    }
    Guardar4(output, left);
    Guardar4(output + 16, middle);
    Guardar4(output + 32, right);
    if constexpr (ramp) {
      // Two successive additions retain the rounding of the single-frame loop.
      a = vaddq_f32(vaddq_f32(a, d03), d03);
      b = vaddq_f32(vaddq_f32(b, db), db);
      c = vaddq_f32(vaddq_f32(c, dc), dc);
    }
  }
}
#endif

}  // namespace

#ifdef MP3_TIENE_mp3_XAudioMixMonoTo6  // codegen/names.toml names it (CMakeLists.txt)
REX_EXTERN(__imp__mp3_XAudioMixMonoTo6);
REX_EXTERN(mp3_XAudioMixMonoTo6) {
#if defined(__aarch64__)
  if (!REXCVAR_GET(mp3_mezcla_neon)) {
    __imp__mp3_XAudioMixMonoTo6(ctx, base);
    return;
  }
  const uint32_t trabajo = ctx.r3.u32;
  const uint32_t input = REX_LOAD_U32(trabajo + 0);
  const uint32_t output = REX_LOAD_U32(trabajo + 4);
  const uint8_t* entrada = base + input;
  uint8_t* salida = base + output;
  const uint32_t ganancias = REX_LOAD_U32(trabajo + 8);
  const uint32_t pasos = REX_LOAD_U32(trabajo + 12);
  const uint32_t n = REX_LOAD_U32(trabajo + 20);
  const bool sumar = REX_LOAD_U32(trabajo + 32) != 0;

  float32x4_t g03 = Cargar4(base + ganancias);
  float32x2_t g45 = Cargar2(base + ganancias + 16);
  float32x4_t d03 = vdupq_n_f32(0.0f);
  float32x2_t d45 = vdup_n_f32(0.0f);
  if (pasos) {
    d03 = Cargar4(base + pasos);
    d45 = Cargar2(base + pasos + 16);
  }
  // Distinct guest memory views can alias (e.g. the A/C/E physical windows). All view boundaries are
  // 16 MiB aligned. Two disjoint ranges wholly in the same 16 MiB region have separate backing bytes.
  const uint64_t input_end = input + uint64_t(n) * 4, output_end = output + uint64_t(n) * 24;
  const uint64_t region_end = uint64_t(input | 0x00ffffffu) + 1;
  if (n >= 2 && (n & 1) == 0 && (input >> 24) == (output >> 24) &&
      input_end <= region_end && output_end <= region_end && (input_end <= output || output_end <= input)) {
    // Preserve the original FP operand order for exceptional gain inputs (including NaN payload selection).
    const float32x4_t tail = vcombine_f32(g45, d45);
    const uint32x4_t largest = vmaxq_u32(vreinterpretq_u32_f32(vabsq_f32(g03)), vreinterpretq_u32_f32(vabsq_f32(d03)));
    if (vmaxvq_u32(vmaxq_u32(largest, vreinterpretq_u32_f32(vabsq_f32(tail)))) < 0x7f800000u) {
      // A gain that stays bit-identical after one step will stay so for the whole block. Compare bits
      // because -0 + 0 can change sign and FZ can flush a subnormal gain on the first step.
      const uint32x4_t same03 = vceqq_u32(vreinterpretq_u32_f32(g03), vreinterpretq_u32_f32(vaddq_f32(g03, d03)));
      const uint32x2_t same45 = vceq_u32(vreinterpret_u32_f32(g45), vreinterpret_u32_f32(vadd_f32(g45, d45)));
      if (vminvq_u32(same03) && vminv_u32(same45)) {
        MixPairs<false>(entrada, salida, n, g03, g45, d03, d45, sumar);
      } else {
        MixPairs<true>(entrada, salida, n, g03, g45, d03, d45, sumar);
      }
      return;
    }
  }
  for (uint32_t f = 0; f < n; ++f) {
    const float x = LeerF(entrada + f * 4);
    uint8_t* o = salida + f * 24;
    float32x4_t r03 = vmulq_n_f32(g03, x);
    float32x2_t r45 = vmul_n_f32(g45, x);
    if (sumar) {
      r03 = vaddq_f32(r03, Cargar4(o));
      r45 = vadd_f32(r45, Cargar2(o + 16));
    }
    Guardar4(o, r03);
    Guardar2(o + 16, r45);
    g03 = vaddq_f32(g03, d03);
    g45 = vadd_f32(g45, d45);
  }
  // The guest leaves r3 pointing into its own stack frame; nobody reads it back (the callers reload it).
#else
  __imp__mp3_XAudioMixMonoTo6(ctx, base);
#endif
}
#endif  // MP3_TIENE_mp3_XAudioMixMonoTo6
