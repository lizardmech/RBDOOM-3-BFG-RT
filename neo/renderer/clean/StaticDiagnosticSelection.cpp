// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "StaticDiagnosticSelection.h"
#include "../Model_local.h"
#include "../RenderCommon.h"
#include "../RenderWorld_local.h"
#include "NativeAdmission.h"
#include <cmath>
namespace renderer_clean {
namespace {
thread_local CensusMaterialCounts127 censusMaterialCounts;
thread_local bool recordingCensusMaterial = false;
}
CensusMaterialProfile127::CensusMaterialProfile127(bool measure, bool reuseRequested) noexcept {
    censusMaterialCounts = {0, 0, measure, reuseRequested};
    recordingCensusMaterial = measure;
}
void CensusMaterialProfile127::Finish() noexcept { recordingCensusMaterial = false; }
CensusMaterialCounts127 LastCensusMaterialCounts127() noexcept { return censusMaterialCounts; }

static const char *DiagnosticSurface(const idRenderEntityLocal &,int,bool,NativeMaterialCaptureSelections *,
    const NativeResolvedRemaps *);
static const char *StaticDiagnosticSurfaceImpl(const idRenderEntityLocal &,int,bool,NativeMaterialCaptureSelections *,
    const NativeResolvedRemaps *);
static const char *StaticDiagnosticEntityImpl(const idRenderEntityLocal &def, bool corePreview,
    NativeMaterialCaptureSelections *selections,const NativeResolvedRemaps *remaps,
    CensusDiagnosticSelection *census = nullptr, bool hasRegisteredSurface = false,
    bool *ownerSupported = nullptr) {
  const auto &e = def.ReadCleanParms();
  const bool md5=NativeMd5Model(e.hModel);
  const bool viewWeapon=NativeViewWeaponCandidate(e);
  if(corePreview && md5 && !NativeMd5CaptureEnabled())return "MD5 capture is disabled";
  if (corePreview && (!e.hModel || e.hModel->IsDefaultModel() || !NativeSkinReady(e)))
    return nullptr; // Unknown/unready required input is never an omission.
  if (!(NativeMd5CaptureEnabled() && NativeMd5Model(e.hModel)) &&
      (e.callback || e.callbackData || e.numJoints || e.joints ||
      (e.hModel && e.hModel->IsDynamicModel() != DM_STATIC)))
    return "dynamic/callback/skinned/effect model";
  if(!NativeSkinReady(e))return corePreview ? nullptr : "unready/defaulted native skin";
  if ((e.weaponDepthHack && !viewWeapon) || e.modelDepthHack != 0 ||
      e.remoteRenderView || e.timeGroup<0 || e.timeGroup>1 ||
      (e.xrayIndex != 0 && e.xrayIndex != 1) || e.suppressSurfaceInViewID ||
      (e.allowSurfaceInViewID && !viewWeapon) || e.suppressShadowInViewID ||
      e.suppressShadowInLightID ||
      e.noDynamicInteractions || (!corePreview && (def.decals || def.overlays)) ||
      def.needsPortalSky)
  {
    if(corePreview && md5) {
      if(e.weaponDepthHack && !viewWeapon)return "MD5 weapon depth hack without positive native view identity";
      if(e.modelDepthHack!=0)return "MD5 model depth hack";
      if(e.suppressSurfaceInViewID || (e.allowSurfaceInViewID && !viewWeapon))return "MD5 native per-view surface restriction";
      if(e.timeGroup<0 || e.timeGroup>1)return "MD5 invalid native time group";
      if(e.remoteRenderView)return "MD5 remote native view";
      if(e.suppressShadowInViewID || e.suppressShadowInLightID)return "MD5 native selective shadow restriction";
      if(e.noDynamicInteractions)return "MD5 native interaction restriction";
      if(def.needsPortalSky)return "MD5 native portal sky restriction";
      return "MD5 native view/shadow/interaction/portal restriction";
    }
    return "entity skin/view/shadow/depth/decal/portal-sky behavior";
  }
  for (auto *gui : e.gui)
    if (gui && !corePreview)
      return "entity GUI";
  if (!e.hModel || e.hModel->IsDefaultModel())
    return nullptr; // real error, not an omission
  if (!renderModelManager || !renderModelManager->OwnsModel(e.hModel))
    return corePreview ? nullptr : "transient model outside registered native static ownership";
  // The native proc loader also creates named, non-drawing inline brushes.
  // They are not completed empty *areas* and remain unsupported by normal
  // admission. Omit only this diagnostic's loaded non-drawing inline case;
  // a purged source or a newly constructed/incomplete model is still an error.
  const auto *nativeStatic = dynamic_cast<const idRenderModelStatic *>(e.hModel);
  if (nativeStatic && nativeStatic->IsCompletedCleanNonDrawingInlineModel() &&
      def.world && def.world->localModels.FindIndex(e.hModel) >= 0)
    return "non-drawing inline brush outside completed-empty area subset";
  if (hasRegisteredSurface) {
    *ownerSupported = true;
    return nullptr;
  }
  for (int i = 0; i < NativeSurfaceCount(e.hModel); ++i) {
    const char *reason = census ? StaticDiagnosticSurfaceImpl(def,i,corePreview,selections,remaps) :
        DiagnosticSurface(def,i,corePreview,selections,remaps);
    if (!reason) {
      if (census) {
        census->scan = CensusDiagnosticSelection::Scan::FirstSupported;
        census->firstSupported = i;
      }
      return nullptr;
    }
  }
  const bool hasSurfaces = NativeSurfaceCount(e.hModel) != 0;
  if (census)
    census->scan = hasSurfaces ? CensusDiagnosticSelection::Scan::AllOmitted : CensusDiagnosticSelection::Scan::Empty;
  return hasSurfaces ? (corePreview && md5 ? "MD5 model has no supported surfaces" : "no supported static surfaces") : nullptr;
}
static const char *StaticDiagnosticMaterial(const renderEntity_s &e, const idMaterial *m,
    bool corePreview, bool dormant, const PrototypeMaterialSelection &selected) {
  if (recordingCensusMaterial) ++censusMaterialCounts.classified;
  // The dedicated retained sky route never consumes an ordinary albedo/decal
  // response. Do not let the ordinary classifier mask a supported sky stage.
  if(NativeSkyStageIndex(m)<0 && (selected.forceFallback || selected.absorbingBlack || selected.detailDecal || selected.additiveDecal))
    return "selected prototype fallback/decal response requires a clean delivery connection";
  if(!m->ConstantRegisters() && selected.emissionChoices>1)
    return "multiple runtime emissive choices require the prototype live per-surface selection route";
  if(selected.emissive && !NativeEmissionEnabled())return "selected prototype emission requires enabled clean delivery";
  for(int ordinal:{selected.normalMatrixStage,selected.emissionStage})
  if(ordinal>=0 && m->GetStage(ordinal)->texture.hasMatrix)
    for(unsigned r=0;r<2;++r)for(unsigned c=0;c<3;++c) {
      float value;if(m->ReadLiteralRegister(m->GetStage(ordinal)->texture.matrix[r][c],value) && !std::isfinite(value))return nullptr;
    }
  std::array<float,6> primaryUv;bool hasPrimaryUv=false;
  if(!NativeStaticPrimaryUv(e,m,nullptr,m->GetNumRegisters(),primaryUv,hasPrimaryUv,&selected))
    return "selected emissive primary UV matrix needs runtime/rigid delivery";
  if(selected.emissionStage>=0 && NativeMd5Model(e.hModel))
    return "MD5 emissive surfaces are outside the rigid/static cohort";
  if (m->Coverage() == MC_TRANSLUCENT)return "material translucent coverage";
  if (m->Coverage() != MC_OPAQUE && m->Coverage()!=MC_PERFORATED)return "unsupported native material coverage kind";
  if (m->HasSubview() || m->HasGui())return "material GUI/subview";
  if (m->GetCullType() != CT_FRONT_SIDED)return "material two-sided/backface behavior";
  if (m->TestMaterialFlag(MF_UNLIT))return "unlit material";
  // Chosen RT compatibility: native noShadows/noSelfShadow do not restrict
  // path-traced visibility. Required image/stage/geometry checks still apply.
  if (m->Spectrum())return "material spectrum";
  if(NativeSkyStageIndex(m)>=0)
    return e.hModel->IsStaticWorldModel()?nullptr:"native sky requires a static world area";
  // This run selects the already-validated native packaged ordinary subset.
  // The two-stage RGBA source-file path is not a packaged-image conversion.
  const bool cutout=selected.hasAlphaTest && !dormant;
  if(!selected.diffuse || selected.diffuseStage<0)return "prototype selected no ordinary diffuse source for clean delivery";
  if(selected.emissive && !selected.emission)return "prototype constant emission requires a clean constant-response delivery path";
  unsigned diffuse = 0, bump = 0, specular = 0, coverage = 0;
  std::array<float,6> normalUv;bool hasNormalUv=false;
  const bool matrixSupported=NativeStaticNormalUv(e,m,m->ConstantRegisters(),m->GetNumRegisters(),normalUv,hasNormalUv,&selected);
  if(selected.normalMatrixStage>=0 && !matrixSupported)
    return "first authored bump matrix needs unsupported runtime/rigid delivery";
  for (int stage = 0; stage < m->GetNumStages(); ++stage) {
    const auto *v = m->GetStage(stage);
    if(stage==selected.emissionStage)continue;
    if(NativeDormantAlphaStage(e,m,stage))continue;
    if(!selected.SurfaceStage(stage))continue;
    if ((v->hasAlphaTest && !(cutout && v->lighting==SL_COVERAGE && !v->ignoreAlphaTest)) || v->newStage || v->stencilStage ||
        v->vertexColor != SVC_IGNORE || v->texture.cinematic ||
        v->texture.dynamic || v->texture.texgen != TG_EXPLICIT ||
        (v->texture.hasMatrix && !matrixSupported))
      return "material program/texture-transform/dynamic/vertex-color "
             "behavior";
    if (!v->texture.image)
      return nullptr;
    if (v->texture.image->IsDefaulted())
      return corePreview ? nullptr : "unavailable/defaulted image excluded from diagnostic";
    const bool flat=v->lighting==SL_BUMP &&
        !idStr::Icmp(v->texture.image->GetName(),"_flat");
    if (v->texture.image->GetName()[0] == '_' && !flat)
      return "procedural image outside packaged CPU surface subset";
    if ((v->texture.image->GetDeclaredRepeat() != TR_REPEAT &&
         !(!cutout && v->texture.image->GetDeclaredRepeat() == TR_CLAMP)) ||
        (v->texture.image->GetDeclaredFilter() != TF_DEFAULT &&
         v->texture.image->GetDeclaredFilter() != TF_LINEAR))
      return "material sampler outside supported native default/linear "
             "repeat/opaque prototype-wrap compatibility";
    if(v->lighting==SL_COVERAGE && cutout) {
      if(!v->hasAlphaTest || v->ignoreAlphaTest || !m->ConstantRegisters())
        return "cutout requires a constant authored native alpha-test stage";
      ++coverage;
    } else if (v->lighting == SL_DIFFUSE)
      ++diffuse;
    else if (v->lighting == SL_BUMP)
      ++bump;
    else if (v->lighting == SL_SPECULAR)
      ++specular;
    else
      return "material ambient/flat-bump/other lighting stage";
  }
  if (diffuse != 1 || bump>1 || specular>1 || coverage!=(cutout?1u:0u))
    return "material stage set";
  return nullptr;
}
static const char *StaticDiagnosticSurfaceImpl(const idRenderEntityLocal &def,
                                           int ordinal, bool corePreview,NativeMaterialCaptureSelections *selections,
                                           const NativeResolvedRemaps *remaps) {
  const auto &e = def.ReadCleanParms();
  if(!NativeSkinReady(e))return nullptr; // Unready required state is an error.
  if (!e.hModel || ordinal < 0 || ordinal >= NativeSurfaceCount(e.hModel))
    return nullptr;
  const auto s = NativeSurface(e.hModel,ordinal);
  if (!s || !s.Geometry())
    return nullptr;
  const auto *m = remaps ? remaps->effective(remaps->recipe,ordinal) : NativeEffectiveMaterial(e,s.Shader());
  if (!m)
    return nullptr;
  if (corePreview && m->GetState()!=DS_PARSED)
    return nullptr; // Native MakeDefault clears parser flags while keeping this state.
  for(int stage=0;stage<m->GetNumStages();++stage)
    if(m->GetStage(stage)->conditionRegister==EXP_REG_PARM7 && !std::isfinite(e.shaderParms[7]))
      return nullptr; // Invalid required current evaluation is never an omission.
  if (NativeMaterialNeedsReferenceEvaluation(e, m))
    return "nonconstant material requires reference shader/sound evaluation";
  if (m->TestMaterialFlag(MF_DEFAULTED))
    return corePreview ? nullptr : "unavailable/defaulted material excluded from diagnostic";
  if(const auto *values=m->ConstantRegisters())
    for(int i=0;i<m->GetNumRegisters();++i)if(!std::isfinite(values[i]))return nullptr; // Required invalid data is an error, not an omission.
  if ((s.Shader() && s.Shader()->Deform() != DFRM_NONE) ||
      m->Deform() != DFRM_NONE)
    return "material deformation";
  const bool dormant=NativeDormantAlphaMaterial(e,m);
  NativeMaterialCaptureSelections::MaterialDiagnostic *diagnostic = nullptr;
  // Opaque constant materials have no dormant-alpha or numeric entity input.
  // Both UV checks need a model, and the remaining model branches only
  // distinguish MD5 emission and world sky. Neither varies in this subset.
  const bool share = selections && selections->MaterialDiagnosticReuseEnabled() &&
      typeid(*e.hModel) == typeid(idRenderModelStatic) && !e.hModel->IsStaticWorldModel() &&
      m->GetState() == DS_PARSED && m->Coverage() == MC_OPAQUE && m->ConstantRegisters();
  const auto selected = share ? selections->SelectForDiagnostic(m,diagnostic) :
      selections ? selections->Select(m) : CapturePrototypeMaterialSelection(m);
  if (!diagnostic)
    return StaticDiagnosticMaterial(e,m,corePreview,dormant,selected);
  const int policy = (corePreview ? 1 : 0) | (NativeEmissionEnabled() ? 2 : 0) |
      (NativeSkyEnabled() ? 4 : 0);
  if (diagnostic->policy != policy) {
    diagnostic->reason = StaticDiagnosticMaterial(e,m,corePreview,dormant,selected);
    diagnostic->policy = policy;
  } else if (recordingCensusMaterial) ++censusMaterialCounts.reused;
  return diagnostic->reason;
}
bool StaticDiagnosticRegisteredOwner(const idRenderEntityLocal &def,bool preview) {
  bool eligible=false;
  StaticDiagnosticEntityImpl(def,preview,nullptr,nullptr,nullptr,true,&eligible);
  return eligible;
}
CensusDiagnosticSelection StaticDiagnosticCensus(const idRenderEntityLocal &def,bool preview,
    NativeMaterialCaptureSelections &selections,const NativeResolvedRemaps *remaps) {
  CensusDiagnosticSelection result;
  result.reason = StaticDiagnosticEntityImpl(def,preview,&selections,remaps,&result);
  return result;
}
const char *StaticDiagnosticCensusSurface(const idRenderEntityLocal &def,int ordinal,bool preview,
    NativeMaterialCaptureSelections &selections,const NativeResolvedRemaps *remaps) {
  return StaticDiagnosticSurfaceImpl(def,ordinal,preview,&selections,remaps);
}
static const char *DiagnosticEntity(const idRenderEntityLocal &def,bool preview,NativeMaterialCaptureSelections *selections,
    const NativeResolvedRemaps *remaps) {
  const char *reason=nullptr;
  if(selections && selections->FindDiagnostic(&def,-1,preview,reason))return reason;
  reason=StaticDiagnosticEntityImpl(def,preview,selections,remaps);
  if(selections)selections->RememberDiagnostic(&def,-1,preview,reason);
  return reason;
}
static const char *DiagnosticSurface(const idRenderEntityLocal &def,int ordinal,bool preview,NativeMaterialCaptureSelections *selections,
    const NativeResolvedRemaps *remaps) {
  if(ordinal<0)return StaticDiagnosticSurfaceImpl(def,ordinal,preview,selections,remaps); // -1 is the entity-only memo key.
  const char *reason=nullptr;
  if(selections && selections->FindDiagnostic(&def,ordinal,preview,reason))return reason;
  reason=StaticDiagnosticSurfaceImpl(def,ordinal,preview,selections,remaps);
  if(selections)selections->RememberDiagnostic(&def,ordinal,preview,reason);
  return reason;
}
const char *StaticDiagnosticExclude(const idRenderEntityLocal &def,bool preview,NativeMaterialCaptureSelections *selections) {
  return DiagnosticEntity(def,preview,selections,nullptr);
}
const char *StaticDiagnosticSurfaceExclude(const idRenderEntityLocal &def,int ordinal,bool preview,NativeMaterialCaptureSelections *selections) {
  return DiagnosticSurface(def,ordinal,preview,selections,nullptr);
}
const char *StaticDiagnosticExcludeResolved(const idRenderEntityLocal &def,bool preview,
    NativeMaterialCaptureSelections *selections,const NativeResolvedRemaps &remaps) {
  return DiagnosticEntity(def,preview,selections,&remaps);
}
const char *StaticDiagnosticSurfaceExcludeResolved(const idRenderEntityLocal &def,int ordinal,bool preview,
    NativeMaterialCaptureSelections *selections,const NativeResolvedRemaps &remaps) {
  return DiagnosticSurface(def,ordinal,preview,selections,&remaps);
}
const char *StaticDiagnosticExclude(const idRenderLightLocal &l, bool corePreview,
                                    bool actualGameLight) {
  const auto &p = l.parms;
  const auto *m = l.lightShader;
  if (!m || m->TestMaterialFlag(MF_DEFAULTED) || (corePreview && m->GetState()!=DS_PARSED))
    return nullptr;
  if (m->IsImplicit())
    return "implicit light material outside supported explicit sphere subset";
  // The accepted sphere route does not restrict RT visibility/specular with
  // native raster noShadows/noSpecular or material shadow flags.
  if (!p.pointLight || p.parallel ||
      ((p.lightId || p.suppressLightInViewID || p.allowLightInViewID) && !l.cleanWeaponLightPresented) || p.referenceSound ||
      m->IsFogLight() || m->IsBlendLight() || m->IsAmbientLight() ||
      m->Spectrum() || m->HasGui() ||
      m->HasSubview() || m->Deform() != DFRM_NONE)
    return "light outside unchanged supported sphere compatibility subset";
  for (int s = 0; s < m->GetNumStages(); ++s)
    if (!m->GetStage(s) || m->GetStage(s)->newStage ||
        m->GetStage(s)->texture.cinematic ||
        m->GetStage(s)->lighting != SL_AMBIENT)
      return "light stage/program";
  if (corePreview && !actualGameLight && !l.cleanGameOwnerPresented)
    return "native light outside supported idLight current-color/hidden/level ownership";
  return nullptr;
}
} // namespace renderer_clean
