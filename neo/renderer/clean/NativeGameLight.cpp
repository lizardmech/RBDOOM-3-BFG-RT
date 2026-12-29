// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "../../d3xp/Game_local.h"
#include "../RenderCommon.h"
#include "UnifiedShadingCache.h"
#include <chrono>
#include "ConnectedStaticRenderer.h"
#include "../Model_local.h"
#include "NativeAssetServices.h"
#include "NativeSourceProvider.h"
#include "NativeEscapedPose.h"
#include "NativeWorldAdmission.h"
#include "PtFixtureCapture.h"
#include "PtDynamicLights.h"
#include "StaticDiagnosticSelection.h"
#include "NativeDeclEpoch121.h"
#include "NativeGameFrontend.h"
#include "NativeBoundaryObserver.h"
#include "PlacedEffectLights.h"
#include "MaterialSurfaceClassifier.h"
#include "TransientCards.h"
#include "ConnectedStaticGpu.h"
#include "NativeSurfaceView.h"
#include "UnifiedSkinnedScene.h"
#include <cstring>
#include <memory_resource>
#include <new>
#include <optional>

void RB_GetShaderTextureMatrix(const float *, const textureStage_t *, float [16]);
void RB_BakeTextureMatrixIntoTexgen(idPlane [3], const float *);

namespace renderer_clean {
bool NativeWorldMembership::TryBuiltinPoseCallback126(idRenderEntityLocal &def,
    const renderView_s &view,bool &result) {
  if(def.parms.callback!=idEntity::ModelCallback || def.HasCleanWritableParmsAlias120())
    return false;
  // ModelCallback -> nonvirtual idEntity::UpdateRenderEntity reads entityNum
  // and timeGroup, and passes only the selected integer time to CreateFrame.
  // Neither function retains or forwards this address. The animator may update
  // joint bytes even at an unchanged address; the caller always deep-copies
  // the current palette after the callback, independent of its return value.
  result=idEntity::ModelCallbackReadOnly(&def.parms,&view);
  return true;
}
bool SealedNativeSkinSource::Matches(const idRenderModel *model,SourceKey key) const {
  return NativeMd5Model(model) && provider.ModelReady(model) && provider.ModelKey(model)==key &&
      static_cast<const idRenderModelMD5*>(model)->MatchesCleanSkinSource(key,jointCount);
}
AdmissionError CaptureNativeSkinPose(const idRenderEntityLocal &def,const renderView_s &view,
    RootStamp stamp,InstanceHandle handle,SourceKey source,uint64_t maxJoints,bool requireGameOwner,
    std::shared_ptr<const native_frontend::SkinPose> &out,bool rootView,const SealedNativeSkinSource *seal,
    uint32_t collapsedViewmodelVertices) {
  auto *profile=activeNativeCaptureProfile;
  if(profile && profile->enabled)++profile->poseCaptureCalls;
  out.reset();const auto &e=def.ReadCleanParms();
  auto fail=[&](AdmissionCode code,const char *why,uint64_t observed=0) {
    return AdmissionError{code,stamp,handle,observed,maxJoints,why,
      "Provide a completed native MD5 owner, exact current pose and explicit capacity; no bind-pose fallback"};
  };
  if(!NativeMd5Model(e.hModel) || !source.Valid() || !handle.generation || !stamp.Valid())
    return fail(AdmissionCode::SourceRevisionUnready,"Current MD5 bind source or incarnation is unready");
  const auto *model=static_cast<const idRenderModelMD5*>(e.hModel);
  if(seal && (!requireGameOwner || !NativeFrontendHasSerialOwner() ||
              !seal->Matches(model,source) || e.numJoints!=seal->jointCount))
    return fail(AdmissionCode::SourceRevisionUnready,"Sealed MD5 bind source or joint extent changed");
  if(!maxJoints)return fail(AdmissionCode::CapacityUnconfigured,"Explicit MD5 joint capacity is required");
  if(e.numJoints<=0 || uint64_t(e.numJoints)>maxJoints || e.numJoints!=model->NumJoints() || !e.joints)
    return fail(AdmissionCode::CapacityExceeded,"Required native joint palette is missing or exceeds capacity",uint64_t(std::max(0,e.numJoints)));
  const bool viewWeapon=NativeViewWeaponMatches(e,view.viewID,rootView);
  if(collapsedViewmodelVertices && !viewWeapon)
    return fail(AdmissionCode::InvalidIdentity,"Only a current native viewmodel can collapse a frozen prefix");
  if((e.weaponDepthHack && !viewWeapon) || (e.allowSurfaceInViewID && !viewWeapon) || e.modelDepthHack || e.timeGroup<0 || e.timeGroup>1 || e.callbackData)
    return fail(AdmissionCode::UnsupportedEntity,"MD5 depth-hack/time-group/custom callback behavior is unsupported");
  bool gameOwner=false;int spawn=-1;
  const idJointMat *checkedInput=nullptr;
  if(e.callback || requireGameOwner) {
    if(gameLocal.inCinematic && gameLocal.skipCinematic)
      return fail(AdmissionCode::SourceRevisionUnready,"Native animator evaluation is skipped during cinematic transition");
    const int n=e.entityNum;
    if(e.callback!=idEntity::ModelCallback || n<0 || n>=MAX_GENTITIES || !gameLocal.entities[n] ||
       gameLocal.spawnIds[n]<0 || gameRenderWorld!=def.world)
      return fail(AdmissionCode::InvalidIdentity,"Required MD5 game-owner linkage is stale or unsupported");
    auto *owner=gameLocal.entities[n];auto *native=owner->GetRenderEntity();
    auto *animator=owner->GetAnimator();
    const int slot=def.index, timeGroup=e.timeGroup;
    if(owner->GetModelDefHandle()!=slot || !native || native->hModel!=e.hModel ||
       native->joints!=e.joints || native->numJoints!=e.numJoints || !animator)
      return fail(AdmissionCode::InvalidIdentity,"MD5 game owner does not own this renderer handle/palette");
    if((viewWeapon || seal) && animator->ModelHandle()!=model)
      return fail(AdmissionCode::InvalidIdentity,seal ?
          "Sealed MD5 animator source differs from current renderer source" :
          "Weapon animator source differs from current renderer source");
    const auto *world=def.world;
    const auto *inputJoints=e.joints;
    spawn=gameLocal.spawnIds[n];gameOwner=true;
    // The real native callback creates the current animator frame here, once
    // at this original per-owner capture point. Only the current native owner,
    // including a privately issued and joined View borrow, may execute it;
    // arbitrary immutable preparation/publication jobs have no such role.
    if (auto *observer = activeNativeBoundaryObserver)
      observer->Record(BoundaryEventKind::PoseCallbackEnter, def.index, -1,
          view.time[e.timeGroup], false, nullptr, 0,
          gameLocal.GetTimeGroupTime(e.timeGroup));
    if(profile && profile->enabled)++profile->poseCallbackCalls;
    bool callbackResult=false;
    auto &mutableDef=const_cast<idRenderEntityLocal&>(def);
    const bool checkedEscape=def.HasCleanWritableParmsAlias120() &&
        CanStageEscapedPose(def,stamp,handle,source,*owner,spawn,*animator);
    if(checkedEscape) {
      callbackResult=idEntity::ModelCallbackReadOnly(&e,&view);
      if(auto status=StageEscapedPose(&def,stamp,handle,source,owner,spawn,animator,checkedInput))
        return status;
    } else if(!NativeWorldMembership::TryBuiltinPoseCallback126(mutableDef,view,callbackResult)) {
      const int previous=writerPoseGameEntity121;
      writerPoseGameEntity121=n;
      auto *parms=mutableDef.LegacyParmsAddress();
      writerPoseGameEntity121=previous;
      callbackResult=idEntity::ModelCallback(parms,&view);
    }
    if(profile && profile->enabled) {
      if(callbackResult)++profile->poseCallbackTrue;else ++profile->poseCallbackFalse;
    }
    if (auto *observer = activeNativeBoundaryObserver)
      observer->Record(BoundaryEventKind::PoseCallbackExit, slot, -1,
          view.time[timeGroup], false, nullptr, 0,
          gameLocal.GetTimeGroupTime(timeGroup), 0, callbackResult ? 1 : 0);
    if(gameLocal.entities[n]!=owner || gameLocal.spawnIds[n]!=spawn || owner->GetModelDefHandle()!=slot)
      return fail(AdmissionCode::InvalidIdentity,"MD5 owner changed during capture");
    if(seal) {
      // The callback can modify the palette. Resolve every live owner again
      // before reading either the current joints or the sealed inverse source.
      const auto *currentDef=gameRenderWorld==world ? world->ReadCleanEntityDef(slot) : nullptr;
      const auto *currentNative=owner->GetRenderEntity();
      auto *currentAnimator=owner->GetAnimator();
      if(currentDef!=&def || !currentNative || !currentAnimator || currentAnimator!=animator)
        return fail(AdmissionCode::InvalidIdentity,"Sealed MD5 definition or animator changed during capture");
      const auto &current=currentDef->ReadCleanParms();
      int animatorCount=0;
      idJointMat *animatorJoints=nullptr;
      currentAnimator->GetJoints(&animatorCount,&animatorJoints);
      if(current.entityNum!=n || current.hModel!=model || currentNative->hModel!=model ||
         currentAnimator->ModelHandle()!=model || !seal->Matches(current.hModel,source))
        return fail(AdmissionCode::SourceRevisionUnready,"Sealed MD5 source changed during capture");
      if(current.joints!=inputJoints || currentNative->joints!=inputJoints || animatorJoints!=inputJoints ||
         current.numJoints!=seal->jointCount || currentNative->numJoints!=seal->jointCount ||
         animatorCount!=seal->jointCount)
        return fail(AdmissionCode::InvalidIdentity,"Sealed MD5 palette changed during capture");
    }
  }
  try {
    auto pose=image_lease_audit::MakeSharedOwned<native_frontend::SkinPose>(image_lease_audit::OwnedTrackingActive()?image_lease_audit::PlanVectorBytes<gpu::Affine>(SIMD_ROUND_JOINTS(e.numJoints)):0);
    pose->stamp=stamp;pose->handle=handle;pose->source=source;
    pose->jointCount=uint32_t(e.numJoints);pose->nativeOwnerSpawn=spawn;pose->gameOwner=gameOwner;
    pose->viewWeapon=viewWeapon;pose->viewId=viewWeapon?view.viewID:0;
    pose->collapsedViewmodelVertices=collapsedViewmodelVertices;
    pose->joints.resize(SIMD_ROUND_JOINTS(e.numJoints));
    static_assert(sizeof(gpu::Affine)==sizeof(idJointMat),"native joint48");
    if(!model->CleanSkinMatrices(checkedInput?checkedInput:e.joints,e.numJoints,reinterpret_cast<idJointMat*>(pose->joints.data())))
      return fail(AdmissionCode::SourceRevisionUnready,"Native current/inverse-bind matrix capture failed");
    if(profile && profile->enabled) {
      profile->poseLogicalMatrices+=uint64_t(e.numJoints);
      profile->poseJointMatrices+=pose->joints.size();
      profile->poseCopiedBytes+=pose->joints.size()*sizeof(gpu::Affine);
    }
    for(const auto &joint:pose->joints)for(const auto *row:{joint.row0,joint.row1,joint.row2})
      for(int k=0;k<4;++k)if(!std::isfinite(row[k]))return fail(AdmissionCode::InvalidEvaluation,"Native joint matrix is nonfinite");
    if(auto *observer=activeNativeBoundaryObserver; observer && observer->poseEnabled) {
      // vector::size() is already bounded by its max_size; the guard is also
      // explicit so a diagnostic extent can never wrap or affect admission.
      if(pose->joints.size()>SIZE_MAX/sizeof(gpu::Affine) || pose->joints.size()>UINT32_MAX)
        observer->overflow=true;
      else observer->Pose({stamp.world,stamp.config,stamp.history,stamp.root,stamp.membership,
          handle.slot,handle.world,handle.generation,source.asset,source.reload,source.topology,
          pose->jointCount,uint32_t(pose->joints.size()),pose->nativeOwnerSpawn,pose->viewId,
          pose->gameOwner,pose->viewWeapon,0,0},pose->joints.data(),pose->joints.size()*sizeof(gpu::Affine));
    }
    if(profile && profile->enabled)++profile->poseCaptureSuccesses;
    out=std::move(pose);return {};
  } catch(const std::bad_alloc&) {return fail(AdmissionCode::AllocationExhausted,"Current owned MD5 pose allocation unavailable");}
}
namespace {
// All reads stay under the existing joined game/frontend lease. Weapons with
// no currently presented muzzle light contribute no required light member.
template<class F> void ForGameLights(F &&visit) {
  CountNativeLightCapture(&NativeLightCaptureProfile::gameOwnerPasses);
  for(int entity=0;entity<MAX_GENTITIES;++entity) {
    CountNativeLightCapture(&NativeLightCaptureProfile::gameOwnerSlots);
    const auto *e=gameLocal.entities[entity];if(!e)continue;
    CountNativeLightCapture(&NativeLightCaptureProfile::gameOwnerEntities);
    if(e->IsType(idLight::Type)) {
      CountNativeLightCapture(&NativeLightCaptureProfile::gameOwnerCandidates);
      visit(*e,static_cast<const idLight*>(e)->GetLightDefHandle(),false);
    }
    else if(e->IsType(idWeapon::Type)) {
      const auto &weapon=*static_cast<const idWeapon*>(e);
      for(bool world:{false,true})if(weapon.CleanMuzzleLightHandle(world)>=0) {
        CountNativeLightCapture(&NativeLightCaptureProfile::gameOwnerCandidates);
        visit(*e,weapon.CleanMuzzleLightHandle(world),true);
      }
    }
  }
}
}
void NativeOwnerLightPresented(const idEntity &owner,int slot,bool weapon,bool gui) {
  auto *world = dynamic_cast<idRenderWorldLocal *>(gameRenderWorld);
  if (!world)
    return;
  const int entity = owner.entityNumber;
  if (entity < 0 || entity >= MAX_GENTITIES ||
      gameLocal.entities[entity] != &owner || gameLocal.spawnIds[entity] < 0 ||
      slot < 0 || slot >= world->lightDefs.Num() || !world->lightDefs[slot] ||
      world->lightDefs[slot]->world != world ||
      world->lightDefs[slot]->index != slot)
    return; // Missing link is rejected by the opt-in capture, never guessed.
  auto &native = *world->lightDefs[slot];
  if (gui) {
    native.cleanWeaponGuiLightIncarnation = native.cleanCompiledIncarnation;
    native.cleanWeaponGuiLightOwner = entity;
    native.cleanWeaponGuiLightSpawn = gameLocal.spawnIds[entity];
    return;
  }
  native.cleanGameOwnerEntity = entity;
  native.cleanGameOwnerSpawn = gameLocal.spawnIds[entity];
  native.cleanGameOwnerPresented = true;
  native.cleanWeaponLightPresented = weapon;
  if (!weapon && owner.IsType(idLight::Type) &&
      cvarSystem->GetCVarBool("r_cleanCompiledWorldOnly") &&
      cvarSystem->GetCVarBool("r_cleanCompiledAuthoredLights")) {
    world->RegisterCleanCompiledLight(entity, gameLocal.spawnIds[entity]);
  }
  if (!world->cleanMembership)
    return;
  auto &m = *world->cleanMembership;
  if (m.filteredStaticDiagnostic_ && StaticDiagnosticExclude(native, m.corePreview_))
    return;
  if (size_t(slot) >= m.gameLightLinks_.size())
    return;
  const auto identity = m.LightIdentity(slot);
  if (!identity.generation)
    return;
  auto &link = m.gameLightLinks_[slot];
  link = {};
  link.light = identity;
  link.entityNumber = uint32_t(entity);
  link.spawnId = gameLocal.spawnIds[entity];
  link.evaluatedStageColor = weapon;
}
// Only the producer of a newly allocated light can label it. Updates
// animate that same instance. No entity pointer or handle survives free.
static void TagEffectLight(int slot,const std::string &key) {
  auto *world=dynamic_cast<idRenderWorldLocal *>(gameRenderWorld);
  if (!world || slot<0 || slot>=world->lightDefs.Num()) return;
  auto *light=world->lightDefs[slot];
  if (!light || light->world!=world || light->index!=slot) return;
  light->cleanEffectKey=key.c_str();
}
void NativeEffectLightCreated(int slot,const char *role,const char *definition) {
  TagEffectLight(slot,dynamic_light::effects::Key(role,definition));
}
void NativeWeaponGlowCreated(int slot,const idDeclEntityDef *definition,const char *part) {
  if (definition) TagEffectLight(slot,dynamic_light::effects::GlowKey(definition->GetName(),part));
}

void NativeGameLightPresented(const idLight &owner) {
  NativeOwnerLightPresented(owner,owner.GetLightDefHandle(),false,false);
}
void NativeWeaponLightsPresented(const idWeapon &owner) {
  for(bool world:{false,true})NativeOwnerLightPresented(owner,owner.CleanMuzzleLightHandle(world),true,false);
}
void NativeWeaponGuiLightPresented(const idWeapon &owner) {
  NativeOwnerLightPresented(owner, owner.CleanGuiLightHandle(), true, true);
}

static bool BindWeaponGuiLight(const idRenderLightLocal &light, const std::array<float, 3> &rgb,
    UnifiedShadingCache &shading, UnifiedShadingAppend &append, WeaponGuiLight &out) {
  const auto *material = light.lightShader;
  if (!light.parms.pointLight || !material || light.LightCastsShadows() ||
      light.parms.noSpecular || material->GetNumStages() != 1) return false;
  const auto &stage = *material->GetStage(0);
  if (stage.texture.hasMatrix) return false;

  WeaponGuiLight binding;
  const auto &projection = light.baseLightProject;
  for (size_t i = 0; i < 4; ++i) {
    if (!std::isfinite(projection[0][i]) || !std::isfinite(projection[1][i]) ||
        !std::isfinite(projection[2][i])) return false;
    binding.s[i] = projection[0][i];
    binding.t[i] = projection[1][i];
    binding.falloff[i] = projection[2][i];
  }
  const float scale = connected::CurrentPtLightScales().analytic;
  for (size_t i = 0; i < 3; ++i) {
    binding.origin[i] = light.globalLightOrigin[i];
    binding.rgb[i] = std::max(rgb[i], 0.0f) * scale;
    if (!std::isfinite(binding.origin[i]) || !std::isfinite(binding.rgb[i])) return false;
  }
  const auto projectionImage = shading.ResolveWeaponGuiLightImage(stage.texture.image, append);
  const auto falloffImage = shading.ResolveWeaponGuiLightImage(light.falloffImage, append);
  if (!projectionImage.valid || !falloffImage.valid) return false;
  binding.projectionTexture = projectionImage.bindlessIndex;
  binding.falloffTexture = falloffImage.bindlessIndex;
  out = binding;
  return true;
}


namespace {

void CaptureProjectedPointStages(const idRenderLightLocal &light, const renderView_t &view,
    const NativeAdmissionLimits &limits, UnifiedShadingCache &cache, UnifiedShadingAppend &append,
    std::vector<SpectrumLight> &out, bool spectrum) {
  const auto &material = *light.lightShader;
  const uint64_t tableLimit = limits.maxNativeTableSamples ? limits.maxNativeTableSamples : 1024u;
  if (out.size() == SpectrumFrame::MaxLights || !light.parms.pointLight ||
      light.parms.parallel || (spectrum && light.LightCastsShadows()) || material.GetState() != DS_PARSED ||
      material.TestMaterialFlag(MF_DEFAULTED) || material.IsFogLight() ||
      material.IsBlendLight() || material.IsAmbientLight() ||
      material.GetNumRegisters() > MAX_EXPRESSION_REGISTERS ||
      !material.CleanTablesReady(tableLimit)) return;
  float regs[MAX_EXPRESSION_REGISTERS];
  if (material.CleanEvaluateRegisters(regs, light.parms.shaderParms, view.shaderParms,
          view.time[0] * .001f, light.parms.referenceSound, tableLimit) !=
      CleanMaterialEvalStatus::Complete) return;
  for (int i = 0; i < material.GetNumStages() && out.size() < SpectrumFrame::MaxLights; ++i) {
    const auto &stage = *material.GetStage(i);
    if (!regs[stage.conditionRegister] || stage.lighting != SL_AMBIENT || stage.newStage ||
        stage.texture.cinematic || stage.texture.dynamic != DI_STATIC ||
        stage.texture.texgen != TG_EXPLICIT) continue;
    SpectrumLight value{};
    auto &binding = value.binding;
    bool lit = false;
    for (int c = 0; c < 3; ++c) {
      const float native = regs[stage.color.registers[c]];
      // Spectrum stages control the writing's reveal and sampled artwork.
      // Ordinary projected interactions retain the native analytic gain.
      const float scale = spectrum ? 1.f : connected::CurrentPtLightScales().analytic * r_lightScale.GetFloat();
      binding.rgb[c] = native >= .001f && std::isfinite(native) ? native * scale : 0.f;
      lit |= binding.rgb[c] > 0.f;
      binding.origin[c] = light.globalLightOrigin[c];
      value.mins[c] = light.globalLightBounds[0][c];
      value.maxs[c] = light.globalLightBounds[1][c];
    }
    if (!lit) continue;
    idPlane projected[3]{light.lightProject[0], light.lightProject[1], light.lightProject[2]};
    // Native orthographic point projection has Q=1. Keep the original box planes
    // for volume rejection while applying the authored animated matrix to S/T.
    if (projected[2][0] != 0.f || projected[2][1] != 0.f ||
        projected[2][2] != 0.f || projected[2][3] != 1.f) continue;
    if (stage.texture.hasMatrix) {
      float matrix[16];
      RB_GetShaderTextureMatrix(regs, &stage.texture, matrix);
      RB_BakeTextureMatrixIntoTexgen(projected, matrix);
    }
    bool finite = true;
    for (int c = 0; c < 4; ++c) {
      binding.s[c] = light.lightProject[0][c];
      binding.t[c] = light.lightProject[1][c];
      binding.falloff[c] = light.lightProject[3][c];
      binding.projectedS[c] = projected[0][c];
      binding.projectedT[c] = projected[1][c];
      finite &= std::isfinite(binding.s[c]) && std::isfinite(binding.t[c]) &&
          std::isfinite(binding.falloff[c]) && std::isfinite(projected[0][c]) &&
          std::isfinite(projected[1][c]);
    }
    if (!finite) continue;
    const auto image = cache.ResolveWeaponGuiLightImage(stage.texture.image, append);
    const auto falloff = cache.ResolveWeaponGuiLightImage(light.falloffImage, append);
    if (!image.valid || !falloff.valid) continue;
    const uint32_t lobes = light.parms.noSpecular ? 1u : 3u;
    binding.images = {image.bindlessIndex, falloff.bindlessIndex, spectrum ? 0u : lobes, 0};
    value.spectrum = material.Spectrum();
    value.specular = !light.parms.noSpecular;
    out.push_back(value);
  }
}

constexpr char PlacedEffectLightPath[] = "pt/effects/lights.txt";

bool ReadEffectLightRules(const char *path, std::vector<PlacedEffectLight> &rules) {
  idFileLocal file = fileSystem->OpenFileRead(path, false);
  if (!file) return false;
  const int size = file->Length();
  std::string bytes(size > 0 && size <= 65536 ? size_t(size) : 0, '\0');
  const bool read = size == 0 || (!bytes.empty() && file->Read(bytes.data(), size) == size);
  std::istringstream input(bytes);
  if (read && ParsePlacedEffectLights(input, rules)) return true;
  common->Warning("Invalid PT effect lights in %s", path);
  return false;
}

const std::vector<PlacedEffectLight> &PlacedEffectLightsForWorld(uint64_t world) {
  static uint64_t loadedWorld = 0;
  static std::vector<PlacedEffectLight> entries;
  if (loadedWorld == world) return entries;
  loadedWorld = world;
  entries.clear();
  ReadEffectLightRules(StockEffectLightPath, entries);
  std::vector<PlacedEffectLight> overrides;
  if (ReadEffectLightRules(PlacedEffectLightPath, overrides))
    MergeEffectLightRules(entries, overrides);
  idStr map = gameLocal.GetMapName();
  map.BackSlashesToSlashes();
  map.StripFileExtension();
  if (!idStr::Icmpn(map.c_str(), "maps/", 5)) map = map.Mid(5, map.Length() - 5);
  entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const auto &entry) {
    return !entry.map.empty() && idStr::Icmp(map.c_str(), entry.map.c_str()) != 0;
  }), entries.end());
  return entries;
}

