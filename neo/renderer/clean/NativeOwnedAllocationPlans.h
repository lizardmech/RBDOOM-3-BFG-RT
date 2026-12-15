// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeImageLeaseAudit.h"
#include "NativeContainerAuditPlans.h"
#include "NativePortal.h"
#include <initializer_list>
namespace renderer_clean::owned_output {
namespace audit=image_lease_audit;
inline uint64_t Sum(std::initializer_list<uint64_t> terms) noexcept {
  uint64_t bytes=0;for(auto n:terms){if(n==audit::UnknownBytes || n>UINT64_MAX-bytes)return audit::UnknownBytes;bytes+=n;}return bytes;
}
template<class T> uint64_t PushGrowthPeak(uint64_t count) noexcept {
  uint64_t cap=0,peak=0;
  while(cap<count) {
    const auto step=cap/2?cap/2:1;
    if(step>UINT64_MAX-cap)return audit::UnknownBytes;
    const auto next=cap+step;
    const auto overlap=Sum({audit::PlanVectorBytes<T>(cap),audit::PlanVectorBytes<T>(next)});
    if(overlap==audit::UnknownBytes)return overlap;
    if(overlap>peak)peak=overlap;cap=next;
  }
  return peak;
}
// Arbitrary inserts/copies can jump directly to a bulk size before geometric
// growth. PushGrowthPeak alone does not bound that history. For final size C,
// before the last growth old<C, and the new capacity is at most the
// greater of C and old+old/2 in the pinned MSVC layout. Include both raw backing
// requests (including each large-allocation alignment allowance).
inline uint64_t Multiply(uint64_t a,uint64_t b) noexcept {
  if(a==audit::UnknownBytes || b==audit::UnknownBytes || (b && a>UINT64_MAX/b))return audit::UnknownBytes;
  return a*b;
}
template<class T> uint64_t VectorRequest(uint64_t count) noexcept {
  return container_audit::NativeRequest(audit::PlanVectorBytes<T>(count));
}
inline uint64_t StringRequest(uint64_t length) noexcept {
  return container_audit::NativeRequest(audit::PlanStringBytes(length));
}
template<class T> uint64_t NativePushGrowthPeak(uint64_t count) noexcept {
  uint64_t cap=0,peak=0;
  while(cap<count) {
    const auto step=cap/2?cap/2:1;
    if(step>UINT64_MAX-cap)return audit::UnknownBytes;
    const auto next=cap+step;
    const auto overlap=Sum({VectorRequest<T>(cap),VectorRequest<T>(next)});
    if(overlap==audit::UnknownBytes)return overlap;
    if(overlap>peak)peak=overlap;cap=next;
  }
  return peak;
}
template<class T> uint64_t BulkGrowthPeak(uint64_t count) noexcept {
  if(!count)return 0;
  if(count==audit::UnknownBytes)return count;
  const auto old=count-1;
  const auto grown=Sum({old,old/2});
  if(grown==audit::UnknownBytes)return grown;
  return Sum({VectorRequest<T>(old),VectorRequest<T>(grown>count?grown:count)});
}
inline uint64_t Geometry(const native_frontend::Geometry &g,bool moved=false) noexcept {
  return Sum({audit::PlanVectorBytes<native_frontend::Vertex>(moved?g.vertices.capacity():g.vertices.size()),
    audit::PlanVectorBytes<uint32_t>(moved?g.indices.capacity():g.indices.size()),
    audit::PlanVectorBytes<native_frontend::Geometry::SkinInfluence>(moved?g.skinInfluences.capacity():g.skinInfluences.size()),
    audit::PlanVectorBytes<native_frontend::Geometry::SurfaceRange>(moved?g.surfaces.capacity():g.surfaces.size()),
    audit::PlanVectorBytes<uint8_t>(moved?g.completedDrawVertexBytes.capacity():g.completedDrawVertexBytes.size())});
}
inline uint64_t Image(const native_frontend::Image &i,bool moved=false) noexcept {
  return Sum({audit::PlanVectorBytes<uint8_t>(moved?i.rgba.capacity():i.rgba.size()),
    audit::PlanVectorBytes<uint8_t>(moved?i.packed.capacity():i.packed.size()),
    audit::PlanVectorBytes<native_frontend::Image::Mip>(moved?i.mips.capacity():i.mips.size()),
    moved?audit::PlanStringCapacityBytes(i.program.capacity()):audit::PlanStringBytes(i.program.size()),
    moved?audit::PlanStringCapacityBytes(i.binaryName.capacity()):audit::PlanStringBytes(i.binaryName.size()),
    moved?audit::PlanStringCapacityBytes(i.resolvedBinaryPath.capacity()):audit::PlanStringBytes(i.resolvedBinaryPath.size())});
}
// Fresh private Image copies remain independent immutable snapshots. Each
// dynamic allocation has its own native padded request; image/control storage
// belongs to the separately observed MakeSharedOwned holder.
inline uint64_t NativeImageCopy(const native_frontend::Image &i) noexcept {
  return Sum({VectorRequest<uint8_t>(i.rgba.size()),VectorRequest<uint8_t>(i.packed.size()),
    VectorRequest<native_frontend::Image::Mip>(i.mips.size()),StringRequest(i.program.size()),
    StringRequest(i.binaryName.size()),StringRequest(i.resolvedBinaryPath.size())});
}
inline uint64_t Material(const native_frontend::Material &m,bool moved=false) noexcept {
  // Frozen registers and declaration strings have independent shared owners.
  if(!m.registers.FrozenWitness().expired())return 0;
  return audit::PlanVectorBytes<float>(moved?m.registers.capacity():m.registers.size());
}
inline uint64_t Product(const native_frontend::Products &p,bool moved=false) noexcept {
  auto bytes=Sum({Geometry(p.geometry,moved),Image(p.image,moved),Material(p.material,moved),
    audit::PlanVectorBytes<native_frontend::SurfaceMaterial>(moved?p.surfaceMaterials.capacity():p.surfaceMaterials.size()),
    audit::PlanVectorBytes<native_frontend::OpaqueSurface>(moved?p.opaqueSurfaces.capacity():p.opaqueSurfaces.size())});
  for(const auto &s:p.surfaceMaterials)bytes=Sum({bytes,Material(s.material,moved)});
  return bytes;
}
inline std::shared_ptr<native_frontend::Products> CloneProduct(const native_frontend::Products &source) {
  if(!audit::OwnedTrackingActive())return std::make_shared<native_frontend::Products>(source);
  return audit::MakeSharedOwned<native_frontend::Products>(Product(source),source);
}
inline uint64_t Portal(const NativePortalDomain &p) noexcept {
  return Sum({audit::PlanVectorBytes<int32_t>(p.seeds.size()),audit::PlanVectorBytes<int32_t>(p.depthByArea.size())});
}
inline std::shared_ptr<const NativePortalDomain> ClonePortal(const NativePortalDomain &source) {
  if(!audit::OwnedTrackingActive())return std::make_shared<const NativePortalDomain>(source);
  return audit::MakeSharedOwned<const NativePortalDomain>(Portal(source),source);
}
// Detached diagnostic paths deliberately replace frozen registers with local
// vectors. Reserve that later replacement before their initial Product copy;
// keep the original representation and its possible old/new overlap.
inline std::shared_ptr<native_frontend::Products> CloneDetachedProduct(const native_frontend::Products &source,bool topMaterial) {
  if(!audit::OwnedTrackingActive())return std::make_shared<native_frontend::Products>(source);
  auto bound=Product(source);
  if(topMaterial)bound=Sum({bound,audit::PlanVectorBytes<float>(source.material.registers.size())});
  for(const auto &s:source.surfaceMaterials)bound=Sum({bound,audit::PlanVectorBytes<float>(s.material.registers.size())});
  return audit::MakeSharedOwned<native_frontend::Products>(bound,source);
}
inline native_frontend::MaterialDeclaration CopyDeclaration(const native_frontend::MaterialDeclaration &source) {
  if(!audit::OwnedTrackingActive()){auto result=source;result=std::string(source.Value());return result;}
  return native_frontend::MaterialDeclaration::FromOwned(audit::MakeSharedOwned<const std::string>(audit::PlanStringBytes(source.size()),source.Value()));
}
inline uint64_t MovedBody(const std::vector<float> &v) noexcept {return audit::PlanVectorBytes<float>(v.capacity());}
inline uint64_t MovedBody(const std::string &s) noexcept {return audit::PlanStringCapacityBytes(s.capacity());}
inline uint64_t MovedBody(const native_frontend::Geometry &g) noexcept {return Geometry(g,true);}
inline uint64_t MovedBody(const native_frontend::Image &i) noexcept {return Image(i,true);}
inline uint64_t MovedBody(const native_frontend::Products &p) noexcept {return Product(p,true);}
inline uint64_t MovedBody(const NativeSkyStage &) noexcept {return 0;}
inline uint64_t MovedBody(const NativeSkyImage &) noexcept {return 0;}
}
