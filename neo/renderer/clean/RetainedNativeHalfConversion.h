// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../../idlib/geometry/DrawVert.h"
#include <cstdint>
#include <cstring>
#include <limits>
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
#include <xmmintrin.h>
#include <intrin.h>
#endif
namespace renderer_clean::retained_detail {
// Integer value mapping for native 16-bit UVs, used only by the proven
// context policy below. The raw mapping is not a universal replacement for
// CRT F16toF32, nor an admission, ownership or source-freshness proof.
class NativeHalfConversion final {
public:
  static constexpr bool Binary32() noexcept {
    return sizeof(float)==4 && std::numeric_limits<float>::is_iec559 &&
        std::numeric_limits<float>::radix==2 && std::numeric_limits<float>::digits==24 &&
        std::numeric_limits<float>::max_exponent==128;
  }
  static constexpr bool SupportedTarget() noexcept {
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    return Binary32();
#else
    return false;
#endif
  }
  // V1 proved that the CRT path rounds differently outside nearest and sets
  // precision when clear. Accept only the independently tested sticky/context
  // subset; never manufacture flags or errno to conceal a conversion change.
  static bool AllowsState(uint32_t mxcsr,uint16_t x87Control,uint16_t x87Status) noexcept {
    return SupportedTarget() && (mxcsr&0xffff0000u)==0 && (mxcsr&0x6000u)==0 &&
        (mxcsr&0x1f80u)==0x1f80u && (mxcsr&0x20u)!=0 && x87Control==0x027fu && x87Status==0;
  }
  // Query once per validated surface, after native accessors and shape/range
  // checks. FXSAVE observes only; no control, status, errno or live register
  // state is written/restored in production.
  static bool SupportedContext() noexcept {
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    const auto mxcsr=_mm_getcsr();
    if(!SupportedTarget() || (mxcsr&0xffff0000u) || (mxcsr&0x6000u) ||
        (mxcsr&0x1f80u)!=0x1f80u || !(mxcsr&0x20u))return false;
    alignas(16) unsigned char state[512];_fxsave64(state);
    uint16_t control=0,status=0;std::memcpy(&control,state,sizeof(control));std::memcpy(&status,state+2,sizeof(status));
    return AllowsState(mxcsr,control,status);
#else
    return false;
#endif
  }
  static uint32_t Bits(halfFloat_t half) noexcept {
    const uint32_t sign=(uint32_t(half)&0x8000u)<<16;
    const uint32_t exponent=(uint32_t(half)>>10)&31u,mantissa=uint32_t(half)&1023u;
    if(exponent && exponent!=31u)return sign|((exponent+112u)<<23)|(mantissa<<13);
    if(!mantissa)return sign; // Native signedzero for e0 AND e31.
    uint32_t leading=0;for(uint32_t remaining=mantissa;remaining>1;remaining>>=1)++leading;
    // m*2^-24: its leading bit is ordinary float32 exponent leading+103.
    return sign|((leading+103u)<<23)|((mantissa-(1u<<leading))<<(23-leading));
  }
  // Ungated primitive: production callers must first prove SupportedContext.
  // The untimed probe intentionally also exercises rejected raw contexts.
  static float Value(halfFloat_t half) noexcept {
    if constexpr(Binary32()) {
      const auto bits=Bits(half);float value;std::memcpy(&value,&bits,sizeof(bits));return value;
    } else return F16toF32(half);
  }
  static idVec2 TexCoord(const idDrawVert &v) noexcept {return idVec2(Value(v.st[0]),Value(v.st[1]));}
};
} // namespace renderer_clean::retained_detail
