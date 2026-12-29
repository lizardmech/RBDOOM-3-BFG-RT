// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "ConnectedStaticGpu.h"
#include "../Framebuffer.h"
#include "PathTracerReconstruction.h"
#include "UnifiedRigidScene.h"
#include "ConnectedFramePreparation.h"
#include "WarmTiming127.h"
// Reuse the validated clean NVRHI consumer. Borrow() never creates or tears
// down the engine's Vulkan/NVRHI device. No offline initializer is called.
#include "StaticWorldGpu.h"
#include "ConnectedMaterialUv.h"
#include "ConnectedAppendBinding.h"
#include "ConnectedMd5Gpu.h"
#include "UnifiedSkinnedGpu.h"
#include "NativeSkyGpu.h"
#include "NativeWorldAdmission.h"
#include <chrono>
#include <exception>
#include <cfenv>
#include <cerrno>
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
#include <intrin.h>
#endif
#ifdef _WIN32
#include <psapi.h>
#endif
#include <type_traits>
#include "TransientCards.h"
namespace renderer_clean::connected {
static idCVar r_PTreflectionquality("r_PTreflectionquality", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL | CVAR_NOCHEAT,
    "PT opaque reflections: 0 simplified GGX, 1 full mirrors and extended glossy bounces");

namespace private_detail {
// The alias owns either the public root or the entire opaque private frame.
// The overlay pointer is never a stack view and cannot outlive that owner.
struct GpuFrameHandle {
private:
  GpuFrameHandle(std::shared_ptr<const OwnedNativeRoot> r,const PrivatePreparedFrame *p)noexcept
      :root(std::move(r)),overlay(p) {}
public:
  GpuFrameHandle()noexcept=default;
  std::shared_ptr<const OwnedNativeRoot> root;
  const PrivatePreparedFrame *overlay=nullptr;
  std::shared_ptr<const CompiledWorldPublication> fixedMap;
  RootStamp fixedStamp{};
  NativeCameraSnapshot fixedCamera{};
  std::shared_ptr<const CompiledMoverState> fixedMovers;
  std::shared_ptr<const UnifiedRigidFrameUpdate> unifiedRigid;
  std::shared_ptr<const UnifiedSkinnedFrameUpdate> unifiedSkinned;
  std::shared_ptr<const UnifiedShadingAppend> unifiedShading;
  uint32_t unifiedTotalMaterials = 0;
  uint32_t unifiedTotalImages = 0;
  std::shared_ptr<const CompiledLightFrame> fixedLights;
  uint32_t ActiveSkinCount() const noexcept {
    return unifiedSkinned ? uint32_t(unifiedSkinned->activeSlots.size()) : 0u;
  }
  const std::vector<NativeSphereLight> &Lights() const noexcept {
    return fixedLights ? fixedLights->rows : root->lights;
  }
  RootStamp Stamp() const noexcept {return fixedMap?fixedStamp:root->snapshot.stamp;}
  explicit operator bool()const noexcept{return bool(root);}
  const OwnedNativeRoot *get()const noexcept{return root.get();}
  void reset()noexcept{root.reset();overlay=nullptr;fixedMap.reset();fixedMovers.reset();unifiedRigid.reset();unifiedSkinned.reset();unifiedShading.reset();unifiedTotalMaterials=0;unifiedTotalImages=0;fixedLights.reset();}
  static GpuFrameHandle Public(std::shared_ptr<const OwnedNativeRoot> root)noexcept {
    return {std::move(root),nullptr};
  }
  static GpuFrameHandle Private(const std::shared_ptr<const PrivatePreparedFrame> &frame)noexcept {
    return {std::shared_ptr<const OwnedNativeRoot>(frame,frame->nativeRoot_.get()),frame.get()};
  }
  static GpuFrameHandle Compiled(std::shared_ptr<const CompiledWorldPublication> map,
      RootStamp stamp,const NativeCameraSnapshot &camera,const std::shared_ptr<const CompiledMoverState>& movers,
      const std::shared_ptr<const CompiledLightFrame>& lights,
      std::shared_ptr<const UnifiedRigidFrameUpdate> unifiedRigidUpdate = {},
      std::shared_ptr<const UnifiedSkinnedFrameUpdate> unifiedSkinnedUpdate = {},
      std::shared_ptr<const UnifiedShadingAppend> unifiedShadingAppend = {},
      uint32_t totalMaterials = 0,
      uint32_t totalImages = 0) {
    GpuFrameHandle result(map->map,nullptr);
    result.fixedMap=std::move(map);
    result.fixedStamp=stamp;
    result.fixedCamera=camera;
    result.fixedMovers=movers;
    result.unifiedRigid=std::move(unifiedRigidUpdate);
    result.unifiedSkinned=std::move(unifiedSkinnedUpdate);
    result.unifiedShading=std::move(unifiedShadingAppend);
    result.unifiedTotalMaterials=totalMaterials;
    result.unifiedTotalImages=totalImages;
    result.fixedLights=lights;
    return result;
  }
  struct View {
    const std::shared_ptr<const PreparedStaticWorld> &preparedStatic;
    const std::shared_ptr<StaticGpuPlan> &preparedGpuInput;
    const std::shared_ptr<const SphereLightTable> &preparedLights;
    const std::shared_ptr<const PreparedEmission> &preparedEmission;
    const std::shared_ptr<const PreparedSky> &preparedSky;
    const NativeCameraSnapshot &camera;
    const PrivateWorkerTimings *workerTimings;
  };
  View Read()const noexcept {
    return {overlay?overlay->preparedStatic_:root->preparedStatic,
      overlay?overlay->plan_:root->preparedGpuInput,
      overlay?overlay->lights_:root->preparedLights,
      root->preparedEmission,root->preparedSky,
      fixedMap?fixedCamera:overlay?overlay->camera_:root->camera,overlay?&overlay->workerTimings_:nullptr};
  }
  uint64_t PayloadBytes()const noexcept{return overlay?overlay->ownedPayloadBytes_:root->ownedPayloadBytes;}
};
static_assert(std::is_nothrow_copy_constructible<GpuFrameHandle>::value &&
              std::is_nothrow_copy_assignable<GpuFrameHandle>::value,
              "GPU owner/history handles must commit without allocation");
} // namespace private_detail
namespace {
using private_detail::GpuFrameHandle;
using GpuFrameView=GpuFrameHandle::View;
struct ShadingImage {
  nvrhi::TextureHandle image;
  uint64_t bytes=0;
};
struct ShadingVersion {
  nvrhi::BufferHandle response,coverage,sky;
  // Present only for response bytes owned by a publication bundle. The
  // timeline protects contents, not just the NVRHI allocation lifetime.
  std::shared_ptr<CpuWritableVersion> responseStorage;
  uint64_t responseContentVersion=0;
  nvrhi::DescriptorTableHandle table;
  std::vector<std::shared_ptr<ShadingImage>> images; // Flat handles, no version chain.
  uint64_t version=1,emissionSignature=0;
  uint32_t materials=0,fixedMaterialCount=0,fixedImageCount=0;
  bool rgbaManaged=false;
  std::shared_ptr<const PreparedRgbaMaterialPayload> rgbaPayload;
  std::shared_ptr<const PreparedSky> nativeSky;
  uint32_t skyRadianceEpoch=0,skyVisibilityEpoch=0,skyPolicy=0;
  uint64_t skyDependencies=0;
  bool skyCacheEnabled=false, compiledSkyApertures=false;
};
// Original sky upload predicate. Geometry/visibility certificates deliberately
// do not enter this payload comparison; their epochs are updated separately.
bool SkyPayloadChanged96(const PreparedSky *old,const PreparedSky &sky) {
  bool payload=!old || old->records!=sky.records || old->cubes.size()!=sky.cubes.size() || old->responses.size()!=sky.responses.size();
  if(old && !payload) {
    for(size_t i=0;i<sky.cubes.size();++i)payload|=old->cubes[i]->identity!=sky.cubes[i]->identity || old->cubes[i]->revision!=sky.cubes[i]->revision;
    for(size_t i=0;i<sky.responses.size();++i)payload|=old->responses[i].material!=sky.responses[i].material || old->responses[i].color!=sky.responses[i].color;
  }
  return payload;
}
bool WarmSkyMetadata97(const std::shared_ptr<const PreparedSky> &old,
                       const std::shared_ptr<const PreparedSky> &next) {
  if(!old || !next || old->cubes.size()!=next->cubes.size())return false;
  for(size_t i=0;i<old->cubes.size();++i) {
    const auto &a=old->cubes[i],&b=next->cubes[i];
    if(!a || !b || !a->gpu || !b->gpu || a->gpu!=b->gpu || a->gpu->texture!=b->gpu->texture ||
       a->nativeDevice!=b->nativeDevice || a->copySerial!=b->copySerial || a->size!=b->size || a->format!=b->format)return false;
  }
  if(SkyPayloadChanged96(old.get(),*next))return false;
  const auto &a=old->settings,&b=next->settings;
  return a.sources==b.sources && a.versions==b.versions && a.gpuBytes==b.gpuBytes &&
    !std::memcmp(&a.brightness,&b.brightness,sizeof(float)) && a.environment==b.environment &&
    a.material==b.material && a.cached==b.cached && a.sourceResponse==b.sourceResponse &&
    a.visibility==b.visibility && a.activity==b.activity && a.approximation==b.approximation;
}
// Logical certificates/epochs change independently of descriptor resources.
// Compare the actual bound handles, never a content hash or revision alone.
bool SameShadingBindings(const ShadingVersion &a,const ShadingVersion &b) {
  if(a.response!=b.response || a.coverage!=b.coverage || a.sky!=b.sky || a.table!=b.table)return false;
  return !DescriptorSkyPresenceOrCubeListChanged(a.nativeSky.get(),b.nativeSky.get(),
      [](const auto &x,const auto &y){return x->gpu->texture==y->gpu->texture;});
}
bool SameNonResponseBindings(const ShadingVersion &a,const ShadingVersion &b) {
  if(a.coverage!=b.coverage || a.sky!=b.sky || a.table!=b.table)return false;
  return !DescriptorSkyPresenceOrCubeListChanged(a.nativeSky.get(),b.nativeSky.get(),
      [](const auto &x,const auto &y){return x->gpu->texture==y->gpu->texture;});
}
void TraceShadingDifferences(DescriptorEvents *events,const ShadingVersion &a,const ShadingVersion &b,bool retired) {
  if(!events)return;
  if(a.response!=b.response)DescriptorMark(events,retired?DescriptorEvent::RetiredResponse:DescriptorEvent::Response);
  if(a.coverage!=b.coverage)DescriptorMark(events,retired?DescriptorEvent::RetiredCoverage:DescriptorEvent::Coverage);
  if(a.sky!=b.sky)DescriptorMark(events,retired?DescriptorEvent::RetiredSkyBuffer:DescriptorEvent::SkyBuffer);
  if(a.table!=b.table)DescriptorMark(events,retired?DescriptorEvent::RetiredImageTable:DescriptorEvent::ImageTable);
  const bool cubes=DescriptorSkyPresenceOrCubeListChanged(a.nativeSky.get(),b.nativeSky.get(),
      [](const auto &x,const auto &y){return x->gpu->texture==y->gpu->texture;});
  if(cubes)DescriptorMark(events,retired?DescriptorEvent::RetiredSkyPresenceOrCubeList:DescriptorEvent::SkyPresenceOrCubeList);
}
struct CompiledEmitterVersion {
  using DynamicTriangle = std::pair<uint32_t, uint32_t>; // Triangle index and owner binding.
  struct RigidEmitter {
    RigidSlotDelta slot;
    std::array<std::shared_ptr<const std::vector<EmissionTriangle>>, 2> transformed;
    std::array<std::shared_ptr<const std::vector<DynamicTriangle>>, 2> dynamicOffsets;
  };
  struct MovedRigidPatch {
    uint32_t firstIndex = 0;
    uint32_t count = 0;
    uint64_t version = 0;
    std::shared_ptr<const std::vector<uint32_t>> replay;
    std::shared_ptr<const std::vector<uint32_t>> geometry;
  };
  uint64_t topologyEpoch = 0;
  uint32_t layeredChangedRows = 0, layeredChangedTriangles = 0;
  std::map<uint32_t, RigidEmitter> active;
  std::vector<fixture::PanelTarget> fixturePanels;
  std::vector<fixture::Pair> matches;
  std::vector<fixture::PanelIssue> panelIssues;
  std::map<uint32_t, std::array<float, 3>> areaColors;
  std::shared_ptr<const std::vector<gpu::RigidConditionalEmission>> areaLayers;
  std::shared_ptr<const PreparedEmission> emission;
  std::shared_ptr<const std::vector<uint32_t>> sharedReplay;
  std::shared_ptr<const std::vector<uint32_t>> sharedGeometry;
  std::shared_ptr<const std::vector<uint32_t>> sharedLookup;
  std::shared_ptr<const std::vector<uint32_t>> sharedIdentityRemap;
  std::shared_ptr<const std::unordered_map<uint32_t, std::vector<uint32_t>>> areaMaterialIndices;
  std::shared_ptr<const std::unordered_map<uint32_t, std::vector<DynamicTriangle>>> rigidDynamicIndices;
  std::shared_ptr<const std::unordered_map<uint32_t, std::array<std::pair<uint32_t, uint32_t>, 2>>> rigidSlotRanges;
  std::map<uint32_t, std::array<MovedRigidPatch, 2>> rigidOverrides;
  CombinedEmissionLights packed;
  std::vector<uint32_t> previousToCurrent;
  std::vector<SphereLightRecord> transitionRecords;
};

const gpu::RigidConditionalEmission *FindAreaLayer(
    const std::shared_ptr<const std::vector<gpu::RigidConditionalEmission>> &layers, uint32_t material) {
  if (!layers) return nullptr;
  const auto &rows = *layers;
  auto at = std::lower_bound(rows.begin(), rows.end(), material,
                            [](const auto &row, uint32_t id) { return row.materialIndex < id; });
  return at != rows.end() && at->materialIndex == material ? &*at : nullptr;
}

bool LayerEnergyChanged(const CompiledEmitterVersion &before, const CompiledEmitterVersion &after,
                        const SphereLightRecord &light, uint32_t stageRow) {
  if (stageRow == gpu::Absent) return false;
  if (light.instanceId == 1u || (light.instanceId & gpu::StaticBucketInstanceBit)) {
    const auto *a = FindAreaLayer(before.areaLayers, light.materialOrLightId);
    const auto *b = FindAreaLayer(after.areaLayers, light.materialOrLightId);
    return a != b && (!a || !b || !a->SameEmission(*b));
  }
  const uint32_t slot = light.instanceId - 2u;
  const unsigned binding = stageRow % gpu::RigidConditionalBindingsPerSlot;
  const auto old = before.active.find(slot), current = after.active.find(slot);
  if (old == before.active.end() || current == after.active.end()) return true;
  const auto &a = old->second.slot.conditionalEmission;
  const auto &b = current->second.slot.conditionalEmission;
  return a != b && (!a || !b || binding >= a->size() || binding >= b->size() ||
                   !(*a)[binding].SameEmission((*b)[binding]));
}

bool RigidInteractionChanged(const UnifiedRigidFrameUpdate *update,
                             const std::vector<RigidSlotDelta> &accepted) {
  if (!update) return false;
  for (const auto &delta : update->slotDeltas) {
    if (delta.slotIndex >= accepted.size()) continue;
    const auto &old = accepted[delta.slotIndex];
    const auto &before = old.conditionalEmission;
    const auto &after = delta.conditionalEmission;
    if (before == after) continue;
    const auto oldCount = before ? before->size() : 0;
    const auto newCount = after ? after->size() : 0;
    for (size_t i = 0; i < std::max(oldCount, newCount); ++i) {
      const float prior = i < oldCount ? (*before)[i].InteractionResponse() : 0.0f;
      const float current = i < newCount ? (*after)[i].InteractionResponse() : 0.0f;
      const bool poweredBefore = i < oldCount && (*before)[i].ArtworkPowered();
      const bool poweredAfter = i < newCount && (*after)[i].ArtworkPowered();
      if (prior != current || poweredBefore != poweredAfter) return true;
    }
  }
  return false;
}

bool AreaArtworkChanged(const UnifiedRigidFrameUpdate *update, const UnifiedRigidFrameUpdate *previous) {
  if (!update) return false;
  const auto before = previous ? previous->areaArtwork : nullptr;
  const auto &after = update->areaArtwork;
  if (after != before && after && (!before || *before != *after)) return true;
  const auto previousLayers = previous ? previous->areaLayers : nullptr;
  if (!update->areaLayers || update->areaLayers == previousLayers) return false;
  for (const auto &row : *update->areaLayers) {
    const auto *old = FindAreaLayer(previousLayers, row.materialIndex);
    if (row.ArtworkPowered() != (old && old->ArtworkPowered())) return true;
  }
  return false;
}

std::shared_ptr<const CompiledEmitterVersion> UpdateCompiledEmitters(
    const std::shared_ptr<const CompiledEmitterVersion> &before,
    const UnifiedRigidFrameUpdate *update, const UnifiedRigidFrameUpdate *previousUpdate,
    const PreparedEmission &area, const RootStamp &stamp, const std::vector<fixture::PanelTarget> &panels) {
  const bool changedPanels = before ? before->fixturePanels != panels : !panels.empty();
  if (!update) {
    Check(!changedPanels, "Missing ownership for a PT fixture panel change");
    return before;
  }
  std::shared_ptr<CompiledEmitterVersion> next;
  bool membershipChanged = !before;
  std::vector<std::pair<uint32_t, std::array<float, 3>>> changedAreaColors;
  std::vector<const RigidSlotDelta *> changedRigidTints;
  std::vector<RigidSlotDelta> movedRigidSlots;
  auto ensureNext = [&] {
    if (!next) {
      next = std::make_shared<CompiledEmitterVersion>();
      next->fixturePanels = panels;
      if (before) { next->matches = before->matches; next->panelIssues = before->panelIssues; }
      if (before) {
        next->active = before->active;
        next->areaColors = before->areaColors;
        next->areaLayers = before->areaLayers;
      }
    }
  };
  if (changedPanels) {
    ensureNext();
    membershipChanged = true;
  }
  for (const auto &ov : update->areaEmissionOverrides) {
    const auto *colors = next ? &next->areaColors : before ? &before->areaColors : nullptr;
    const auto found = colors ? colors->find(ov.materialIndex) : decltype(colors->end()){};
    if (colors && found != colors->end() && found->second == ov.color) continue;
    ensureNext();
    next->areaColors.insert_or_assign(ov.materialIndex, ov.color);
    changedAreaColors.emplace_back(ov.materialIndex, ov.color);
  }
  if (update->areaLayers && (!before || !previousUpdate || previousUpdate->areaLayers != update->areaLayers)) {
    for (const auto &row : *update->areaLayers) {
      const auto *old = before ? FindAreaLayer(before->areaLayers, row.materialIndex) : nullptr;
      if (old && old->SameEmission(row)) continue;
      ensureNext();
      next->areaLayers = update->areaLayers;
      ++next->layeredChangedRows;
      const auto rgb = row.TotalRgb();
      next->areaColors.insert_or_assign(row.materialIndex, rgb);
      changedAreaColors.emplace_back(row.materialIndex, rgb);
    }
  }
  for (const auto &delta : update->slotDeltas) {
    const auto *active = next ? &next->active : before ? &before->active : nullptr;
    const auto prior = active ? active->find(delta.slotIndex) : decltype(active->end()){};
    const bool wasEmitter = active && prior != active->end();
    const bool isEmitter = delta.active && delta.emitters &&
                           (delta.visibilityMask & RigidRayMaskVisible);
    if (!isEmitter && !wasEmitter) continue;
    const bool sameIdentity =
        isEmitter && wasEmitter && prior->second.slot.emitters == delta.emitters &&
        prior->second.slot.generation == delta.generation &&
        prior->second.slot.entityHandle == delta.entityHandle;
    const bool sameTransform =
        sameIdentity &&
        std::memcmp(&prior->second.slot.currentTransform, &delta.currentTransform,
                    sizeof(delta.currentTransform)) == 0;
    if (sameTransform && prior->second.slot.emitterTint == delta.emitterTint) {
      const auto &a = prior->second.slot.conditionalEmission;
      const auto &b = delta.conditionalEmission;
      if (a == b || (a && b && std::equal(a->begin(), a->end(), b->begin(), b->end(),
              [](const auto &lhs, const auto &rhs) { return lhs.SameEmission(rhs); }))) continue;
    }
    ensureNext();
    if (isEmitter) {
      if (delta.conditionalEmission) {
        const auto *oldRows = sameIdentity && prior->second.slot.conditionalEmission
            ? prior->second.slot.conditionalEmission.get() : nullptr;
        for (size_t i = 0; i < delta.conditionalEmission->size(); ++i) {
          const auto &row = (*delta.conditionalEmission)[i];
          if (row.textures[0] != gpu::Absent &&
              (!oldRows || i >= oldRows->size() || !(*oldRows)[i].SameEmission(row))) ++next->layeredChangedRows;
        }
      }
      if (!sameIdentity) membershipChanged = true;
      else if (!sameTransform) movedRigidSlots.push_back(delta);
      else changedRigidTints.push_back(&delta);
      next->active.insert_or_assign(delta.slotIndex, CompiledEmitterVersion::RigidEmitter{delta, {}, {}});
    } else {
      membershipChanged = true;
      next->active.erase(delta.slotIndex);
    }
  }
  if (!next) return before;

  auto floatBits = [](float f) -> uint32_t {
    uint32_t u = 0;
    std::memcpy(&u, &f, 4);
    return u;
  };

  // Fast steady-membership path: when no rigid emitter slots were added or
  // removed (only dynamic colors and/or existing rigid transforms changed),
  // update only the affected triangles in-place and reuse the immutable
  // lookup, identity remap, and base replay/geometry tables.
  if (!membershipChanged && before && before->emission && before->sharedReplay &&
      before->sharedGeometry && before->sharedLookup && before->sharedIdentityRemap &&
      before->areaMaterialIndices && before->rigidDynamicIndices && before->rigidSlotRanges) {
    const auto &prevRecords = before->packed.packed.records;
    const uint32_t n = before->packed.emissiveCount;
    bool fallbackToFull = false;
    auto &records = next->packed.packed.records;
    records = prevRecords;
    next->rigidOverrides = before->rigidOverrides;
    std::vector<uint8_t> shapeChanged;
    if (!movedRigidSlots.empty()) {
      shapeChanged.assign(n, 0);
      static uint64_t s_nextPatchVersion = 1;
      for (const auto &delta : movedRigidSlots) {
        const auto rangeIt = before->rigidSlotRanges->find(delta.slotIndex);
        if (rangeIt == before->rigidSlotRanges->end()) continue;
        const auto &sources = *delta.emitters;
        const auto split = std::partition_point(sources.begin(), sources.end(),
            [](const RigidEmissionTriangle &source) { return !source.embedded; });
        const InstanceHandle owner{stamp.world, delta.entityHandle, delta.generation};
        const auto prevOverrideIt = before->rigidOverrides.find(delta.slotIndex);
        for (int embedded = 0; embedded < 2 && !fallbackToFull; ++embedded) {
          const auto [firstIdx, expectedCount] = rangeIt->second[embedded];
          if (!expectedCount) continue;
          const auto first = embedded ? split : sources.begin();
          const auto end = embedded ? sources.end() : split;
          auto patchReplay = std::make_shared<std::vector<uint32_t>>();
          auto patchGeometry = std::make_shared<std::vector<uint32_t>>();
          patchReplay->reserve(size_t(expectedCount) * 36);
          patchGeometry->reserve(size_t(expectedCount) * 16);
          const std::vector<uint32_t> *prevGeomBuf = nullptr;
          uint32_t prevGeomBase = firstIdx;
          if (prevOverrideIt != before->rigidOverrides.end() &&
              prevOverrideIt->second[embedded].count == expectedCount &&
              prevOverrideIt->second[embedded].geometry) {
            prevGeomBuf = prevOverrideIt->second[embedded].geometry.get();
            prevGeomBase = 0;
          } else {
            prevGeomBuf = before->sharedGeometry.get();
            prevGeomBase = firstIdx;
          }
          uint32_t built = 0;
          for (auto source = first; source != end; ++source) {
            EmissionTriangle tri;
            if (!BuildRigidEmissionTriangle(*source, delta.currentTransform, owner,
                                            delta.emissionSource, 2u + delta.slotIndex, tri,
                                            delta.EmitterRgb(source->conditionalBinding), source->usesEntityRgb)) {
              continue;
            }
            if (built >= expectedCount) {
              fallbackToFull = true;
              break;
            }
            const uint32_t idx = firstIdx + built;
            if (prevGeomBuf && size_t(prevGeomBase + built + 1) * 16 <= prevGeomBuf->size()) {
              if (std::memcmp(tri.geometry.data(),
                              prevGeomBuf->data() + size_t(prevGeomBase + built) * 16,
                              sizeof(tri.geometry)) != 0) {
                shapeChanged[idx] = 1;
              }
            } else {
              shapeChanged[idx] = 1;
            }
            if (!panels.empty() && shapeChanged[idx] &&
                (!prevGeomBuf || size_t(prevGeomBase + built + 1) * 16 > prevGeomBuf->size() ||
                 fixture::TouchesPanel(panels,tri,prevGeomBuf->data()+size_t(prevGeomBase+built)*16))) {
              // Either endpoint can create/remove an ambiguity, including
              // a previously unmatched rigid moving back into alignment.
              fallbackToFull = true;
              break;
            }
            auto rec = tri.record;
            rec.flags |= prevRecords[idx].flags & PtPanelArtworkFlag;
            rec.sourceIndex = idx;
            rec.previousIndex = idx;
            rec.flags |= (1u << 24) | (1u << 25);
            rec.padding0 = 1u;
            records[idx] = rec;
            patchReplay->insert(patchReplay->end(), tri.replay.begin(), tri.replay.end());
            patchGeometry->insert(patchGeometry->end(), tri.geometry.begin(), tri.geometry.end());
            ++built;
          }
          if (fallbackToFull || built != expectedCount) {
            fallbackToFull = true;
            break;
          }
          next->rigidOverrides[delta.slotIndex][embedded] = {
              firstIdx, expectedCount, s_nextPatchVersion++,
              std::move(patchReplay), std::move(patchGeometry)};
        }
        if (fallbackToFull) break;
      }
    }

    if (!fallbackToFull) {
      next->topologyEpoch = before->topologyEpoch;
      next->emission = before->emission;
      next->sharedReplay = before->sharedReplay;
      next->sharedGeometry = before->sharedGeometry;
      next->sharedLookup = before->sharedLookup;
      next->sharedIdentityRemap = before->sharedIdentityRemap;
      next->areaMaterialIndices = before->areaMaterialIndices;
      next->rigidDynamicIndices = before->rigidDynamicIndices;
      next->rigidSlotRanges = before->rigidSlotRanges;
      next->packed.emissiveCount = n;
      next->packed.lookupCapacity = before->packed.lookupCapacity;
      next->packed.packed.currentEligibleCount = n;

      auto applyRgb = [&](uint32_t idx, const std::array<float, 3> &rgb) {
        if (idx >= n) return;
        auto &rec = records[idx];
        const float lum = rgb[0] * 0.2126f + rgb[1] * 0.7152f + rgb[2] * 0.0722f;
        const float areaVal = rec.normalAndArea[3];
        const float weight = areaVal * lum;
        rec.radianceAndLuminance[0] = rgb[0];
        rec.radianceAndLuminance[1] = rgb[1];
        rec.radianceAndLuminance[2] = rgb[2];
        rec.radianceAndLuminance[3] = lum;
        rec.sourceWeight = lum > 0.0f ? std::max(weight, std::max(lum, 1e-6f)) : 0.0f;
      };
      for (const auto &[matIdx, rgb] : changedAreaColors) {
        const auto it = before->areaMaterialIndices->find(matIdx);
        if (it == before->areaMaterialIndices->end()) continue;
        for (uint32_t idx : it->second) applyRgb(idx, rgb);
      }
      for (const auto *delta : changedRigidTints) {
        const auto it = before->rigidDynamicIndices->find(delta->slotIndex);
        if (it == before->rigidDynamicIndices->end()) continue;
        for (const auto &[idx, binding] : it->second) applyRgb(idx, delta->EmitterRgb(binding));
      }

      float totalWeight = 0.0f;
      uint32_t activeCount = 0;
      for (uint32_t i = 0; i < n; ++i) {
        const float w = records[i].normalAndArea[3] * records[i].radianceAndLuminance[3];
        if (w > 0.0f) {
          totalWeight += w;
          ++activeCount;
        }
      }
      const float uniformMix = before->emission->settings.uniformMixture;
      const float uniformProb = activeCount ? (1.0f / float(activeCount)) : 0.0f;
      const float invTotalWeight = totalWeight > 1e-8f ? (1.0f / totalWeight) : 0.0f;

      next->packed.cdf.reserve(size_t(activeCount) * 4);
      next->transitionRecords.resize(n);
      float cumulative = 0.0f;
      uint32_t cdfCount = 0;
      const bool hasShapeChanges = !shapeChanged.empty();
      for (uint32_t i = 0; i < n; ++i) {
        auto &rec = records[i];
        const float w = rec.normalAndArea[3] * rec.radianceAndLuminance[3];
        const float power = (w > 0.0f && invTotalWeight > 0.0f) ? (w * invTotalWeight) : 0.0f;
        rec.sourcePdf = w > 0.0f ? ((1.0f - uniformMix) * power + uniformMix * uniformProb) : 0.0f;
        rec.padding0 = 1u;
        rec.flags = (rec.flags & ~(1u << 26)) | (1u << 25);

        auto tr = rec;
        const auto &old = prevRecords[i];
        const bool shape = hasShapeChanges && shapeChanged[i] != 0;
        const uint32_t stageRow = (*next->sharedReplay)[size_t(i) * 36 + 32];
        const bool layerEnergy = LayerEnergyChanged(*before, *next, tr, stageRow);
        next->layeredChangedTriangles += layerEnergy;
        const bool energy = layerEnergy || std::memcmp(tr.radianceAndLuminance, old.radianceAndLuminance, 16) != 0;
        if (shape) tr.padding0 |= 2u;
        if (energy) tr.padding0 |= 4u;
        const bool changed = shape || energy || tr.sourcePdf != old.sourcePdf || tr.sourceWeight != old.sourceWeight;
        tr.flags = (tr.flags & ~((1u << 25) | (1u << 26))) | (changed ? (1u << 26) : (1u << 25));
        next->transitionRecords[i] = tr;

        if (rec.sourcePdf > 0.0f) {
          cumulative += rec.sourcePdf;
          next->packed.cdf.push_back(i);
          next->packed.cdf.push_back(floatBits(cumulative));
          next->packed.cdf.push_back(floatBits(w));
          next->packed.cdf.push_back(i);
          ++cdfCount;
        }
      }
      next->packed.cdfCount = cdfCount;
      if (cdfCount) next->packed.cdf[size_t(cdfCount - 1) * 4 + 1] = floatBits(1.0f);
      return next;
    }
    next->rigidOverrides.clear();
    next->packed = {};
  }

  static uint64_t s_nextTopologyEpoch = 1;
  next->topologyEpoch = s_nextTopologyEpoch++;
  auto emissionPtr = std::make_shared<PreparedEmission>();
  auto &emission = *emissionPtr;
  emission.settings = area.settings;
  emission.staticTriangles = area.staticTriangles;
  emission.triangles = area.triangles;
  auto areaMatIndices = std::make_shared<std::unordered_map<uint32_t, std::vector<uint32_t>>>();
  for (uint32_t i = 0; i < uint32_t(emission.triangles.size()); ++i) {
    (*areaMatIndices)[emission.triangles[i].record.materialOrLightId].push_back(i);
  }
  if (!next->areaColors.empty()) {
    for (auto &tri : emission.triangles) {
      const auto it = next->areaColors.find(tri.record.materialOrLightId);
      if (it == next->areaColors.end()) continue;
      const auto &rgb = it->second;
      const float lum = rgb[0] * 0.2126f + rgb[1] * 0.7152f + rgb[2] * 0.0722f;
      const float areaVal = tri.record.normalAndArea[3];
      const float weight = areaVal * lum;
      for (unsigned c = 0; c < 3; ++c) {
        tri.record.radianceAndLuminance[c] = rgb[c];
        tri.replay[16 + c] = floatBits(rgb[c]);
      }
      tri.record.radianceAndLuminance[3] = lum;
      tri.record.sourceWeight = lum > 0.0f ? std::max(weight, std::max(lum, 1e-6f)) : 0.0f;
      tri.replay[7] = tri.replay[19] = floatBits(lum);
      tri.replay[14] = tri.replay[20] = floatBits(weight);
    }
  }
  auto rigidDynIndices = std::make_shared<std::unordered_map<uint32_t, std::vector<CompiledEmitterVersion::DynamicTriangle>>>();
  auto slotRanges = std::make_shared<std::unordered_map<uint32_t, std::array<std::pair<uint32_t, uint32_t>, 2>>>();
  const auto limit = emission.settings.triangles;
  auto append = [&](bool embedded) {
    for (auto &[slot, entry] : next->active) {
      const auto &delta = entry.slot;
      const auto &sources = *delta.emitters;
      const auto split = std::partition_point(sources.begin(), sources.end(),
          [](const RigidEmissionTriangle &source) { return !source.embedded; });
      const auto first = embedded ? split : sources.begin();
      const auto end = embedded ? sources.end() : split;
      auto &transformed = entry.transformed[embedded];
      auto &dynOffsets = entry.dynamicOffsets[embedded];
      if (first == end) continue;
      if (size_t(end - first) > limit - emission.triangles.size()) {
        transformed.reset();
        dynOffsets.reset();
        continue;
      }
      if (!transformed) {
        auto triangles = std::make_shared<std::vector<EmissionTriangle>>();
        auto offsets = std::make_shared<std::vector<CompiledEmitterVersion::DynamicTriangle>>();
        triangles->reserve(size_t(end - first));
        const InstanceHandle owner{stamp.world, delta.entityHandle, delta.generation};
        for (auto source = first; source != end; ++source) {
          EmissionTriangle triangle;
          if (BuildRigidEmissionTriangle(*source, delta.currentTransform, owner,
                                         delta.emissionSource, 2u + slot, triangle,
                                         delta.EmitterRgb(source->conditionalBinding), source->usesEntityRgb)) {
            if (source->usesEntityRgb) offsets->emplace_back(uint32_t(triangles->size()), source->conditionalBinding);
            triangles->push_back(triangle);
          }
        }
        transformed = std::move(triangles);
        dynOffsets = std::move(offsets);
      }
      const uint32_t baseIndex = uint32_t(emission.triangles.size());
      const uint32_t count = uint32_t(transformed->size());
      if (count) (*slotRanges)[slot][embedded ? 1 : 0] = {baseIndex, count};
      if (dynOffsets && !dynOffsets->empty()) {
        auto &dst = (*rigidDynIndices)[slot];
        dst.reserve(dst.size() + dynOffsets->size());
        for (const auto &[offset, binding] : *dynOffsets) dst.emplace_back(baseIndex + offset, binding);
      }
      emission.triangles.insert(emission.triangles.end(), transformed->begin(), transformed->end());
    }
  };
  append(false);
  const size_t protectedCount = emission.triangles.size();
  append(true);
  // Ensure `previous` reflects any fast-path color/transform updates made on `before`.
  PreparedEmission previousSynced;
  const PreparedEmission *previousPtr = &area;
  if (before && before->emission) {
    previousSynced = *before->emission;
    const size_t syncCount = std::min(previousSynced.triangles.size(), before->packed.packed.records.size());
    for (size_t i = 0; i < syncCount; ++i) {
      previousSynced.triangles[i].record = before->packed.packed.records[i];
    }
    for (const auto &[slot, patches] : before->rigidOverrides) {
      for (int emb = 0; emb < 2; ++emb) {
        const auto &patch = patches[emb];
        if (!patch.count || !patch.geometry) continue;
        for (uint32_t k = 0; k < patch.count; ++k) {
          const uint32_t idx = patch.firstIndex + k;
          if (idx < previousSynced.triangles.size() && size_t(k + 1) * 16 <= patch.geometry->size()) {
            std::memcpy(previousSynced.triangles[idx].geometry.data(),
                        patch.geometry->data() + size_t(k) * 16,
                        sizeof(previousSynced.triangles[idx].geometry));
          }
        }
      }
    }
    previousPtr = &previousSynced;
  }
  const auto &previous = *previousPtr;
  CombinedEmissionLights transition;
  const RootStamp ordinalPrev{stamp.world, 1, 1, 1, 1};
  const RootStamp ordinalCurr{stamp.world, 1, 1, 2, 1};
  auto pack = [&] {
    emission.rigidTriangles = uint32_t(emission.triangles.size() - area.triangles.size());
    return NormalizeEmissionDistribution(emission) &&
           PackCombinedEmissionLightsWithOrdinalMatch(&emission, &emission, {}, next->packed, ordinalCurr, ordinalPrev) &&
           PackCombinedEmissionLightsWithOrdinalMatch(&emission, &previous, {}, transition, ordinalCurr, ordinalPrev);
  };
  auto finalizeShared = [&] {
    const uint32_t finalCount = uint32_t(emission.triangles.size());
    for (auto it = rigidDynIndices->begin(); it != rigidDynIndices->end();) {
      auto &vec = it->second;
      vec.erase(std::remove_if(vec.begin(), vec.end(),
                               [finalCount](const auto &entry) { return entry.first >= finalCount; }),
                vec.end());
      if (vec.empty()) it = rigidDynIndices->erase(it);
      else ++it;
    }
    for (auto it = slotRanges->begin(); it != slotRanges->end();) {
      for (int emb = 0; emb < 2; ++emb) {
        auto &[firstIdx, count] = it->second[emb];
        if (firstIdx >= finalCount || firstIdx + count > finalCount) {
          firstIdx = 0;
          count = 0;
        }
      }
      if (!it->second[0].second && !it->second[1].second) it = slotRanges->erase(it);
      else ++it;
    }
    next->matches = fixture::ResolvePanels(panels,emission.triangles,&next->panelIssues);
    next->emission = std::move(emissionPtr);
    next->areaMaterialIndices = std::move(areaMatIndices);
    next->rigidDynamicIndices = std::move(rigidDynIndices);
    next->rigidSlotRanges = std::move(slotRanges);
    next->sharedReplay = std::make_shared<std::vector<uint32_t>>(std::move(next->packed.replay));
    next->sharedGeometry = std::make_shared<std::vector<uint32_t>>(std::move(next->packed.geometry));
    next->sharedLookup = std::make_shared<std::vector<uint32_t>>(std::move(next->packed.lookup));
    next->sharedIdentityRemap = std::make_shared<std::vector<uint32_t>>(std::move(next->packed.packed.previousToCurrent));
    next->previousToCurrent = std::move(transition.packed.previousToCurrent);
    next->transitionRecords = std::move(transition.packed.records);
    // Leave the original proposal distribution and hit lookup intact. A
    // draw of paired art is a null sample, never a resampled proposal.
    // The fast color-only path preserves the bit on static prefix rows.
    fixture::MarkPanels(next->matches, next->packed.packed.records);
    fixture::MarkPanels(next->matches, next->transitionRecords);
    if (before) {
      for (size_t i = 0; i < next->transitionRecords.size(); ++i) {
        auto &tr = next->transitionRecords[i];
        if (tr.previousIndex != gpu::Absent &&
            LayerEnergyChanged(*before, *next, tr, (*next->sharedReplay)[i * 36 + 32])) {
          ++next->layeredChangedTriangles;
          tr.padding0 |= 4u;
          tr.flags = (tr.flags & ~(1u << 25u)) | (1u << 26u);
        }
      }
    }
  };
  if (!pack()) {
    if (emission.triangles.size() > protectedCount) {
      emission.triangles.resize(protectedCount);
      if (pack()) {
        finalizeShared();
        return next;
      }
    }
    // Preserve the sealed area lights if the checked lookup cannot represent
    // this optional suffix. The active native slots can retry on their next delta.
    emission.triangles = area.triangles;
    emission.rigidTriangles = 0;
    Check(pack(), "Sealed area emitter publication is inconsistent");
  }
  finalizeShared();
  return next;
}

struct LightingFrame {
  MaterialUvGpu materialUv;
  std::shared_ptr<CpuWritableVersion> storage;
  // This buffer is never exposed through the optional diagnostic handles.
  nvrhi::BufferHandle pooledResponse;
  std::shared_ptr<StaticGpuScene> scene;
  nvrhi::BufferHandle current, previous, remap, counts;
  nvrhi::BufferHandle emissionReplay,emissionGeometry,emissionCdf,emissionLookup;
  uint64_t uploadedEmission=0;
  uint64_t uploadedEmitterTopology=0;
  uint64_t uploadedEmitterIdentityRemapTopology=0;
  std::map<uint32_t, std::array<uint64_t, 2>> uploadedRigidPatchVersion;
  std::shared_ptr<const CompiledEmitterVersion> compiledEmitters, previousCompiledEmitters;
  std::shared_ptr<const std::vector<gpu::AreaAnimatedUv>> areaUvs;
  std::shared_ptr<const std::vector<gpu::RigidConditionalEmission>> areaArtwork, areaLayers;
  std::shared_ptr<const std::vector<gpu::Uint4>> decalValues;
  std::shared_ptr<const std::map<uint32_t,gpu::Uint4>> rigidDecalRows;
  std::array<gpu::Uint4, gpu::WorldScreenRowCount> worldScreenRows{};
  std::shared_ptr<const std::vector<gpu::Uint4>> worldScreenLightRows;
  std::shared_ptr<const SpectrumFrame> spectrum;
  std::shared_ptr<const std::vector<gpu::Uint4>> projectedDecals;
  CombinedEmissionLights combined;
  std::map<std::string, std::array<nvrhi::BindingSetVector, 2>> bindings;
  std::vector<nvrhi::BindingSetHandle> ownedBindings;
  std::shared_ptr<const ShadingVersion> shading;
  const StaticGpuScene *boundScene=nullptr;
  uint64_t boundSceneRevision=0;
  uint32_t descriptorSetsCreated=0,descriptorVersionsReused=0;
  uint64_t descriptorNs=0;
  DescriptorEvents retiredEvents{}; // Value-only observation, never resource ownership.
  SphereLightTable packed;
  uint64_t version = 0;
  uint32_t previousCount = 0, slot = 0;
  LightingFrame(
      uint32_t index, uint32_t capacity, StaticGpuScene &scene,
      OfflineResources &r,
      const std::map<std::string, std::unique_ptr<OfflineStage>> &stages,
      uint32_t emissionCapacity=0,
      std::shared_ptr<const ShadingVersion> initialMaterial={})
      : storage(std::make_shared<CpuWritableVersion>(uint64_t(index) + 1)),
        slot(index) {
    current = StaticSceneBuffer(r.context, "current native light version",
                           uint64_t(capacity) * 112);
    previous =
        StaticSceneBuffer(r.context, "exact preceding submitted light payload",
                     uint64_t(capacity) * 112);
    remap = StaticSceneBuffer(r.context, "preceding-to-current native light remap",
                         uint64_t(capacity) * 4);
    counts = StaticSceneBuffer(r.context, "current coherent scene light count",
                          sizeof(cg::SceneCounts), true);
    if(emissionCapacity) {
      uint64_t slots=1;while(slots<uint64_t(emissionCapacity)*4)slots*=2;
      Check(slots<=UINT32_MAX,"Explicit emission lookup capacity overflow");
      emissionReplay=StaticSceneBuffer(r.context,"versioned native emitter replay",uint64_t(emissionCapacity)*144);
      emissionGeometry=StaticSceneBuffer(r.context,"versioned native emitter geometry",uint64_t(emissionCapacity)*64);
      emissionCdf=StaticSceneBuffer(r.context,"versioned native emitter distribution",uint64_t(emissionCapacity)*16);
      emissionLookup=StaticSceneBuffer(r.context,"versioned native emitter lookup",slots*20);
    }
    Rebind(scene,r,stages,std::move(initialMaterial));
  }
  void Rebind(StaticGpuScene &scene,OfflineResources &r,
      const std::map<std::string,std::unique_ptr<OfflineStage>> &stages,
      std::shared_ptr<const ShadingVersion> material,bool profiling=false,DescriptorEvents *events=nullptr) {
    struct Measure {
      uint64_t &out;bool enabled;std::chrono::steady_clock::time_point start;
      ~Measure(){if(enabled)out+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());}
    } measured{descriptorNs,profiling,profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{}};
    if(material && shading && !bindings.empty() && boundScene==&scene &&
       boundSceneRevision==scene.bindingRevision && SameShadingBindings(*shading,*material)) {
      // Keep the current logical sky/material certificate even when its GPU
      // descriptors are identical. Called only for a writable frame lease.
      shading=std::move(material);++descriptorVersionsReused;DescriptorMark(events,DescriptorEvent::CheckedReuse);return;
    }
    if(events) {
      DescriptorMark(events,DescriptorEvent::Rebuilt);
      if(!material || !shading || bindings.empty())DescriptorMark(events,DescriptorEvent::MissingBinding);
      if(boundScene!=&scene)DescriptorMark(events,DescriptorEvent::SceneOwner);
      if(boundSceneRevision!=scene.bindingRevision)DescriptorMark(events,DescriptorEvent::SceneRevision);
      if(material && shading)TraceShadingDifferences(events,*shading,*material,false);
    }
    auto next=scene.bindings;
    std::vector<nvrhi::BindingSetHandle> owned;
    for (const auto &schema : OfflineInterfaces) {
      auto found = stages.find(schema.name);
      if (found == stages.end() || std::string(schema.name) == "hot48")
        continue;
      for (unsigned bank = 0; bank < 2; ++bank)
        for (unsigned set : {0u, 3u}) {
          auto &row = next.at(schema.name)[bank];
          if(material)
            for(unsigned s=0;s<5;++s)
              if(found->second->layouts[s]==r.bindlessLayout)row[s]=material->table;
          auto desc = *row[set]->getDesc();
          for (const auto &b : found->second->bindings) {
            if (b.set != set)
              continue;
            nvrhi::IBuffer *buffer = nullptr;
            const std::string category = b.category, stage = schema.name;
            if(material && material->nativeSky && category=="separate_images" && std::string(b.type)=="textureCube" &&
               (!material->compiledSkyApertures || (b.slot>=161 && b.slot<=176))) {
              const auto &cubes=material->nativeSky->cubes;
              nvrhi::ITexture *texture=r.cube;
              if(!cubes.empty()) {
                const size_t index=b.slot>=161 && b.slot<=176?size_t(b.slot-161):0;
                texture=cubes[index<cubes.size()?index:0]->gpu->texture;
              }
              bool replaced=false;
              for(auto &item:desc.bindings)if(item.slot==b.slot && item.type==nvrhi::ResourceType::Texture_SRV) {
                item=nvrhi::BindingSetItem::Texture_SRV(b.slot,texture);replaced=true;
              }
              Check(replaced,"Native sky cube descriptor mismatch");
            }
            if (set == 3 && b.slot == 512)
              buffer = counts;
            if(material && category=="ssbos") {
              if((set==3 && b.slot==518) || (set==0 && b.slot==3))buffer=material->response;
              if(set==3 && b.slot==517)buffer=material->coverage;
              if(set==0 && b.slot==160)buffer=material->sky;
            }
            if (set == 0 && category == "ssbos") {
              if (b.slot == 108)
                buffer = previous;
              else if (b.slot == 29 || (stage == "nee" && b.slot == 2))
                buffer = remap;
              else if (b.slot == 2 && stage != "primary" && stage != "hot48")
                buffer = current;
              else if(emissionReplay && b.slot==6)buffer=emissionReplay;
              else if(emissionGeometry && b.slot==32)buffer=emissionGeometry;
              else if(emissionCdf && b.slot==25)buffer=emissionCdf;
              else if(emissionLookup && b.slot==22)buffer=emissionLookup;
            }
            if (!buffer)
              continue;
            auto replacement =
                category == "ubos"
                    ? nvrhi::BindingSetItem::ConstantBuffer(b.slot, buffer)
                : b.readonly
                    ? nvrhi::BindingSetItem::RawBuffer_SRV(b.slot, buffer)
                    : nvrhi::BindingSetItem::RawBuffer_UAV(b.slot, buffer);
            bool replaced = false;
            for (auto &item : desc.bindings)
              if (item.slot == replacement.slot &&
                  item.type == replacement.type) {
                item = replacement;
                replaced = true;
              }
            if(!replaced)throw std::runtime_error("Native lighting binding mismatch in "+stage+" set "+std::to_string(set)+" slot "+std::to_string(b.slot));
          }
          auto binding = r.context.device->createBindingSet(
              desc, found->second->layouts[set]);
          Check(binding != nullptr,
                "Native light version descriptors exhausted");
          row[set] = binding;
          owned.push_back(std::move(binding));++descriptorSetsCreated;
        }
    }
    bindings=std::move(next);ownedBindings=std::move(owned);shading=std::move(material);
    boundScene=&scene;boundSceneRevision=scene.bindingRevision;
  }
};
using MeshCohort = std::vector<std::shared_ptr<StaticGpuBlas>>;
struct SourceAppend {
  std::shared_ptr<Md5GpuOwner::Append> skin;
  std::vector<std::shared_ptr<const RigidSourceBatch>> batches;
  std::shared_ptr<const MeshCohort> meshes;
  std::vector<std::shared_ptr<StaticGpuBlas>> builds;
  nvrhi::BufferHandle metadata;
  Words metadataWords;
  AppendBindingSnapshot hotBindings;
  uint32_t firstVertex=0, vertexCount=0;
  uint64_t addedGpuBytes=0, metadataBytes=0, uploadBytes=0;
  uint64_t shadingUploadBytes=0,responseCopyBytes=0;
  bool profileMaterialAppend=false,profileImageAppend=false,profileEmissionUpdate=false,profileSkyPayload=false;
  std::shared_ptr<const ShadingVersion> previousShading;
  std::shared_ptr<ShadingVersion> newShading;
  bool installPooledResponse=false;
  uint32_t copyMaterialCount=gpu::Absent;
  std::shared_ptr<const PreparedRgbaMaterialPayload> rgbaTail;
  std::shared_ptr<const PreparedEmission> emission;
  std::shared_ptr<const PreparedSky> sky;
  std::vector<std::shared_ptr<ShadingImage>> newImages;
  std::vector<std::pair<nvrhi::BufferHandle,uint64_t>> newBuffers;
  bool unifiedRigid = false;
  std::shared_ptr<const UnifiedRigidFrameUpdate> unifiedUpdate;
  std::shared_ptr<const UnifiedShadingAppend> unifiedShading;
  uint32_t unifiedTotalMaterials = 0, unifiedTotalImages = 0;
  std::vector<std::shared_ptr<StaticGpuBlas>> unifiedBlases;
  std::vector<cg::SceneGeometry> unifiedGeometries;
  uint32_t unifiedVertexHighwater = 0, unifiedIndexHighwater = 0, unifiedFactHighwater = 0;
};
struct PrivateGpuMetadataOwner {
  std::shared_ptr<PrivateOwnerLedger> ledger;
  PrivateOwnerLedger::Reservation reservation;
  uint64_t bytes=0;
  uint32_t entries=0;
};
#include "OrdinaryGlassGpu.inl"
#include "SpectrumWritingGpu.inl"

#include "ConnectedGpuPipeline.inl"

static void CollectShadingLedgers96(Pipeline &pipeline) noexcept {
  auto collect=[&](auto &list) {
    list.erase(std::remove_if(list.begin(),list.end(),[&](const auto &a) {
      const auto refs=a.first->AddRef();a.first->Release();
      if(refs!=2)return false;
      pipeline.knownGpuBytes-=a.second;return true;
    }),list.end());
  };
  const auto before=pipeline.shadingVersions.size();
  pipeline.shadingVersions.erase(std::remove_if(pipeline.shadingVersions.begin(),pipeline.shadingVersions.end(),
      [](const auto &version){return version.expired();}),pipeline.shadingVersions.end());
  collect(pipeline.shadingAllocations);collect(pipeline.imageAllocations);
  pipeline.releasedShadingVersions+=uint32_t(before-pipeline.shadingVersions.size());
}
// Same raw comparison as the coordinator's FP transport. Late retirement is
// optional only when its driver/allocator calls leave that context unchanged.
struct WarmRetirementFp96 {
  std::fenv_t environment{};unsigned csr=0;int error=0;bool valid=false;
  uint16_t control=0,status=0;uint8_t tag=0;
  static WarmRetirementFp96 Read() noexcept {
    WarmRetirementFp96 v;v.error=errno;v.valid=std::fegetenv(&v.environment)==0;
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    v.csr=_mm_getcsr();alignas(16) unsigned char raw[512];_fxsave64(raw);
    std::memcpy(&v.control,raw,2);std::memcpy(&v.status,raw+2,2);v.tag=raw[4];
#else
    v.valid=false;
#endif
    errno=v.error;return v;
  }
  bool Same(const WarmRetirementFp96 &v)const noexcept {
    return valid && v.valid && csr==v.csr && error==v.error && control==v.control &&
      status==v.status && tag==v.tag && !std::memcmp(&environment,&v.environment,sizeof(environment));
  }
};
std::shared_ptr<Pipeline> current, pending;
std::vector<std::pair<uint64_t, std::shared_ptr<Pipeline>>> retired;
GpuFrameHandle pendingRoot;
std::shared_ptr<LightingFrame> pendingLighting;
std::shared_ptr<const CompiledEmitterVersion> pendingCompiledEmitters;
std::shared_ptr<SourceAppend> pendingSource;
nvrhi::ICommandList *pendingCommand=nullptr;
GpuFrameInfo pendingInfo, lastInfo;
bool pendingComplete = false;
bool pendingRecorded = false;
bool privateTransactionActive=false,privateTransactionCall=false;
bool privateBackendTerminal=false;
struct WarmRecordControl96 {
  bool recording=false;
  uint64_t complete=0,retainedPayload=0;
  uint32_t retainedRoots=0;
  LightingFrame *target=nullptr;
};
WarmRecordControl96 *warmRecord96=nullptr;
void ReleaseDrainedPrivateRenderer() noexcept;
// Like current/pending and lastInfo, this belongs to the connected GPU
// consumer's existing serial single-writer contract, not an arbitrary device
// or multi-thread profiler. Reset can split recording and submission events.
GpuAttemptProfile gpuAttemptProfile;
class GpuRecordAttemptScope {
  bool enabled_, completed_=false, timelineRecorded_=false;
  std::chrono::steady_clock::time_point start_;
public:
  GpuRecordAttemptScope(bool enabled,std::chrono::steady_clock::time_point start)
      :enabled_(enabled),start_(start) { if(enabled_)++gpuAttemptProfile.recordAttempts; }
  void TimelineRecorded() { timelineRecorded_=true; }
  void Complete() { completed_=true; }
  ~GpuRecordAttemptScope() {
    if(!enabled_)return;
    if(completed_) { ++gpuAttemptProfile.recordCompleted;return; }
    ++gpuAttemptProfile.recordRejected;
    if(timelineRecorded_)++gpuAttemptProfile.recordRejectedAfterTimeline;
    gpuAttemptProfile.recordRejectedNs+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now()-start_).count());
  }
};
class GpuStageAttemptScope {
  bool enabled_,completed_=false;
  GpuAttemptStageProfile &counter_;
  uint64_t rows_,bytes_;
  std::chrono::steady_clock::time_point start_{};
public:
  GpuStageAttemptScope(bool enabled,GpuAttemptStageProfile &counter,uint64_t rows,uint64_t bytes)
      :enabled_(enabled),counter_(counter),rows_(rows),bytes_(bytes) {
    if(enabled_){++counter_.attempted;counter_.requestedRows+=rows_;counter_.requestedBytes+=bytes_;
      start_=std::chrono::steady_clock::now();}
  }
  void Complete(){completed_=true;}
  ~GpuStageAttemptScope() {
    if(!enabled_)return;
    const auto ns=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now()-start_).count());
    counter_.elapsedNs+=ns;
    if(completed_){++counter_.completed;counter_.completedRows+=rows_;counter_.completedBytes+=bytes_;}
    else {++counter_.failed;counter_.failedNs+=ns;}
  }
};
std::vector<std::pair<uint64_t, GpuFrameHandle>>
    heldRoots;