bool ValidArtworkMaterial(const idMaterial &material) {
  return material.IsDrawn() && material.Coverage()==MC_TRANSLUCENT &&
      !material.TestMaterialFlag(MF_DEFAULTED | MF_POLYGONOFFSET) && !material.HasGui() &&
      !material.GetEntityGui() && !material.HasSubview() && !material.Spectrum() &&
      material.GetSort()>SS_GUI && material.GetSort()<SS_POST_PROCESS;
}

std::optional<EffectStageBlend> NativeArtworkBlend(const shaderStage_t &stage) {
  constexpr uint64_t unsupported = GLS_COLORMASK | GLS_ALPHAMASK | GLS_BLENDOP_BITS |
      GLS_OVERRIDE | GLS_POLYMODE_LINE | GLS_STENCIL_FUNC_BITS | GLS_STENCIL_OP_BITS | GLS_POLYGON_OFFSET;
  if (stage.newStage || stage.stencilStage || stage.privatePolygonOffset ||
      (stage.drawStateBits & unsupported) || stage.lighting!=SL_AMBIENT ||
      !stage.texture.image || stage.texture.texgen!=TG_EXPLICIT ||
      stage.texture.dynamic!=DI_STATIC || stage.texture.cinematic || stage.texture.videoMap) return {};
  switch (stage.drawStateBits & (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS)) {
    case GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE: return EffectStageBlend::Add;
    case GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE: return EffectStageBlend::AlphaAdd;
    case GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA: return EffectStageBlend::AlphaOver;
    case GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE_MINUS_SRC_COLOR: return EffectStageBlend::InverseRgb;
    default: return {};
  }
}

bool ArtworkMayEmit(const idMaterial &material) {
  if (!ValidArtworkMaterial(material)) return false;
  for (int i=0; i<material.GetNumStages(); ++i) {
    const auto blend = NativeArtworkBlend(*material.GetStage(i));
    if (blend==EffectStageBlend::Add || blend==EffectStageBlend::AlphaAdd) return true;
  }
  return false;
}

