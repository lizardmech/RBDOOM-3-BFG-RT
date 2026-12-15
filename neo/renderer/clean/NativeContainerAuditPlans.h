// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeImageLeaseAudit.h"
#include <limits>
#include <map>
#include <unordered_map>
namespace renderer_clean::container_audit {
namespace audit=image_lease_audit;
// Engine translation units route ordinary new through Mem_Alloc16. Include
// its padding; this is a request bound, never allocator/runtime metadata or RSS.
inline uint64_t NativeRequest(uint64_t bytes) noexcept {
  if(bytes>UINT64_MAX-15)return audit::UnknownBytes;
  return (bytes+15)&~uint64_t(15);
}
inline uint64_t Add(uint64_t a,uint64_t b) noexcept {
  return a==audit::UnknownBytes || b==audit::UnknownBytes || b>UINT64_MAX-a?audit::UnknownBytes:a+b;
}
inline uint64_t Nodes(uint64_t count,uint64_t width) noexcept {
  width=NativeRequest(width);
  return !width || count>UINT64_MAX/width?audit::UnknownBytes:count*width;
}
template<class T> uint64_t Array(uint64_t count) noexcept {
#if defined(_MSC_VER) && _MSC_VER==1944 && defined(_M_X64) && defined(_MSVC_LANG) && _MSVC_LANG==201703L && !defined(_DEBUG)
  // Pinned native new[]: allow the nontrivial-destructor size cookie even for
  // empty arrays. This is not vector backing and has no STL large-buffer pad.
  if(alignof(T)>16 || count>(uint64_t(PTRDIFF_MAX)-16)/sizeof(T))return audit::UnknownBytes;
  return NativeRequest(count*sizeof(T)+16);
#else
  (void)count;return audit::UnknownBytes;
#endif
}
template<class Map> uint64_t Tree(uint64_t count) noexcept {
#if defined(_MSC_VER) && _MSC_VER==1944 && defined(_MSVC_STL_VERSION) && _MSVC_STL_VERSION==143 && defined(_MSVC_STL_UPDATE) && _MSVC_STL_UPDATE==202503L && defined(_M_X64) && defined(_MSVC_LANG) && _MSVC_LANG==201703L && !defined(_DEBUG) && defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL==0
  // One sentinel plus at most one node per input; names/register backing have
  // their own escaping owner receipts and are deliberately excluded here.
  using Node=std::_Tree_node<typename Map::value_type,void*>;
  return count==UINT64_MAX?audit::UnknownBytes:Nodes(count+1,audit::PlanVectorBytes<Node>(1));
#else
  (void)count;return audit::UnknownBytes;
#endif
}
template<class Map> uint64_t Hash(uint64_t count) noexcept {
#if defined(_MSC_VER) && _MSC_VER==1944 && defined(_MSVC_STL_VERSION) && _MSVC_STL_VERSION==143 && defined(_MSVC_STL_UPDATE) && _MSVC_STL_UPDATE==202503L && defined(_M_X64) && defined(_MSVC_LANG) && _MSVC_LANG==201703L && !defined(_DEBUG) && defined(_ITERATOR_DEBUG_LEVEL) && _ITERATOR_DEBUG_LEVEL==0
  // Fresh default max_load_factor=1, no caller reserve/rehash. xhash grows 8x
  // below 512 buckets and powers of two thereafter. Float ceil is exact for
  // these small counts; larger unreviewed extents grant no advisory credit.
  if(count>(uint64_t(1)<<24))return audit::UnknownBytes;
  uint64_t buckets=8,previous=0;
  while(buckets<count){previous=buckets;buckets*=buckets<512?8:2;}
  using Node=std::_List_node<typename Map::value_type,void*>;
  using Iterator=typename Map::iterator;
  const auto backing=Add(NativeRequest(audit::PlanVectorBytes<Iterator>(buckets*2)),
    NativeRequest(audit::PlanVectorBytes<Iterator>(previous*2)));
  return Add(Nodes(count+1,audit::PlanVectorBytes<Node>(1)),backing);
#else
  (void)count;return audit::UnknownBytes;
#endif
}
}