uint64_t GlobalCommitBytes(RootStamp stamp) {
  const uint64_t a=uint64_t(heldRoots.capacity())*sizeof(heldRoots[0]);
  const uint64_t b=uint64_t(retired.capacity())*sizeof(retired[0]);
  if(b>UINT64_MAX-a)throw AdmissionError{AdmissionCode::ByteOverflow,stamp,{},b,UINT64_MAX-a,
      "Global GPU commit metadata extent overflow","Correct explicit retained-root capacity"};
  return a+b;
}
// Stage both global containers atomically. A rejected RGBA reservation must not
// grow a retained global allocation, even when only its allocator capacity (or
// the second allocation) exceeds the fixed ceiling. Disabled callers retain
// the original reserve behavior.
idCVar r_cleanCommitQuota127("r_cleanCommitQuota127","0",CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Skip unused exact metadata counts when reserving already resident GPU commit slots");
enum class GlobalCommitRoute : unsigned { Other=1, ResidentExact, ResidentQuota };

GlobalCommitRoute ReserveGlobalCommit(uint32_t flights,RootStamp stamp,const StaticGpuPlan *initial,bool quotaOnly) {
  const uint32_t initialVersions=initial?initial->rgbaMaterialVersions:0;
  const uint64_t initialLimit=initial?initial->rgbaMaterialMetadataLimit:0;
  const uint32_t initialSources=initial?initial->sourceCapacity.sources:0;
  const bool initialRgba=initialVersions && (!current || current->plan->world!=stamp.world);
  bool enabled=initialRgba || (current && current->rgbaVersionCapacity);
  for(const auto &p:retired)enabled|=p.second->rgbaVersionCapacity!=0;
  if(!enabled){heldRoots.reserve(flights);retired.reserve(flights);return GlobalCommitRoute::Other;}
  auto overflow=[&](){throw AdmissionError{AdmissionCode::ByteOverflow,stamp,{},flights,0,
      "Global GPU commit metadata reservation overflow","Correct explicit retained-root capacity"};};
  auto add=[&](uint64_t &a,uint64_t b){if(b>UINT64_MAX-a)overflow();a+=b;};
  auto mul=[&](uint64_t n,uint64_t bytes){if(bytes && n>UINT64_MAX/bytes)overflow();return n*bytes;};
  if(flights>heldRoots.max_size() || flights>retired.max_size())overflow();
  uint64_t initialMinimum=0;
  if(initialRgba) {
    if(initialVersions<3)throw AdmissionError{AdmissionCode::CapacityUnconfigured,stamp,{},initialVersions,3,
        "RGBA material versions must be zero or at least three","Supply a valid fixed material version capacity"};
    initialMinimum=mul(initialSources,sizeof(std::shared_ptr<const RigidSourceBatch>));
    add(initialMinimum,mul(flights,sizeof(decltype(Pipeline::sourceUploads)::value_type)));
    add(initialMinimum,mul(std::max(flights,initialVersions),sizeof(std::weak_ptr<const ShadingVersion>)));
    uint64_t buffers=initialSources;add(buffers,initialVersions);
    add(initialMinimum,mul(mul(buffers,3),sizeof(decltype(Pipeline::shadingAllocations)::value_type)));
    add(initialMinimum,mul(2048,sizeof(decltype(Pipeline::imageAllocations)::value_type)));
  }
  const uint64_t old=GlobalCommitBytes(stamp);
  auto check=[&](auto exact,uint64_t rootsBacking,uint64_t retiredBacking) {
    uint64_t extra=rootsBacking;add(extra,retiredBacking);
    if(current && current->rgbaVersionCapacity)current->CommitMetadataBytes<decltype(exact)::value>(stamp,nullptr,extra,old);
    for(const auto &p:retired)if(p.second->rgbaVersionCapacity)p.second->CommitMetadataBytes<decltype(exact)::value>(stamp,nullptr,extra,old);
    if(initialRgba) {
      uint64_t peak=old;add(peak,extra);add(peak,initialMinimum);
      if(peak>initialLimit)throw AdmissionError{AdmissionCode::CapacityExceeded,stamp,{},peak,initialLimit,
          "Initial RGBA global commit metadata and backing overlap exceed capacity","Supply explicit preparation payload capacity; global containers remain unchanged"};
    }
  };
  const bool growRoots=flights>heldRoots.capacity(),growRetired=flights>retired.capacity();
  const bool resident=!growRoots && !growRetired && current && current->rgbaVersionCapacity &&
      current->frames && current->plan->world==stamp.world;
  if(resident && quotaOnly) {
    // A capacity check consumes only the conservative upper bound. There is
    // no new backing to check and no caller of the exact owner byte count.
    check(std::false_type{},0,0);
  } else {
    const uint64_t requestedRoots=growRoots?mul(flights,sizeof(heldRoots[0])):0;
    const uint64_t requestedRetired=growRetired?mul(flights,sizeof(retired[0])):0;
    check(std::true_type{},requestedRoots,requestedRetired); // no vector/scratch allocation precedes this quota gate
    decltype(heldRoots) nextRoots;decltype(retired) nextRetired;
    if(growRoots)nextRoots.reserve(flights);
    const uint64_t actualRoots=growRoots?mul(nextRoots.capacity(),sizeof(nextRoots[0])):0;
    check(std::true_type{},actualRoots,requestedRetired); // allocator capacity checked before the second reserve
    if(growRetired)nextRetired.reserve(flights);
    const uint64_t actualRetired=growRetired?mul(nextRetired.capacity(),sizeof(nextRetired[0])):0;
    check(std::true_type{},actualRoots,actualRetired); // old + both actual prospective allocations, before either swap
    static_assert(std::is_nothrow_copy_constructible<decltype(heldRoots)::value_type>::value &&
                  std::is_nothrow_copy_constructible<decltype(retired)::value_type>::value,
                  "Global commit staging copies must not allocate child owners");
    if(growRoots)nextRoots.assign(heldRoots.begin(),heldRoots.end());
    if(growRetired)nextRetired.assign(retired.begin(),retired.end());
    if(growRoots)heldRoots.swap(nextRoots);
    if(growRetired)retired.swap(nextRetired);
  }
  const uint64_t finalBytes=GlobalCommitBytes(stamp);
  if(current)current->rgbaGlobalMetadataBytes=finalBytes;
  for(const auto &p:retired)p.second->rgbaGlobalMetadataBytes=finalBytes;
  if(!resident)return GlobalCommitRoute::Other;
  return quotaOnly ? GlobalCommitRoute::ResidentQuota : GlobalCommitRoute::ResidentExact;
}
AdmissionError Error(const OwnedNativeRoot *root, const char *why) {
  return {AdmissionCode::SourceRevisionUnready,
          root ? root->snapshot.stamp : RootStamp{},
          {},
          0,
          0,
          why,
          "Reset/reprepare the explicitly bounded static renderer; no stale "
          "scene, omission or raster fallback"};
}
std::string lastError;
} // namespace
static GpuSkyCertificateCounts skyCertificateCounts;
static bool pendingUploadTrimNeeded = false;
static uint64_t pendingUploadTrimSerial = 0;
static uint64_t totalBackendUploadTrimmedBytes = 0;
static uint64_t lastBackendUploadRetainedBytes = 0;
static DisplayResult RecordGpuFrame(GpuFrameHandle owner,
                        nvrhi::IDevice *device, nvrhi::ICommandList *cmd,
                        uint32_t w, uint32_t h, const std::string &shaders,
                        uint64_t budget, uint32_t flights,
                        uint32_t lightCapacity, bool collectEvidence,uint32_t gpuVersions,
                        const OwnedAreaPreparationReceipt *area=nullptr,
                        std::unique_ptr<SceneInstancePreparation> instances={},
                        bool nativeTakenSky=false,bool muzzleWitness=false) {
  if(!owner){DisplayResult missing;missing.error=Error(nullptr,"Current owned native frame is missing");return missing;}
  const auto &root=owner.root;const auto frame=owner.Read();
  const auto stamp=owner.Stamp();
  const bool fixedMap=bool(owner.fixedMap);
  const auto recordStart = std::chrono::steady_clock::now();
  const bool profiling=root && root->timings.captureProfile.enabled;
  GpuRecordAttemptScope recordAttempt(profiling,recordStart);
  auto profileStart=recordStart;
  GpuFrameInfo::RecordProfile profile;
  DescriptorEvents descriptorEvents{};
  auto *descriptorTrace=profiling?&descriptorEvents:nullptr;
  auto finishPhase=[&](uint64_t &value) {
    if(profiling){const auto now=std::chrono::steady_clock::now();
      value=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(now-profileStart).count());profileStart=now;}
  };
  auto startDetail=[&] { return profiling ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}; };
  auto finishDetail=[&](uint64_t &value, std::chrono::steady_clock::time_point start) {
    if(profiling) value+=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count());
  };
  DisplayResult result;
  try {
    Check(!warmRecord96 || warmRecord96->recording,
          "A private warm command segment owns the recording gate");
    Check(!privateBackendTerminal && (!privateTransactionActive || privateTransactionCall),
          "Private GPU transaction or terminal backend owns the renderer");
    Check(!current || !current->privateMetadata || privateTransactionCall,
          "Public GPU recording requires an explicit verified reset of the private renderer");
    if (!w || !h || uint64_t(w) * h > UINT32_MAX ||
        uint64_t(w) * h > budget / 512)
      throw AdmissionError{AdmissionCode::GpuBudgetExceeded,
                           root ? stamp : RootStamp{},
                           {},
                           uint64_t(w) * h,
                           budget / 512,
                           "Render-target/history pixel lower bound exceeds "
                           "explicit GPU scope before allocation",
                           "Supply valid framebuffer dimensions and an "
                           "explicit GPU resource scope"};
    Check(root && frame.camera.valid && frame.preparedStatic,
          "Current owned camera and prepared static root required");
    auto detailStart=startDetail();
    if(fixedMap) {
      const auto mapStamp=root->snapshot.stamp;
      Check(stamp.Valid() && stamp.world==mapStamp.world && stamp.history==mapStamp.history &&
            stamp.config==mapStamp.config && stamp.membership==mapStamp.membership &&
            !frame.preparedStatic->materialUvs && frame.preparedGpuInput && owner.fixedMap->rows &&
            frame.preparedGpuInput->prepared==frame.preparedStatic &&
            frame.preparedStatic->objectLocalRigid==(!owner.fixedMap->rows->moverSources.empty() ||
                frame.preparedStatic->unifiedSkinSlots != 0 || owner.fixedMap->unifiedRigid) &&
            (!root->emission.Enabled() ||
                (frame.preparedEmission && owner.fixedLights &&
                 owner.fixedMap->emission.emissiveCount==frame.preparedEmission->triangles.size())) &&
            !root->sky.Enabled(),
            "Compiled map frame does not match the sealed map scope");
    } else {
      Check(StaticPreparationMatchesWithOwnedArea(*root,*frame.preparedStatic,area),
            "Current geometry/material/image content does not match preparation");
    }
    if(area)for(auto bits=area->ConsumedRows();bits;bits&=bits-1)++profile.ownedAreaRows;
    if(current && current->plan->world==stamp.world && current->rgbaReceiptRequired)
      Check(bool(frame.preparedStatic->RgbaMaterialReceipt()),"Enabled RGBA membership omitted its factory material receipt");
    if(current && current->plan->world==stamp.world && current->rgbaVersionCapacity && !current->rgbaReceiptRequired)
      Check(!frame.preparedStatic->RgbaMaterialReceipt() && !frame.preparedStatic->rgbaMaterials,
            "Resident-only pipeline cannot activate current material receipts or tails");
    finishDetail(profile.staticCertificate,detailStart);
    Check(!frame.preparedGpuInput ||
              frame.preparedGpuInput->prepared == frame.preparedStatic ||
              frame.preparedGpuInput->prepared == frame.preparedStatic->catalogue ||
              (frame.preparedStatic->catalogue && frame.preparedGpuInput->prepared == frame.preparedStatic->catalogue->baseStorage),
          "Current CPU upload sidecar belongs to another source preparation");
    detailStart=startDetail();
    Check(!owner.fixedLights || (owner.fixedLights->stamp==stamp &&
          owner.fixedLights->viewTime==frame.camera.time[0]),"Compiled light envelope does not match the frame");
    for(const auto &light:owner.Lights()) Check(light.identity.world==stamp.world,"Current light belongs to another world epoch");
    Check(!frame.preparedLights || PreparedSphereMatches(owner.Lights(),*frame.preparedLights),
          "Current light state does not match worker preparation");
    finishDetail(profile.lightCertificate,detailStart);
    detailStart=startDetail();
    if(root->emission.Enabled() && !fixedMap)Check(frame.preparedEmission && NativeEmissionMatches(*root,*frame.preparedStatic,*frame.preparedEmission),
                                     "Current emission does not match immutable worker preparation");
    finishDetail(profile.emissionCertificate,detailStart);
    detailStart=startDetail();
    if(root->sky.Enabled()) {
      Check(frame.preparedSky && root->sky.Valid(),"Current native sky worker certificate is stale");
      if(nativeTakenSky) {
        if(profiling)++skyCertificateCounts.nativeTaken;
      } else {
        if(profiling)++skyCertificateCounts.walked;
        Check(NativeSkyMatches(*root,*frame.preparedStatic,*frame.preparedSky),
              "Current native sky worker certificate is stale");
      }
    }
    finishDetail(profile.skyCertificate,detailStart);
    Check(!frame.camera.flipProjection && !frame.camera.eye &&
              frame.camera.stereoSeparation == 0 && !frame.camera.flags,
          "Unsupported first-image camera override/stereo view");
    Check(!pending, "Previous GPU frame has no submission receipt");
    Check(flights >= 2,
          "Explicit GPU publication capacity requires at least two slots");
    if(!gpuVersions)gpuVersions=flights;
    if(gpuVersions<2 || gpuVersions>flights)
      throw AdmissionError{AdmissionCode::CapacityUnconfigured,stamp,{},gpuVersions,flights,
        "Physical GPU versions must be at least two and no greater than retained-root capacity",
        "Supply explicit root and GPU version capacities; no automatic growth"};
    auto *quotaSample=warm_timing::QuotaForBackend();
    if(quotaSample) {
      ++quotaSample->calls;
      quotaSample->begin=warm_timing::Clock();
    }
    const auto quotaRoute=ReserveGlobalCommit(flights,stamp,frame.preparedGpuInput.get(),
                                              r_cleanCommitQuota127.GetBool());
    if(quotaSample) {
      quotaSample->end=warm_timing::Clock();
      quotaSample->route=static_cast<unsigned>(quotaRoute);
    }
    finishPhase(profile.validation);
    uint64_t complete = 0;
    if (current) {
      if(current->descriptorProfiling!=profiling) {
        current->descriptorProfiling=profiling;
        for(auto &frame:current->lightFrames)frame->retiredEvents.fill(0);
      }
      if(warmRecord96) complete=warmRecord96->complete;
      else {
        PollGpuRetirement();
        complete = current->context.backend->queueGetCompletedInstance(
            nvrhi::CommandQueue::Graphics);
        current->timeline->Retire(complete, flights);
        retired.erase(
          std::remove_if(retired.begin(), retired.end(),
                         [&](const auto &r) { return r.first <= complete; }),
          retired.end());
      heldRoots.erase(
          std::remove_if(heldRoots.begin(), heldRoots.end(),
                         [&](const auto &r) { return r.first <= complete; }),
          heldRoots.end());
      }
    }
    if (heldRoots.size() >= flights)
      throw AdmissionError{AdmissionCode::CapacityExhausted,
                           stamp,
                           {},
                           heldRoots.size(),
                           flights,
                           "Pending owned-root capacity exhausted",
                           "Provide explicit capacity; no wait or overwrite"};
    if (current && current->plan->world != stamp.world) {
      Check(retired.size() + 1 < flights,
            "Retired static scene capacity exhausted");
      retired.push_back({current->lastSubmission, current});
      current.reset();
    }
    const auto request = reconstruction::Select(w,h,fixedMap);
    if (!current) {
      current = std::make_shared<Pipeline>(owner, device, cmd, request.width,request.height, shaders,
          budget, flights, lightCapacity, gpuVersions, GlobalCommitBytes(stamp),
          !owner.overlay && !privateTransactionCall);
      if (fixedMap) pendingUploadTrimNeeded = true;
    }
    current->descriptorProfiling=profiling;
    Check(!current->requiresReset && current->Matches(frame, w, h, fixedMap) &&
          (!fixedMap || !current->committedRoot || current->committedRoot.fixedMap==owner.fixedMap),
          "Static geometry/material source or target changed; explicit new "
          "preparation required");
    Check(current->physicalVersions==gpuVersions,
          "Physical GPU version capacity changed; explicit renderer reset required");
    auto &p = *current;
    if (p.reconstructionRequest != request) {
      p.reconstructionRequest = request;
      p.reconstructionTargets.ForgetFailure();
      p.refusedExtent = {};
    }
    auto rr = request;
    if (p.reconstructionTargets.FailedFor(request))
      rr = {reconstruction::Mode::Off,w,h,w,h};
    if (fixedMap && (rr.width != p.width || rr.height != p.height)) {
      if (p.refusedExtent != rr) {
        if (p.ChangePixelExtent(rr,budget,cmd)) {
          complete = p.context.backend->queueGetCompletedInstance(nvrhi::CommandQueue::Graphics);
          p.timeline->Retire(complete,flights);
          common->Printf("PT pixel extent: root=%llu render=%ux%u display=%ux%u pixelBytes=%llu\n",
              (unsigned long long)stamp.root,p.width,p.height,w,h,
              (unsigned long long)p.resources->pixels.Bytes());
        } else {
          p.refusedExtent = rr;
          common->Warning("PT pixel extent %ux%u unavailable; keeping %ux%u ordinary beauty",
              rr.width,rr.height,p.width,p.height);
        }
      }
      if (rr.width != p.width || rr.height != p.height)
        rr.mode = reconstruction::Mode::Off;
    }
    w = p.width;
    h = p.height;
    EmissionDifference emissionDifference;
    if(profiling && !fixedMap)emissionDifference=CompareEmissionMaterials(
        p.committedRoot && p.committedRoot.Read().preparedEmission?p.committedRoot.Read().preparedEmission.get():nullptr,
        root->emission.Enabled()?frame.preparedEmission.get():nullptr);
    Check(p.emissionCapacity==(root->emission.Enabled()?root->emission.triangles:0),
          "Emissive resource capacity changed; explicit renderer reset required");
    auto &input = *p.plan->arena;
    auto skinAppend=p.skin && !fixedMap?p.skin->PrepareAppend(*root):nullptr;
    if(p.skin && !fixedMap)p.skin->Validate(*root,skinAppend.get());
    Check(lightCapacity == p.lightCapacity &&
              owner.Lights().size() <= p.lightCapacity,
          "Explicit native light version capacity changed or was exceeded");
    const auto mergeStart = std::chrono::steady_clock::now();
    finishPhase(profile.setup);
    detailStart=startDetail();
    const auto *areaEmitters=fixedMap && root->emission.Enabled()?&owner.fixedMap->emission:nullptr;
    const auto previousEmitters = p.committedLighting ? p.committedLighting->compiledEmitters : nullptr;
    std::vector<fixture::PanelTarget> panels;
    if (owner.fixedLights)
      for (const auto &req : owner.fixedLights->fixturePanels) panels.emplace_back(req.corners,req.material,req.switched);
    const auto emitters = areaEmitters && frame.preparedEmission
        ? UpdateCompiledEmitters(previousEmitters, owner.unifiedRigid.get(),
            p.committedRoot.unifiedRigid.get(), *frame.preparedEmission, stamp, panels)
        : nullptr;
    static const std::vector<fixture::Pair> noMatches;
    const auto &matches = emitters ? emitters->matches : noMatches;
    const auto &previousMatches = previousEmitters ? previousEmitters->matches : noMatches;
    if (!panels.empty()) {
      Check(!frame.preparedLights && (matches.empty() || matches.size() == panels.size()),
            "PT panel resolution must precede packing");
      bool restore=false;
      for (size_t i=0;i<panels.size();++i)
        if (!panels[i].material && (matches.empty() || matches[i]==fixture::Unmatched)) {restore=true;break;}
      if (restore) {
        // Copy only on local rejection. The source packet is immutable.
        // Both the remap and the accepted predecessor must see stock values.
        auto corrected = std::make_shared<CompiledLightFrame>(*owner.fixedLights);
        fixture::RestoreUnmatched(*corrected,matches);
        owner.fixedLights = std::move(corrected);
      }
    }
    finishDetail(profile.emissionRemap,detailStart);
    detailStart=startDetail();
    const auto &currentLights=owner.Lights();
    SphereLightTable packed;
    const std::vector<NativeSphereLight> noPrevious;
    const auto &previousLights = p.committedRoot ? p.committedRoot.Lights() : noPrevious;
    Check(frame.preparedLights
              ? RemapPreparedSphereLights(currentLights, previousLights, *frame.preparedLights, packed)
              : PackSphereLights(currentLights, previousLights, packed),
          "Current native sphere mapping rejected");
    finishDetail(profile.analyticRemap,detailStart);
    auto available = std::find_if(
        p.lightFrames.begin(), p.lightFrames.end(),
        [&](const auto &frame) { return frame->storage->CanWrite(complete); });
    if (available == p.lightFrames.end())
      throw AdmissionError{
          AdmissionCode::CapacityExhausted,
          stamp,
          {},
          p.lightFrames.size(),
          p.lightFrames.size(),
          "Physical GPU publication bundles exhausted",
          "Provide explicit gpu_scene_versions within the byte budget or reset after completion; no wait, overwrite or partial scene"};
    auto lighting = *available;
    Check(!warmRecord96 || lighting.get()==warmRecord96->target,
          "Warm writable bundle changed before its private recording");
    if(descriptorTrace)for(size_t i=0;i<descriptorEvents.size();++i)
      descriptorEvents[i]|=lighting->retiredEvents[i];
    Check(lighting->storage->BeginWrite(complete),
          "Native light version is not writable");
    detailStart=startDetail();
    p.rgbaGlobalMetadataBytes=uint64_t(heldRoots.capacity())*sizeof(heldRoots[0])+uint64_t(retired.capacity())*sizeof(retired[0]);
    std::shared_ptr<SourceAppend> append;
    if(fixedMap && owner.fixedMap->unifiedRigid) {
      append=p.PrepareUnifiedRigidAppend(*root,owner.unifiedRigid,owner.unifiedShading,
          owner.unifiedTotalMaterials,owner.unifiedTotalImages,budget);
    } else {
      append=p.PrepareAppend(*root,frame,budget);
      p.PrepareCurrentShading(*root,frame,budget,append);
      if(!fixedMap)p.PrepareEmissionShading(*root,frame,budget,*lighting,collectEvidence,append);
      p.PrepareSkyShading(*root,frame,budget,append);
    }
    finishDetail(profile.sourceShading,detailStart);
    if(append && descriptorTrace) {
      if(append->profileMaterialAppend)DescriptorMark(descriptorTrace,DescriptorEvent::MaterialAppend);
      if(append->profileImageAppend)DescriptorMark(descriptorTrace,DescriptorEvent::ImageAppend);
      if(append->profileEmissionUpdate)DescriptorMark(descriptorTrace,DescriptorEvent::EmissionUpdate);
      if(append->profileSkyPayload)DescriptorMark(descriptorTrace,DescriptorEvent::SkyPayload);
    }
    Check(!skinAppend || append,"New MD5 bind requires the matching coherent geometry/material append");
    if(append)append->skin=skinAppend;
    std::shared_ptr<const ShadingVersion> shading=append && append->newShading?append->newShading:p.shading;
    const uint32_t expectedMaterials = (fixedMap && owner.fixedMap->unifiedRigid && owner.unifiedTotalMaterials)
        ? owner.unifiedTotalMaterials
        : frame.preparedStatic->geometryCounts.responseCount;
    Check(shading && shading->materials==expectedMaterials,
          "Current geometry and shading cohort counts disagree");
    // Rollback restores shared owners during unwinding; reserve before the
    // guard so that its restoration cannot allocate or terminate on failure.
    lighting->scene->meshes.reserve(p.sourceMeshes->size());
    struct AppendRollback {
      Pipeline &p;std::shared_ptr<LightingFrame> frame;bool fixedMap=false,recorded=false;
      ~AppendRollback(){if(!fixedMap && !recorded && !warmRecord96){frame->scene->membership.reset();frame->scene->sourceCohort.reset();frame->scene->meshes=*p.sourceMeshes;
        frame->bindings.clear();frame->ownedBindings.clear();frame->shading.reset();}}
    } rollback{p,lighting,fixedMap};
    const auto membershipStarted=profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    if(!fixedMap)
      lighting->scene->SetMembership(*root, *p.plan,frame.preparedStatic,append?append->meshes:p.sourceMeshes);
    if(profiling)profile.membership=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-membershipStarted).count());
    if(p.skin && !fixedMap)
      p.skin->Prepare(lighting->slot,*lighting->scene,*root,p.committedRoot.get(),skinAppend.get());
    const uint64_t skinBlasBytes = p.unifiedSkin ? p.unifiedSkin->TotalBlasBytes() : (p.skin ? p.skin->BlasBytes() : 0);
    const uint64_t occupied=p.knownGpuBytes+(append?append->addedGpuBytes:0)+skinBlasBytes+
        p.MaterialUvBytes()+p.glass.Bytes()+p.spectrum.Bytes();
    if(occupied>budget)throw AdmissionError{AdmissionCode::GpuBudgetExceeded,stamp,{},occupied,budget,"Current and retained GPU scope exceeds capacity before UV publication","Supply explicit scoped capacity"};
    const bool uvBindingChanged=lighting->materialUv.Prepare(p.context,*lighting->scene,*p.resources,*root,*frame.preparedStatic,budget-occupied,descriptorTrace);
    if(uvBindingChanged)lighting->scene->Bind(*p.resources,p.stages);
    if(skinBlasBytes>budget-std::min(budget,p.knownGpuBytes))
      throw AdmissionError{AdmissionCode::GpuBudgetExceeded,stamp,{},p.knownGpuBytes+skinBlasBytes,budget,
        "MD5 current/retired AS plus existing GPU scope exceeds capacity","Supply explicit scoped capacity; no recording or history promotion"};
    lighting->descriptorSetsCreated=lighting->descriptorVersionsReused=0;
    lighting->descriptorNs=0;
    if(uvBindingChanged || lighting->bindings.empty() || lighting->shading!=shading)lighting->Rebind(*lighting->scene,*p.resources,p.stages,shading,profiling,descriptorTrace);
    else DescriptorMark(descriptorTrace,DescriptorEvent::NoCallReuse);
    profile.descriptors=lighting->descriptorNs/1000;
    detailStart=startDetail();
    const auto *fixedEmitters = emitters ? &emitters->packed : areaEmitters;
    const auto *priorFixedEmitters = previousEmitters ? &previousEmitters->packed : areaEmitters;
    const bool emitterTransition = emitters != previousEmitters;
    const uint32_t fixedPrefix = fixedEmitters ? fixedEmitters->emissiveCount : 0;
    const uint32_t previousPrefix = priorFixedEmitters ? priorFixedEmitters->emissiveCount : 0;
    if(fixedEmitters) {
      Check(uint64_t(fixedPrefix)+packed.records.size()<=p.lightCapacity &&
            uint64_t(previousPrefix)+packed.previousToCurrent.size()<=p.lightCapacity &&
            (!p.committedRoot || p.committedRoot.fixedMap==owner.fixedMap),
            "Compiled emitters and native analytic suffix exceed the publication");
      for (auto &light : packed.records)
        if (light.previousIndex != UINT32_MAX) light.previousIndex += previousPrefix;
      for (auto &index : packed.previousToCurrent)
        if (index != UINT32_MAX) index += fixedPrefix;
      for (auto &index : packed.currentToPrevious)
        if (index != UINT32_MAX) index += previousPrefix;
      lighting->packed=std::move(packed);
    } else if(root->emission.Enabled()) {
      const uint64_t total=frame.preparedEmission->triangles.size()+packed.records.size();
      if(total>p.lightCapacity)throw AdmissionError{AdmissionCode::CapacityExceeded,stamp,{},total,p.lightCapacity,
        "Combined analytic/emissive light capacity exhausted","Supply explicit combined capacity; no recording or history promotion"};
      const auto *previousEmission=p.committedRoot?p.committedRoot.Read().preparedEmission.get():nullptr;
      const int mode=warm_timing::EmissionMeasurementMode();
      bool useOrdinal=mode==2;

      auto *sample=mode ? warm_timing::EmissionForBackend() : nullptr;
      bool exact=false;
      if(sample) {
        auto timingStamp=[](const RootStamp &s) -> warm_timing::Root {return {s.world,s.config,s.history,s.root,s.membership};};
        ++sample->calls;
        sample->mode=mode;
        sample->attempted=timingStamp(stamp);
        sample->previous=p.committedRoot ? timingStamp(p.committedRoot.Stamp()) : warm_timing::Root{};
        sample->previousSerial=p.timeline->CommittedSerial();
        sample->currentCount=frame.preparedEmission->triangles.size();
        sample->previousCount=previousEmission ? previousEmission->triangles.size() : 0;
        sample->begin=warm_timing::Clock();
      }
      const bool packedEmission=useOrdinal && p.committedRoot
          ? PackCombinedEmissionLightsWithOrdinalMatch(frame.preparedEmission.get(),previousEmission,
                packed,lighting->combined,stamp,p.committedRoot.Stamp(),&exact)
          : PackCombinedEmissionLights(frame.preparedEmission.get(),previousEmission,packed,lighting->combined);
      if(sample) {
        sample->end=warm_timing::Clock();
        sample->exact=exact;
        sample->packed=packedEmission;
      }
      Check(packedEmission,"Combined current/previous emissive identity or lookup packing failed");
      lighting->packed=std::move(lighting->combined.packed);
    } else lighting->packed = std::move(packed);
    finishDetail(profile.emissionRemap,detailStart);
    lighting->version = stamp.root;
    lighting->previousCount =
        p.committedLighting
            ? previousPrefix+uint32_t(p.committedLighting->packed.records.size())
            : 0;
    input.lightCount = fixedPrefix+uint32_t(lighting->packed.records.size());
    const auto &emissionTables=fixedEmitters?*fixedEmitters:lighting->combined;
    detailStart=startDetail();
    RootSnapshot publicSnapshot;
    const bool currentInstances=!owner.overlay && instances &&
        instances->Matches(root,root->snapshot,frame.preparedStatic);
    if(!fixedMap && !owner.overlay && !currentInstances) {
      const auto snapshotCopyStart=startDetail();
      publicSnapshot = [&] {
        GpuStageAttemptScope copy(profiling,gpuAttemptProfile.snapshotCopy,
            uint64_t(root->snapshot.instances.size()),
            uint64_t(root->snapshot.instances.size())*sizeof(InstanceSnapshot));
        auto result=root->snapshot;
        copy.Complete();
        return result;
      }();
      finishDetail(profile.sceneSnapshotCopyUs,snapshotCopyStart);
      if(profiling) {
        profile.sceneSnapshotCopies=1;
        profile.sceneSnapshotRows=uint64_t(publicSnapshot.instances.size());
        profile.sceneSnapshotBytes=uint64_t(publicSnapshot.instances.size())*sizeof(InstanceSnapshot);
      }
      publicSnapshot.requiredLightCount = input.lightCount;
      publicSnapshot.requiredLightVersion = lighting->version;
    } else if(owner.overlay) {
      profile.sceneSnapshotBorrows=1;
      profile.sceneSnapshotBorrowedRows=uint64_t(root->snapshot.instances.size());
    } else {
      profile.sceneInstanceSnapshotBorrows=1;
    }
    const RootSnapshot &snapshot=fixedMap || owner.overlay || currentInstances?root->snapshot:publicSnapshot;
    auto publicationOwner =
        std::make_shared<std::pair<std::shared_ptr<StaticGpuScene>,
                                   std::shared_ptr<const OwnedNativeRoot>>>(
            lighting->scene, root);
    const uint32_t drawables = fixedMap ? owner.fixedMap->rows->drawables+(owner.unifiedRigid ? owner.unifiedRigid->activeSlots : (owner.fixedMovers ? owner.fixedMovers->active : 0))+owner.ActiveSkinCount() : currentInstances ? instances->DrawableCount() : uint32_t(std::count_if(
        snapshot.instances.begin(), snapshot.instances.end(),
        [](const auto &i) { return !i.completedEmptyStaticArea; }));
    SceneResources resources;
    resources[GeometryTable] = {stamp, lighting->version, drawables,
                                publicationOwner, lighting->storage};
    resources[Tlas] = resources[GeometryTable];
    resources[Materials] = {stamp, shading->responseStorage?shading->responseContentVersion:shading->version,
        shading->materials, shading, shading->responseStorage};
    resources[Lights] = {stamp, lighting->version, input.lightCount,
                         lighting, lighting->storage};
    std::vector<PreparedMesh> meshes;
    if(!fixedMap && !currentInstances)for (const auto &member : frame.preparedStatic->members)
      if (member.triangleCount)
        meshes.push_back({member.instance.source, member.certificate});
    Check(p.timeline->Capture(stamp) == SceneResult::Ok,
          "Current renderer root stamp rejected");
    if(profiling || owner.overlay) {
      profile.sceneMeshCandidates=currentInstances?instances->MeshCandidates():uint64_t(meshes.size());
      profile.sceneDrawableRows=drawables;
      const auto previous=p.timeline->Committed();
      profile.scenePreviousRows=previous?uint64_t(previous->Instances().size()):0;
      profile.scenePreviousIndexedRows=previous?previous->IndexedRows():0;
    }
    std::shared_ptr<const ScenePublication> publication;
    const auto sealStart=startDetail();
    {
      GpuStageAttemptScope seal(profiling,gpuAttemptProfile.sceneSeal,
          uint64_t(snapshot.instances.size()),0);
      SceneResult prepared=SceneResult::InvalidSnapshot;
      bool consumed=false;
      if(currentInstances) {
        const auto rows=instances->Rows(),sources=instances->SourceGroups();
        const auto workspace=instances->WorkspaceBytes(),meshWorkspace=instances->MeshWorkspaceBytes();
        consumed=p.timeline->TryPrepareCurrentInstances(root,snapshot,frame.preparedStatic,input.lightCount,lighting->version,
            resources,instances,publication,prepared);
        if(consumed) {
          profile.sceneInstancePreparedRows=rows;profile.sceneInstanceSources=sources;
          profile.sceneInstanceWorkspaceBytes=workspace;profile.sceneMeshWorkspaceBytes=meshWorkspace;
        }
      }
      if(fixedMap) {
        prepared=p.timeline->PrepareFixedMap(stamp,input.lightCount,lighting->version,
            owner.fixedMap->rows,resources,publication,owner.fixedMovers,
            owner.ActiveSkinCount() + (owner.unifiedRigid ? owner.unifiedRigid->activeSlots : 0u));
        consumed=true;
      }
      if(!consumed) {
        if(currentInstances) {
          // An optional authority miss still reaches the original public gate
          // with its original temporary snapshot and mesh-candidate ownership.
          const auto snapshotCopyStart=startDetail();
          GpuStageAttemptScope copy(profiling,gpuAttemptProfile.snapshotCopy,
              uint64_t(root->snapshot.instances.size()),uint64_t(root->snapshot.instances.size())*sizeof(InstanceSnapshot));
          publicSnapshot=root->snapshot;copy.Complete();
          finishDetail(profile.sceneSnapshotCopyUs,snapshotCopyStart);
          publicSnapshot.requiredLightCount=input.lightCount;publicSnapshot.requiredLightVersion=lighting->version;
          profile.sceneSnapshotCopies=1;profile.sceneSnapshotRows=publicSnapshot.instances.size();
          profile.sceneSnapshotBytes=publicSnapshot.instances.size()*sizeof(InstanceSnapshot);profile.sceneInstanceSnapshotBorrows=0;
          for(const auto &member:frame.preparedStatic->members)if(member.triangleCount)
            meshes.push_back({member.instance.source,member.certificate});
        }
        prepared=owner.overlay
            ?p.timeline->PrepareBorrowedWithPackedLights(snapshot,input.lightCount,lighting->version,meshes,resources,publication)
            :p.timeline->Prepare(publicSnapshot,meshes,resources,publication);
      }
      Check(prepared == SceneResult::Ok,
            "Current GPU scene publication incompatible");
      seal.Complete();
    }
    finishDetail(profile.sceneSealUs,sealStart);
    if(profiling || owner.overlay) profile.scenePublishedRows=uint64_t(publication->Instances().size());
    finishDetail(profile.scenePrepare,detailStart);
    const auto scales = CurrentPtLightScales();
    const auto previousScales = lastInfo.lightScales;
    const bool scalesChanged = !(scales == previousScales);
    // A cached path can retain a rigid anchor's old BSDF without fetching its
    // response again. Discard that history for the accepted switch frame.
    const bool decalChanged = p.committedLighting && owner.unifiedRigid &&
        p.committedLighting->decalValues != owner.unifiedRigid->decalValues;
    const uint64_t overrideRevision = p.materialOverrides ? MaterialOverrideRevision() : 0;
    const bool overrideChanged = overrideRevision != p.acceptedMaterialOverrideRevision;
    const bool interactionChanged = p.frames != 0 &&
        ((owner.fixedLights && (!p.committedRoot.fixedLights ||
          owner.fixedLights->fixtureRevision != p.committedRoot.fixedLights->fixtureRevision ||
          owner.fixedLights->dynamicLightRevision != p.committedRoot.fixedLights->dynamicLightRevision ||
          matches != previousMatches)) ||
         overrideChanged || decalChanged || RigidInteractionChanged(owner.unifiedRigid.get(), p.unifiedRigidSlots) ||
         (scales.emissive > 0.0f && AreaArtworkChanged(owner.unifiedRigid.get(),
             p.committedRoot.unifiedRigid.get())));
    const auto& currentView = frame.camera;
    const auto& acceptedViewForHistory = p.previousCamera;
    const bool shotChanged = currentView.scriptCamera != acceptedViewForHistory.scriptCamera ||
        currentView.scriptPlayback != acceptedViewForHistory.scriptPlayback || currentView.scriptSegment != acceptedViewForHistory.scriptSegment;
    float translationSquared = 0.0f, forwardAgreement = 0.0f;
    for (unsigned axis = 0; axis < 3; ++axis) {
      const float delta = currentView.origin[axis] - acceptedViewForHistory.origin[axis];
      translationSquared += delta * delta;
      forwardAgreement += currentView.axes[0][axis] * acceptedViewForHistory.axes[0][axis];
    }
    const bool cut = shotChanged || currentView.viewId != acceptedViewForHistory.viewId || currentView.eye != acceptedViewForHistory.eye ||
        translationSquared > 256.0f * 256.0f || forwardAgreement < 0.5f;
    // Replay must use the same specular proposal as the frame that produced
    // the reservoir. Only an accepted frame can establish the new RR history.
    p.recordedFullReflections = r_PTreflectionquality.GetBool();
    const bool useHistory = p.pixelHistoryValid && !cut && !scalesChanged && !interactionChanged &&
        p.recordedFullReflections == p.acceptedFullReflections;
    if (shotChanged && cvarSystem->GetCVarBool("g_debugCinematic"))
      common->Printf("PT camera cut: frame=%d root=%llu camera=%u playback=%llu segment=%d\n",
          idLib::frameNumber, (unsigned long long)stamp.root, currentView.scriptCamera,
          (unsigned long long)currentView.scriptPlayback, currentView.scriptSegment);
    auto primary = PrimaryControls(useHistory, input),
         settings = Settings(uint32_t(p.frames)),
         native = NativeControls(0, input),
         push = NativePush(input, uint32_t(p.frames));
    settings[0] = useHistory ? 1u : 0u;
    if (!p.recordedFullReflections) settings[2] |= 0x00800000u; // RcpFullReflections
    const uint32_t textureCount=shading->images.empty()?input.TextureCount():uint32_t(shading->images.size());
    primary[16] = Word(float(textureCount));
    primary[400] = Word(owner.unifiedSkinned ? owner.unifiedSkinned->viewmodelNearPlane : 0.0f); // ProducerReservedTail[0].x
    // RcpSettings.options: only the sealed compiled-map cutout route enables
    // the existing alpha-aware finite shadow query in Direct.
    if(fixedMap && owner.fixedMap->cutouts)settings[2] |= 0x40000000u;
    push[15]=shading->materials;
    if (p.ordinary) {
      primary[17] = Word(1);
      primary[19] = Word(float(4131u | 4u | 8u | 16u | 128u));
      push[10] |= 16 | 32 | 128;
    }
    // Use the prototype's continuous grazing correction for the live receiver.
    float primaryFlags;
    std::memcpy(&primaryFlags, &primary[19], sizeof(primaryFlags));
    primary[19] = Word(float(uint32_t(primaryFlags) | 8192u));
    push[0] = w;
    push[1] = h;
    push[2] = w * h;
    push[7] = push[8] = 0;
    push[9] = input.lightCount;
    push[10] |= 2 | 0x10000000u;
    push[11] = textureCount;
    push[16] = input.lightCount;
    push[17] = p.staticPositionCount;
    push[18] = p.staticIndexCount;
    push[19] = p.staticMaterialCount;
    push[20] = push[21] = push[22] = 0;
    const uint32_t activeRigidVertices = (fixedMap && owner.fixedMap->unifiedRigid)
        ? (append ? append->unifiedVertexHighwater : p.unifiedRigidVertexHighwater)
        : frame.preparedStatic->geometryCounts.pools[2].x;
    const uint32_t activeRigidIndices = (fixedMap && owner.fixedMap->unifiedRigid)
        ? (append ? append->unifiedIndexHighwater : p.unifiedRigidIndexHighwater)
        : frame.preparedStatic->geometryCounts.pools[2].y;
    const uint32_t activeRigidFacts = (fixedMap && owner.fixedMap->unifiedRigid)
        ? (append ? append->unifiedFactHighwater : p.unifiedRigidFactHighwater)
        : frame.preparedStatic->geometryCounts.pools[2].z;
    if (frame.preparedStatic->objectLocalRigid) {
      push[23] = activeRigidVertices;
      push[24] = activeRigidIndices;
      push[25] = activeRigidFacts;
      push[26] = frame.preparedStatic->rigidCount;
    }
    if(lighting->scene->materialUvs && lighting->scene->materialUvs->rigidPool) {
      push[23]=lighting->scene->materialPools[2].extent;
      push[24]=uint32_t(lighting->scene->materialUvs->indices.size());
    }
    if (p.unifiedSkin && owner.unifiedSkinned && !owner.unifiedSkinned->activeSlots.empty()) {
      push[26] = frame.preparedStatic->rigidCount;
      push[27] = uint32_t(owner.unifiedSkinned->activeSlots.size());
      push[28] = owner.unifiedSkinned->triangles.extent;
      push[29] = owner.unifiedSkinned->bindIndexHighwater;
      push[30] = owner.unifiedSkinned->outputVertexHighwater;
    } else if (p.skin && !fixedMap) {
      const auto &s = *p.skin->slots.at(lighting->slot);
      push[26] = s.rigids;
      push[27] = uint32_t(s.rows.size());
      push[28] = s.triCount;
      push[29] = lighting->scene->skinIndices;
      push[30] = s.extent;
    }
    push[35] = (useHistory ? 0x80000000u : 0u) | lighting->previousCount;
    push[47] = push[48] = 0;
    // A compiled true miss has no authored environment. Aperture hits use
    // their own local cube records and brightness below.
    if (fixedMap) push[10] &= ~4u;
    if (fixedMap && owner.fixedMap->liquidPools) {
      primary[404] = Word(1.0f); // ProducerReservedTail[1].x
      push[10] |= gpu::CompiledDecalWetEnabled;
    }
    push[50] = Word(fixedMap ? 0.f : scales.sky);
    push[54] = Word(0);
    const float emissionCalibration = root->emission.Enabled() ? root->emission.scale : 1.f;
    const float emissionScale = emissionCalibration * scales.emissive;
    const float emissiveViewScale = emissionCalibration * CurrentPtEmissiveViewGain();
    primary[403] = Word(emissiveViewScale); // ProducerReservedTail[0].w
    primary[1152/4+2] = Word(emissionScale);
    push[31] = Word(emissionScale);
    primary[402] = Word(scales.emissiveMapContrast); // ProducerReservedTail[0].z
    push[51] = Word(scales.emissiveMapContrast);
    if(root->emission.Enabled()) {
      push[55]=Word(root->emission.blackFloor);
      push[6]=0;push[7]=emissionTables.emissiveCount;push[8]=emissionTables.emissiveCount;
      push[9]=input.lightCount-emissionTables.emissiveCount;
      push[47]=emissionTables.cdfCount?(0x80000000u|emissionTables.cdfCount):0;
      push[48]=emissionTables.lookupCapacity?(0x80000000u|emissionTables.lookupCapacity):0;
      native[7] = Word(useHistory && p.committedRoot && p.committedRoot.root->emission.Enabled()
          ? p.committedRoot.root->emission.scale * previousScales.emissive : emissionScale);
    }
    native[5] = lighting->previousCount;
    // Each captured root publishes a new light version. Never assert the
    // prototype's same-publication shortcut for a merely consecutive frame.
    p.CameraWords(primary, push, native, frame.camera, useHistory);
    const bool reconstruct = frame.camera.valid &&
        p.reconstructionTargets.Prepare(device,rr,shaders,
            budget-std::min(budget,occupied+p.MaterialUvBytes()),p.resources->bindlessLayout);
    p.recordedReconstruction = false;
    p.recordedReconstructionMode = rr.mode;
    p.recordedJitterX = reconstruct ? reconstruction::Jitter(stamp.root, 2) : 0.0f;
    p.recordedJitterY = reconstruct ? reconstruction::Jitter(stamp.root, 3) : 0.0f;
    if (reconstruct) {
      F4(primary, 1568, p.recordedJitterX, p.recordedJitterY, 1, 0); // RayReconstructionInfo
    }
    push[52] = Word(useHistory ? p.acceptedJitterX : 0.0f);
    push[53] = Word(useHistory ? p.acceptedJitterY : 0.0f);
    primary[1360/4+1] = Word(shading->compiledSkyApertures
        ? shading->nativeSky->settings.brightness * scales.sky : scales.sky);
    if (shading->compiledSkyApertures) {
      push[54] = primary[1360/4+1];
      settings[2] |= 32768u; // Fresh sky contribution, outside temporal/spatial seed replay.
    }
    if(root->sky.Enabled()) {
      const auto &sky=*shading->nativeSky;
      float availability;std::memcpy(&availability,&primary[19],4);
      uint32_t bits=uint32_t(availability);bits=sky.settings.environment?(bits|4096u):(bits&~4096u);
      const float skyBrightness = sky.settings.brightness * scales.sky;
      primary[19]=Word(float(bits));primary[1360/4+1]=Word(skyBrightness);
      push[10]=sky.settings.environment?(push[10]|4u):(push[10]&~4u);push[54]=Word(skyBrightness);
      native[22]=sky.settings.cached?shading->skyRadianceEpoch:0;native[23]=shading->skyPolicy;
      // The optional compact sky suffix stores response instead of its
      // primitive ID. A newly projected film can cover its old dry anchor.
      // Keep that private policy on seed replay while wet projections exist.
      if (fixedMap && owner.fixedMap->liquidPools && owner.unifiedRigid &&
          owner.unifiedRigid->projectedDecals && (owner.unifiedRigid->projectedDecals->front().w & gpu::ProjectedWetFlag)!=0u) {
        native[22]=0;
        native[23]=0;
      }
    }
    p.ReserveCommit(append.get(),stamp);
    Check(heldRoots.size()<heldRoots.capacity(),"Submission root metadata was not reserved before recording");
    Check(p.timeline->Record(publication, {lighting->storage}) ==
              SceneResult::Ok,
          "Current renderer publication record failed");
    recordAttempt.TimelineRecorded();
    pending = current;
    pendingRoot = owner;
    pendingLighting = lighting;
    pendingCompiledEmitters = emitters;
    pendingSource=append;rollback.recorded=true;
    pendingCommand=cmd;
    if(privateTransactionCall) {
      auto diagnosticCapacity=std::move(pendingInfo.greenAlphaTextureSlots);
      diagnosticCapacity.clear();pendingInfo={};
      pendingInfo.greenAlphaTextureSlots=std::move(diagnosticCapacity);
    } else pendingInfo = {};
    if (emitters && emitterTransition) {
      pendingInfo.layeredChangedRows = emitters->layeredChangedRows;
      pendingInfo.layeredChangedTriangles = emitters->layeredChangedTriangles;
      pendingInfo.layeredNormalizedTriangles = fixedPrefix;
    }
    pendingInfo.descriptorSetsCreated=lighting->descriptorSetsCreated;
    pendingInfo.descriptorVersionsReused=lighting->descriptorVersionsReused;
    pendingInfo.responsePoolUsed=shading->responseStorage==lighting->storage;
    pendingInfo.responsePoolAllocated=append && append->installPooledResponse;
    pendingInfo.descriptorEvents=descriptorEvents;
    pendingInfo.emissionDifference=emissionDifference;
    pendingInfo.stamp = stamp;
    pendingInfo.lightScales = scales;
    pendingInfo.lightScalesChanged = scalesChanged;
    pendingInfo.interactionResponseChanged = interactionChanged;
    pendingInfo.materialOverrideRevision = overrideRevision;
    pendingInfo.emissiveCount=emissionTables.emissiveCount;
    if(frame.preparedEmission) {
      pendingInfo.staticEmissiveCount=frame.preparedEmission->staticTriangles;
      pendingInfo.rigidEmissiveCount=(emitters && emitters->emission) ? emitters->emission->rigidTriangles : frame.preparedEmission->rigidTriangles;
    }
    pendingInfo.skyRadianceEpoch=shading->skyRadianceEpoch;pendingInfo.skyVisibilityEpoch=shading->skyVisibilityEpoch;pendingInfo.skyPolicy=shading->skyPolicy;
    pendingInfo.emissiveDistributionCount=emissionTables.cdfCount;
    pendingInfo.emissiveLookupCapacity=emissionTables.lookupCapacity;
    pendingInfo.timings = root->timings;
    if(frame.workerTimings) {
      const auto &t=*frame.workerTimings;
      pendingInfo.timings.sourcePrepareUs=t.sourcePrepareUs;
      pendingInfo.timings.lightPrepareUs=t.lightPrepareUs;
      pendingInfo.timings.coldJoinUs=t.coldJoinUs;
      pendingInfo.timings.sourceWorker=t.sourceWorker;
      pendingInfo.timings.lightWorker=t.lightWorker;
      pendingInfo.timings.sourceReused=t.sourceReused;
    }
    pendingInfo.copies=root->copies;
    pendingInfo.timings.mergeUs =
        uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                     std::chrono::steady_clock::now() - mergeStart)
                     .count());
    pendingInfo.nativeMembers = uint32_t(root->products.size());
    pendingInfo.arenaVertices=activeRigidVertices;
    pendingInfo.arenaIndices=activeRigidIndices;
    const auto &sourceCatalogue=frame.preparedStatic->catalogue?frame.preparedStatic->catalogue:frame.preparedStatic;
    for(const auto &b:sourceCatalogue->rigidBatches)pendingInfo.arenaSources+=uint32_t(b->packed->members.size());
    if (fixedMap && owner.fixedMap->unifiedRigid) {
      pendingInfo.arenaSources = uint32_t(p.unifiedRigidBlases.size() + (append ? append->unifiedBlases.size() : 0));
      pendingInfo.newSourceBatches = append ? uint32_t(append->unifiedBlases.size()) : 0;
    } else {
      pendingInfo.newSourceBatches=append?uint32_t(append->batches.size()):0;
    }
    const auto countsAsMoving=[](const PublishedInstance& instance) {
      return instance.continuous &&
             std::memcmp(&instance.current.transform,&instance.previous,sizeof(instance.previous))!=0;
    };
    if(fixedMap) {
      pendingInfo.rigidChildren = owner.unifiedRigid ? owner.unifiedRigid->activeSlots : publication->ActiveMovers();
      pendingInfo.nativeMembers=uint32_t(publication->Instances().size())+pendingInfo.rigidChildren;
      if (owner.unifiedRigid) {
        for (const auto &delta : owner.unifiedRigid->slotDeltas) {
          if (delta.active && delta.continuous &&
              std::memcmp(&delta.currentTransform, &delta.previousTransform, sizeof(delta.previousTransform)) != 0)
            ++pendingInfo.movingChildren;
        }
      } else {
        for (uint32_t row : publication->ChangedMovers()) {
          if (!countsAsMoving(publication->FixedMover(row))) continue;
          ++pendingInfo.movingChildren;
          if ((row >= owner.fixedMap->firstFileDoor && row < owner.fixedMap->endFileDoors) ||
              (row >= owner.fixedMap->firstSkinDoor && row < owner.fixedMap->endSkinDoors))
            ++pendingInfo.movingFileDoors;
        }
      }
    } else {
      pendingInfo.rigidChildren=frame.preparedStatic->rigidCount;
      for(const auto& draw:frame.preparedStatic->draws)
        if(draw.rigid && countsAsMoving(publication->Instances().at(draw.parent)))
          ++pendingInfo.movingChildren;
    }
    pendingInfo.predecessorSerial = publication->PredecessorSerial();
    pendingInfo.bank = publication->WorkBank();
    pendingInfo.rootCapacity=flights;pendingInfo.gpuVersions=gpuVersions;
    pendingInfo.lightVersion = lighting->version;
    pendingInfo.lightSlot = lighting->slot;
    pendingInfo.lightCount = input.lightCount;
    pendingInfo.previousLightCount = lighting->previousCount;
    pendingInfo.nativeTime = frame.camera.time[0];
    pendingInfo.nativeTimeFast = frame.camera.time[1];
    std::copy(frame.camera.origin, frame.camera.origin + 3,
              pendingInfo.cameraOrigin);
    pendingInfo.completedBeforeRecord = complete;
    pendingInfo.knownGpuBytes = p.knownGpuBytes;
    pendingInfo.knownGpuBytes+=p.MaterialUvBytes()+p.reconstructionTargets.Bytes();
    if(append)pendingInfo.knownGpuBytes+=append->addedGpuBytes;
    pendingInfo.materialCount=shading->materials;pendingInfo.imageCount=uint32_t(shading->images.size());
    pendingInfo.shadingVersion=shading->version;
    if(collectEvidence || profiling)pendingInfo.shadingBufferAddress=shading->response->getGpuVirtualAddress();
    pendingInfo.geometryUploadBytes =
        p.frames ? 0 : p.resources->geometryUploadBytes;
    pendingInfo.CPU_plan_payload_bytes = p.plan->ownedPayloadBytes;
    pendingInfo.blasBuilds = p.frames ? 0u : uint32_t(std::count_if(p.scene->meshes.begin(),p.scene->meshes.end(),[](const auto &m){return bool(m);}));
    pendingInfo.tlasBuilds =
        frame.preparedStatic->objectLocalRigid ? 1u : (p.frames ? 0u : 1u);
    if (collectEvidence) {
      std::copy(push.begin(),push.end(),result.secondaryControls.begin());
      for(size_t i=0;i<5;++i) {
        result.secondaryLayouts[i]=p.stages.at("path")->layouts[i];
        result.secondaryBindings[i]=lighting->bindings.at("path")[publication->WorkBank()][i];
      }
      pendingInfo.tlasAddress = lighting->scene->tlas->as->getDeviceAddress();
      pendingInfo.geometryBufferHandle =
          p.resources->B("raw1")
              ->getNativeObject(nvrhi::ObjectTypes::VK_Buffer)
              .integer;
      if(p.resources->buffers.count("rigidRaw"))
        pendingInfo.rigidArenaHandle=p.resources->B("rigidRaw")->getNativeObject(nvrhi::ObjectTypes::VK_Buffer).integer;
    }
    if (owner.fixedLights) {
      const uint32_t dense = owner.fixedLights->muzzleDense;
      if (dense != UINT32_MAX) {
        pendingInfo.muzzleDense = fixedPrefix + dense;
        pendingInfo.muzzlePrevious = lighting->packed.records.at(dense).previousIndex;
      }
      if (const auto &previous = p.committedRoot.fixedLights; previous && previous->muzzleDense != UINT32_MAX) {
        const uint32_t oldDense = previous->muzzleDense;
        if (lighting->packed.previousToCurrent.at(oldDense) == UINT32_MAX)
          pendingInfo.muzzleRetired = previousPrefix + oldDense;
      }
    }
    if (collectEvidence && owner.fixedLights) {
      auto &sample = pendingInfo.compiledLight;
      sample.rows = uint32_t(currentLights.size());
      sample.missing = owner.fixedLights->missing;
      sample.unsupported = owner.fixedLights->unsupported;
      sample.eligible = lighting->packed.currentEligibleCount;
      sample.viewTime = owner.fixedLights->viewTime;
      uint32_t dense = 0;
      for (const auto &row : currentLights) {
        if (!SphereActive(row)) continue;
        if (SphereCurrentEligible(row)) {
          sample.row = row;
          sample.dense = fixedPrefix+dense;
          sample.previous = lighting->packed.records[dense].previousIndex;
          Check(sample.previous == UINT32_MAX || (sample.previous >= previousPrefix &&
              lighting->packed.previousToCurrent.at(sample.previous-previousPrefix) == sample.dense),
              "Compiled light history remap is inconsistent");
          break;
        }
        ++dense;
      }
    }
    uint64_t radiance = 1469598103934665603ull;
    for (const auto &l : collectEvidence ? currentLights : noPrevious) {
      for (uint32_t word :
           {l.identity.slot, uint32_t(l.identity.generation),
            uint32_t(l.identity.generation >> 32), Word(l.radiance[0]),
            Word(l.radiance[1]), Word(l.radiance[2])}) {
        radiance ^= word;
        radiance *= 1099511628211ull;
      }
    }
    pendingInfo.nativeRadianceHash = collectEvidence ? radiance : 0;
    if (collectEvidence)
      for (const auto &record : lighting->packed.records)
        pendingInfo.invalidatedCacheLights += (record.flags & (1u << 26)) != 0;
    pendingComplete = false;
    pendingRecorded = true;
    finishPhase(profile.publication);
    auto upload = [&](nvrhi::IBuffer *buffer, const void *data, size_t bytes) {
      const uint32_t zero[4] = {};
      cmd->writeBuffer(buffer, bytes ? data : zero,
                       bytes ? bytes : sizeof(zero));
      pendingInfo.lightUploadBytes += bytes ? bytes : sizeof(zero);
    };
    if (fixedEmitters) {
      const bool differentCurrent = lighting->compiledEmitters != emitters;
      const bool differentPrevious = lighting->previousCompiledEmitters != previousEmitters;
      const uint64_t currTopology = emitters ? emitters->topologyEpoch : 0;
      const uint64_t prevTopology = previousEmitters ? previousEmitters->topologyEpoch : 0;
      const bool sameIdentityTopology =
          currTopology != 0 &&
          (!emitterTransition || (previousEmitters && prevTopology == currTopology));
      if (differentCurrent || differentPrevious) {
        const auto &records = emitterTransition ? emitters->transitionRecords : fixedEmitters->packed.records;
        const auto &remap = (emitterTransition && !emitters->previousToCurrent.empty())
            ? emitters->previousToCurrent
            : (emitters && emitters->sharedIdentityRemap
                   ? *emitters->sharedIdentityRemap
                   : fixedEmitters->packed.previousToCurrent);
        auto prefix = [&](nvrhi::IBuffer *buffer, const auto &data) {
          if (!data.empty()) upload(buffer, data.data(), data.size() * sizeof(data.front()));
        };
        prefix(lighting->current, records);
        const bool needRemapUpload =
            !sameIdentityTopology || lighting->uploadedEmitterIdentityRemapTopology != currTopology;
        if (needRemapUpload) prefix(lighting->remap, remap);
        if (differentPrevious) prefix(lighting->previous, priorFixedEmitters->packed.records);
        if (differentCurrent) {
          prefix(lighting->emissionCdf, fixedEmitters->cdf);
          const bool needTopologyUpload =
              currTopology == 0 || lighting->uploadedEmitterTopology != currTopology;
          if (needTopologyUpload) {
            const auto &replay = (emitters && emitters->sharedReplay) ? *emitters->sharedReplay : fixedEmitters->replay;
            const auto &geometry = (emitters && emitters->sharedGeometry) ? *emitters->sharedGeometry : fixedEmitters->geometry;
            const auto &lookup = (emitters && emitters->sharedLookup) ? *emitters->sharedLookup : fixedEmitters->lookup;
            prefix(lighting->emissionReplay, replay);
            prefix(lighting->emissionGeometry, geometry);
            prefix(lighting->emissionLookup, lookup);
          }
          if (emitters && !emitters->rigidOverrides.empty()) {
            for (const auto &[slot, patches] : emitters->rigidOverrides) {
              const auto uploadedIt = lighting->uploadedRigidPatchVersion.find(slot);
              for (int emb = 0; emb < 2; ++emb) {
                const auto &patch = patches[emb];
                if (!patch.count || !patch.replay || !patch.geometry) continue;
                const uint64_t uploadedVer =
                    (!needTopologyUpload && uploadedIt != lighting->uploadedRigidPatchVersion.end())
                        ? uploadedIt->second[emb]
                        : 0;
                if (uploadedVer == patch.version) continue;
                const size_t replayBytes = patch.replay->size() * sizeof(uint32_t);
                const size_t geomBytes = patch.geometry->size() * sizeof(uint32_t);
                cmd->writeBuffer(lighting->emissionReplay, patch.replay->data(), replayBytes,
                                 uint64_t(patch.firstIndex) * 36 * sizeof(uint32_t));
                cmd->writeBuffer(lighting->emissionGeometry, patch.geometry->data(), geomBytes,
                                 uint64_t(patch.firstIndex) * 16 * sizeof(uint32_t));
                pendingInfo.lightUploadBytes += replayBytes + geomBytes;
              }
            }
          }
        }
      }
    }
    auto suffix=[&](nvrhi::IBuffer *buffer,const auto &values,uint32_t offset) {
      const size_t stride=sizeof(values.front());
      const size_t bytes=values.size()*stride;
      if(bytes) {
        cmd->writeBuffer(buffer,values.data(),bytes,uint64_t(offset)*stride);
        pendingInfo.lightUploadBytes+=bytes;
      } else if(!fixedEmitters)upload(buffer,nullptr,0);
    };
    suffix(lighting->current,lighting->packed.records,fixedPrefix);
    const std::vector<SphereLightRecord> noPreviousRecords;
    const auto &previous = p.committedLighting
                               ? p.committedLighting->packed.records
                               : noPreviousRecords;
    suffix(lighting->previous,previous,previousPrefix);
    suffix(lighting->remap,lighting->packed.previousToCurrent,previousPrefix);
    if(root->emission.Enabled() && !fixedEmitters && lighting->uploadedEmission!=frame.preparedEmission->signature) {
      auto words=[&](nvrhi::IBuffer *buffer,const Words &data){upload(buffer,data.data(),data.size()*4);};
      words(lighting->emissionReplay,lighting->combined.replay);
      words(lighting->emissionGeometry,lighting->combined.geometry);
      words(lighting->emissionCdf,lighting->combined.cdf);
      words(lighting->emissionLookup,lighting->combined.lookup);
    }
    if(append) {
      if (append->unifiedRigid) {
        p.RecordUnifiedRigidAppend(*append, cmd);
        pendingInfo.geometryUploadBytes += append->uploadBytes;
        pendingInfo.materialUploadBytes = append->shadingUploadBytes;
        pendingInfo.responseCopyBytes = append->responseCopyBytes;
        pendingInfo.blasBuilds += uint32_t(append->unifiedBlases.size());
        if (append->shadingUploadBytes + append->uploadBytes >= (4ull << 20))
          pendingUploadTrimNeeded = true;
      } else {
        p.RecordAppend(*append,cmd);
        pendingInfo.geometryUploadBytes+=append->uploadBytes;
        pendingInfo.materialUploadBytes=append->shadingUploadBytes;
        pendingInfo.responseCopyBytes=append->responseCopyBytes;
        pendingInfo.blasBuilds+=uint32_t(append->builds.size());
      }
    }
    if (overrideChanged)
      RecordMaterialOverrideChanges(cmd, p.materialOverrides, p.acceptedMaterialOverrideRevision);
    if (owner.unifiedRigid && owner.unifiedRigid->areaLayers &&
        lighting->areaLayers != owner.unifiedRigid->areaLayers) {
      const auto base = uint64_t(lighting->scene->rigidCapacity) * gpu::RigidConditionalBindingsPerSlot;
      for (const auto &row : *owner.unifiedRigid->areaLayers) {
        const auto *old = FindAreaLayer(lighting->areaLayers, row.materialIndex);
        if (old && *old == row) continue;
        cmd->writeBuffer(lighting->scene->buffers.at("rigid-conditional"), &row, sizeof(row),
                         (base + row.materialIndex) * sizeof(row));
        pendingInfo.lightUploadBytes += sizeof(row);
      }
    }
    if (owner.unifiedRigid && !owner.unifiedRigid->areaEmissionOverrides.empty() && shading && shading->response) {
      for (const auto &ov : owner.unifiedRigid->areaEmissionOverrides) {
        if (ov.materialIndex < shading->materials) {
          cmd->writeBuffer(shading->response, ov.color.data(), sizeof(float) * 3,
                           uint64_t(ov.materialIndex) * 112 + 16);
        }
      }
    }
    if (owner.unifiedRigid && owner.unifiedRigid->areaArtwork &&
        lighting->areaArtwork != owner.unifiedRigid->areaArtwork) {
      const auto base = uint64_t(lighting->scene->rigidCapacity) * gpu::RigidConditionalBindingsPerSlot;
      const auto &rows = *owner.unifiedRigid->areaArtwork;
      Check(owner.fixedMap && rows.size() == owner.fixedMap->initialAreaArtworkRows.size(),
            "Area artwork bank differs from sealed material extent");
      for (size_t i = 0; i < rows.size(); ++i) {
        const auto &row = rows[i];
        if (lighting->areaArtwork && (*lighting->areaArtwork)[i] == row) continue;
        cmd->writeBuffer(lighting->scene->buffers.at("rigid-conditional"), &row, sizeof(row),
                         (base + row.materialIndex) * sizeof(row));
      }
    }
    if (owner.unifiedRigid && !owner.unifiedRigid->flowRows.empty()) {
      const auto &rows = owner.unifiedRigid->flowRows;
      auto dst = lighting->scene->buffers.at("rigid-conditional");
      Check(rows.size()<=gpu::FlowLimit, "Opaque flow bank exceeds reserved rows");
      cmd->writeBuffer(dst, rows.data(), rows.size()*sizeof(rows[0]),
                       dst->getDesc().byteSize - gpu::FlowLimit*sizeof(rows[0]));
    }
    if (owner.unifiedRigid && owner.unifiedRigid->areaUvs && lighting->areaUvs != owner.unifiedRigid->areaUvs) {
      const auto &uvs = *owner.unifiedRigid->areaUvs;
      const auto base = uint64_t(lighting->scene->rigidCapacity) * gpu::RigidConditionalBindingsPerSlot;
      auto dst = lighting->scene->buffers.at("rigid-conditional");
      Check(owner.fixedMap && uvs.size() == owner.fixedMap->animatedAreaUvs.size(),
            "Animated UV bank differs from sealed area material extent");
      for (size_t i = 0; i < uvs.size(); ++i) {
        const auto &uv = uvs[i];
        const auto *old = lighting->areaUvs ? &(*lighting->areaUvs)[i] : nullptr;
        if (!old || !(old->head == uv.head)) {
          cmd->writeBuffer(dst, &uv.head, sizeof(uv.head), (base + uv.head.material) * sizeof(uv.head));
          pendingInfo.materialUvUploadBytes += sizeof(uv.head);
        }
        if (!old || !(old->tail == uv.tail)) {
          cmd->writeBuffer(dst, &uv.tail, sizeof(uv.tail), (base + uv.head.tail) * sizeof(uv.tail));
          pendingInfo.materialUvUploadBytes += sizeof(uv.tail);
        }
      }
    }
    if (owner.fixedLights) pendingInfo.effectCardDrops = owner.fixedLights->effectCardsDropped;
    if (owner.fixedMap && owner.unifiedRigid) {
      const auto &layout = p.plan->decalLayout;
      const auto &current = *owner.unifiedRigid;
      const auto writeRows = [&](size_t row, const gpu::Uint4* data, size_t count) {
        cmd->writeBuffer(lighting->scene->buffers.at("decals"),data,
            count*sizeof(gpu::Uint4),row*sizeof(gpu::Uint4));
      };
      const auto writePermanent = [&](size_t row, const gpu::Uint4 &value) {
        Check(row != 0 && row < layout.permanent.End(),
            "Decal receiver update exceeds sealed permanent rows");
        writeRows(row,&value,1);
      };

      if (current.decalValues && lighting->decalValues != current.decalValues) {
        const auto &values = *current.decalValues;
        const auto *before = lighting->decalValues.get();
        Check(values.size()==owner.fixedMap->decalOwners.size(),
            "Decal owner bank differs from sealed receiver charts");
        for (size_t i=0;i<values.size();++i)
          if (!before || std::memcmp(&values[i],&(*before)[i],sizeof(gpu::Uint4))!=0)
            writePermanent(owner.fixedMap->decalOwners[i].row,values[i]);
      }
      if (lighting->rigidDecalRows != current.rigidDecalRows) {
        const auto *before = lighting->rigidDecalRows.get();
        const auto *after = current.rigidDecalRows.get();
        if (before) for (const auto &[row,value] : *before) {
          if (after && after->count(row)) continue;
          writePermanent(row,{});
        }
        if (after) for (const auto &[row,value] : *after) {
          if (before) {
            const auto old = before->find(row);
            if (old!=before->end() && std::memcmp(&value,&old->second,sizeof(value))==0) continue;
          }
          writePermanent(row,value);
        }
      }

      const auto &pictures = current.worldScreenRows;
      if (std::memcmp(pictures.data(),lighting->worldScreenRows.data(),sizeof(pictures))!=0)
        writeRows(layout.pictures.first,pictures.data(),pictures.size());

      if (lighting->projectedDecals != current.projectedDecals) {
        const auto *snapshot = current.projectedDecals.get();
        Check(!snapshot || snapshot->size() <= layout.projected.count,
            "Projected decal rows exceed reserved capacity");
        layout.projected.WriteChanges(lighting->projectedDecals.get(),snapshot,writeRows);
      }
      if (owner.fixedLights && !owner.fixedLights->effectCardRows.empty()) {
        const auto &cards = owner.fixedLights->effectCardRows;
        Check(layout.ValidEffectCards(cards),"Invalid packed world effect card lights");
        writeRows(layout.effectCards.first,cards.data(),cards.size());
        pendingInfo.effectCardCount = cards.front().x;
        pendingInfo.effectCardUploadBytes = uint32_t(cards.size()*sizeof(cards.front()));
      }
      if (lighting->spectrum != current.spectrum) {
        const auto rows = [](const auto &spectrum) -> const std::vector<gpu::Uint4>* {
          return spectrum && !spectrum->spillRows.empty() ? &spectrum->spillRows : nullptr;
        };
        const auto *before = rows(lighting->spectrum);
        const auto *after = rows(current.spectrum);
        Check(!after || after->size() <= layout.spectrumSpill.count,
            "Spectrum spill rows exceed their reserved lighting range");
        if (before || after) layout.spectrumSpill.WriteChanges(before,after,writeRows);
      }

      if (lighting->worldScreenLightRows != current.worldScreenLightRows) {
        const auto *snapshot = current.worldScreenLightRows.get();
        Check(!snapshot || layout.ValidScreenLights(*snapshot),
            "Invalid packed world-screen light count");
        layout.screenLights.WriteChanges(lighting->worldScreenLightRows.get(),snapshot,writeRows);
      }
    }
    finishPhase(profile.uploads);
    if (p.unifiedSkin) {
      static const UnifiedSkinnedFrameUpdate emptySkinnedUpdate{};
      const auto &skinUpdate = owner.unifiedSkinned ? *owner.unifiedSkinned : emptySkinnedUpdate;
      uint64_t skinSrcBytes = 0;
      detailStart = startDetail();
      p.unifiedSkin->PrepareAndRecord(
          lighting->slot, *lighting->scene, skinUpdate,
          frame.preparedStatic->unifiedSkinDrawBase,
          frame.preparedStatic->unifiedSkinGeomBase,
          frame.preparedStatic->rigidCount,
          stamp.root, cmd, skinSrcBytes);
      finishDetail(profile.skinRecord, detailStart);
      const auto &s = *p.unifiedSkin->flights.at(lighting->slot);
      pendingInfo.skinChildren = s.activeInstances;
      pendingInfo.skinVertices = s.extent;
      pendingInfo.skinPreviousChildren = s.continuous;
      pendingInfo.skinBuilds = s.builds;
      pendingInfo.skinUpdates = s.updates;
      pendingInfo.skinReleased = s.released;
      pendingInfo.skinPoseUploadBytes = s.uploadBytes;
      for (const auto &d : s.dispatches) pendingInfo.skinDispatchVertices += d.vertices;
      if (!s.dispatches.empty())
        pendingInfo.skinDispatchGroups =
            (1u + (s.maxDispatchVertices - 1u) / 64u) * uint64_t(s.dispatches.size());
      pendingInfo.skinSourceUploadBytes = skinSrcBytes;
      pendingInfo.skinMetadataUploadBytes = s.metadataUploadBytes;
      pendingInfo.skinActiveTriangles = skinUpdate.triangles.instanceTriangles;
      pendingInfo.skinMetadataTriangles = skinUpdate.triangles.extent;
      pendingInfo.skinBindVertices = skinUpdate.bindVertexHighwater;
      pendingInfo.skinBindIndices = skinUpdate.bindIndexHighwater;
      pendingInfo.skinAppendedSources =
          uint32_t(skinUpdate.bindAppends.size() + skinUpdate.indexAppends.size());
      for (const auto &inst : skinUpdate.activeSlots) {
        if (inst.isViewmodel) {
          pendingInfo.weaponMask = inst.visibilityMask;
          pendingInfo.weaponContinuous = inst.continuous ? 1u : 0u;
          const auto &sb = s.slotBlases[inst.slotIndex];
          if (sb.blas && sb.blas->as) pendingInfo.weaponBlas = sb.blas->as->getDeviceAddress();
          break;
        }
      }
      if (collectEvidence) {
        pendingInfo.skinBindHandle = p.unifiedSkin->bindBuffer->getGpuVirtualAddress();
        pendingInfo.skinIndexHandle = p.unifiedSkin->indexBuffer->getGpuVirtualAddress();
        pendingInfo.skinOutputHandle = s.raw->getGpuVirtualAddress();
      }
      const uint64_t totalBlasBytes = p.unifiedSkin->TotalBlasBytes();
      pendingInfo.skinGpuBytes = p.unifiedSkin->bufferBytes + totalBlasBytes;
      pendingInfo.knownGpuBytes += totalBlasBytes;
    } else if (p.skin) {
      const bool initial = !p.skin->sourcesUploaded;
      detailStart = startDetail();
      pendingInfo.skinBootRecorded = p.skin->Initialize(cmd);
      finishDetail(profile.skinInitialize, detailStart);
      if (skinAppend) p.skin->RecordAppend(*skinAppend, cmd);
      detailStart = startDetail();
      p.skin->Record(lighting->slot, cmd);
      finishDetail(profile.skinRecord, detailStart);
      const auto &s = *p.skin->slots.at(lighting->slot);
      pendingInfo.skinChildren = uint32_t(s.rows.size());
      pendingInfo.skinVertices = s.extent;
      pendingInfo.skinPreviousChildren = s.continuous;
      pendingInfo.skinChangedPoses = s.changedPoses;
      pendingInfo.skinBuilds = s.builds;
      pendingInfo.skinUpdates = s.updates;
      pendingInfo.skinReleased = s.released;
      pendingInfo.skinPoseUploadBytes = s.uploadBytes;
      for (const auto &row : s.rows) pendingInfo.skinDispatchVertices += row.vertices;
      if (!s.rows.empty())
        pendingInfo.skinDispatchGroups = (1u + (s.maxVertices - 1u) / 64u) * uint64_t(s.rows.size());
      pendingInfo.skinSourceUploadBytes = (initial ? p.skin->sourceUploadBytes : 0) + (skinAppend ? skinAppend->bytes : 0);
      pendingInfo.skinBindVertices = skinAppend ? skinAppend->vertices : p.skin->sourceVertexCount;
      pendingInfo.skinBindIndices = skinAppend ? skinAppend->indices : p.skin->sourceIndexCount;
      pendingInfo.skinAppendedSources = skinAppend ? uint32_t(skinAppend->additions.size()) : 0;
      if (collectEvidence) {
        pendingInfo.skinBindHandle = p.skin->bindBuffer->getGpuVirtualAddress();
        pendingInfo.skinIndexHandle = p.skin->indexBuffer->getGpuVirtualAddress();
        pendingInfo.skinOutputHandle = s.raw->getGpuVirtualAddress();
      }
      pendingInfo.skinOutputInitBytes = initial ? p.skin->outputInitBytes : 0;
      pendingInfo.skinGpuBytes = p.skin->bufferBytes + p.skin->BlasBytes();
      pendingInfo.knownGpuBytes += p.skin->BlasBytes();
    }
    finishPhase(profile.skin);
    detailStart=startDetail();
    lighting->materialUv.Record(*lighting->scene,*p.resources,*root,*frame.preparedStatic,cmd);
    finishDetail(profile.materialUvRecord,detailStart);
    pendingInfo.materialUvUploadBytes+=lighting->materialUv.uploadBytes;
    pendingInfo.materialUvGpuCopyBytes=lighting->materialUv.copyBytes;
    pendingInfo.materialUvGpuBytes=p.MaterialUvBytes();
    if(frame.preparedStatic->materialUvs && frame.preparedStatic->materialUvs->stamp.root==stamp.root) {
      const auto &u=*frame.preparedStatic->materialUvs;
      pendingInfo.materialUvCpuBytes=u.copiedBytes;pendingInfo.materialUvWorkerUs=u.preparationUs;
      pendingInfo.materialUvPlaneAllocations=u.allocatedPlanes;pendingInfo.materialUvPlaneReuse=u.reusedPlanes;
    }
    const bool measureGpu = fixedMap && warm_timing::RecordCompiledGpuPasses();
    if (frame.preparedStatic->objectLocalRigid) {
      detailStart=startDetail();
      if(fixedMap) {
        const auto& fixed = *owner.fixedMap->rows;
        static const std::vector<std::shared_ptr<StaticGpuBlas>> emptyPendingBlases;
        static const std::vector<cg::SceneGeometry> emptyPendingGeoms;
        pendingInfo.tlasBuilds = lighting->scene->UpdateUnifiedDynamicScene(
            *frame.preparedStatic, fixed,
            p.unifiedRigidBlases,
            append ? append->unifiedBlases : emptyPendingBlases,
            p.unifiedRigidGeometries,
            append ? append->unifiedGeometries : emptyPendingGeoms,
            p.unifiedRigidSlots,
            owner.unifiedRigid.get(),
            owner.unifiedSkinned.get(),
            activeRigidVertices, activeRigidIndices, activeRigidFacts,
            shading->materials, cmd,
            pendingInfo.compiledMoverWrites, measureGpu) ? 1u : 0u;
        if(stamp.root==1) {
          for(size_t i=0;i<fixed.propProbeRows.size();++i) {
            const auto probe=fixed.propProbeRows[i];
            if(probe==UINT32_MAX)continue;
            const auto drawIndex=fixed.moverDraws.at(probe);
            const auto &record=lighting->scene->hardwareRecords.at(drawIndex);
            const auto &draw=frame.preparedStatic->draws.at(drawIndex);
            common->Printf("Compiled prop traversal: root=%llu probe=%u row=%u instance=%u mask=%u "
                "blas=%llx material=%u first_index=%u origin=%.4f,%.4f,%.4f\n",
                (unsigned long long)stamp.root,unsigned(i),probe,unsigned(record.instanceCustomIndex),
                unsigned(record.mask),(unsigned long long)record.accelerationStructureReference,
                draw.material,draw.firstIndex,record.transform.matrix[0][3],record.transform.matrix[1][3],
                record.transform.matrix[2][3]);
          }
        }
        if (owner.fixedMap->casingRow != UINT32_MAX) {
          const auto row = owner.fixedMap->casingRow;
          pendingInfo.compiledCasing = publication->FixedMover(row);
          const auto &hardware = lighting->scene->hardwareRecords.at(fixed.moverDraws.at(row));
          pendingInfo.compiledCasingMask = hardware.mask;
          pendingInfo.compiledCasingBlas = hardware.accelerationStructureReference;
        }
        if(fixed.firstCasingPoolEvidence!=UINT32_MAX) {
          for(const uint32_t row:publication->ChangedMovers()) {
            if(row<fixed.firstCasingPoolEvidence || row>=fixed.endCasingPoolEvidence)continue;
            const auto active=publication->FixedMover(row);
            if(!active.current.handle.generation || active.continuous ||
               pendingInfo.casingPoolEventCount==pendingInfo.casingPoolEvents.size())continue;
            const auto &record=lighting->scene->hardwareRecords.at(fixed.moverDraws.at(row));
            pendingInfo.casingPoolEvents[pendingInfo.casingPoolEventCount++]={row,active.current.handle.slot,
                active.current.handle.generation,record.accelerationStructureReference,uint8_t(record.mask)};
          }
          if(pendingInfo.casingPoolEventCount) {
            // Transition-only GPU record evidence. Rows for one asset are contiguous.
            uint32_t lastParent=gpu::Absent;
            for(uint32_t row=fixed.firstCasingPoolEvidence;row<fixed.endCasingPoolEvidence;++row) {
              const auto index=fixed.moverDraws.at(row);
              if(!lighting->scene->hardwareRecords.at(index).mask)continue;
              ++pendingInfo.casingPoolActiveRows;
              const auto parent=frame.preparedStatic->draws.at(index).parent;
              if(parent!=lastParent)++pendingInfo.casingPoolActiveSources;
              lastParent=parent;
            }
          }
        }
        if (fixed.doorCheckRow!=UINT32_MAX) {
          pendingInfo.compiledMover=publication->FixedMover(fixed.doorCheckRow);
          pendingInfo.compiledMoverBlas=lighting->scene->hardwareRecords.at(
              fixed.moverDraws.at(fixed.doorCheckRow)).accelerationStructureReference;
        }
      } else {
        lighting->scene->Update(*p.resources, *frame.preparedStatic, *publication,cmd);
      }
      finishDetail(profile.sceneUpdate,detailStart);
    }
    const uint32_t hotExtent = std::max(
        lighting->scene->materialHotExtent,
        p.unifiedSkin ? p.unifiedSkin->ActiveOutputExtent(lighting->slot)
                      : (p.skin ? p.skin->slots.at(lighting->slot)->extent : 0u));
    if (hotExtent) {
      detailStart = startDetail();
      nvrhi::ComputeState state;
      state.pipeline = p.stages.at("hot48")->compute;
      state.bindings = lighting->scene->bindings.at("hot48")[publication->WorkBank()];
      cmd->setComputeState(state);
      cmd->dispatch(1u + (hotExtent - 1u) / 64u, 1, 1);
      finishDetail(profile.hotDispatch, detailStart);
    }
    finishPhase(profile.tlasHot);
    if(root->casingDiagnostic) try {
      auto &sample=pendingInfo.casingSample;const auto &diag=*root->casingDiagnostic;
      sample.tlasInstances=uint32_t(lighting->scene->hardwareRecords.size());
      std::set<uint64_t> caseBlas;std::set<const void*> casePlanes;
      for(size_t i=0;i<lighting->scene->hardwareRecords.size();++i) {
        const auto &hardware=lighting->scene->hardwareRecords[i];sample.activeTlasInstances+=hardware.mask!=0;
        if(i<frame.preparedStatic->draws.size() && diag.Contains(root->snapshot.instances.at(frame.preparedStatic->draws[i].parent).handle)) {
          sample.casingInstances+=hardware.mask!=0;
          if(hardware.mask)caseBlas.insert(hardware.accelerationStructureReference);
        }
      }
      sample.casingUniqueBlas=uint32_t(caseBlas.size());
      if(frame.preparedStatic->materialUvs)for(const auto &u:frame.preparedStatic->materialUvs->members)
        if(diag.Contains(root->snapshot.instances.at(u.parent).handle)) {
          ++sample.casingUvMembers;sample.casingUvVertices+=u.vertexCount;casePlanes.insert(u.planes.get());
        }
      sample.casingUniqueUvPlanes=uint32_t(casePlanes.size());
    } catch(...) {pendingInfo.casingSample.complete=false;casing_diag::Incomplete();} // Diagnostics never reject a valid scene on scratch exhaustion.
    auto counts = lighting->scene->counts;
    counts.emitterCount = input.lightCount;
    upload(lighting->counts, &counts, sizeof(counts));
    cmd->writeBuffer(p.resources->B("primaryControls"), primary.data(),
                     primary.size() * 4);
    cmd->writeBuffer(p.resources->B("settings"), settings.data(),
                     settings.size() * 4);
    if (owner.fixedLights && owner.fixedLights->weaponGuiLight.projectionTexture != UINT32_MAX) {
      const auto &gui = owner.fixedLights->weaponGuiLight;
      Check(gui.projectionTexture < shading->images.size() && gui.falloffTexture < shading->images.size() &&
            native.size()*sizeof(uint32_t) == 112 + sizeof(gui),
            "Weapon GUI light requires its accepted native image bindings");
      std::memcpy(native.data()+24, &gui, sizeof(gui));
    }
    // currentUp.w carries an address from the same sealed plan used by
    // allocation and both bank uploads. Zero bypasses spill on empty frames.
    if (owner.fixedMap && owner.unifiedRigid && owner.unifiedRigid->spectrum &&
        !owner.unifiedRigid->spectrum->spillRows.empty())
      native[19] = uint32_t(p.plan->decalLayout.spectrumSpill.first);
    if (owner.fixedMap && owner.unifiedRigid && owner.fixedLights &&
        !owner.fixedLights->effectCardRows.empty())
      native[44] = uint32_t(p.plan->decalLayout.effectCards.first);
    cmd->writeBuffer(p.resources->B("nativeControls"), native.data(),
                     native.size() * 4);
    auto bank = publication->WorkBank();
    auto &bindings = lighting->bindings;
    auto dispatch = [&](const char *name, const uint32_t *data, uint64_t &elapsed) {
      const auto started=startDetail();
      if (p.primaryMirrors && p.recordedFullReflections && std::string_view(name) == "path") {
        // Both stages share the same descriptors and frame seed. The residual
        // reads its pixel's scratch word before replacing the current reservoir.
        p.primaryMirrors->Dispatch(cmd, *p.resources, 0, bank, data, &bindings.at(name)[bank]);
        cmd->commitBarriers();
        VkCommandBuffer cb = cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer);
        VkMemoryBarrier mem{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mem.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        mem.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
            VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, 0, 1, &mem, 0, nullptr, 0, nullptr);
      }
      p.stages.at(name)->Dispatch(cmd, *p.resources, 0, bank, data,
                                  &bindings.at(name)[bank]);
      finishDetail(elapsed,started);
    };
    auto measuredDispatch = [&](renderLogMainBlock_t pass, const char* name,
                                const uint32_t* data, uint64_t& elapsed) {
      const bool timed = measureGpu && renderLog.BeginCompiledPass(pass);
      dispatch(name,data,elapsed);
      if (timed) renderLog.EndCompiledPass(pass);
    };
    measuredDispatch(MRB_COMPILED_PRIMARY,"primary",nullptr,profile.primaryDispatch);
    dispatch("emitter", push.data(), profile.emitterDispatch);
    // Exact retained Control: cellCount, reset, remapCount, lightCount.
    // Preserve cache identities through the authoritative predecessor remap.
    const uint32_t nee[] = {32768,
                            (!useHistory || !lighting->previousCount) ? 1u : 0u,
                            lighting->previousCount, input.lightCount};
    pendingInfo.neeReset = nee[1];
    pendingInfo.neeRemapCount = nee[2];
    pendingInfo.neeLightCount = nee[3];
    dispatch("nee", nee, profile.neeDispatch);
    measuredDispatch(MRB_COMPILED_DIRECT,"direct",push.data(),profile.directDispatch);
    if (muzzleWitness && pendingInfo.muzzleDense != UINT32_MAX) {
      Check((settings[2] & 0x08000000u) != 0, "Muzzle witness requires a single primary NEE winner");
      nvrhi::BufferDesc desc;
      desc.byteSize = uint64_t(w)*h*4*sizeof(float);
      Check(desc.byteSize <= 16u*1024u*1024u, "Muzzle Direct witness exceeds diagnostic extent");
      desc.cpuAccess = nvrhi::CpuAccessMode::Read;
      desc.initialState = nvrhi::ResourceStates::CopyDest;
      desc.debugName = "One accepted compiled muzzle Direct witness";
      result.muzzleDirectReadback = device->createBuffer(desc);
      Check(bool(result.muzzleDirectReadback), "Muzzle Direct witness allocation failed");
      cmd->copyBuffer(result.muzzleDirectReadback,0,p.resources->B("canonical"),0,desc.byteSize);
    }
    measuredDispatch(MRB_COMPILED_PATH,"path",push.data(),profile.pathDispatch);
    const bool reuseTimed = measureGpu && renderLog.BeginCompiledPass(MRB_COMPILED_REUSE);
    const uint32_t best[] = {w, h, input.lightCount, 0};
    dispatch("best", best, profile.bestDispatch);
    dispatch("temporal", push.data(), profile.temporalDispatch);
    measuredDispatch(MRB_COMPILED_SPATIAL,"spatial",push.data(),profile.spatialDispatch);
    if (reuseTimed) renderLog.EndCompiledPass(MRB_COMPILED_REUSE);
    finishPhase(profile.passes);
    pendingInfo.recordProfile=profile;
    pendingComplete = true;
    result.hdr = p.resources->pixels.output;
    const auto *writing = owner.unifiedRigid ? owner.unifiedRigid->spectrum.get() : nullptr;
    static const std::vector<SpectrumLight> noSpectrumLights;
    const auto &spectrumLights = owner.fixedLights ? owner.fixedLights->spectrum : noSpectrumLights;
    const uint64_t oldSpectrumBytes = p.spectrum.Bytes();
    p.spectrum.Record(device, cmd, shaders, *p.stages.at("path"), bindings.at("path")[bank],
        result.hdr, p.resources->pixels.common[bank], currentView, p.recordedJitterX, p.recordedJitterY,
        owner.unifiedSkinned ? owner.unifiedSkinned->viewmodelNearPlane : 0.f, writing, spectrumLights,
        budget - std::min(budget, occupied + p.reconstructionTargets.Bytes() - oldSpectrumBytes));
    pendingInfo.knownGpuBytes += p.spectrum.Bytes();
    if (reconstruct) {
      const reconstruction::Frame rrFrame{currentView, acceptedViewForHistory, stamp.root, p.recordedJitterX,
          p.recordedJitterY, !useHistory || !p.acceptedReconstruction ||
              p.reconstructionNeedsAcceptance || p.recordedReconstructionMode != p.acceptedReconstructionMode};
      const auto decals=lighting->scene->buffers.find("decals");
      // Legacy scenes don't publish decal charts. Bind a live SRV and leave the chart resolver disabled.
      if (auto* beauty = p.reconstructionTargets.Record(cmd, bank, p.resources->pixels.output,
              p.resources->pixels.common[bank], p.resources->pixels.motion[bank], p.resources->B("canonical"),
              decals!=lighting->scene->buffers.end() ? decals->second.Get() : lighting->scene->buffers.at("instances").Get(),
              p.resources->sampler, shading->table,
              decals!=lighting->scene->buffers.end() ? textureCount : 0, rrFrame)) {
        result.hdr = beauty;
        p.recordedReconstruction = true;
        p.reconstructionNeedsAcceptance = true;
      }
    }
    p.glass.Begin();
    if (owner.fixedMap) {
      const bool opticsTimed = measureGpu && renderLog.BeginCompiledPass(MRB_COMPILED_OPTICS);
      p.glass.Record(p.context, cmd, shaders, *p.stages.at("path"), bindings.at("path")[bank],
          result.hdr, p.resources->pixels.common[bank], p.resources->pixels.identity[bank],
          currentView, p.recordedJitterX, p.recordedJitterY,
          owner.unifiedSkinned ? owner.unifiedSkinned->viewmodelNearPlane : 0.f, p.recordedReconstruction,
          owner.unifiedRigid && owner.unifiedRigid->areaGlass
              ? *owner.unifiedRigid->areaGlass : owner.fixedMap->glass,
          owner.unifiedRigid ? owner.unifiedRigid->glass.get() : nullptr,
          owner.unifiedSkinned.get(),
          owner.unifiedRigid ? owner.unifiedRigid->worldScreenRows.data() : nullptr,
          owner.unifiedRigid ? owner.unifiedRigid->cards.get() : nullptr,
          lighting->packed.records, fixedPrefix, push.data(), emissiveViewScale,
          budget - std::min(budget, occupied + p.reconstructionTargets.Bytes() +
              p.spectrum.Bytes() - oldSpectrumBytes - p.glass.Bytes()));
      if (opticsTimed) renderLog.EndCompiledPass(MRB_COMPILED_OPTICS);
      pendingInfo.knownGpuBytes += p.glass.Bytes();
    }
    result.receiver = p.resources->pixels.common[bank];
    if (p.materialOverrides)
      result.materialPickSource = p.resources->pixels.emission;
    result.identity = p.resources->pixels.identity[bank];
    result.sceneInstances = lighting->scene->buffers.at("instances");
    result.sceneInstanceCount = uint32_t(lighting->scene->layout.instances.size());
    if (lighting->scene->buffers.count("rigid")) {
      result.rigidHeaders = lighting->scene->buffers.at("rigid");
      result.rigidHeaderCount = frame.preparedStatic->rigidCount;
    }
    result.camera = frame.camera;
    result.currentLights = lighting->current;
    result.previousLights = lighting->previous;
    result.lightRemap = lighting->remap;
    result.sceneCounts = lighting->counts;
    if (collectEvidence) {
      if(lighting->scene->materialUvs) {
        result.materialUvPools=lighting->scene->buffers.at("pools");
        if(lighting->scene->materialUvs->staticPool)result.materialUvStatic=lighting->scene->buffers.at("materialRaw0");
        if(lighting->scene->materialUvs->rigidPool){result.materialUvRigid=lighting->scene->buffers.at("materialRaw2");result.materialUvIndices=lighting->scene->buffers.at("materialIndices2");}
      }
      if (p.unifiedSkin) {
        const auto &skin = *p.unifiedSkin->flights.at(lighting->slot);
        result.skinOutput = skin.raw;
        result.skinLayout = skin.layout;
        result.skinHeaders = skin.route;
        result.skinDispatch = skin.dispatch;
        result.skinJoints = skin.joints;
        result.skinPreviousJoints = skin.previousJoints;
        result.skinChildren = skin.activeInstances;
        result.skinVertices = skin.extent;
      } else if (p.skin) {
        const auto &skin = *p.skin->slots.at(lighting->slot);
        result.skinOutput = skin.raw;
        result.skinLayout = skin.layout;
        result.skinHeaders = skin.route;
        result.skinDispatch = skin.dispatch;
        result.skinJoints = skin.joints;
        result.skinPreviousJoints = skin.previousJoints;
        result.skinChildren = uint32_t(skin.rows.size());
        result.skinVertices = skin.extent;
      }
      result.materialVersionOwner=shading;
      result.materialResponses=shading->response;result.materialCoverage=shading->coverage;
      result.skyMaterialRecords=shading->sky;
      result.primaryEmission=p.resources->pixels.emission;
      result.emissionReplay=lighting->emissionReplay;result.emissionGeometry=lighting->emissionGeometry;
      result.emissionDistribution=lighting->emissionCdf;result.emissionLookup=lighting->emissionLookup;
      for(uint32_t i=0;i<shading->images.size();++i) {
        const auto &mapping=shading->images[i]->image->getDesc().componentMapping;
        if(mapping.a==nvrhi::ComponentSwizzle::Green && mapping.r==nvrhi::ComponentSwizzle::One &&
           mapping.g==nvrhi::ComponentSwizzle::One && mapping.b==nvrhi::ComponentSwizzle::One)
          pendingInfo.greenAlphaTextureSlots.push_back(i);
      }
      if(frame.preparedStatic->objectLocalRigid)result.rigidExpandedVertices=
        lighting->scene->materialUvs && lighting->scene->materialUvs->rigidPool?lighting->scene->buffers.at("materialHot2"):p.resources->B("hot2");
      result.pathHistory = p.resources->B("reservoir" + std::to_string(bank));
      result.neeCandidates = p.resources->B("neeCandidates");
    }
    result.activeLights = input.lightCount;
    result.previousActiveLights = lighting->previousCount;
    pendingInfo.timings.recordUs =
        uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                     std::chrono::steady_clock::now() - recordStart)
                     .count());
    recordAttempt.Complete();
    return result;
  } catch (const AdmissionError &e) {
    if (pending)
      pending->timeline->Reject();
    result.error = e;
    return result;
  } catch (const std::exception &e) {
    lastError = e.what();
    if (pending)
      pending->timeline->Reject();
    result.error = Error(root.get(), lastError.c_str());
    if(fixedMap)result.error.root=stamp;
    return result;
  }
}