const idDeclParticle *PlacedParticle(const renderEntity_t &parms) {
  const auto *model = dynamic_cast<const idRenderModelPrt *>(parms.hModel);
  return model ? model->CleanParticleDecl() : nullptr;
}

const idMaterial *EffectMaterial(const idParticleStage &stage, const renderEntity_t &parms) {
  return R_RemapShaderBySkin(stage.material,parms.customSkin,parms.customShader);
}

struct ArtworkEffectCache {
  static constexpr size_t ScratchBytes = 768 * 1024;
  std::unique_ptr<std::byte[]> scratch;
  uint64_t world = 0, ownerRevision = 0, declarationRevision = 0;
  std::vector<int> owners;
  const connected::CompiledWorldPublication *areaCardSource = nullptr;
  std::vector<size_t> areaCards;
  bool warnedBudget = false, warnedRows = false;
};

// Each producer gets a bounded share before unused integration work can
// roll forward. Finite-light slots are assigned independently of this work.
constexpr unsigned MaxEffectTapsPerProducer = 16384;
constexpr unsigned MaxEffectOwnersPerProducer = 1024;

struct ArtworkLightStage {
  uint32_t image = UINT32_MAX;
  std::array<float,4> tint{};
  float uv[16]{};
  float alphaTest = -1.f;
  textureRepeat_t repeat = TR_REPEAT;
  stageVertexColor_t vertexColor = SVC_IGNORE;
  EffectStageBlend blend = EffectStageBlend::Add;

};

const PlacedEffectLight *FindMaterialLight(const std::vector<PlacedEffectLight> &rules,
    const idMaterial &material) {
  const auto match = std::find_if(rules.begin(),rules.end(),[&](const auto &entry) {
    return (entry.rule==EffectLightRule::Material || entry.rule==EffectLightRule::AppearanceOnly) &&
        !idStr::Icmp(material.GetName(),entry.particle.c_str());
  });
  return match==rules.end() ? nullptr : &*match;
}

bool IsAppearanceOnly(const PlacedEffectLight *rule) {
  return rule && rule->rule==EffectLightRule::AppearanceOnly;
}

struct EffectIntegrationBudget {
  unsigned taps = 0;
  unsigned ownerTaps = 0;
  bool lost = false;

  bool Charge(unsigned count) {
    if (count>taps || count>ownerTaps) {
      lost = true;
      return false;
    }
    taps -= count;
    ownerTaps -= count;
    return true;
  }
};

idVec3 EffectTransform(const gpu::Affine &a, const idVec3 &p) {
  return idVec3(a.row0[0]*p.x+a.row0[1]*p.y+a.row0[2]*p.z+a.row0[3],
      a.row1[0]*p.x+a.row1[1]*p.y+a.row1[2]*p.z+a.row1[3],
      a.row2[0]*p.x+a.row2[1]*p.y+a.row2[2]*p.z+a.row2[3]);
}

enum class CardLightShape : uint32_t { Fixed, Billboard, Ribbon };

uint32_t CardLightWord(float value) {
  uint32_t word;
  std::memcpy(&word,&value,sizeof(word));
  return word;
}

gpu::Uint4 CardLightWords(float a, float b, float c, float d) {
  return {CardLightWord(a),CardLightWord(b),CardLightWord(c),CardLightWord(d)};
}

struct CardLightCollection {
  using Rows = std::array<gpu::Uint4,gpu::EffectCardRows>;
  using StageRows = std::array<gpu::Uint4,gpu::EffectCardStageRows>;
  struct Candidate { Rows rows; float weight; };
  struct StageGroup {
    std::array<StageRows,8> rows{};
    unsigned count = 0;
    uint32_t address = UINT32_MAX;
  };
  struct OwnerCards {
    explicit OwnerCards(std::pmr::memory_resource *memory) : cards(memory) {}
    std::pmr::vector<Candidate> cards;
    size_t next = 0;
  };
  const idRenderWorldLocal &world;
  UnifiedShadingCache &shading;
  UnifiedShadingAppend &append;
  std::pmr::memory_resource *memory;
  uint64_t owner = 0;
  // Keep BSP and owner sort order. Consecutive births often share both,
  // but moving particles can cross an area boundary within one stage.
  using Key = std::pair<int,uint64_t>;
  std::pmr::map<Key,OwnerCards> candidates{memory};
  Key lastKey{};
  OwnerCards *lastBatch = nullptr;
  std::pmr::vector<StageGroup> stageGroups{memory};
  std::pmr::map<const idImage *,uint32_t> images{memory};
  bool bindingsDeferred = false;

  uint32_t Image(const idImage &image, textureRepeat_t repeat) {
    const auto existing = images.find(&image);
    if (existing!=images.end()) return existing->second;
    if (images.size()==64) {
      bindingsDeferred = true;
      return UINT32_MAX;
    }
    using Image = native_frontend::Image;
    const auto tex = shading.ResolveImage(&image,Image::Usage::Emission,Image::Encoding::Rgba,
        append,repeat==TR_CLAMP_TO_ZERO);
    const uint32_t index = tex.valid ? tex.bindlessIndex : UINT32_MAX;
    images.emplace(&image,index);
    return index;
  }

  void Add(const idDrawVert (&verts)[4], const float (&width)[4], const triIndex_t (&tri)[6],
      CardLightShape shape, cullType_t cull, const std::array<ArtworkLightStage,8> &stages,
      unsigned count, uint32_t &stageGroup, float gain) {
    if (!count || !(gain>0.f)) return;
    static_assert(SVC_IGNORE==0 && SVC_MODULATE==1 && SVC_INVERSE_MODULATE==2);
    static_assert(CT_FRONT_SIDED==0 && CT_BACK_SIDED==1 && CT_TWO_SIDED==2);
    Rows rows{};
    idVec3 pivot{0,0,0};
    float widthSum = 0.f;
    uint32_t colors[4]{};
    for (int i=0;i<4;++i) {
      const auto &v = verts[i];
      if (!std::isfinite(v.xyz.x) || !std::isfinite(v.xyz.y) || !std::isfinite(v.xyz.z) ||
          !std::isfinite(v.GetTexCoord().x) || !std::isfinite(v.GetTexCoord().y) ||
          !std::isfinite(width[i])) return;
      pivot += v.xyz*.25f;
      if (shape==CardLightShape::Ribbon) {
        widthSum += std::abs(width[i]);
      }
      rows[i] = CardLightWords(v.xyz.x,v.xyz.y,v.xyz.z,width[i]);
      for (unsigned c=0;c<4;++c) colors[i] |= uint32_t(v.color[c])<<(8*c);
    }
    const idVec3 center = pivot;
    float area = 0.f;
    if (shape==CardLightShape::Ribbon) {
      // The two farthest corners lie on opposite ends of the centre line.
      // Use the first distinct endpoint to preserve the native winding.
      pivot = vec3_zero;
      for (int i=1;i<4;++i) {
        const auto axis = verts[i].xyz-verts[0].xyz;
        if (axis.LengthSqr()>pivot.LengthSqr()) pivot = axis;
      }
      area = .5f*widthSum*pivot.Length();
    } else {
      for (int i=0;i<6;i+=3)
        area += .5f*(verts[tri[i+1]].xyz-verts[tri[i]].xyz).
                         Cross(verts[tri[i+2]].xyz-verts[tri[i]].xyz).Length();
    }
    if (!(area>0.f && area<=1.e7f)) return;

    // Tint times area is a cheap conservative importance estimate. It gives
    // dark-edged images and narrow bright texels full endpoint support.
    float peak = 0.f;
    for (unsigned i=0;i<count;++i) {
      const auto &stage = stages[i];
      if (stage.blend!=EffectStageBlend::Add && stage.blend!=EffectStageBlend::AlphaAdd) continue;
      const bool alphaAdd = stage.blend==EffectStageBlend::AlphaAdd;
      for (const auto &v : verts) {
        const auto mod = [&](int k) {
          const float c = v.color[k]/255.f;
          return stage.tint[k]*(stage.vertexColor==SVC_IGNORE ? 1.f :
                 (stage.vertexColor==SVC_MODULATE ? c : 1.f-c));
        };
        const float alpha = alphaAdd ? mod(3) : 1.f;
        peak = std::max(peak,alpha*std::max({mod(0),mod(1),mod(2)}));
      }
    }
    if (!(peak>0.f)) return;

    if (stageGroup==UINT32_MAX) {
      stageGroup = uint32_t(stageGroups.size());
      auto &group = stageGroups.emplace_back();
      group.count = count;
      for (unsigned i=0;i<count;++i) {
        const auto &st = stages[i];
        const uint32_t address = st.repeat==TR_REPEAT ? 0u : (st.repeat==TR_CLAMP ? 1u : 2u);
        group.rows[i] = {{
          {st.image,uint32_t(st.blend)|(uint32_t(st.vertexColor)<<2)|(address<<4),
              CardLightWord(st.alphaTest),CardLightWord(st.tint[3])},
          CardLightWords(st.uv[0],st.uv[4],st.uv[12],st.tint[0]),
          CardLightWords(st.uv[1],st.uv[5],st.uv[13],st.tint[1]),
          CardLightWords(st.tint[2],0.f,0.f,0.f)
        }};
      }
    }
    for (int i=0;i<2;++i) {
      const auto a = verts[i*2].GetTexCoord(), b = verts[i*2+1].GetTexCoord();
      rows[4+i] = CardLightWords(a.x,a.y,b.x,b.y);
    }
    uint32_t indices = 0;
    for (int i=0;i<6;++i) indices |= uint32_t(tri[i])<<(2*i);
    rows[6] = {colors[0],colors[1],colors[2],colors[3]};
    rows[7] = {stageGroup,uint32_t(shape)|(uint32_t(cull)<<2)|(indices<<4),CardLightWord(gain),count};
    rows[8] = CardLightWords(pivot.x,pivot.y,pivot.z,0.f);
    const float weight = area*std::max(.015625f,peak)*gain;
    if (!std::isfinite(weight)) return;
    const Key key{world.PointInArea(center),owner};
    if (!lastBatch || key!=lastKey) {
      lastBatch = &candidates.try_emplace(key,memory).first->second;
      lastKey = key;
    }
    lastBatch->cards.push_back({rows,weight});
  }

  void Finish(CompiledLightFrame &frame) {
    if (candidates.empty()) return;
    float total = 0.f;
    // Round-robin occupied BSP areas, then owners within each area. An
    // inactive owner never enters the queue. Keep native row order per owner.
    struct AreaQueue {
      explicit AreaQueue(std::pmr::memory_resource *storage) : owners(storage) {}
      std::pmr::vector<OwnerCards*> owners;
      size_t first = 0;
    };
    std::pmr::vector<AreaQueue> areas{memory};
    size_t remaining = 0;
    int currentArea = 0;
    for (auto &[key,batch] : candidates) {
      if (areas.empty() || currentArea!=key.first) {
        areas.emplace_back(memory);
        currentArea=key.first;
      }
      remaining += batch.cards.size();
      areas.back().owners.push_back(&batch);
    }

    // Write accepted records straight into the final upload. Defer only the
    // stage indices so the shared stage suffix stays in first-use order.
    auto &out = frame.effectCardRows;
    uint32_t accepted = 0, stageCount = 0;
    size_t possibleStages = 0;
    for (const auto &group : stageGroups) possibleStages += group.count;
    out.reserve(1+std::min<size_t>(remaining,gpu::EffectCardCapacity)*gpu::EffectCardRows+
        std::min<size_t>(possibleStages,gpu::EffectCardStageCapacity)*gpu::EffectCardStageRows);
    out.emplace_back();
    std::pmr::vector<uint32_t> stageOrder{memory};
    stageOrder.reserve(stageGroups.size());
    for (bool progressed=true; progressed && accepted<gpu::EffectCardCapacity;) {
      progressed = false;
      for (auto &area : areas) {
        if (area.first==area.owners.size() || accepted==gpu::EffectCardCapacity) continue;
        auto *batch = area.owners[area.first++];
        auto &candidate = batch->cards[batch->next++];
        if (batch->next<batch->cards.size()) area.owners.push_back(batch);
        progressed = true;
        const auto groupIndex = candidate.rows[7].x;
        auto &group = stageGroups[groupIndex];
        if (group.address==UINT32_MAX) {
          if (stageCount+group.count>gpu::EffectCardStageCapacity) continue;
          group.address = stageCount*gpu::EffectCardStageRows;
          stageCount += group.count;
          stageOrder.push_back(groupIndex);
        }
        // Keep the actual density from adjacent CDF values. If float
        // precision would give this card zero support, raise its proposal
        // weight by one representable increment.
        const float next = std::max(total+candidate.weight,std::nextafter(total,INFINITY));
        if (!std::isfinite(next)) continue;
        total = next;
        auto &record = candidate.rows;
        record[7].x = group.address;
        record[8].w = CardLightWord(total);
        out.insert(out.end(),record.begin(),record.end());
        ++accepted;
      }
    }
    frame.effectCardsDropped = uint32_t(remaining-accepted);
    if (!accepted) { out.clear(); return; }
    out.front() = {accepted,uint32_t(out.size()),CardLightWord(total),0};
    for (const auto index : stageOrder) {
      const auto &group = stageGroups[index];
      for (unsigned i=0;i<group.count;++i)
        out.insert(out.end(),group.rows[i].begin(),group.rows[i].end());
    }
  }
};

