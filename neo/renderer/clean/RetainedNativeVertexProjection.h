// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeOwnedProducts.h"
#include "RetainedBitangentReuse.h"
#include "RetainedNativeHalfConversion.h"
namespace renderer_clean::retained_detail {
// Value projection only. This grants no source/lifetime or current-byte proof.
// The caller supplies the existing executing-thread per-surface FP decision.
ID_FORCE_INLINE native_frontend::Vertex ProjectRetainedNativeVertex(const idDrawVert &v,bool nativeHalf) {
  native_frontend::Vertex copy{};
  const idVec3 position=v.xyz,normal=v.GetNormal(),tangent=v.GetTangent();
  const idVec3 vectors[]={position,normal,tangent,RetainedBitangent(v,normal,tangent,nativeHalf)};
  float *fields[]={copy.position,copy.normal,copy.tangent,copy.bitangent};
  for(unsigned field=0;field<4;++field)for(unsigned c=0;c<3;++c)fields[field][c]=vectors[field][c];
  const auto uv=nativeHalf?NativeHalfConversion::TexCoord(v):v.GetTexCoord();copy.uv[0]=uv.x;copy.uv[1]=uv.y;copy.sign=v.GetBiTangentSign();
  return copy;
}
ID_FORCE_INLINE native_frontend::Geometry::SkinInfluence ProjectRetainedNativeInfluence(const idDrawVert &v) {
  native_frontend::Geometry::SkinInfluence influence{};
  for(unsigned k=0;k<4;++k){influence.joints[k]=v.color[k];influence.weights[k]=v.color2[k]/255.f;}
  return influence;
}
} // namespace renderer_clean::retained_detail