AdmissionError BuildCompiledWorldGpuPlan(OwnedNativeRoot &map, uint32_t width, uint32_t height, uint64_t limit,
    const UnifiedRigidArenaLimits *rigidLimits,
    const UnifiedSkinnedArenaLimits *skinnedLimits,const CompiledWorldPublication *decals) {
  auto plan = std::make_shared<StaticGpuPlan>(map, map.preparedStatic, width, height);
  if (decals) {
    plan->decalRows = decals->decalRows;
    plan->decalLayout = CompiledDecalRowPlan(plan->decalRows.size());
    plan->decalLayout.SealPrefix(plan->decalRows);
    plan->ownedPayloadBytes += plan->decalLayout.ByteSize();
    for (const auto &[primitive,chart] : decals->decalCharts) {
      const uint32_t flags=gpu::EncodeCompiledStaticDecalChart(chart);
      plan->arena->facts.at(primitive).triangleClassAndFlags |= flags;
      plan->arena->classes.at(primitive) |= flags;
    }
  }
  if (rigidLimits && rigidLimits->maxModels && rigidLimits->maxVertices && rigidLimits->maxIndices) {
    plan->unifiedRigidArena = true;
    plan->sourceCapacity.vertices = rigidLimits->maxVertices;
    plan->sourceCapacity.indices = rigidLimits->maxIndices;
    plan->sourceCapacity.sources = rigidLimits->maxModels;
    plan->sourceCapacity.bytes = rigidLimits->arenaBytes;
    plan->rigidGeometryCapacity = rigidLimits->maxModels;
    plan->rigidFactCapacity = rigidLimits->maxFacts;
    plan->arena->pools[2] = renderer_clean::RigidArenaPool(plan->sourceCapacity, 0, true);
    plan->arena->counts.pools[2] = {0u, 0u, uint32_t(plan->prepared->facts.size()), 1u};
  }
  if (skinnedLimits && skinnedLimits->maxSlots && skinnedLimits->maxBindVertices &&
      skinnedLimits->maxBindIndices && skinnedLimits->maxOutputVertices) {
    plan->unifiedSkinnedArena = true;
    plan->unifiedSkinnedLimits = *skinnedLimits;
  }
  if (map.ownedPayloadBytes > limit || plan->ownedPayloadBytes > limit - map.ownedPayloadBytes)
    return {AdmissionCode::CapacityExceeded, map.snapshot.stamp, {}, plan->ownedPayloadBytes, limit,
        "Compiled world GPU plan exceeds CPU capacity", "Supply a complete fixed-map payload capacity"};
  map.ownedPayloadBytes += plan->ownedPayloadBytes;
  map.preparedGpuInput = std::move(plan);
  return {};
}
DisplayResult RecordCompiledWorld(std::shared_ptr<const CompiledWorldPublication> map,
    RootStamp stamp, const NativeCameraSnapshot &camera, const std::shared_ptr<const CompiledMoverState>& movers,
    const std::shared_ptr<const CompiledLightFrame>& lights, nvrhi::IDevice *device,
    nvrhi::ICommandList *commands, uint32_t width, uint32_t height, const std::string &shaders,
    uint64_t budget, uint32_t flights, uint32_t versions,
    bool evidence,
    bool muzzleWitness,
    std::shared_ptr<const UnifiedRigidFrameUpdate> unifiedRigid,
    std::shared_ptr<const UnifiedSkinnedFrameUpdate> unifiedSkinned,
    std::shared_ptr<const UnifiedShadingAppend> unifiedShading,
    uint32_t totalMaterials,
    uint32_t totalImages) {
  const auto capacity = map->lightCapacity;
  return RecordGpuFrame(
      GpuFrameHandle::Compiled(
          std::move(map), stamp, camera, movers, lights,
          std::move(unifiedRigid), std::move(unifiedSkinned), std::move(unifiedShading),
          totalMaterials, totalImages),
      device, commands, width, height, shaders, budget, flights, capacity,
      evidence, versions, nullptr, {}, false, muzzleWitness);
}

