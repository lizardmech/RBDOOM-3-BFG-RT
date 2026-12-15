// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../../idlib/geometry/DrawVert.h"
namespace renderer_clean::retained_detail {
// Pure call-local value reuse only. The caller supplies its existing executing-
// thread compatibility decision; this stores nothing and grants no source proof.
inline idVec3 RetainedBitangent(const idDrawVert &vertex,const idVec3 &normal,
    const idVec3 &tangent,bool compatible) {
  if(!compatible)return vertex.GetBiTangent();
  idVec3 bitangent;bitangent.Cross(normal,tangent);
  bitangent*=vertex.GetBiTangentSign();return bitangent;
}
} // namespace renderer_clean::retained_detail