unsigned ReadArtworkLightStages(const idMaterial &material, const renderEntity_t &parms,
    const renderView_s &view, uint64_t tableLimit, CardLightCollection &cards,
    std::array<ArtworkLightStage,8> &stages) {
  if (!ArtworkMayEmit(material) || parms.timeGroup<0 || parms.timeGroup>=2 ||
      material.GetNumRegisters() > MAX_EXPRESSION_REGISTERS ||
      !material.CleanTablesReady(tableLimit) || material.GetNumStages() > int(stages.size())) return 0;
  const float time = view.time[parms.timeGroup]*.001f;
  float parmsRgb[MAX_ENTITY_SHADER_PARMS];
  std::copy_n(parms.shaderParms,MAX_ENTITY_SHADER_PARMS,parmsRgb);
  if (parms.referenceShader && !EvaluateReferenceShaderRgb(*parms.referenceShader,parmsRgb,
      view.shaderParms,time,parms.referenceSound)) return 0;
  float regs[MAX_EXPRESSION_REGISTERS];
  if (material.CleanEvaluateRegisters(regs,parmsRgb,view.shaderParms,
          time,parms.referenceSound,tableLimit)!=CleanMaterialEvalStatus::Complete) return 0;

  unsigned count = 0;
  bool haveAdd = false;
  for (int i=0; i<material.GetNumStages(); ++i) {
    const auto &stage = *material.GetStage(i);
    if (!std::isfinite(regs[stage.conditionRegister])) return 0;
    if (regs[stage.conditionRegister]==0.f || stage.lighting!=SL_AMBIENT) continue;
    const auto rawBlend = stage.drawStateBits & (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS);
    if (rawBlend==(GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE)) continue;
    const auto blend = NativeArtworkBlend(stage);
    // No estimate for an active external destination-alpha or screen reader.
    if (!blend) return 0;
    const bool additive = *blend==EffectStageBlend::Add || *blend==EffectStageBlend::AlphaAdd;
    if (!additive && !haveAdd) continue;

    ArtworkLightStage out{};
    out.blend = *blend;
    out.vertexColor = stage.vertexColor;
    for (int c=0; c<4; ++c) {
      const float channel = regs[stage.color.registers[c]];
      if (!std::isfinite(channel)) return 0;
      out.tint[c] = std::clamp(channel,0.f,1.f);
    }
    if (stage.hasAlphaTest) {
      out.alphaTest = regs[stage.alphaTestRegister];
      if (!std::isfinite(out.alphaTest)) return 0;
    }
    if (*blend!=EffectStageBlend::AlphaOver && std::max({out.tint[0],out.tint[1],out.tint[2]})==0.f) continue;
    if ((*blend==EffectStageBlend::AlphaAdd || *blend==EffectStageBlend::AlphaOver ||
         stage.hasAlphaTest) && out.tint[3]==0.f) continue;
    out.uv[0] = out.uv[5] = 1.f;
    if (stage.texture.hasMatrix) RB_GetShaderTextureMatrix(regs,&stage.texture,out.uv);
    if (!std::all_of(std::begin(out.uv),std::end(out.uv),[](float v){return std::isfinite(v);})) return 0;
    out.repeat = stage.texture.image->GetDeclaredRepeat();
    if (out.repeat!=TR_REPEAT && out.repeat!=TR_CLAMP && out.repeat!=TR_CLAMP_TO_ZERO) return 0;
    out.image = cards.Image(*stage.texture.image,out.repeat);
    if (out.image==UINT32_MAX) return 0;
    stages[count++] = out;
    haveAdd |= additive;
  }
  return haveAdd ? count : 0;
}

// Expand the native birth once, using a fixed basis for view-facing cards.
// Ribbon endpoints remain in world space and only their width turns at shading.
void AddParticleBirthCards(CardLightCollection &cards, const idParticleStage &particle,
    const PlacedEffectLight *rule, particleGen_t gen, const std::array<ArtworkLightStage,8> &stages,
    unsigned count, uint32_t &stageGroup, EffectIntegrationBudget &budget,
    cullType_t cull, const gpu::Affine *transform = nullptr) {
  if (budget.lost || !count || particle.animationFrames>64 ||
      !std::isfinite(particle.animationRate) || particle.animationRate<0.f ||
      particle.animationRate>1000.f || !(particle.particleLife>0.f && particle.particleLife<=60.f))
    return;
  const bool aimed = particle.orientation==POR_AIMED;
  if (aimed && (!(particle.orientationParms[0]>=0 && particle.orientationParms[0]<=8) ||
      std::abs(particle.orientationParms[1])>60.f || !std::isfinite(particle.orientationParms[1]))) return;
  const unsigned quads = unsigned(aimed ? idMath::Ftoi(particle.orientationParms[0])+1 : 1)*
      (particle.animationFrames>1 ? 2u : 1u);
  if (!budget.Charge(quads*count*4u)) return;

  static const renderView_t canonical = [] {
    renderView_t view{};
    view.viewaxis.Identity();
    return view;
  }();
  gen.renderView = &canonical;
  idDrawVert vertices[72];
  const int written = particle.CreateParticle(&gen,vertices,aimed);
  const auto shape = aimed ? CardLightShape::Ribbon :
      (particle.orientation==POR_VIEW ? CardLightShape::Billboard : CardLightShape::Fixed);
  constexpr triIndex_t triangles[6] = {0,2,3,0,3,1};
  for (int base=0;base<written;base+=4) {
    idDrawVert quad[4];
    float widths[4]{};
    for (int i=0;i<4;++i) {
      quad[i] = vertices[base+i];
      auto &p = quad[i].xyz;
      p = transform ? EffectTransform(*transform,p) : gen.renderEnt->origin+p*gen.renderEnt->axis;
    }
    if (aimed) for (int i=0;i<4;i+=2) {
      const float half = .5f*(quad[i].xyz-quad[i+1].xyz).Length();
      widths[i] = half;
      widths[i+1] = -half;
      quad[i].xyz = quad[i+1].xyz = (quad[i].xyz+quad[i+1].xyz)*.5f;
    }
    cards.Add(quad,widths,triangles,shape,cull,stages,count,stageGroup,rule ? rule->artworkGain : 1.f);
  }
}

void AddPlacedParticleCards(CardLightCollection &cards, const idParticleStage &particle,
    const idMaterial &material, const PlacedEffectLight *rule, const renderEntity_t &parms,
    const renderView_s &view, uint64_t tableLimit, EffectIntegrationBudget &budget) {
  if (material.Deform()!=DFRM_NONE || particle.totalParticles<=0 ||
      particle.totalParticles>MaxSpillParticlesPerStage) return;
  const int time = view.time[parms.timeGroup];
  const float stageAge = time+parms.shaderParms[SHADERPARM_TIMEOFFSET]*1000.f-particle.timeOffset*1000.f;
  const float diversity = parms.shaderParms[SHADERPARM_DIVERSITY];
  if (!(std::abs(stageAge)<1.e9f && std::abs(diversity)<=1.e4f) || particle.cycleMsec<=0) return;
  const int cycle = int(stageAge)/particle.cycleMsec;
  const auto seed = [diversity](int cycle) {
    return int((uint32_t(cycle)<<10)&idRandom::MAX_RAND)^int(diversity*idRandom::MAX_RAND);
  };
  idRandom current(seed(cycle)), previous(seed(cycle-1));
  int stepped = -1;
  std::array<ArtworkLightStage,8> stages{};
  unsigned count = 0;
  bool readStages = false;
  uint32_t stageGroup = UINT32_MAX;
  VisitPlacedEffectParticles(time,parms.shaderParms[SHADERPARM_TIMEOFFSET],
      parms.shaderParms[SHADERPARM_PARTICLE_STOPTIME],particle.timeOffset,particle.particleLife,
      particle.spawnBunching,particle.cycles,particle.cycleMsec,particle.totalParticles,
      [&](int index,float fraction) {
    if (budget.lost) return;
    if (!readStages) {
      count = ReadArtworkLightStages(material,parms,view,tableLimit,cards,stages);
      readStages = true;
    }
    if (!count) return;
    while (stepped<index) {
      current.RandomInt();
      previous.RandomInt();
      ++stepped;
    }
    const int bunch = int(particle.particleLife*1000.f*particle.spawnBunching*index/particle.totalParticles);
    particleGen_t gen{};
    gen.renderEnt = &parms;
    gen.renderView = &view;
    gen.axis.Identity();
    gen.origin.Zero();
    gen.frac = fraction;
    gen.age = fraction*particle.particleLife;
    gen.index = index;
    gen.random = (int(stageAge)-bunch)/particle.cycleMsec==cycle ? current : previous;
    gen.originalRandom = gen.random;
    AddParticleBirthCards(cards,particle,rule,gen,stages,count,stageGroup,budget,material.GetCullType());
  });
}

void AddDeformedMeshCards(CardLightCollection &cards, const PlacedEffectLight *rule,
    const idMaterial &material, const renderEntity_t &parms, const renderView_s &view, uint64_t tableLimit,
    EffectIntegrationBudget &budget, const idDrawVert *vertices, int numVerts, const triIndex_t *indices,
    int numIndices, const gpu::Affine *transform, const gpu::Affine *joints = nullptr, uint32_t jointCount = 0) {
  if (numVerts<=0 || numVerts>64 || numVerts%4 || numIndices!=numVerts/4*6 ||
      (material.Deform()!=DFRM_SPRITE && material.Deform()!=DFRM_TUBE) || r_skipDeforms.GetBool()) return;
  std::array<ArtworkLightStage,8> stages{};
  const unsigned count = ReadArtworkLightStages(material,parms,view,tableLimit,cards,stages);
  if (!count || !budget.Charge(count*(numVerts/4)*4)) return;

  std::array<idDrawVert,64> points;
  for (int i=0;i<numVerts;++i) {
    points[i] = vertices[i];
    auto &point = points[i].xyz;
    if (joints) {
      point.Zero();
      unsigned total = 0;
      for (int k=0;k<4;++k) {
        const unsigned weight = vertices[i].color2[k];
        if (!weight) continue;
        if (vertices[i].color[k]>=jointCount) return;
        point += EffectTransform(joints[vertices[i].color[k]],vertices[i].xyz)*(weight/255.f);
        total += weight;
      }
      if (!total) return;
      std::fill_n(points[i].color,4,255);
    }
    if (transform) point = EffectTransform(*transform,point);
  }
  for (int i=0;i<numIndices;++i) {
    const int first = (i/6)*4;
    if (indices[i]<first || indices[i]>=first+4) return;
  }
  const bool tube = material.Deform()==DFRM_TUBE;
  uint32_t stageGroup = UINT32_MAX;
  for (int base=0;base<numVerts;base+=4) {
    idDrawVert quad[4];
    std::copy_n(points.data()+base,4,quad);
    triIndex_t tri[6];
    for (int i=0;i<6;++i) tri[i] = indices[(base/4)*6+i]-base;
    float widths[4]{};
    if (tube) R_DeformTubeQuad(quad,tri,vec3_zero,widths);
    else R_DeformSpriteQuad(quad,idVec3(0,1,0),idVec3(0,0,1));
    cards.Add(quad,widths,tri,tube ? CardLightShape::Ribbon : CardLightShape::Billboard,
        material.GetCullType(),stages,count,stageGroup,rule ? rule->artworkGain : 1.f);
  }
}

void AddNativeBillboardCard(CardLightCollection &cards, const PlacedEffectLight *rule,
    const idMaterial &material, const renderEntity_t &parms, const renderView_s &view, uint64_t tableLimit,
    EffectIntegrationBudget &budget, bool beam) {
  const auto *shader = parms.shaderParms;
  const idVec3 end = beam ? idVec3(shader[SHADERPARM_BEAM_END_X],shader[SHADERPARM_BEAM_END_Y],
      shader[SHADERPARM_BEAM_END_Z]) : parms.origin;
  const float width = shader[beam ? SHADERPARM_BEAM_WIDTH : SHADERPARM_SPRITE_WIDTH];
  const float height = shader[SHADERPARM_SPRITE_HEIGHT];
  const auto shape = beam ? MeasureNativeEffect(true,width,(end-parms.origin).Length())
                          : MeasureNativeEffect(false,width,height);
  if (!(shape.area>0.f) || material.Deform()!=DFRM_NONE) return;
  byte color[4];
  for (int c=0;c<4;++c) {
    if (!(std::abs(shader[c])<1.e4f)) return;
    color[c] = byte(idMath::Ftoi(shader[c]*255.f));
  }
  std::array<ArtworkLightStage,8> stages{};
  const unsigned count = ReadArtworkLightStages(material,parms,view,tableLimit,cards,stages);
  if (!count || !budget.Charge(count*4)) return;

  idDrawVert quad[4];
  for (auto &v : quad) {
    v.Clear();
    std::copy_n(color,4,v.color);
  }
  float widths[4]{};
  uint32_t stageGroup = UINT32_MAX;
  const float half = beam && width==0.f ? 1.f : .5f*width;
  if (beam) {
    quad[0].xyz = quad[1].xyz = parms.origin;
    quad[2].xyz = quad[3].xyz = end;
    widths[0] = widths[2] = half;
    widths[1] = widths[3] = -half;
    quad[0].SetTexCoord(0,0);
    quad[1].SetTexCoord(0,1);
    quad[2].SetTexCoord(1,0);
    quad[3].SetTexCoord(1,1);
    constexpr triIndex_t tri[6] = {0,2,1,2,3,1};
    cards.Add(quad,widths,tri,CardLightShape::Ribbon,material.GetCullType(),
        stages,count,stageGroup,rule ? rule->artworkGain : 1.f);
  } else {
    const idVec3 right(0,half,0), up(0,0,height*.5f);
    quad[0].xyz = parms.origin+(right+up)*parms.axis;
    quad[1].xyz = parms.origin+(-right+up)*parms.axis;
    quad[2].xyz = parms.origin+(-right-up)*parms.axis;
    quad[3].xyz = parms.origin+(right-up)*parms.axis;
    quad[0].SetTexCoord(0,0);
    quad[1].SetTexCoord(1,0);
    quad[2].SetTexCoord(1,1);
    quad[3].SetTexCoord(0,1);
    constexpr triIndex_t tri[6] = {0,1,3,1,2,3};
    cards.Add(quad,widths,tri,CardLightShape::Fixed,material.GetCullType(),
        stages,count,stageGroup,rule ? rule->artworkGain : 1.f);
  }
}