DisplayResult RecordGpu(std::shared_ptr<const OwnedNativeRoot> root,
                        nvrhi::IDevice *device,nvrhi::ICommandList *cmd,
                        uint32_t w,uint32_t h,const std::string &shaders,
                        uint64_t budget,uint32_t flights,
                        uint32_t lightCapacity,bool collectEvidence,uint32_t gpuVersions,
                        const OwnedAreaPreparationReceipt *area,
                        std::unique_ptr<SceneInstancePreparation> instances) {
  return RecordGpuFrame(GpuFrameHandle::Public(std::move(root)),device,cmd,w,h,
      shaders,budget,flights,lightCapacity,collectEvidence,gpuVersions,area,std::move(instances));
}

DisplayResult RecordNativeTakenGpu(NativeTakenFrame native,
                        nvrhi::IDevice *device,nvrhi::ICommandList *cmd,
                        uint32_t w,uint32_t h,const std::string &shaders,
                        uint64_t budget,uint32_t flights,
                        uint32_t lightCapacity,bool collectEvidence,uint32_t gpuVersions,
                        const OwnedAreaPreparationReceipt *area,
                        std::unique_ptr<SceneInstancePreparation> instances) {
  auto root=std::move(native).Release();
  return RecordGpuFrame(GpuFrameHandle::Public(std::move(root)),device,cmd,w,h,
      shaders,budget,flights,lightCapacity,collectEvidence,gpuVersions,area,std::move(instances),true);
}

