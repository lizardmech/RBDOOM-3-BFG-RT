// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../../idlib/geometry/DrawVert.h"
#include <array>
#include <cstdint>
#include <cstddef>

namespace renderer_clean::retained_detail {
// Value conversion only. No source pointer, owner, revision or lifetime proof.
// One instance belongs to one complete geometry validator call. Every vertex
// still reads its full packed key and compares the unchanged owned fields.
class PackedDirectionMemo final {
  struct Entry {
    uint32_t key=UINT32_MAX; // Outside every valid full 24-bit direction key.
    idVec3 value;
  };
  std::array<Entry,64> normals_,tangents_;
  static uint32_t Key(const byte *p) noexcept {
    return uint32_t(p[0]) | (uint32_t(p[1])<<8) | (uint32_t(p[2])<<16);
  }
  static std::size_t Slot(uint32_t key) noexcept {return (key^(key>>8)^(key>>16))&63u;}
public:
  // Optional untimed test observations. Production stores neither statistics
  // nor their address and performs no per-vertex profiling writes.
  struct Stats {uint64_t normalQueries=0,normalHits=0,tangentQueries=0,tangentHits=0;};
  struct Frame {idVec3 normal,tangent,bitangent;float sign;};
  Frame Decode(const idDrawVert &v,Stats *stats=nullptr) {
    Frame out;
    const auto normal=Key(v.normal),tangent=Key(v.tangent);
    auto &n=normals_[Slot(normal)];auto &t=tangents_[Slot(tangent)];
    if(stats)++stats->normalQueries;
    if(n.key==normal) {if(stats)++stats->normalHits;out.normal=n.value;}
    else {out.normal=v.GetNormal();n.value=out.normal;n.key=normal;}
    if(stats)++stats->tangentQueries;
    if(t.key==tangent) {if(stats)++stats->tangentHits;out.tangent=t.value;}
    else {out.tangent=v.GetTangent();t.value=out.tangent;t.key=tangent;}
    // Match idDrawVert::GetBiTangent exactly, including its sign threshold.
    out.bitangent.Cross(out.normal,out.tangent);
    out.sign=v.GetBiTangentSign();out.bitangent*=out.sign;
    return out;
  }
};
static_assert(sizeof(PackedDirectionMemo)==2048,"Two 64-entry packed-direction tables stay within 2KiB");
} // namespace renderer_clean::retained_detail