struct SurfaceBirthBudget {
  unsigned int triangles = 0;
  unsigned int quads = 0;
  bool deferred = false;

  void NextProducer() {
    triangles += 1024;
    quads += 512;
  }
};

const idDeclParticle *EmittingSurfaceParticleDecl(const idMaterial &source,
    const std::vector<PlacedEffectLight> &rules) {
  if (!source.IsDrawn() || !HasSurfaceParticleDeform(source)) return nullptr;
  const auto *decl = static_cast<const idDeclParticle*>(source.GetDeformDecl());
  if (!decl || !std::any_of(decl->stages.begin(),decl->stages.end(),[&](const idParticleStage *stage) {
        return stage && !stage->hidden && stage->material && ArtworkMayEmit(*stage->material) &&
            !IsAppearanceOnly(FindMaterialLight(rules,*stage->material));
      })) return nullptr;
  return decl;
}

void AddSurfaceParticleCards(CardLightCollection &cards, const idMaterial &sourceMaterial,
    const renderEntity_t &parms, const renderView_s &view, uint64_t tableLimit,
    EffectIntegrationBudget &budget, SurfaceBirthBudget &sourceBudget,
    const std::vector<PlacedEffectLight> &rules, const idDrawVert *verts, int nv, const triIndex_t *indices,
    int ni, const gpu::Affine *affine, const gpu::Affine *joints, uint32_t jointCount) {
  if (budget.lost) return;
  const auto *decl = EmittingSurfaceParticleDecl(sourceMaterial,rules);
  if (!decl || !verts || !indices || nv<=0 || ni<=0 || ni%3 ||
      parms.timeGroup<0 || parms.timeGroup>=2 ||
      !(std::abs(parms.shaderParms[SHADERPARM_TIMEOFFSET])<1.e6f &&
        std::abs(parms.shaderParms[SHADERPARM_PARTICLE_STOPTIME])<1.e6f &&
        std::abs(parms.shaderParms[SHADERPARM_DIVERSITY])<1.e4f)) return;

  if (!sourceBudget.quads || unsigned(ni/3)>sourceBudget.triangles || unsigned(nv)>sourceBudget.triangles*3) {
    sourceBudget.deferred = true;
    return;
  }
  sourceBudget.triangles -= unsigned(ni/3);
  if (!std::all_of(indices,indices+ni,[nv](triIndex_t i) { return i<nv; })) return;

  alignas(16) idJointMat posedJoints[256];
  if (joints) {
    if (!jointCount || jointCount>256) return;
    for (uint32_t i=0;i<jointCount;++i) {
      std::copy_n(joints[i].row0,4,posedJoints[i].ToFloatPtr());
      std::copy_n(joints[i].row1,4,posedJoints[i].ToFloatPtr()+4);
      std::copy_n(joints[i].row2,4,posedJoints[i].ToFloatPtr()+8);
    }
    for (int i=0;i<nv;++i)
      for (unsigned k=0;k<4;++k) if (verts[i].color[k]>=jointCount) return;
  }
  srfTriangles_t source{};
  source.numVerts = nv;
  source.numIndexes = ni;
  source.verts = const_cast<idDrawVert*>(verts);
  source.indexes = const_cast<triIndex_t*>(indices);

  struct State {
    CardLightCollection &cards;
    EffectIntegrationBudget &budget;
    const std::vector<PlacedEffectLight> &rules;
    const renderEntity_t &parms;
    const renderView_t &view;
    const gpu::Affine *affine;
    uint64_t tableLimit;
    const idParticleStage *current = nullptr;
    const PlacedEffectLight *rule = nullptr;
    std::array<ArtworkLightStage,8> stages{};
    unsigned count = 0;
    uint32_t stageGroup = UINT32_MAX;
  } state{cards,budget,rules,parms,view,affine,tableLimit};

  const unsigned int quota = std::min(sourceBudget.quads,256u);
  unsigned int remaining = quota;
  R_EmitSurfaceParticles(source,joints ? posedJoints : nullptr,parms,view,*decl,
      sourceMaterial.Deform()==DFRM_PARTICLE,&remaining,&state,nullptr,
      [](void *ctx,const idParticleStage &stage,const particleGen_t &gen) {
        auto &job = *static_cast<State*>(ctx);
        if (job.budget.lost) return;
        if (job.current!=&stage) {
          job.current = &stage;
          job.stageGroup = UINT32_MAX;
          job.rule = FindMaterialLight(job.rules,*stage.material);
          job.count = ReadArtworkLightStages(*stage.material,job.parms,job.view,job.tableLimit,job.cards,job.stages);
        }
        AddParticleBirthCards(job.cards,stage,job.rule,gen,job.stages,job.count,job.stageGroup,job.budget,
            stage.material->GetCullType(),job.affine);
      },
      [](void *ctx,const idParticleStage &stage) {
        const auto &job = *static_cast<State*>(ctx);
        return stage.particleLife>0.f && stage.particleLife<=60.f &&
            std::abs(stage.timeOffset)<1.e6f && std::isfinite(stage.cycles) &&
            stage.spawnBunching>=0.f && stage.spawnBunching<=1.f &&
            !(stage.orientation==POR_AIMED && !(stage.orientationParms[0]>=0.f && stage.orientationParms[0]<=8.f)) &&
            stage.animationFrames<=64 && stage.material->Deform()==DFRM_NONE &&
            ArtworkMayEmit(*stage.material) && !IsAppearanceOnly(FindMaterialLight(job.rules,*stage.material));
      },&sourceBudget.deferred);
  sourceBudget.quads -= quota-remaining;
}