#include "WarmGpuRecord.inl"

AdmissionError SubmitGpu(uint64_t serial, uint64_t submitMicroseconds) {
  if(warmRecord96)
    return Error(pendingRoot.get(),"A warm private segment has not reached its actual command gate");
  if(privateTransactionActive && !privateTransactionCall)
    return Error(pendingRoot.get(),"Private GPU transaction owns the submission receipt");
  if (!pending)
    return {};
  auto status = pendingRecorded
                    ? pending->timeline->Submit(serial, pendingComplete)
                    : SceneResult::InvalidSubmission;
  if (status != SceneResult::Ok &&
      status != SceneResult::SubmittedWithoutCommit) {
    if(pendingRoot && pendingRoot.root->timings.captureProfile.enabled)++gpuAttemptProfile.submitInvalid;
    return Error(pendingRoot.get(),
                 "Actual engine submission receipt is invalid; resources "
                 "remain retained and rendering stops");
  }
  if(pendingRoot && pendingRoot.root->timings.captureProfile.enabled) {
    if(pendingComplete && status==SceneResult::Ok)++gpuAttemptProfile.submitCommitted;
    else ++gpuAttemptProfile.submitPartial;
  }
  pending->lastSubmission = serial;
  if (pendingUploadTrimNeeded) {
    pendingUploadTrimSerial = serial;
    pendingUploadTrimNeeded = false;
  }
  heldRoots.push_back({serial, pendingRoot});
  AdmissionError result;
  if (pendingComplete && status == SceneResult::Ok) {
    if(pendingRoot.root->timings.captureProfile.enabled)pendingLighting->retiredEvents.fill(0);
    pendingLighting->materialUv.Submitted();
    pending->acceptedMaterialOverrideRevision = pendingInfo.materialOverrideRevision;
    if(pendingRoot.Read().preparedEmission)pendingLighting->uploadedEmission=pendingRoot.Read().preparedEmission->signature;
    if (pending->unifiedSkin && pendingRoot.unifiedSkinned) {
      pending->unifiedSkin->Submitted(
          pendingLighting->slot,
          pendingRoot.unifiedSkinned->bindVertexHighwater,
          pendingRoot.unifiedSkinned->bindIndexHighwater);
    } else if (pending->skin) {
      pending->skin->Submitted(pendingLighting->slot,
          pendingSource ? pendingSource->skin.get() : nullptr);
    }
    pending->predecessorRoot = pending->committedRoot;
    pending->committedRoot = pendingRoot;
    if (pendingRoot.fixedMap && pendingRoot.Read().preparedStatic->objectLocalRigid) {
      if (pendingSource && pendingSource->unifiedRigid) {
        pending->unifiedRigidBlases.insert(
            pending->unifiedRigidBlases.end(),
            pendingSource->unifiedBlases.begin(),
            pendingSource->unifiedBlases.end());
        pending->unifiedRigidGeometries.insert(
            pending->unifiedRigidGeometries.end(),
            pendingSource->unifiedGeometries.begin(),
            pendingSource->unifiedGeometries.end());
        pending->unifiedRigidVertexHighwater = pendingSource->unifiedVertexHighwater;
        pending->unifiedRigidIndexHighwater = pendingSource->unifiedIndexHighwater;
        pending->unifiedRigidFactHighwater = pendingSource->unifiedFactHighwater;
      }
      if (pendingRoot.unifiedRigid) {
        for (const auto &delta : pendingRoot.unifiedRigid->slotDeltas) {
          if (delta.slotIndex < pending->unifiedRigidSlots.size()) {
            pending->unifiedRigidSlots[delta.slotIndex] = delta;
            for (const auto &frame : pending->lightFrames)
              frame->scene->MarkUnifiedRigidSlot(delta.slotIndex);
          }
        }
      }
      pendingLighting->scene->FinishCompiledMovers();
    }
    pending->initialRoot.reset();
    if(pendingSource && pendingSource->installPooledResponse)
      pendingLighting->pooledResponse=pendingSource->newShading->response;
    for (auto &frame : pending->lightFrames)
      frame->scene->nativeRoot.reset();
    pending->scene->nativeRoot
        .reset(); // Prepared certificates own the static catalogue; keep no
                  // extra initial view.
    if(pendingSource) {
      pending->sourceMeshes=pendingSource->meshes;
      pending->uploadedBatches.insert(pending->uploadedBatches.end(),pendingSource->batches.begin(),pendingSource->batches.end());
      if(pendingSource->newShading)pending->shading=pendingSource->newShading;
    }
    pending->glass.Accept();
    pending->spectrum.Accept();
    pending->previousCamera = pendingRoot.Read().camera;
    pending->pixelHistoryValid = true;
    pending->acceptedFullReflections = pending->recordedFullReflections;
    pending->acceptedJitterX = pending->recordedJitterX;
    pending->acceptedJitterY = pending->recordedJitterY;
    pending->acceptedReconstruction = pending->recordedReconstruction;
    pending->acceptedReconstructionMode = pending->recordedReconstructionMode;
    pending->reconstructionNeedsAcceptance = false;
    const auto prevEmitters = pending->committedLighting
        ? pending->committedLighting->compiledEmitters : nullptr;
    const uint64_t committedTopology = pendingCompiledEmitters ? pendingCompiledEmitters->topologyEpoch : 0;
    const bool committedIdentityRemap =
        committedTopology != 0 &&
        (pendingCompiledEmitters == prevEmitters ||
         (prevEmitters && prevEmitters->topologyEpoch == committedTopology));
    if (pendingLighting->uploadedEmitterTopology != committedTopology) {
      pendingLighting->uploadedRigidPatchVersion.clear();
    }
    pendingLighting->uploadedEmitterTopology = committedTopology;
    pendingLighting->uploadedEmitterIdentityRemapTopology = committedIdentityRemap ? committedTopology : 0;
    if (pendingCompiledEmitters && !pendingCompiledEmitters->rigidOverrides.empty()) {
      for (const auto &[slot, patches] : pendingCompiledEmitters->rigidOverrides) {
        pendingLighting->uploadedRigidPatchVersion[slot] = {patches[0].version, patches[1].version};
      }
    }
    pendingLighting->previousCompiledEmitters = prevEmitters;
    pendingLighting->compiledEmitters = std::move(pendingCompiledEmitters);
    if (const auto &lights=pending->committedRoot.fixedLights; lights && lights->previewArtwork) {
      const auto &accepted=pendingLighting->compiledEmitters;
      fixture::ReportArtwork(lights->fixtureRevision,lights->previewArtwork,lights->fixturePanels,
          accepted?&accepted->matches:nullptr,accepted?&accepted->panelIssues:nullptr);
    }
    if (const auto &lights = pending->committedRoot.fixedLights;
        lights && lights->previewRow < lights->rows.size()) {
      const auto &accepted = pendingLighting->compiledEmitters;
      const bool matched = lights->previewPanel == UINT32_MAX || (accepted &&
          lights->previewPanel < accepted->matches.size() &&
          accepted->matches[lights->previewPanel] != fixture::Unmatched);
      fixture::ReportPreview(lights->fixtureRevision, matched,
          lights->rows[lights->previewRow], lights->previewMuted);
    }
    pendingLighting->areaUvs = pendingRoot.unifiedRigid ? pendingRoot.unifiedRigid->areaUvs : nullptr;
    pendingLighting->areaArtwork = pendingRoot.unifiedRigid ? pendingRoot.unifiedRigid->areaArtwork : nullptr;
    pendingLighting->areaLayers = pendingRoot.unifiedRigid ? pendingRoot.unifiedRigid->areaLayers : nullptr;
    pendingLighting->decalValues = pendingRoot.unifiedRigid ? pendingRoot.unifiedRigid->decalValues : nullptr;
    pendingLighting->rigidDecalRows = pendingRoot.unifiedRigid ? pendingRoot.unifiedRigid->rigidDecalRows : nullptr;
    if (pendingRoot.unifiedRigid) pendingLighting->worldScreenRows = pendingRoot.unifiedRigid->worldScreenRows;
    pendingLighting->worldScreenLightRows = pendingRoot.unifiedRigid ? pendingRoot.unifiedRigid->worldScreenLightRows : nullptr;
    pendingLighting->projectedDecals = pendingRoot.unifiedRigid ? pendingRoot.unifiedRigid->projectedDecals : nullptr;
    pendingLighting->spectrum = pendingRoot.unifiedRigid ? pendingRoot.unifiedRigid->spectrum : nullptr;
    pending->committedLighting = pendingLighting;
    pendingInfo.serial = serial;
    pendingInfo.timings.submitUs = submitMicroseconds;
    if(pendingRoot.root->casingDiagnostic) {
      auto &s=pendingInfo.casingSample;const auto &f=pendingInfo;const auto &t=f.timings;const auto &p=t.captureProfile;
      s.serial=serial;s.bridgeProfile=p.enabled;
      s.phases={t.captureUs,t.sourcePrepareUs,t.recordUs,t.mergeUs,p.assetBindingsUs,p.admissionValidateUs,p.admissionCopyUs,t.submitUs,
                f.materialUvWorkerUs,f.recordProfile.setup,f.recordProfile.skin,f.recordProfile.tlasHot,
                p.sourceRegistrationUs,p.nativeResolveUs,p.nativePreflightUs,p.declarationSelectionNs/1000};
      s.materialAllocations=f.copies.materialPayloadAllocations;s.materialEvaluations=p.materialEvaluations;s.materialBytes=f.copies.materialBytes;
      s.registeredSources=p.registeredSources;s.loadedImages=p.loadedSourceImages;
      s.geometryUpload=f.geometryUploadBytes;s.skinSourceUpload=f.skinSourceUploadBytes;s.newSources=f.newSourceBatches;
      s.sourceBlasBuilds=f.blasBuilds;s.skinBlasBuilds=f.skinBuilds;s.skinBlasUpdates=f.skinUpdates;
      s.UVcpu=f.materialUvCpuBytes;s.UVupload=f.materialUvUploadBytes;s.UVcopy=f.materialUvGpuCopyBytes;
      s.descriptorSets=f.descriptorSetsCreated;s.descriptorReuse=f.descriptorVersionsReused;
      const auto &camera=pendingRoot.Read().camera;std::copy(camera.origin,camera.origin+3,s.origin);
      for(unsigned i=0;i<3;++i)std::copy(camera.axes[i],camera.axes[i]+3,s.axes+i*3);
      s.fov[0]=camera.fovX;s.fov[1]=camera.fovY;s.viewTime=camera.time[0];
      casing_diag::Submitted(*pendingRoot.root->casingDiagnostic,s);
    }
    // Move the diagnostic vector too; private execution preflights all other
    // append storage before submitting, so commit cannot allocate here.
    static_assert(std::is_nothrow_move_constructible<GpuFrameInfo>::value &&
                  std::is_nothrow_move_assignable<GpuFrameInfo>::value,
                  "GPU history metadata must commit without allocation");
    std::swap(lastInfo,pendingInfo);
    ++pending->frames;
  } else {
    pending->requiresReset = true;
    result =
        Error(pendingRoot.get(), "Submitted partial GPU work retained without "
                                 "history promotion; reset required");
  }
  if(pendingSource) {
    pending->knownGpuBytes+=pendingSource->addedGpuBytes;
    pending->sourceUploads.push_back({serial,pendingSource});
    if(pendingSource->newShading) {
      pending->shadingVersions.push_back(pendingSource->newShading);
      pending->shadingAllocations.insert(pending->shadingAllocations.end(),pendingSource->newBuffers.begin(),pendingSource->newBuffers.end());
      for(const auto &image:pendingSource->newImages)pending->imageAllocations.push_back({image->image,image->bytes});
    }
  }
  pendingSource.reset();
  pendingCommand=nullptr;
  pending.reset();
  pendingRoot.reset();
  pendingLighting.reset();pendingCompiledEmitters.reset();
  pendingComplete = false;
  pendingRecorded = false;
  return result;
}
GpuFrameInfo LastGpuFrame() { return lastInfo; }
RootStamp LastUsableGpuSceneStamp() noexcept {
  if (!current || current->requiresReset || pending || !lastInfo.serial ||
      !current->timeline || current->timeline->CommittedSerial() != lastInfo.serial)
    return {};
  return lastInfo.stamp;
}
void ReportColdSetup(uint64_t serial) {
  if (!current || !current->coldSetup.measured || lastInfo.serial != serial || current->frames != 1)
    return;
  const auto &c = current->coldSetup;
  common->Printf("Clean first record CPU us: root=%llu serial=%llu deferred_scene=%d record=%llu pipeline_ctor=%llu plan_checks=%llu resource_alloc=%llu upload_record=%llu geometry_record=%llu rt_create=%llu compute_create=%llu stage_other=%llu shading_skin_owner=%llu frame_slots=%llu budget=%llu slowest_pipeline=%s slowest_create=%llu submit_call=%llu\n",
      static_cast<unsigned long long>(lastInfo.stamp.root), static_cast<unsigned long long>(serial),
      current->scene->deferredTlas, lastInfo.timings.recordUs, c.total, c.checks, c.resources,
      c.uploads, c.geometry, c.rt, c.compute,
      c.stageHost, c.shadingAndSkin, c.slots, c.budget, c.slowestStage, c.slowest, lastInfo.timings.submitUs);
}
GpuAttemptProfile ReadGpuAttemptProfile() { return gpuAttemptProfile; }
GpuSkyCertificateCounts ReadGpuSkyCertificateCounts() noexcept { return skyCertificateCounts; }
void ResetGpuAttemptProfile() { gpuAttemptProfile={};skyCertificateCounts={}; }
nvrhi::BufferHandle CopyPendingMaterialResponseForDiagnostic(nvrhi::ICommandList *cmd,uint64_t maxBytes) {
  if(warmRecord96)return {};
  if(!pending || !pendingComplete || !pendingRecorded || !cmd || cmd!=pendingCommand || !maxBytes)return {};
  const auto &shading=pendingSource && pendingSource->newShading ? pendingSource->newShading : pending->shading;
  if(!shading || !shading->response)return {};
  const uint64_t bytes=uint64_t(shading->materials)*112;
  if(!bytes || bytes>maxBytes)return {};
  nvrhi::BufferDesc desc;desc.byteSize=bytes;desc.cpuAccess=nvrhi::CpuAccessMode::Read;
  desc.initialState=nvrhi::ResourceStates::CopyDest;desc.keepInitialState=true;
  auto snapshot=pending->context.device->createBuffer(desc);
  if(snapshot)cmd->copyBuffer(snapshot,0,shading->response,0,bytes);
  return snapshot;
}
uint64_t RetainedGpuPayload() {
  if(warmRecord96)return warmRecord96->retainedPayload;
  uint64_t bytes = 0;
  std::set<const OwnedNativeRoot *> seen;
  std::set<const PreparedRgbaMaterialPayload *> rgbaSeen;
  std::set<const PreparedStaticWorld *> preparedSeen;
  auto add = [&](const GpuFrameHandle &r) {
    if (r && seen.insert(r.get()).second) {
      const auto p=r.Read().preparedStatic;
      if(p) {
        preparedSeen.insert(p.get());if(p->catalogue){preparedSeen.insert(p->catalogue.get());if(p->catalogue->baseStorage)preparedSeen.insert(p->catalogue->baseStorage.get());}
        if(p->baseStorage)preparedSeen.insert(p->baseStorage.get());
        if(p->rgbaMaterials)rgbaSeen.insert(p->rgbaMaterials->payload.get());
      }
      if (r.PayloadBytes() > UINT64_MAX - bytes)
        bytes = UINT64_MAX;
      else
        bytes += r.PayloadBytes();
    }
  };
  auto metadata=[&](const std::shared_ptr<Pipeline> &p) {
    if(!p || !p->rgbaVersionCapacity)return;
    try {p->rgbaCommitMetadataBytes=p->CommitMetadataBytes(p->committedRoot?p->committedRoot.get()->snapshot.stamp:RootStamp{},pending==p?pendingSource.get():nullptr);}catch(...){}
    if(p->rgbaCommitMetadataBytes>UINT64_MAX-bytes)bytes=UINT64_MAX;else bytes+=p->rgbaCommitMetadataBytes;
  };
  metadata(current);
  for(const auto &p:retired)metadata(p.second);
  const bool rgbaGlobals=(current && current->rgbaVersionCapacity) ||
    std::any_of(retired.begin(),retired.end(),[](const auto &p){return p.second && p.second->rgbaVersionCapacity;});
  if(rgbaGlobals) {
    const uint64_t globals=uint64_t(heldRoots.capacity())*sizeof(heldRoots[0])+uint64_t(retired.capacity())*sizeof(retired[0]);
    if(globals>UINT64_MAX-bytes)bytes=UINT64_MAX;else bytes+=globals;
  }
  if (current) {
    add(current->initialRoot);
    add(current->committedRoot);
    add(current->predecessorRoot);
  }
  for (const auto &r : retired) {
    add(r.second->initialRoot);
    add(r.second->committedRoot);
    add(r.second->predecessorRoot);
  }
  for (const auto &r : heldRoots)
    add(r.second);
  add(pendingRoot);
  auto payload=[&](const std::shared_ptr<const PreparedRgbaMaterialPayload> &p) {
    if(!p)return;
    auto charge=[&](uint64_t n){if(n>UINT64_MAX-bytes)bytes=UINT64_MAX;else bytes+=n;};
    if(rgbaSeen.insert(p.get()).second)charge(p->ownedPayloadBytes);
    if(p->catalogue && preparedSeen.insert(p->catalogue.get()).second)charge(p->catalogue->ownedPayloadBytes);
    if(p->catalogue && p->catalogue->baseStorage && preparedSeen.insert(p->catalogue->baseStorage.get()).second)charge(p->catalogue->baseStorage->ownedPayloadBytes);
  };
  auto materials=[&](const std::shared_ptr<Pipeline> &p) {
    if(!p)return;if(p->shading)payload(p->shading->rgbaPayload);
    for(const auto &w:p->shadingVersions)if(const auto m=w.lock())payload(m->rgbaPayload);
    for(const auto &u:p->sourceUploads){if(u.second->newShading)payload(u.second->newShading->rgbaPayload);if(u.second->previousShading)payload(u.second->previousShading->rgbaPayload);}
  };
  materials(current);for(const auto &p:retired)materials(p.second);
  if(pendingSource){payload(pendingSource->rgbaTail);if(pendingSource->newShading)payload(pendingSource->newShading->rgbaPayload);}
  return bytes;
}
uint32_t RetainedGpuRoots() {
  if(warmRecord96)return warmRecord96->retainedRoots;
  std::set<const OwnedNativeRoot *> roots;
  auto add = [&](const GpuFrameHandle &r) {
    if (r)
      roots.insert(r.get());
  };
  auto scene = [&](const std::shared_ptr<Pipeline> &p) {
    if (p) {
      add(p->initialRoot);
      add(p->committedRoot);
      add(p->predecessorRoot);
    }
  };
  scene(current);
  for (const auto &p : retired)
    scene(p.second);
  for (const auto &r : heldRoots)
    add(r.second);
  add(pendingRoot);
  return roots.size() > UINT32_MAX ? UINT32_MAX : uint32_t(roots.size());
}
void PollGpuRetirement() {
  if(warmRecord96)return; // Keep the exact pre-capture owners/sky occupancy.
  auto p = current           ? current
           : retired.empty() ? std::shared_ptr<Pipeline>{}
                             : retired.front().second;
  if (!p)
    return;
  const auto complete = p->context.backend->queueGetCompletedInstance(
      nvrhi::CommandQueue::Graphics);
  if (current)
    current->timeline->Retire(complete, heldRoots.capacity());
  if (current)
    for (auto &frame : current->lightFrames)
      if (frame->storage->CanWrite(complete) && frame->scene->membership &&
          frame->scene->membership->catalogue &&
          (!current->committedRoot ||
           frame->scene->membership != current->committedRoot.Read().preparedStatic))
        frame->scene->membership.reset();
  if(current) current->sourceUploads.erase(
      std::remove_if(current->sourceUploads.begin(),current->sourceUploads.end(),[&](const auto &u){
        if(u.first>complete)return false;
        current->knownGpuBytes-=u.second->metadataBytes;
        return true;
      }),current->sourceUploads.end());
  if(current) {
    for(auto &frame:current->lightFrames)frame->materialUv.Collect();
    for(auto &frame:current->lightFrames)
      if(frame->storage->CanWrite(complete) && frame->shading!=current->shading) {
        if(frame->shading && current->shading && !frame->bindings.empty() &&
           frame->boundScene==frame->scene.get() && frame->boundSceneRevision==frame->scene->bindingRevision &&
           SameShadingBindings(*frame->shading,*current->shading)) {
          // Release old metadata without discarding identical GPU descriptors.
          // Pending readers and committed frame pins still forbid this branch.
          frame->shading=current->shading;
        } else if(frame->shading && current->shading && !frame->bindings.empty() &&
           frame->pooledResponse && frame->shading->response==frame->pooledResponse &&
           frame->shading->responseStorage==frame->storage &&
           frame->boundScene==frame->scene.get() && frame->boundSceneRevision==frame->scene->bindingRevision &&
           SameNonResponseBindings(*frame->shading,*current->shading)) {
          // Preserve descriptors to this bundle's own writable response. Refresh
          // equivalent sky owners without claiming its old response bytes
          // have the committed version's contents. The descriptor table is
          // immutable; changing its image owners always creates a new table,
          // already rejected by SameNonResponseBindings above.
          if(frame->shading->nativeSky!=current->shading->nativeSky) {
            auto retained=std::make_shared<ShadingVersion>(*frame->shading);
            retained->nativeSky=current->shading->nativeSky;
            frame->shading=std::move(retained);
          }
        } else {
          if(current->descriptorProfiling && (frame->shading || !frame->bindings.empty())) {
            DescriptorMark(&frame->retiredEvents,DescriptorEvent::RetiredInvalidated);
            if(frame->shading && current->shading)
              TraceShadingDifferences(&frame->retiredEvents,*frame->shading,*current->shading,true);
          }
          frame->bindings.clear();frame->ownedBindings.clear();frame->shading.reset();
        }
      }
    CollectShadingLedgers96(*current);
  }
  retired.erase(
      std::remove_if(retired.begin(), retired.end(),
                     [&](const auto &r) { return r.first <= complete; }),
      retired.end());
  heldRoots.erase(
      std::remove_if(heldRoots.begin(), heldRoots.end(),
                     [&](const auto &r) { return r.first <= complete; }),
      heldRoots.end());
}
uint64_t SubmittedGpuFrames() { return current ? current->frames : 0; }
uint32_t RetiredGpuMaterialVersions(){return current?current->releasedShadingVersions:0;}
uint64_t ChargedGpuShadingBuffers(){uint64_t n=0;if(current)for(const auto &a:current->shadingAllocations)n+=a.second;return n;}
uint64_t KnownGpuAllocationBytes(){return current?current->knownGpuBytes+current->MaterialUvBytes()+
    current->glass.Bytes()+current->spectrum.Bytes():0;}
