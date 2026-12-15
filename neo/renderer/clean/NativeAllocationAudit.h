// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
namespace renderer_clean {
// Caller-owned, fixed storage. These named-site observations grant no credit,
// change no reservation/admission result and are not a complete heap/RSS trace.
enum class NativeAllocationSite : uint8_t {
  CopyPlan,RootConstructed,ProductConstructed,CopyComplete,RegistersConstructed,
  DeclarationConstructed,GeometryConstructed,PackagedPlan,PackagedObserved,RawProgramUnproved,
  IntrinsicOutputPlan,RawOutputCopyPlan,RawOutputCopyObserved,CopyScratchPlan
};
struct NativeAllocationEvent {
  NativeAllocationSite site{};uint64_t root=0,values[8]{};bool complete=false;
};
struct NativeAllocationAudit {
  NativeAllocationEvent *events=nullptr;size_t capacity=0,count=0;uint64_t dropped=0;
  bool overflow=false,arithmeticUnknown=false;
  void Record(NativeAllocationSite site,uint64_t root,uint64_t a=0,uint64_t b=0,
      uint64_t c=0,uint64_t d=0,uint64_t e=0,uint64_t f=0,uint64_t g=0,uint64_t h=0,bool complete=false) noexcept {
    if(count>=capacity || !events){overflow=true;if(dropped!=UINT64_MAX)++dropped;return;}
    events[count++]={site,root,{a,b,c,d,e,f,g,h},complete};
  }
};
inline thread_local NativeAllocationAudit *activeNativeAllocationAudit=nullptr;
class NativeAllocationAuditScope {
  NativeAllocationAudit *previous_;
public:
  explicit NativeAllocationAuditScope(NativeAllocationAudit &sink) noexcept:previous_(activeNativeAllocationAudit){activeNativeAllocationAudit=&sink;}
  ~NativeAllocationAuditScope(){activeNativeAllocationAudit=previous_;}
  NativeAllocationAuditScope(const NativeAllocationAuditScope &)=delete;
  NativeAllocationAuditScope &operator=(const NativeAllocationAuditScope &)=delete;
};
// This is an observation of the pinned MSVC implementation's make_shared
// control/object request, not a portable allocator promise or process peak.
template<class T> constexpr uint64_t NativeSharedRequestBytes() noexcept {
#if defined(_MSC_VER) && defined(_MSVC_STL_VERSION)
  return sizeof(std::_Ref_count_obj2<T>);
#else
  return 0;
#endif
}
inline bool NativeAuditAdd(uint64_t &value,uint64_t n,uint64_t stride=1) noexcept {
  if(stride && n>(UINT64_MAX-value)/stride)return false;value+=n*stride;return true;
}
}