void AppendPlacedEffectLights(const idRenderWorldLocal &world, const renderView_s &view,
    const NativePortalDomain &domain, const NativeAdmissionLimits &limits, uint64_t declarationRevision,
    CompiledLightFrame &frame, const connected::CompiledWorldPublication *compiled,
    const SparseRigidEntityTable *rigid, const RigidModelCache *rigidCache,
    const UnifiedSkinnedFrameUpdate *skin, UnifiedShadingCache &shading, UnifiedShadingAppend &append) {
  static ArtworkEffectCache cache;
  if (cache.world!=frame.stamp.world || cache.declarationRevision!=declarationRevision) {
    cache = {};
    cache.world = frame.stamp.world;
    cache.declarationRevision = declarationRevision;
  }
  // Only the scratch bytes survive capture. Rebuild the queues and all live
  // particle state each time. Overflow uses the upstream allocator, never a
  // smaller light budget. The submitted frame owns its output independently.
  if (!cache.scratch) cache.scratch.reset(new std::byte[ArtworkEffectCache::ScratchBytes]);
  std::pmr::monotonic_buffer_resource scratch(cache.scratch.get(), ArtworkEffectCache::ScratchBytes);
  CardLightCollection cards{world,shading,append,&scratch};
  const auto &rules = PlacedEffectLightsForWorld(frame.stamp.world);
  const float emissive = connected::CurrentPtLightScales().emissive;
  const auto ownerRule = [&](const idEntity &entity) -> const PlacedEffectLight * {
    const auto match = std::find_if(rules.begin(),rules.end(),[&](const auto &entry) {
      return !entry.owner.empty() && !idStr::Icmp(entity.name.c_str(),entry.owner.c_str());
    });
    return match==rules.end() ? nullptr : &*match;
  };
  const auto particleRule = [&](const idDeclParticle &particle) -> const PlacedEffectLight * {
    const auto match = std::find_if(rules.begin(),rules.end(),[&](const auto &entry) {
      return entry.rule==EffectLightRule::Particle && !idStr::Icmp(particle.GetName(),entry.particle.c_str());
    });
    return match==rules.end() ? nullptr : &*match;
  };
  const bool artworkOn = emissive>0.f;
  const bool particlesOn = artworkOn && !r_skipParticles.GetBool();
  const bool meshesOn = artworkOn && !r_skipDeforms.GetBool();
  const auto eligible = [&](const idMaterial &material) {
    return ArtworkMayEmit(material) && !IsAppearanceOnly(FindMaterialLight(rules,material));
  };
  if (particlesOn && cache.ownerRevision!=world.cleanPlacedParticleRevision) {
    cache.owners.clear();
    cache.ownerRevision = world.cleanPlacedParticleRevision;
    for (const int slot : world.cleanPlacedParticleSlots) {
      const auto *def = world.ReadCleanEntityDef(slot);
      if (!def) continue;
      const auto &parms = def->ReadCleanParms();
      const auto *particle = PlacedParticle(parms);
      if (!particle || particle->stages.Num()>8) continue;
      if (std::any_of(particle->stages.begin(),particle->stages.end(),
          [&](const idParticleStage *stage) {
            const auto *material = stage && stage->material && !stage->hidden ? EffectMaterial(*stage,parms) : nullptr;
            return material && eligible(*material);
          })) cache.owners.push_back(slot);
    }
  }

  EffectIntegrationBudget budget;
  unsigned visited = 0, deferred = 0;
  const auto nextProducer = [&] {
    budget.taps += MaxEffectTapsPerProducer;
    visited = 0;
  };
  const auto withinBudget = [&] {
    budget.lost = false;
    budget.ownerTaps = MaxEffectTapsPerProducer/4;
    return ++visited<=MaxEffectOwnersPerProducer;
  };
  std::vector<NativeSphereLight> legacyLights;
  const auto publish = [&](NativeSphereLight row, const idVec3 &origin) {
    if (!SphereActive(row) || !std::isfinite(origin.x) ||
        !std::isfinite(origin.y) || !std::isfinite(origin.z)) return;
    const int area = world.PointInArea(origin);
    if (area<0 || size_t(area)>=domain.depthByArea.size()) return;
    row.origin = {origin.x,origin.y,origin.z};
    row.portalArea = area;
    row.portalDepth = 0;  // Emission membership is independent of the camera.
    legacyLights.push_back(row);
  };
  const auto worldEffect = [](const renderEntity_t &parms) {
    return !parms.weaponDepthHack && !parms.allowSurfaceInViewID && !parms.suppressSurfaceInViewID &&
        !parms.modelDepthHack && parms.timeGroup>=0 && parms.timeGroup<2;
  };
  const auto ownerForSlot = [&](int slot, const renderEntity_t &parms) -> const idEntity * {
    if (!worldEffect(parms) || parms.entityNum<0 || parms.entityNum>=MAX_GENTITIES) return nullptr;
    auto *entity = gameLocal.entities[parms.entityNum];
    if (!entity || entity->GetModelDefHandle()!=slot || entity->IsHidden() ||
        gameLocal.spawnIds[parms.entityNum]<=0) return nullptr;
    return entity;
  };
  const auto ownerRow = [&](const idEntity &entity) {
    NativeSphereLight row;
    const auto incarnation = uint64_t(gameLocal.spawnIds[entity.entityNumber]);
    row.identity = {frame.stamp.world,0x80000000u | uint32_t(entity.entityNumber),incarnation};
    row.entityNumber = uint32_t(entity.entityNumber);
    row.revision = incarnation;
    return row;
  };
  const auto particleLight = [&](const idEntity *entity, const renderEntity_t &parms,
                                 const PlacedEffectLight *placement) {
    if (parms.callback || parms.joints) return;
    const auto *particle = PlacedParticle(parms);
    if (!particle || particle->stages.Num()>8) return;
    const auto *recipe = placement ? placement : particleRule(*particle);
    if (recipe && (recipe->rule==EffectLightRule::DisablePlacement ||
        idStr::Icmp(particle->GetName(),recipe->particle.c_str()))) return;
    const bool legacy = recipe && recipe->rule==EffectLightRule::LegacyPlacement;
    if (!legacy && !particlesOn) return;
    float livingFraction = 0.f;
    for (const auto *stage : particle->stages) {
      if (!stage || stage->hidden || !stage->material) continue;
      const auto *material = EffectMaterial(*stage,parms);
      if (!material || !eligible(*material)) continue;
      if (legacy) {
        bool fixedAdd = false;
        for (int i=0; i<material->GetNumStages(); ++i) {
          const auto &native = *material->GetStage(i);
          float condition = 0.f;
          fixedAdd |= NativeArtworkBlend(native)==EffectStageBlend::Add && !native.hasAlphaTest &&
              material->ReadLiteralRegister(native.conditionRegister,condition) &&
              std::isfinite(condition) && condition!=0.f;
        }
        if (!fixedAdd) continue;
        livingFraction = std::max(livingFraction,PlacedEffectStageFraction(view.time[parms.timeGroup],
            parms.shaderParms[SHADERPARM_TIMEOFFSET],parms.shaderParms[SHADERPARM_PARTICLE_STOPTIME],
            stage->timeOffset,stage->particleLife,stage->spawnBunching,stage->cycles,
            stage->cycleMsec,stage->totalParticles));
        continue;
      }
      const auto *rule = recipe ? recipe : FindMaterialLight(rules,*material);
      AddPlacedParticleCards(cards,*stage,*material,rule,parms,view,limits.maxNativeTableSamples,budget);
    }
    if (budget.lost) ++deferred;
    if (legacy && entity) {
      auto row = ownerRow(*entity);
      row.emitterRadius = recipe->emitterRadius;
      row.influenceRadius = recipe->influenceRadius;
      for (int c=0;c<3;++c) row.radiance[c] = recipe->radiance[c]*livingFraction;
      const auto &o = recipe->offset;
      publish(row,parms.origin+idVec3(o[0],o[1],o[2])*parms.axis);
    }
  };
  nextProducer();
  for (const auto &rule : rules) {
    if (rule.owner.empty() || rule.rule==EffectLightRule::DisablePlacement) continue;
    auto *entity = gameLocal.FindEntity(rule.owner.c_str());
    const int slot = entity ? entity->GetModelDefHandle() : -1;
    const auto *def = world.ReadCleanEntityDef(slot);
    if (entity && def && ownerForSlot(slot,def->ReadCleanParms())==entity && withinBudget()) {
      cards.owner = uint32_t(slot);
      particleLight(entity,def->ReadCleanParms(),&rule);
    }
  }

  if (particlesOn) for (const int slot : cache.owners) {
    if (!withinBudget()) { ++deferred; break; }
    const auto *def = world.ReadCleanEntityDef(slot);
    if (!def) continue;
    const auto &parms = def->ReadCleanParms();
    const auto *entity = ownerForSlot(slot,parms);
    if ((entity && !ownerRule(*entity)) || (parms.cleanWorldFxParticle && worldEffect(parms))) {
      cards.owner = uint32_t(slot);
      particleLight(entity,parms,nullptr);
    }
  }
  nextProducer();
  if (artworkOn && rigid) for (const auto slot : rigid->ParticleOwners()) {
    if (!withinBudget()) { ++deferred; break; }
    const auto *def = world.ReadCleanEntityDef(int(slot));
    if (!def) continue;
    const auto &parms = def->ReadCleanParms();
    const bool beam = dynamic_cast<const idRenderModelBeam*>(parms.hModel)!=nullptr;
    if ((!beam && !dynamic_cast<const idRenderModelSprite*>(parms.hModel)) ||
        parms.callback || parms.joints) continue;
    const auto *entity = ownerForSlot(int(slot),parms);
    const auto *material = R_RemapShaderBySkin(tr.defaultMaterial,parms.customSkin,parms.customShader);
    if (!entity || ownerRule(*entity) || !material || !eligible(*material)) continue;
    cards.owner = uint32_t(slot);
    AddNativeBillboardCard(cards,FindMaterialLight(rules,*material),*material,parms,view,
        limits.maxNativeTableSamples,budget,beam);
    if (budget.lost) ++deferred;
  }

  nextProducer();
  if (particlesOn && gameLocal.smokeParticles) {
    struct State {
      CardLightCollection &cards;
      const renderView_s &view;
      const std::vector<PlacedEffectLight> &rules;
      EffectIntegrationBudget &budget;
      uint64_t tableLimit;
      const renderEntity_t *parms = nullptr;
      const PlacedEffectLight *rule = nullptr;
      std::array<ArtworkLightStage,8> stages{};
      unsigned count = 0;
      uint32_t stageGroup = UINT32_MAX;
    } state{cards,view,rules,budget,limits.maxNativeTableSamples};

    const bool complete = gameLocal.smokeParticles->CleanVisitWorldBirths(&state,
        [](void *ctx,const idParticleStage &stage,const renderEntity_t &parms) {
          auto &job = *static_cast<State*>(ctx);
          job.parms = &parms;
          if (stage.hidden || !stage.material || stage.material->Deform()!=DFRM_NONE ||
              !(stage.particleLife>0.f && stage.particleLife<=60.f)) return false;
          job.rule = FindMaterialLight(job.rules,*stage.material);
          if (IsAppearanceOnly(job.rule) || !ArtworkMayEmit(*stage.material)) return false;
          job.stageGroup = UINT32_MAX;
          job.count = ReadArtworkLightStages(*stage.material,parms,job.view,job.tableLimit,job.cards,job.stages);
          return job.count!=0;
        },
        [](void *ctx,const idParticleStage &stage,const singleSmoke_t &birth,unsigned int) {
          auto &job = *static_cast<State*>(ctx);
          const int time = birth.timeGroup ? gameLocal.fast.time : gameLocal.time;
          const auto fraction = LiveEffectBirthFraction(time,birth.privateStartTime,stage.particleLife);
          if (!fraction) return true;
          particleGen_t gen{};
          gen.renderEnt = job.parms;
          gen.origin = birth.origin;
          gen.axis = birth.axis;
          gen.random = gen.originalRandom = birth.random;
          gen.index = birth.index;
          gen.frac = *fraction;
          gen.age = gen.frac*stage.particleLife;
          job.cards.owner = (uint64_t(1)<<32)|uint32_t(birth.ptSource);
          job.budget.ownerTaps = MaxEffectTapsPerProducer/4;
          job.budget.lost = false;
          AddParticleBirthCards(job.cards,stage,job.rule,gen,job.stages,job.count,job.stageGroup,job.budget,
              stage.material->GetCullType());
          return !job.budget.lost;
        },MaxEffectOwnersPerProducer);
    if (!complete) ++deferred;
  }

  nextProducer();
  SurfaceBirthBudget surfaceBudget;
  surfaceBudget.NextProducer();
  const auto addMesh = [&](const idMaterial &material, const renderEntity_t &parms,
      const idDrawVert *verts, int nv, const triIndex_t *indices, int ni, const gpu::Affine *transform,
      const gpu::Affine *joints = nullptr, uint32_t jointCount = 0) {
    if (budget.lost) return;
    if (HasSurfaceParticleDeform(material)) {
      if (particlesOn)
        AddSurfaceParticleCards(cards,material,parms,view,limits.maxNativeTableSamples,budget,
            surfaceBudget,rules,verts,nv,indices,ni,transform,joints,jointCount);
      return;
    }
    if (!eligible(material)) return;
    AddDeformedMeshCards(cards,FindMaterialLight(rules,material),material,parms,view,
        limits.maxNativeTableSamples,budget,verts,nv,indices,ni,transform,joints,jointCount);
  };
  if (meshesOn && rigid && rigidCache) for (const auto slot : rigid->CardOwners()) {
    if (!withinBudget()) { ++deferred; break; }
    const auto *def = world.ReadCleanEntityDef(int(slot));
    if (!def) continue;
    const auto &parms = def->ReadCleanParms();
    const auto *entity = ownerForSlot(int(slot),parms);
    if (!entity || ownerRule(*entity)) continue;
    gpu::Affine transform;
    const auto *model = rigid->FindCardOwner(int(slot),parms.hModel,*rigidCache,transform);
    const auto *source = dynamic_cast<const idRenderModelStatic *>(parms.hModel);
    if (!model || !source) continue;
    cards.owner = uint32_t(slot);
    for (const auto &card : model->cardSurfaces) {
      if (card.material->CleanMutationVersion()!=card.revision) continue;
      if (int(card.ordinal)>=source->NumSurfaces()) continue;
      const auto mesh = source->ReadCleanSurface(int(card.ordinal)).Geometry();
      if (mesh) addMesh(*card.material,parms,mesh.Vertices(),mesh.NumVerts(),
          mesh.Indices(),mesh.NumIndexes(),&transform);
    }
    if (budget.lost) ++deferred;
  }
  nextProducer();
  surfaceBudget.NextProducer();
  if (meshesOn && skin) for (const auto &pose : skin->cardPoses) {
    if (!withinBudget()) { ++deferred; break; }
    if (pose.isViewmodel || !pose.jointCount ||
        uint64_t(pose.jointOffset)+pose.jointCount>skin->cardJoints.size()) continue;
    const auto *def = world.ReadCleanEntityDef(int(pose.entityHandle));
    if (!def) continue;
    const auto &parms = def->ReadCleanParms();
    const auto *entity = ownerForSlot(int(pose.entityHandle),parms);
    if (!entity || ownerRule(*entity)) continue;
    cards.owner = pose.entityHandle;
    for (const auto &card : pose.variant->cards) {
      if (card.material->CleanMutationVersion()!=card.materialRevision) continue;
      addMesh(*card.material,parms,card.vertices.data(),int(card.vertices.size()),
          card.indices.data(),int(card.indices.size()),&pose.transform,
          skin->cardJoints.data()+pose.jointOffset,pose.jointCount);
    }
    if (budget.lost) ++deferred;
  }
  nextProducer();
  surfaceBudget.NextProducer();
  if (meshesOn && compiled && cache.areaCardSource!=compiled) {
    cache.areaCards.clear();
    for (size_t i=0;i<compiled->areaCards.size();++i)
      if (const auto &material = *compiled->areaCards[i].material;
          EmittingSurfaceParticleDecl(material,rules) ||
          ((material.Deform()==DFRM_SPRITE || material.Deform()==DFRM_TUBE) && eligible(material)))
        cache.areaCards.push_back(i);
    cache.areaCardSource = compiled;
  }
  if (meshesOn && compiled) for (const size_t i : cache.areaCards) {
    if (!withinBudget()) { ++deferred; break; }
    const auto &card = compiled->areaCards[i];
    const auto *def = world.ReadCleanEntityDef(card.slot);
    if (!def || def!=card.owner || !def->CleanOwnedAreaInputs() ||
        def->ReadCleanParms().hModel!=card.model || card.material->CleanMutationVersion()!=card.revision ||
        i>=0x3fffffffu) continue;
    const auto surface = NativeSurface(card.model,card.ordinal);
    const auto mesh = surface.Geometry();
    if (!mesh || surface.Shader()!=card.material) continue;
    cards.owner = (uint64_t(2)<<32)|uint32_t(i);
    addMesh(*card.material,def->ReadCleanParms(),mesh.Vertices(),mesh.NumVerts(),
        mesh.Indices(),mesh.NumIndexes(),nullptr);
    if (budget.lost) ++deferred;
  }
  cards.Finish(frame);
  const size_t legacyDropped = AppendEffectLightRows(frame.rows,legacyLights,limits.maxNativeLights);
  frame.eligible += unsigned(legacyLights.size()-legacyDropped);
  const size_t dropped = frame.effectCardsDropped+legacyDropped;
  if (dropped && !cache.warnedRows) {
    common->Warning("PT effect lights: %u positive records exceeded the effect-light table capacity",
        unsigned(dropped));
    cache.warnedRows = true;
  }
  if ((deferred || surfaceBudget.deferred || cards.bindingsDeferred) && !cache.warnedBudget) {
    common->Warning("PT effect lights: capture or image-binding budget reached; some sources were not evaluated");
    cache.warnedBudget = true;
  }
}

// Only the player's actual flashlight pair is adapted. A turret or an
// authored idLight can share the material without sharing the preset.
void ApplyFlashlight(dynamic_light::Snapshot &snapshot,const idRenderLightLocal &light,
    const std::array<float,3> &fixed,UnifiedShadingCache *cache,UnifiedShadingAppend *append,
    NativeSphereLight &row) {
  using namespace dynamic_light;
  const auto &p=light.parms;
  const auto &preset=snapshot.preset;
  snapshot.status="Unsupported projection. Using the original PT sphere.";
  if (preset.mode==LegacySphere) { snapshot.status="Original PT sphere"; return; }
  if (preset.mode==Disabled) { row.radiance={}; snapshot.status="Disabled in PT"; return; }
  if (p.pointLight || p.parallel || p.start.LengthSqr()!=0 ||
      light.lightShader->GetNumStages()!=1) return;
  auto unit=[](idVec3 v) {
    v.Normalize();
    return Vector{v.x,v.y,v.z};
  };
  const auto &stage=*light.lightShader->GetStage(0);
  const float size=p.right.Length();
  if (!(size>0 && std::fabs(p.up.Length()-size)<.001f && p.target.LengthSqr()>0) ||
      stage.texture.hasMatrix || stage.texture.dynamic!=DI_STATIC ||
      stage.texture.dynamicFrameCount || stage.texture.cinematic || stage.texture.videoMap) return;
  uint32_t textures=UINT32_MAX;
  if (preset.mode==Texture && cache && append) {
    const auto image=cache->ResolveWeaponGuiLightImage(stage.texture.image,*append);
    const auto falloff=cache->ResolveWeaponGuiLightImage(light.falloffImage,*append);
    if (image.valid && falloff.valid && image.bindlessIndex<gpu::WorldScreenAtlasTexture &&
        falloff.bindlessIndex<gpu::WorldScreenAtlasTexture)
      textures=image.bindlessIndex | (falloff.bindlessIndex<<16);
  }
  const float range=(p.end*p.target)/p.target.Length();
  if (!Apply(preset,unit(p.target*p.axis),unit(p.right*p.axis),unit(p.up*p.axis),
             range,textures,fixed,row)) return;
  snapshot.status=!SphereActive(row) ? "Source dark" : row.portalDepth<0 ? "Outside current portal set" :
      preset.mode==Focused ? "Hotspot + spill" :
      preset.mode==Circular ? "Circular beam" : textures==UINT32_MAX ?
      "Texture unavailable. Using circular beam." : "Native beam texture and falloff";
}

} // namespace