void TrimCompletedUploadPools(nvrhi::ICommandList *cmd) noexcept {
  if (!pendingUploadTrimSerial || !cmd) return;
  nvrhi::vulkan::UploadPoolStats upload{}, scratch{};
  if (!nvrhi::vulkan::inspectCommandListPools(cmd, UINT64_MAX, upload, scratch)) return;
  if (upload.trimmedBytes) {
    totalBackendUploadTrimmedBytes += upload.trimmedBytes;
    lastBackendUploadRetainedBytes = upload.reservedBytes - upload.trimmedBytes;
    common->Printf("Clean backend upload trim: completed_serial=%llu target_serial=%llu "
        "trimmed_mib=%.1f retained_mib=%.1f in_flight_mib=%.1f\n",
        (unsigned long long)upload.completedSerial, (unsigned long long)pendingUploadTrimSerial,
        double(upload.trimmedBytes) / (1024.0 * 1024.0),
        double(lastBackendUploadRetainedBytes) / (1024.0 * 1024.0),
        double(upload.inFlightBytes) / (1024.0 * 1024.0));
  } else {
    lastBackendUploadRetainedBytes = upload.reservedBytes;
  }
  if (upload.completedSerial >= pendingUploadTrimSerial && upload.inFlightBytes == 0) {
    pendingUploadTrimSerial = 0;
  }
}

