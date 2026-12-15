// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <vector>

namespace renderer_clean {

// CandidatePolicy.triangleClass bits 24..26 on opaque skin only. One bit
// per indexed corner. No coordinate welding, even across coincident seams.
inline std::vector<uint32_t> SkinnedFanMasks(const std::vector<uint32_t>& indices,
                                             uint32_t first, uint32_t count) {
  constexpr uint32_t none = UINT32_MAX;
  constexpr unsigned limit = 16; // Refuse pathological valence, bound cold validation.
  std::vector<uint32_t> masks(indices.size()/3);
  std::vector<uint32_t> head(count,none), next(indices.size());
  if (indices.size()%3 || indices.size()>=none) return masks;
  for (uint32_t i=0; i<indices.size(); ++i) {
    const uint32_t v=indices[i]-first;
    if (v>=count) return masks;
    next[i]=head[v];
    head[v]=i;
  }
  for (uint32_t v=0; v<count; ++v) {
    // The directed link around this vertex must be a single simple cycle.
    // Open boundaries, bow ties, duplicate faces and wrong winding fail closed.
    uint32_t from[limit], to[limit];
    unsigned n=0;
    bool valid=true;
    for (uint32_t i=head[v]; i!=none; i=next[i]) {
      if (n==limit) { valid=false; break; }
      const uint32_t t=i-i%3;
      from[n]=indices[t+(i+1)%3];
      to[n]=indices[t+(i+2)%3];
      if (from[n]==to[n] || from[n]==first+v || to[n]==first+v) valid=false;
      for (unsigned k=0; k<n; ++k)
        if (from[k]==from[n] || to[k]==to[n]) valid=false;
      ++n;
    }
    if (!valid || n<3) continue;
    uint32_t cursor=to[0];
    unsigned visited=1;
    while (cursor!=from[0] && visited<n) {
      unsigned k=1;
      while (k<n && from[k]!=cursor) ++k;
      if (k==n) break;
      cursor=to[k];
      ++visited;
    }
    if (cursor!=from[0] || visited!=n) continue;
    for (uint32_t i=head[v]; i!=none; i=next[i])
      masks[i/3] |= 1u << (24u+i%3u);
  }
  return masks;
}

} // namespace renderer_clean