AdmissionError CaptureCompiledLights(idRenderWorldLocal &world, const renderView_s &view,
    const NativeAdmissionLimits &limits, const NativePortalRequest &portal, uint64_t adjacency,
    std::shared_ptr<const CompiledLightFrame> &out, const idWeapon *viewWeapon,
    UnifiedShadingCache *shading, UnifiedShadingAppend *append, TransientCardFrame *cards,
    const connected::CompiledWorldPublication *compiled, const SparseRigidEntityTable *rigid,
    const RigidModelCache *rigidCache, const UnifiedSkinnedFrameUpdate *skin, uint64_t *effectUs) {
  out.reset();
  auto fail = [&](AdmissionCode code, const char *reason, InstanceHandle light = {}) {
    return AdmissionError{code,portal.stamp,light,world.cleanCompiledLightOwners.size(),
                          limits.maxNativeLights,reason,"Use the joined map-authored light source"};
  };
  if (gameRenderWorld != &world || !portal.stamp.Valid() || !NativeFrontendHasSerialOwner() ||
      (world.cleanMembership && world.cleanMembership->EntityMutationInProgress()))
    return fail(AdmissionCode::InvalidRoot,"Compiled native light capture has no joined game world");
  if (!limits.maxNativeLights || !limits.previousSphere.Valid() ||
      !limits.maxNativeTableSamples || !limits.ValidNativeTableCapacity())
    return fail(AdmissionCode::CapacityUnconfigured,"Compiled native lights need bounded checked evaluation");
  if (world.cleanCompiledLightOwners.size() > limits.maxNativeLights)
    return fail(AdmissionCode::CapacityExceeded,"Compiled native light owners exceed capacity");
  const auto declarations = NativeDeclEpoch121::Ready();
  const auto revision = world.cleanCompiledLightRevision;
  if (!declarations || revision == UINT64_MAX)
    return fail(AdmissionCode::StaleCurrentRoot,"Compiled native light source is unavailable");
  try {
    auto frame = std::make_shared<CompiledLightFrame>();
    frame->stamp = portal.stamp;
    frame->viewTime = view.time[0];
    std::vector<NativeGameLightOwner> owners;
    owners.reserve(std::min<size_t>(size_t(std::max(0, world.lightDefs.Num())), limits.maxNativeLights));
    uint64_t registers = 0;
    const auto *player = gameLocal.GetLocalPlayer();
    const int viewMuzzleSlot = (viewWeapon && player && player->weapon.GetEntity() == viewWeapon &&
        view.viewID == player->entityNumber + 1) ? viewWeapon->CleanMuzzleLightHandle(false) : -1;
    auto *equipped = player ? player->weapon.GetEntity() : nullptr;
    const int guiSlot = (shading && append && equipped && equipped->GetOwner() == player &&
        !equipped->IsHidden() && !equipped->IsHolstered() && !gameLocal.inCinematic &&
        player->CanShowWeaponViewmodel() && view.viewID == player->entityNumber + 1)
        ? equipped->CleanGuiLightHandle() : -1;
    auto *torch=player ? player->flashlight.GetEntity() : nullptr;
    const bool handheld=equipped && player && equipped->GetOwner()==player && player->IsEquippedFlashlight(equipped);
    const bool mounted=torch && torch->GetOwner()==player && torch->GetDeclEntityDef();
    // Classic mode can drive both the inventory muzzle and the separate
    // flashlight entity, including while the weapon is being drawn.
    const bool classic=handheld || (mounted && player->UsesClassicFlashlight());
    auto beam=dynamic_light::Capture(mounted || handheld ? idPlayer::MountedFlashlightDef() : "",classic);
    if (!handheld && equipped && equipped!=torch && equipped->GetOwner()==player) {
      if (const auto *def=equipped->GetDeclEntityDef())
        beam.effectsFrame.equipped=dynamic_light::effects::Key("muzzle",def->GetName());
    }
    frame->dynamicLightRevision=beam.revision;
    auto fixtures = fixture::Capture();
    const bool editing = fixtures.previewSpawn != -1;
    const bool needFixed = editing || (fixtures.entries && !fixtures.entries->empty());
    // Capture a diagnostic only for this selected spawn, using the same
    // native pass as the renderer. No second lookup of dynamic registers.
    auto previewOwner = [&](const idRenderLightLocal &light) {
      const int ent = light.cleanGameOwnerEntity;
      return editing && ent >= 0 && ent < MAX_GENTITIES && gameLocal.entities[ent] &&
          gameLocal.spawnIds[ent] == light.cleanGameOwnerSpawn &&
          gameLocal.GetSpawnId(gameLocal.entities[ent]) == fixtures.previewSpawn;
    };
    // Unified world-light capture: walk all live idRenderLightLocal slots directly
    // (map idLights, flickering/sound lights, swinging projected lights, imp/projectile
    // lights, AI/sentry muzzle flashes, FX lights, weapon/flashlight/moveable lights).
    for (int slot = 0; slot < world.lightDefs.Num(); ++slot) {
      const auto *light = world.lightDefs[slot];
      if (!light || light->world != &world || light->index != slot || !light->cleanCompiledIncarnation) {
        continue;
      }
      if (NativeLightSuppressedForView(light->parms, view.viewID)) {
        if (previewOwner(*light)) fixtures.feedback.reason = "Suppressed in this view.";
        continue;
      }
      if (light->lightShader && light->lightShader->Spectrum() != 0) {
        if (previewOwner(*light)) fixtures.feedback.reason = "Spectrum lights use a separate renderer.";
        if (shading && append)
          CaptureProjectedPointStages(*light, view, limits, *shading, *append, frame->spectrum, true);
        ++frame->unsupported;
        continue;
      }
      if (owners.size() >= limits.maxNativeLights) {
        break;
      }
      const InstanceHandle handle{portal.stamp.world, uint32_t(slot), light->cleanCompiledIncarnation};
      const bool isViewMuzzle = (slot == viewMuzzleSlot && viewMuzzleSlot >= 0);
      if (auto error = PreflightNativeSphere(portal.stamp, *light, limits, isViewMuzzle, true, registers)) {
        if (previewOwner(*light)) fixtures.feedback.reason = error.reason;
        if (error.code == AdmissionCode::UnsupportedEntity ||
            error.code == AdmissionCode::UnsupportedMaterial ||
            error.code == AdmissionCode::SourceRevisionUnready ||
            error.code == AdmissionCode::CapacityExceeded) {
          ++frame->unsupported;
          continue;
        }
        return error;
      }
      NativeGameLightOwner current;
      current.light = handle;
      current.currentLevel = 1;
      current.hidden = false;
      current.evaluatedStageColor = true;
      current.entityNumber = UINT32_MAX;
      current.spawnId = -1;
      const int ent = light->cleanGameOwnerEntity;
      if (ent >= 0 && ent < MAX_GENTITIES &&
          gameLocal.spawnIds[ent] == light->cleanGameOwnerSpawn &&
          gameLocal.entities[ent]) {
        current.entityNumber = uint32_t(ent);
        current.spawnId = light->cleanGameOwnerSpawn;
        if (!light->cleanWeaponLightPresented && gameLocal.entities[ent]->IsType(idLight::Type)) {
          const auto &owner = *static_cast<const idLight*>(gameLocal.entities[ent]);
          current.currentLevel = owner.GetCurrentLightLevel();
          current.hidden = owner.IsHidden();
        }
      }
      owners.push_back(current);
    }
    std::shared_ptr<const NativePortalDomain> domain;
    if (auto error = CaptureNativePortalDomain(world,view,portal,domain,&adjacency)) return error;
    frame->fixtureRevision = fixtures.revision;
    if (world.lightDefs.Num() < 0x40000000)
      fixtures.extraLimit = size_t(limits.maxNativeLights-owners.size());
    frame->rows.reserve(owners.size());
    std::vector<float> evaluated;
    uint32_t dense = 0;
    for (const auto &owner : owners) {
      const auto &light = *world.lightDefs[owner.light.slot];
      NativeSphereLight row;
      std::array<float, 3> rgb{};
      const bool currentGui = guiSlot >= 0 && int(owner.light.slot) == guiSlot &&
          light.cleanWeaponGuiLightIncarnation == owner.light.generation &&
          light.parms.allowLightInViewID == view.viewID &&
          light.cleanWeaponGuiLightOwner == equipped->entityNumber &&
          light.cleanWeaponGuiLightSpawn == gameLocal.spawnIds[equipped->entityNumber] &&
          light.cleanCompiledIncarnation == owner.light.generation;
      const auto ownsBeam=[&](const idWeapon *source) {
        return owner.entityNumber==uint32_t(source->entityNumber) &&
            (source->CleanMuzzleLightHandle(false)==light.index || source->CleanMuzzleLightHandle(true)==light.index);
      };
      const bool flashlight=beam.selected && light.cleanWeaponLightPresented &&
          ((mounted && ownsBeam(torch)) || (handheld && ownsBeam(equipped)));
      std::array<float,3> fixedRadiance{};
      if (auto error = EvaluateNativeSphere(portal.stamp,world,light,owner.light,light.cleanCompiledRevision,
                                           &owner,view,limits,domain.get(),row,evaluated,currentGui ? &rgb : nullptr,
                                           (needFixed || flashlight) ? &fixedRadiance : nullptr)) {
        if (previewOwner(light)) fixtures.feedback.reason = error.reason;
        if (error.code == AdmissionCode::UnsupportedEntity ||
            error.code == AdmissionCode::UnsupportedMaterial ||
            error.code == AdmissionCode::SourceRevisionUnready) {
          ++frame->unsupported;
          continue;
        }
        return error;
      }
      if (flashlight) ApplyFlashlight(beam,light,fixedRadiance,shading,append,row);
      const bool nativeActive = SphereActive(row);
      // Edit exactly the view-selected native row, never a second light.
      // Keep the original card-lighting decision independent of PT controls.
      dynamic_light::effects::Settings preset;
      if (!flashlight) {
        const bool muzzle=!currentGui && !beam.effectsFrame.equipped.empty() && light.cleanWeaponLightPresented &&
            owner.entityNumber==uint32_t(equipped->entityNumber) &&
            (light.index==equipped->CleanMuzzleLightHandle(false) ||
             light.index==equipped->CleanMuzzleLightHandle(true));
        const std::string_view effectKey=muzzle ? std::string_view(beam.effectsFrame.equipped) :
            std::string_view(light.cleanEffectKey.c_str());
        if (!effectKey.empty()) {
          preset=beam.effectsFrame.Observe(effectKey);
          if (!dynamic_light::ApplyEffect(preset,row))
            return fail(AdmissionCode::InvalidEvaluation,"Invalid PT dynamic light settings");
        }
      }
      if (previewOwner(light)) {
        auto &diag = fixtures.feedback;
        diag.reason = "Light handle or owner no longer matches.";
        diag.fixedPeak = *std::max_element(fixedRadiance.begin(),fixedRadiance.end());
        diag.legacyPeak = *std::max_element(row.radiance.begin(),row.radiance.end());
        diag.soundDriven = light.lightShader->UsesSoundExpressions();
        diag.hasSound = light.parms.referenceSound != nullptr;
        diag.inPortal = row.portalDepth >= 0;
      }
      if (owner.entityNumber < MAX_GENTITIES && !light.cleanWeaponLightPresented &&
          gameLocal.spawnIds[owner.entityNumber] == owner.spawnId) {
        const auto *entity = gameLocal.entities[owner.entityNumber];
        if (entity && entity->IsType(idLight::Type)) {
          const auto &source = *static_cast<const idLight *>(entity);
          if (source.GetLightDefHandle() == light.index &&
              !fixture::Apply(fixtures, source, light.parms, row, *frame, fixedRadiance))
            return fail(AdmissionCode::InvalidEvaluation, "Invalid PT fixture transform or energy");
        }
      }
      // The bound display projection replaces the fallback sphere. Start from
      // its own native color so intensity is applied exactly once on either path.
      if (currentGui && BindWeaponGuiLight(light, rgb, *shading, *append, frame->weaponGuiLight)) {
        if (!dynamic_light::ApplyDisplay(preset,light.parms.lightRadius[0],frame->weaponGuiLight))
          return fail(AdmissionCode::InvalidEvaluation,"Invalid PT weapon display light settings");
        continue;
      }
      if (cards && cards->hasLitGeometry && shading && append && nativeActive &&
          row.portalDepth >= 0 && cards->lights.size() < SpectrumFrame::MaxLights) {
        bool overlaps = true;
        for (int axis=0;axis<3;++axis)
          overlaps &= cards->litMins[axis] <= light.globalLightBounds[1][axis] &&
                      cards->litMaxs[axis] >= light.globalLightBounds[0][axis];
        if (overlaps) CaptureProjectedPointStages(light, view, limits, *shading, *append, cards->lights, false);
      }
      if (viewWeapon && SphereActive(row)) {
        if (int(owner.light.slot) == viewMuzzleSlot)
          frame->muzzleDense = dense;
        ++dense;
      }
      frame->eligible += SphereCurrentEligible(row);
      frame->rows.push_back(row);
    }
    // Preserve native dense indices, including the weapon and paired panels.
    // The extra cells occupy a separate slot range before placed effects.
    for (const auto &cell : fixtures.extraRows) {
      frame->eligible += SphereCurrentEligible(cell);
      frame->rows.push_back(cell);
    }
    for (const auto &link : fixtures.links) {
      const bool muted = fixture::MuteLinkedStock(*frame,link.slot,link.entity,link.replacement);
      if (link.replacement == frame->previewRow) frame->previewMuted = muted;
    }
    if (shading && append) {
      using Clock = std::chrono::steady_clock;
      const auto begin = effectUs ? Clock::now() : Clock::time_point{};
      AppendPlacedEffectLights(world,view,*domain,limits,declarations,*frame,
          compiled,rigid,rigidCache,skin,*shading,*append);
      if (effectUs) *effectUs = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
          Clock::now()-begin).count());
    }
    if (world.cleanCompiledLightRevision != revision || NativeDeclEpoch121::Ready() != declarations)
      return fail(AdmissionCode::StaleCurrentRoot,"Compiled light inputs changed during joined capture");
    dynamic_light::Report(beam);
    fixture::FinishPreview(fixtures);
    out = std::move(frame);
    return {};
  } catch (const std::bad_alloc &) {
    return fail(AdmissionCode::AllocationExhausted,"Compiled native light capture allocation failed");
  }
}