void ReportCleanMemoryBreakdown(const char *phase) noexcept {
  double privMiB = 0.0, wsMiB = 0.0;
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS_EX pmc{};
  pmc.cb = sizeof(pmc);
  if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&pmc), sizeof(pmc))) {
    privMiB = double(pmc.PrivateUsage) / (1024.0 * 1024.0);
    wsMiB = double(pmc.WorkingSetSize) / (1024.0 * 1024.0);
  }
#endif
  static VkPhysicalDevice lastReportedPhysical = VK_NULL_HANDLE;
  if (current && current->context.physical)
    lastReportedPhysical = current->context.physical;
  double vkDevUsageMiB = 0.0, vkHostUsageMiB = 0.0, vkDevBudgetMiB = 0.0;
  if (lastReportedPhysical) {
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{};
    budget.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
    VkPhysicalDeviceMemoryProperties2 props2{};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
    props2.pNext = &budget;
    vkGetPhysicalDeviceMemoryProperties2(lastReportedPhysical, &props2);
    const auto &mp = props2.memoryProperties;
    for (uint32_t h = 0; h < mp.memoryHeapCount; ++h) {
      if (mp.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
        vkDevUsageMiB += double(budget.heapUsage[h]) / (1024.0 * 1024.0);
        vkDevBudgetMiB += double(budget.heapBudget[h]) / (1024.0 * 1024.0);
      } else {
        vkHostUsageMiB += double(budget.heapUsage[h]) / (1024.0 * 1024.0);
      }
    }
  }
  const double toMiB = 1.0 / (1024.0 * 1024.0);
  if (current) {
    const auto &p = *current;
    const uint64_t skinGpu = p.unifiedSkin ? (p.unifiedSkin->bufferBytes + p.unifiedSkin->TotalBlasBytes()) : 0;
    const uint64_t totalCleanGpu = p.knownGpuBytes + skinGpu;
    common->Printf(
        "Clean memory breakdown [%s]: process_private=%.1fMiB working_set=%.1fMiB | "
        "vk_device_local=%.1f/%.1fMiB vk_host_visible=%.1fMiB | "
        "clean_gpu_total=%.1fMiB (targets=%.1fMiB buffers=%.1fMiB static_tex=%.1fMiB dyn_tex=%.1fMiB "
        "rigid_arena=%.1fMiB skin=%.1fMiB blas_tlas=%.1fMiB) | "
        "clean_cpu_freed=(static_tex=%.1fMiB dyn_tex=%.1fMiB arena=%.1fMiB) "
        "backend_upload=(trimmed=%.1fMiB retained=%.1fMiB)\n",
        phase ? phase : "snapshot", privMiB, wsMiB,
        vkDevUsageMiB, vkDevBudgetMiB, vkHostUsageMiB,
        double(totalCleanGpu) * toMiB,
        double(p.offlineTargetsGpuBytes) * toMiB,
        double(p.offlineBuffersGpuBytes) * toMiB,
        double(p.staticTexturesGpuBytes) * toMiB,
        double(p.dynamicTexturesGpuBytes) * toMiB,
        double(p.rigidArenaGpuBytes) * toMiB,
        double(skinGpu) * toMiB,
        double(p.blasTlasGpuBytes) * toMiB,
        double(p.releasedStaticTexCpuBytes) * toMiB,
        double(p.releasedDynamicTexCpuBytes) * toMiB,
        double(p.releasedArenaCpuBytes) * toMiB,
        double(totalBackendUploadTrimmedBytes) * toMiB,
        double(lastBackendUploadRetainedBytes) * toMiB);
  } else {
    common->Printf(
        "Clean memory breakdown [%s]: process_private=%.1fMiB working_set=%.1fMiB | "
        "vk_device_local=%.1f/%.1fMiB vk_host_visible=%.1fMiB (pipeline inactive) | "
        "backend_upload=(trimmed=%.1fMiB retained=%.1fMiB)\n",
        phase ? phase : "snapshot", privMiB, wsMiB,
        vkDevUsageMiB, vkDevBudgetMiB, vkHostUsageMiB,
        double(totalBackendUploadTrimmedBytes) * toMiB,
        double(lastBackendUploadRetainedBytes) * toMiB);
  }
}

