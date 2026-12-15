// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <memory>
#include <new>
#include <limits>
#include <cerrno>
#include <type_traits>
// Private allocating array-new form. Unlike raw-placement adoption, this is a
// real array new-expression and is retired by the existing ordinary delete[].
// The stack-local tag bounds the ACTUAL compiler request and Native16 rounding.
namespace renderer_clean { namespace retained_detail {
struct StaticVertexAllocation {
  uint64_t allowance=0,requested=0,rounded=0;
  bool refuse=false,attempted=false;
};
}}
inline void *operator new[](size_t bytes,renderer_clean::retained_detail::StaticVertexAllocation &tag) noexcept {
  tag.requested=bytes;
  if(bytes>std::numeric_limits<size_t>::max()-15)return nullptr;
  tag.rounded=(uint64_t(bytes)+15)&~uint64_t(15);
  if(tag.refuse || !bytes || tag.rounded>tag.allowance)return nullptr;
  tag.attempted=true;
  return Mem_Alloc16(bytes,TAG_NEW);
}
inline void operator delete[](void *p,renderer_clean::retained_detail::StaticVertexAllocation &) noexcept {Mem_Free16(p);}
namespace renderer_clean { namespace retained_detail {
inline std::unique_ptr<idDrawVert[]> AllocateOptionalStaticVertices(uint64_t count,StaticVertexAllocation &tag) {
  struct RestoreErrno {int value=errno;~RestoreErrno(){errno=value;}} restoreErrno;
  tag.requested=tag.rounded=0;tag.attempted=false;
  if(!count || count>uint64_t(std::numeric_limits<size_t>::max()/sizeof(idDrawVert)))return {};
  try {return std::unique_ptr<idDrawVert[]>(new(tag) idDrawVert[size_t(count)]);}
  catch(const std::bad_alloc &) {return {};}
}
static_assert(sizeof(idDrawVert)==32 && alignof(idDrawVert)<=16 && std::is_standard_layout<idDrawVert>::value &&
    std::is_trivially_destructible<idDrawVert>::value && offsetof(idDrawVert,xyz)==0 && offsetof(idDrawVert,st)==12 &&
    offsetof(idDrawVert,normal)==16 && offsetof(idDrawVert,tangent)==20 && offsetof(idDrawVert,color)==24 &&
    offsetof(idDrawVert,color2)==28,"Native vertex primitive fields cover exactly32 bytes; no wrapper-copy trait assumed");
static_assert(sizeof(std::unique_ptr<idDrawVert[]>)==sizeof(idDrawVert*),"Optional vertices reuse the existing one-pointer owner");
}}