AdmissionError NativeWorldMembership::CaptureGameLightOwners(
    uint64_t root, uint64_t capacity,
    std::shared_ptr<const NativeGameLightSet> &out) {
  out.reset();
  const auto stamp = CurrentStamp(root);
  auto fail = [&](AdmissionCode code, const char *reason,
                  uint64_t observed = 0, InstanceHandle light = InstanceHandle{}) {
    return AdmissionError{code,
                          stamp,
                          light,
                          observed,
                          capacity,
                          reason,
                          "Capture all actual current owners under a stable "
                          "serial game/frontend read lease"};
  };
  if (EntityMutationInProgress())
    return fail(AdmissionCode::InvalidRoot, "Native entity mutation is incomplete");
  if (!world_ || gameRenderWorld != world_ || !stamp.Valid() ||
      root <= lastAttempt_ || world_->cleanMembership != this)
    return fail(AdmissionCode::InvalidRoot, "No current game/render world");
  if (!capacity || capacity > SIZE_MAX / sizeof(NativeGameLightOwner))
    return fail(capacity ? AdmissionCode::ByteOverflow
                         : AdmissionCode::CapacityUnconfigured,
                "Explicit bounded game-owner capacity required");
  uint64_t count = 0;
  ForGameLights([&](const idEntity &,int,bool){++count;});
  if (count > capacity)
    return fail(AdmissionCode::CapacityExceeded,
                "Complete game-light ownership exceeds capacity", count);
  try {
    auto candidate = std::make_shared<NativeGameLightSet>();
    candidate->stamp = stamp;
    candidate->owners.reserve(size_t(count));
    std::vector<bool> seen(liveLights_.size(), false);
    AdmissionError ownerError;
    ForGameLights([&](const idEntity &owner,int slot,bool weapon) {
      if(ownerError)return;
      const int entity=owner.entityNumber;
      if(entity<0 || entity>=MAX_GENTITIES || gameLocal.entities[entity]!=&owner) {
        ownerError=fail(AdmissionCode::InvalidIdentity,"Actual owner registry identity is invalid");return;
      }
      if (filteredStaticDiagnostic_ &&
          (slot < 0 ||
           (slot < world_->lightDefs.Num() && world_->lightDefs[slot] &&
            StaticDiagnosticExclude(*world_->lightDefs[slot], corePreview_, true))))
        return;
      if (owner.entityNumber != entity || gameLocal.spawnIds[entity] < 0 ||
          slot < 0 || size_t(slot) >= liveLights_.size())
        {ownerError=fail(AdmissionCode::InvalidIdentity,
                    "Actual light owner lacks a current presented handle");return;}
      const auto &link = gameLightLinks_[slot];
      if (seen[slot] || !(link.light == LightIdentity(slot)) ||
          !link.light.generation || link.entityNumber != uint32_t(entity) ||
          link.spawnId != gameLocal.spawnIds[entity] ||
          slot >= world_->lightDefs.Num() || !world_->lightDefs[slot] ||
          world_->lightDefs[slot]->cleanGameOwnerEntity != entity ||
          world_->lightDefs[slot]->cleanGameOwnerSpawn != link.spawnId ||
          world_->lightDefs[slot]->cleanWeaponLightPresented!=weapon || link.evaluatedStageColor!=weapon)
        {ownerError=fail(AdmissionCode::InvalidIdentity,
                    "Stale or ambiguous owner/native incarnation linkage");return;}
      seen[slot] = true;
      auto captured = link;
      idVec3 rgb;
      rgb.Zero();if(!weapon)static_cast<const idLight&>(owner).GetColor(rgb);
      // Weapons retain the prototype's unlinked color behavior. Their native
      // producer removes the handles on hide/expiry; do not add idLight's
      // game-hidden or level rules to the evaluated-stage route.
      captured.hidden = !weapon && owner.IsHidden();
      captured.currentLevel = weapon ? 1 : static_cast<const idLight&>(owner).GetCurrentLightLevel();
      if (captured.currentLevel < 0)
        {ownerError=fail(AdmissionCode::InvalidEvaluation,
                    "Invalid current native light level");return;}
      for (unsigned c = 0; c < 3; ++c) {
        if (!std::isfinite(rgb[c]))
          {ownerError=fail(AdmissionCode::InvalidEvaluation,
                      "Non-finite actual light GetColor");return;}
        captured.color[c] = rgb[c];
      }
      if (auto *observer=activeNativeBoundaryObserver; observer && observer->detailEnabled)
        observer->LightOwner({captured.light.slot,captured.entityNumber,captured.light.world,captured.light.generation,
            captured.spawnId,captured.currentLevel,captured.hidden,captured.evaluatedStageColor,
            {captured.color[0],captured.color[1],captured.color[2]}});
      candidate->owners.push_back(captured);
    });
    if(ownerError)return ownerError;
    for (size_t slot = 0; slot < gameLightLinks_.size(); ++slot) {
      CountNativeLightCapture(&NativeLightCaptureProfile::ownerLinkSlots);
      if (gameLightLinks_[slot].entityNumber != UINT32_MAX && !seen[slot] &&
          !(filteredStaticDiagnostic_ &&
            slot < size_t(world_->lightDefs.Num()) && world_->lightDefs[slot] &&
            StaticDiagnosticExclude(*world_->lightDefs[slot], corePreview_)))
        return fail(AdmissionCode::InvalidIdentity,
                    "Presented game light has no surviving actual owner");
    }
    if (requireGameOwners_)
      for (int slot = 0; slot < world_->lightDefs.Num(); ++slot) {
        CountNativeLightCapture(&NativeLightCaptureProfile::ownerNativeSlots);
        if (world_->lightDefs[slot] &&
            !(filteredStaticDiagnostic_ &&
              StaticDiagnosticExclude(*world_->lightDefs[slot], corePreview_)) &&
            (size_t(slot) >= seen.size() || !seen[slot]))
          return fail(AdmissionCode::IncompleteScene,
                      "Required native light is not registered to an owner",
                      uint64_t(slot), LightIdentity(uint32_t(slot)));
      }
    out = std::move(candidate);
    return {};
  } catch (const std::bad_alloc &) {
    return fail(AdmissionCode::AllocationExhausted,
                "Complete game-owner snapshot allocation unavailable");
  }
}

AdmissionError NativeWorldMembership::CaptureGameAssets(
    uint64_t root, const renderView_s &view,
    NativeAssetCaptureCapacity capacity, uint64_t owners,
    std::shared_ptr<const OwnedNativeRoot> &out,
    const NativePortalRequest *portal) {
  out.reset();
  if (EntityMutationInProgress())
    return {AdmissionCode::InvalidRoot, CurrentStamp(root), {}, 0, 0,
      "Native entity mutation is incomplete", "Capture after the native mutation completes"};
  NativeCapturePhase phase(&NativeCaptureProfile::gameOwnersUs);
  std::shared_ptr<const NativeGameLightSet> current;
  auto status = CaptureGameLightOwners(root, owners, current);
  if (status)
    return status;
  phase.Stop();
  return CaptureAssets(root, view, capacity, out, current.get(), portal);
}
AdmissionError NativeWorldMembership::AttachLoadedGameWorld(
    idRenderWorldLocal &world, uint64_t epoch, uint64_t config,
    uint64_t history, uint64_t capacity, uint64_t areaCapacity) {
  auto fail = [&](AdmissionCode code, const char *reason,
                  uint64_t observed = 0) {
    return AdmissionError{code,
                          {epoch, config, history, 0, 0},
                          {},
                          observed,
                          capacity,
                          reason,
                          "Register every actual current owner under the same "
                          "serial lease; present stale owners explicitly"};
  };
  if (world_ || world.cleanMembership || gameRenderWorld != &world)
    return fail(AdmissionCode::InvalidRoot,
                "Initial owner registration has no exclusive current world");
  if (!areaCapacity || world.numPortalAreas < 1 ||
      uint64_t(world.numPortalAreas) > areaCapacity)
    return {AdmissionCode::CapacityExceeded,
            {epoch, config, history, 0, 0},
            {},
            uint64_t(std::max(world.numPortalAreas, 0)),
            areaCapacity,
            "Native portal area count exceeds explicit attachment capacity",
            "Supply complete area capacity and current portal requests"};
  if (!capacity || capacity > SIZE_MAX / sizeof(NativeGameLightOwner))
    return fail(capacity ? AdmissionCode::ByteOverflow
                         : AdmissionCode::CapacityUnconfigured,
                "Explicit initial owner capacity required");
  uint64_t count = 0;
  ForGameLights([&](const idEntity &,int,bool){++count;});
  if (count > capacity)
    return fail(AdmissionCode::CapacityExceeded,
                "Complete initial owner set exceeds capacity", count);
  try {
    std::vector<NativeGameLightOwner> pending;
    pending.reserve(size_t(count));
    std::vector<bool> seen(liveLights_.size(), false);
    AdmissionError ownerError;
    ForGameLights([&](const idEntity &owner,int slot,bool weapon) {
      if(ownerError)return;
      const int entity=owner.entityNumber;
      if(entity<0 || entity>=MAX_GENTITIES || gameLocal.entities[entity]!=&owner) {
        ownerError=fail(AdmissionCode::InvalidIdentity,"Initial owner registry identity is invalid");return;
      }
      if (filteredStaticDiagnostic_ &&
          (slot < 0 || (slot < world.lightDefs.Num() && world.lightDefs[slot] &&
                        StaticDiagnosticExclude(*world.lightDefs[slot], corePreview_, true))))
        return;
      if (slot >= 0 && size_t(slot) >= liveLights_.size())
        {ownerError={AdmissionCode::CapacityExceeded,
                {epoch, config, history, 0, 0},
                {},
                uint64_t(slot) + 1,
                liveLights_.size(),
                "Initial native light slot exceeds lifecycle capacity",
                "Provide explicit capacity for every occupied native slot"};return;}
      if (owner.entityNumber != entity || gameLocal.spawnIds[entity] < 0 ||
          slot < 0 || size_t(slot) >= liveLights_.size() ||
          slot >= world.lightDefs.Num() || !world.lightDefs[slot])
        {ownerError=fail(AdmissionCode::InvalidIdentity,
                    "Required initial owner has no current native light");return;}
      const auto &light = *world.lightDefs[slot];
      if (seen[slot] || light.world != &world || light.index != slot ||
          light.cleanGameOwnerEntity != entity ||
          light.cleanGameOwnerSpawn != gameLocal.spawnIds[entity] || light.cleanWeaponLightPresented!=weapon)
        {ownerError=fail(AdmissionCode::InvalidIdentity,
                    "Initial owner authorship is stale or ambiguous");return;}
      seen[slot] = true;
      NativeGameLightOwner link;
      link.light.slot = uint32_t(slot);
      link.entityNumber = uint32_t(entity);
      link.spawnId = gameLocal.spawnIds[entity];
      link.evaluatedStageColor = weapon;
      pending.push_back(link);
    });
    if(ownerError)return ownerError;
    for (int slot = 0; slot < world.lightDefs.Num(); ++slot)
      if (world.lightDefs[slot] &&
          !(filteredStaticDiagnostic_ &&
            StaticDiagnosticExclude(*world.lightDefs[slot], corePreview_)) &&
          (size_t(slot) >= seen.size() || !seen[slot]))
        return fail(AdmissionCode::IncompleteScene,
                    "Required initial native light has no actual owner");
    // All fallible input/ownership checks precede namespace publication.
    auto status = AttachWorld(world, epoch, config, history, true, true);
    if (status)
      return status;
    requireGameOwners_ = true;
    for (auto link : pending) {
      const auto slot = link.light.slot;
      link.light = LightIdentity(slot);
      gameLightLinks_[slot] = link;
    }
    return {};
  } catch (const std::bad_alloc &) {
    return fail(AdmissionCode::AllocationExhausted,
                "Initial owner registration allocation unavailable");
  }
}
} // namespace renderer_clean