void ResetGpuForWorldUnload() {
  ReportCleanMemoryBreakdown("before_unload");
  ShutdownGpu();
  pendingUploadTrimNeeded = false;
  pendingUploadTrimSerial = 0;
  ReportCleanMemoryBreakdown("after_unload");
}
void ShutdownGpu() {
  // A failed wait is never permission to release the private operation. Its
  // owner uses Reset/DrainQuarantine, which checks the actual drain result.
  if(privateTransactionActive)return;
  if(current && current->privateMetadata) {
    // The experimental ownership charge includes retained global capacities.
    // Only a verified drain may release them and the private owner graph.
    try {if(current->context.device->waitForIdle())ReleaseDrainedPrivateRenderer();}catch(...){}
    return;
  }
  auto device = current           ? current->context.device
                : retired.empty() ? nvrhi::DeviceHandle{}
                                  : retired.front().second->context.device;
  if (device) {
    // A failed/device-lost wait proves no completion. Keep the one existing
    // current/pending/retired graph in place; pending recording pins still
    // prevent reuse, and another ShutdownGpu may attempt a verified drain.
    try {if(!device->waitForIdle())return;}catch(...) {return;}
  }
  pending.reset();
  pendingCommand=nullptr;
  pendingRoot.reset();
  pendingLighting.reset();pendingCompiledEmitters.reset();
  pendingSource.reset();
  heldRoots.clear();
  current.reset();
  retired.clear();
  if (device) device->runGarbageCollection();
  lastInfo = {};
}
#include "ConnectedPrivateGpu.inl"
} // namespace renderer_clean::connected
