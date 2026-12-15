// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace renderer_clean::connected {
// One decision per successfully submitted profiled root. Reasons are
// overlapping per-root observations, not mutually exclusive blame or a trace.
enum class DescriptorEvent : size_t {
  NoCallReuse, CheckedReuse, Rebuilt,
  MissingBinding, SceneOwner, SceneRevision, Response, Coverage, SkyBuffer,
  ImageTable, SkyPresenceOrCubeList, UvMode, UvBuffer, MaterialAppend, ImageAppend,
  EmissionUpdate, SkyPayload, RetiredInvalidated, RetiredResponse, RetiredCoverage,
  RetiredSkyBuffer, RetiredImageTable, RetiredSkyPresenceOrCubeList, Count
};
constexpr size_t DescriptorEventCount=static_cast<size_t>(DescriptorEvent::Count);
using DescriptorEvents=std::array<uint32_t,DescriptorEventCount>;
inline constexpr std::array<const char *,DescriptorEventCount> DescriptorEventNames={
  "no_call_reuse", "checked_reuse", "rebuilt", "missing_binding", "scene_owner",
  "scene_revision", "response", "coverage", "sky_buffer", "image_table", "sky_presence_or_cube_list",
  "uv_mode", "uv_buffer", "material_append", "image_append", "emission_update", "sky_payload",
  "retired_invalidated", "retired_response", "retired_coverage", "retired_sky_buffer", "retired_image_table", "retired_sky_presence_or_cube_list"};
inline void DescriptorMark(DescriptorEvents *events,DescriptorEvent event) {
  if(events)(*events)[static_cast<size_t>(event)]=1;
}
inline bool DescriptorDecisionValid(const DescriptorEvents &events) {
  return events[0]+events[1]+events[2]==1;
}
// Preserve the existing conservative rebind guard exactly. Presence is
// intentionally distinguished from an empty cube list, even when both sample
// the same fallback texture; this is not an effective-texture comparator.
template<typename Sky,typename Equal>
bool DescriptorSkyPresenceOrCubeListChanged(const Sky *a,const Sky *b,Equal equal) {
  if(bool(a)!=bool(b))return true;
  if(!a)return false;
  if(a->cubes.size()!=b->cubes.size())return true;
  for(size_t i=0;i<a->cubes.size();++i)if(!equal(a->cubes[i],b->cubes[i]))return true;
  return false;
}
}
