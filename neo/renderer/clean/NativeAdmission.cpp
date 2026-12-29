// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "NativeAdmission.h"
#include "NativeSkyWobble.h"
#include "MaterialSurfaceClassifier.h"
#include "NativeWarmReferenceReservation.h"
#include "NativeAllocationAudit.h"
#include "NativeImageLeaseAudit.h"
#include "NativeOwnedAllocationPlans.h"
#include "NativeContainerAuditPlans.h"
#include "CasingDiagnostic.h"
#include "NativeBoundaryObserver.h"
#include "RetainedNativeHalfConversion.h"
#include "../../idlib/AllocationObserver.h"
#include "../Model_local.h"
#include "../RenderCommon.h"
#include "../GLState.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cfenv>
#include <cerrno>
#include <cstring>
#include <limits>
#include <functional>
#include <map>
#include <string_view>
#include <new>
#include "PrototypeMaterialSelection.inl"
#include "PrototypePrimaryRuntime.inl"

namespace renderer_clean {
// The memo is owned by the native declaration, not a map keyed by a recycled
// address. Native parse/free/sort/flag/GUI mutation clears it before changing
// data. Name changes and external image usage/format changes are checked on
// every reuse. No current evaluated registers or GPU resources live here.
struct NativeMaterialSelectionMemo {
  struct ImageFact {
    const idImage *image=nullptr;
    idStr name;
    int usage=0,colorFormat=0;
    explicit ImageFact(const idImage *p):image(p) {
      if(p){name=p->GetName();usage=p->GetUsage();colorFormat=p->GetOpts().colorFormat;}
    }
    bool Matches(const idImage *p) const {
      return image==p && (!p || (name==p->GetName() && usage==p->GetUsage() && colorFormat==p->GetOpts().colorFormat));
    }
  };
  idStr name;
  int textureCode=0,guiTextures=0;
  PrototypeMaterialSelection value;
  std::vector<ImageFact> images;
  static const idImage *Image(const idMaterial *m,int i) {
    const int n=m->GetNumStages();
    return i<n ? m->GetStage(i)->texture.image : i==n ? m->GetFastPathDiffuseImage() :
        i==n+1 ? m->GetFastPathBumpImage() : m->GetFastPathSpecularImage();
  }
  bool Matches(const idMaterial *m,int code,int gui) const {
    if(name!=m->GetName() || textureCode!=code || guiTextures!=gui ||
       images.size()!=size_t(m->GetNumStages())+3)return false;
    for(size_t i=0;i<images.size();++i)if(!images[i].Matches(Image(m,int(i))))return false;
    return true;
  }
};
class NativeMaterialSelectionAccess {
public:
  static PrototypeMaterialSelection Capture(const idMaterial *m) {
    NativeCaptureCall timing(&NativeCaptureProfile::declarationSelectionChecks,&NativeCaptureProfile::declarationSelectionNs);
    if(!m || m->GetState()!=DS_PARSED || m->GetNumStages()<0 || m->GetNumStages()>MAX_SHADER_STAGES)
      return SelectPrototypeMaterial(m);
    const int code=prototype_material::r_pathTracingForceTextureCodeUse.GetInteger(),
              gui=prototype_material::r_pathTracingAllowGuiTextures.GetInteger();
    if(m->cleanSelectionMemo && m->cleanSelectionMemo->Matches(m,code,gui)) {
      if(auto *p=activeNativeCaptureProfile)++p->declarationSelectionReuses;
      return m->cleanSelectionMemo->value;
    }
    auto value=SelectPrototypeMaterial(m);
    // The declaration memo outlives this reference attempt. Existing valid
    // memos still hit above. On a miss, classify without publishing a memo.
    if (NativeWarmReferenceReservation::Active()) return value;
    try {
      auto memo=std::make_shared<NativeMaterialSelectionMemo>();memo->name=m->GetName();
      memo->textureCode=code;memo->guiTextures=gui;memo->value=value;
      memo->images.reserve(size_t(m->GetNumStages())+3);
      for(int i=0;i<m->GetNumStages()+3;++i)memo->images.emplace_back(NativeMaterialSelectionMemo::Image(m,i));
      size_t bytes=sizeof(NativeMaterialSelectionMemo)+memo->name.Allocated()+memo->images.capacity()*sizeof(NativeMaterialSelectionMemo::ImageFact);
      for(const auto &image:memo->images)bytes+=image.name.Allocated();
      m->cleanSelectionMemo=std::move(memo);m->cleanSelectionBytes=bytes;
    } catch(const std::bad_alloc &) {
      // Optional acceleration cannot reject otherwise valid current content.
      m->InvalidateCleanSelection();
    }
    return value;
  }
};
PrototypeMaterialSelection CapturePrototypeMaterialSelection(const idMaterial *m) {return NativeMaterialSelectionAccess::Capture(m);}
static thread_local NativeMaterialCaptureSelections *currentMaterialSelections=nullptr;
NativeMaterialCaptureSelectionScope::NativeMaterialCaptureSelectionScope(NativeMaterialCaptureSelections &values)
    :previous_(currentMaterialSelections) {values.diagnostics_.clear();currentMaterialSelections=&values;}
NativeMaterialCaptureSelectionScope::~NativeMaterialCaptureSelectionScope() {currentMaterialSelections->diagnostics_.clear();currentMaterialSelections=previous_;}
bool NativeMaterialCaptureSelections::FindDiagnostic(const void *entity,int surface,bool preview,const char *&reason) {
  if(!currentMaterialSelections)return false;
  if(auto *p=activeNativeCaptureProfile)++p->diagnosticSelectionChecks;
  auto &memo=currentMaterialSelections->diagnostics_;
  const auto found=memo.find({entity,surface,preview});
  if(found==memo.end())return false;
  reason=found->second;if(auto *p=activeNativeCaptureProfile)++p->diagnosticSelectionReuses;
  return true;
}
void NativeMaterialCaptureSelections::RememberDiagnostic(const void *entity,int surface,bool preview,const char *reason) {
  if(!currentMaterialSelections || currentMaterialSelections->diagnostics_.size()>=currentMaterialSelections->limit_)return;
  try{currentMaterialSelections->diagnostics_.emplace(DiagnosticKey{entity,surface,preview},reason);}
  catch(const std::bad_alloc &){/* Optional memo exhaustion only repeats the original rules. */}
}
NativeMaterialCaptureSelections::Entry *NativeMaterialCaptureSelections::FindOrInsertEntry(const idMaterial *m) {
  const auto found=values_.find(m);if(found!=values_.end()){if(auto *p=activeNativeCaptureProfile)++p->selectionCacheHits;return &found->second;}
  if(values_.size()>=limit_)return nullptr;
  return &values_.emplace(m,Entry{CapturePrototypeMaterialSelection(m),{}}).first->second;
}
const PrototypeMaterialSelection *NativeMaterialCaptureSelections::FindOrInsert(const idMaterial *m) {
  const auto *entry = FindOrInsertEntry(m);
  return entry ? &entry->selection : nullptr;
}
PrototypeMaterialSelection NativeMaterialCaptureSelections::SelectForDiagnostic(
    const idMaterial *material, MaterialDiagnostic *&diagnostic) {
  diagnostic = nullptr;
  if (currentMaterialSelections != this || !reuseMaterialDiagnostics_)
    return Select(material);
  if (auto *entry = FindOrInsertEntry(material)) {
    diagnostic = &entry->diagnostic;
    return entry->selection;
  }
  return SelectPrototypeMaterial(material);
}
PrototypeMaterialSelection NativeMaterialCaptureSelections::Select(const idMaterial *m) {
  const auto *value=currentMaterialSelections && currentMaterialSelections!=this ? currentMaterialSelections->FindOrInsert(m):nullptr;
  if(!value)value=FindOrInsert(m);
  return value?*value:SelectPrototypeMaterial(m);
}
uint32_t PrototypeMaterialSelection::SelectedSurfaceStageCount() const {
  const int stages[]={diffuseStage,normalStage,specularStage,coverageStage};
  uint32_t n=0;
  for(unsigned i=0;i<4;++i)if(stages[i]>=0 && std::find(stages,stages+i,stages[i])==stages+i)++n;
  return n;
}
PrototypeMaterialSelection SelectPrototypeMaterial(const idMaterial *m) {
  NativeCaptureCall profile(&NativeCaptureProfile::selectionBuilds,&NativeCaptureProfile::selectionNs);
  PrototypeMaterialSelection out;if(!m)return out;
  using namespace prototype_material;
  const auto classifier=ComputePrototypeClassifier(m);
  ClassifierScope classifierScope(m,classifier);
  idStr reason;idVec4 emission,sky,fallback;
  out.diffuse=FindSmokeDiffuseImage(m,reason);out.normal=FindSmokeNormalImage(m,reason);
  out.specular=FindSmokeSpecularImage(m,reason);out.coverage=FindSmokeAlphaImage(m,reason);
  out.emission=FindSmokeEmissiveImage(m,reason,emission,out.lightCandidate,&out.emissionStage);
  out.sky=FindSmokeSkyEnvironmentImage(m,sky);
  out.hasFallbackAlbedo=FindSmokeMaterialFallbackAlbedo(m,fallback);
  out.detailDecal=IsSmokeDetailDecalCardMaterial(m,classifier);out.additiveDecal=IsSmokeAdditiveDecalMaterial(m);
  out.forceFallback=IsSmokeReflectiveEyewearMaterial(m);out.absorbingBlack=IsSmokeAbsorbingBlackMaterial(m);
  idVec4 unusedColor;bool unusedCandidate=false;
  out.emissionChoices=CountSmokeEmissiveChoices(m,reason,unusedColor,unusedCandidate);
  ResolveSmokeMaterialAlphaInfo(m,classifier,out.hasAlphaTest,out.alphaCutoff);
  for(int i=0;i<m->GetNumStages();++i)if(m->GetStage(i)->hasAlphaTest && !m->GetStage(i)->ignoreAlphaTest){out.alphaTestStage=i;break;}
  out.emissive=out.emission || emission.x>0 || emission.y>0 || emission.z>0;
  for(unsigned c=0;c<4;++c){out.emissionColor[c]=emission[c];out.skyColor[c]=sky[c];out.fallbackAlbedo[c]=fallback[c];}
  auto ordinal=[&](const idImage *image,stageLighting_t lighting) {
    if(!image)return -1;
    for(int i=0;i<m->GetNumStages();++i)if(m->GetStage(i)->texture.image==image && m->GetStage(i)->lighting==lighting)return i;
    for(int i=0;i<m->GetNumStages();++i)if(m->GetStage(i)->texture.image==image)return i;
    return -1;
  };
  out.diffuseStage=ordinal(out.diffuse,SL_DIFFUSE);out.normalStage=ordinal(out.normal,SL_BUMP);
  out.specularStage=ordinal(out.specular,SL_SPECULAR);out.coverageStage=ordinal(out.coverage,SL_COVERAGE);
  // PathTraceSceneCapture's source.normalStage is a matrix choice, not an
  // image choice: first authored matrix-bearing bump, even if disabled or
  // another bump supplied the selected image.
  for(int i=0;i<m->GetNumStages();++i)if(m->GetStage(i)->lighting==SL_BUMP && m->GetStage(i)->texture.hasMatrix) {
    out.normalMatrixStage=i;break;
  }
  for(int i=0;out.sky && i<m->GetNumStages();++i)if(m->GetStage(i)->texture.image==out.sky &&
      (m->GetStage(i)->texture.texgen==TG_SKYBOX_CUBE || m->GetStage(i)->texture.texgen==TG_WOBBLESKY_CUBE)){out.skyStage=i;break;}
  return out;
}
static idCVar r_cleanMd5("r_cleanMd5","0",CVAR_RENDERER|CVAR_INIT|CVAR_BOOL,
  "Opt-in bounded native MD5 GPU deformation; requires explicit joint/output capacities");
bool NativeMd5CaptureEnabled() {return r_cleanMd5.GetBool();}
static idCVar r_cleanEmission("r_cleanEmission","0",CVAR_RENDERER|CVAR_INIT|CVAR_BOOL,
  "Opt-in ordinary native emissive cohort; requires explicit preparation capacities and controls");
bool NativeEmissionEnabled(){return r_cleanEmission.GetBool();}
static idCVar r_cleanSky("r_cleanSky","0",CVAR_RENDERER|CVAR_INIT|CVAR_BOOL,
  "Opt-in immutable native LDR sky GPU snapshots; requires explicit capacities and controls");
bool NativeSkyEnabled(){return r_cleanSky.GetBool();}
// Names/defaults are the functional prototype controls. A profile explicitly
// enables its opt-in material/cache policies; admission captures current values.
static idCVar r_pathTracingSkyCubeEnvironment("r_pathTracingSkyCubeEnvironment","1",CVAR_RENDERER|CVAR_INTEGER,"Retained cube sampling; zero selects the white terminal fallback");
static idCVar r_uptSkyMaterial("r_uptSkyMaterial","0",CVAR_RENDERER|CVAR_BOOL,"Retained evaluated native sky material provider");
static idCVar r_pathTracingUnifiedPtCachedReplicaCachedSky("r_pathTracingUnifiedPtCachedReplicaCachedSky","0",CVAR_RENDERER|CVAR_BOOL,"Retained certified cached sky policy");
static idCVar r_uptCachedSkySourceResponse("r_uptCachedSkySourceResponse","0",CVAR_RENDERER|CVAR_BOOL,"Retained cached sky source response");
static idCVar r_uptCachedSkyVisibility("r_uptCachedSkyVisibility","0",CVAR_RENDERER|CVAR_BOOL,"Retained selective constant-world anchors");
static idCVar r_uptCachedSkyApproximation("r_uptCachedSkyApproximation","0",CVAR_RENDERER|CVAR_INTEGER,"Retained sky certificate approximation bits",0,3);
static idCVar r_uptCachedSkyActivity("r_uptCachedSkyActivity","0",CVAR_RENDERER|CVAR_BOOL,"Retained sky activity diagnostic policy");
SkySettings CaptureNativeSkyControls(SkySettings capacity) {
  // Preserve the established cube calibration. Live PT gain is applied at dispatch.
  capacity.brightness = 20.f;
  capacity.environment=r_pathTracingSkyCubeEnvironment.GetInteger()!=0;capacity.material=r_uptSkyMaterial.GetBool();
  capacity.cached=r_pathTracingUnifiedPtCachedReplicaCachedSky.GetBool();capacity.sourceResponse=r_uptCachedSkySourceResponse.GetBool();
  capacity.visibility=r_uptCachedSkyVisibility.GetBool();capacity.approximation=uint32_t(r_uptCachedSkyApproximation.GetInteger())&3u;
  capacity.activity=r_uptCachedSkyActivity.GetBool();return capacity;
}
bool NativeMd5Model(const idRenderModel *model) {
#if defined(DMAP)
  (void)model;return false; // The existing compiler closure has no MD5 loader.
#else
  return model && typeid(*model)==typeid(idRenderModelMD5);
#endif
}
bool NativeViewWeaponCandidate(const renderEntity_s &e) {
  return e.weaponDepthHack && e.allowSurfaceInViewID>0 && NativeMd5Model(e.hModel);
}
bool NativeViewWeaponMatches(const renderEntity_s &e,int viewId,bool rootView) {
  return rootView && viewId>0 && NativeViewWeaponCandidate(e) && e.allowSurfaceInViewID==viewId;
}
bool NativeViewWeaponOutside(const renderEntity_s &e,const renderView_s &view,bool rootView) {
  return rootView && NativeViewWeaponCandidate(e) && !NativeViewWeaponMatches(e,view.viewID,rootView);
}
int NativeSurfaceCount(const idRenderModel *model) {
#if defined(DMAP)
  return model?model->NumSurfaces():0;
#else
  return !model ? 0 : NativeMd5Model(model) ? static_cast<const idRenderModelMD5*>(model)->CleanBindSurfaceCount() : model->NumSurfaces();
#endif
}
NativeSurfaceView NativeSurface(const idRenderModel *model,int ordinal) {
  if(!model)return {};
  if(typeid(*model)==typeid(idRenderModelStatic))
    return static_cast<const idRenderModelStatic*>(model)->ReadCleanSurface(ordinal);
#if defined(DMAP)
  return NativeSurfaceView(model->Surface(ordinal));
#else
  if(NativeMd5Model(model))
    return static_cast<const idRenderModelMD5*>(model)->ReadCleanBindSurface(ordinal);
  return NativeSurfaceView(model->Surface(ordinal));
#endif
}
bool NativeSkinReady(const renderEntity_s &entity) {
  return !entity.customSkin || DeclManagerOwnsParsedSkin(entity.customSkin);
}
const idMaterial *NativeEffectiveMaterial(const renderEntity_s &entity,const idMaterial *source) {
  if(!NativeSkinReady(entity))return nullptr;
  return R_RemapShaderBySkin(source,entity.customSkin,entity.customShader);
}
const char *NativeImageRoleName(unsigned role) {
  static const char *names[]={"diffuse","normal","specular","coverage","emission","sky"};
  return role<unsigned(NativeImageRole::Count)?names[role]:"invalid";
}
NativeMaterialImages NativeSelectedMaterialImages(const renderEntity_s &e,const idMaterial *m,
    const PrototypeMaterialSelection &s,bool ordinary,bool emission,bool sky) {
  NativeMaterialImages out{};
  const int skyStage=sky?NativeSkyStageIndex(m):-1;
  if(skyStage>=0){out[unsigned(NativeImageRole::Sky)]=m->GetStage(skyStage)->texture.image;return out;}
  out[0]=s.diffuse;
  if(ordinary) {
    out[1]=s.normal;
    if(out[1] && !idStr::Icmp(out[1]->GetName(),"_flat"))out[1]=nullptr; // Existing retained absent-normal path.
    out[2]=s.specular;
    if(!NativeDormantAlphaMaterial(e,m))out[3]=s.coverage;
  }
  if(emission)out[4]=s.emission;
  return out;
}
bool NativeStaticNormalUv(const renderEntity_s &entity,const idMaterial *material,
    const float *registers,uint64_t count,std::array<float,6> &matrix,bool &enabled,const PrototypeMaterialSelection *selection) {
  NativeCaptureCall profile(&NativeCaptureProfile::normalUvCalls,&NativeCaptureProfile::normalUvNs);
  const std::array<float,6> identity{1,0,0,0,1,0};matrix=identity;enabled=false;
  if(!material)return false;
  PrototypeMaterialSelection local;
  if(!selection){local=SelectPrototypeMaterial(material);selection=&local;}
  const auto *constant=material->ConstantRegisters();
  const float *values=registers?registers:constant;
  if(!entity.hModel || count!=uint64_t(material->GetNumRegisters()))return false;
  // Registration has no current view registers. This is structural only;
  // numeric capture below is mandatory before publication.
  if(!values)return true;
  for(int i=0;i<material->GetNumStages();++i) {
    const bool normalMatrix=i==selection->normalMatrixStage;
    if(!normalMatrix)continue;
    const auto &stage=*material->GetStage(i);if(!stage.texture.hasMatrix)continue;
    std::array<float,6> selectedValues;
    for(unsigned r=0;r<2;++r)for(unsigned c=0;c<3;++c) {
      const int index=stage.texture.matrix[r][c];
      if(index<0 || uint64_t(index)>=count || !std::isfinite(values[index]) ||
         (constant && registers && std::memcmp(&registers[index],&constant[index],sizeof(float))))return false;
      selectedValues[r*3+c]=values[index];
    }
    matrix=selectedValues;enabled=true;
  }
  return true;
}
bool NativeStaticPrimaryUv(const renderEntity_s &entity,const idMaterial *material,
    const float *registers,uint64_t count,std::array<float,6> &matrix,bool &enabled,const PrototypeMaterialSelection *selection) {
  NativeCaptureCall profile(&NativeCaptureProfile::primaryUvCalls,&NativeCaptureProfile::primaryUvNs);
  matrix={1,0,0,0,1,0};enabled=false;if(!material)return false;
  (void)selection; // The original runtime winner scans all authored stages, independently of discovery.
  bool anyMatrix=false;for(int i=0;i<material->GetNumStages();++i)anyMatrix|=material->GetStage(i)->texture.hasMatrix;
  if(!anyMatrix)return true;
  using namespace prototype_material;
  const int stages=material->GetNumStages();
  // This delivery subset is non-translucent, so the prototype's translucent-only
  // opaque-swinglight exception is provably false. Do not approximate it.
  if(!entity.hModel || material->Coverage()==MC_TRANSLUCENT || stages<0 || stages>MAX_SHADER_STAGES ||
     !count || count>MAX_EXPRESSION_REGISTERS || count!=uint64_t(material->GetNumRegisters()))return false;
  // Numeric scratch only: original capture overwrites every used row. This
  // serial function invokes no loading/callbacks/reentrant capture and never
  // returns a pointer to the scratch. Avoid a full-capacity clear per surface.
  static thread_local std::array<RtPathTraceRuntimeMaterialStagePod,MAX_SHADER_STAGES> facts;
  if(!CapturePathTraceRuntimeMaterialStages(material,facts.data(),stages))return false;
  int fallback=-1;for(int i=0;i<stages;++i)if(material->GetStage(i)->lighting==SL_DIFFUSE){fallback=i;break;}
  if(fallback<0)return false; // Ambient registry fallback remains unconnected.
  int primary=-1;
  const float *values=registers?registers:material->ConstantRegisters();
  // Registration has no evaluated view/entity registers. This is only
  // structural admission, never a numeric matrix certificate. Every captured
  // surface below evaluates the original runtime kernel with current registers.
  if(!values)return true;
  if(values) {
    for(uint64_t i=0;i<count;++i)if(!std::isfinite(values[i]))return false;
    const auto evaluated=BuildPathTraceRuntimeMaterialEvalFromPod(true,1,facts.data(),stages,values,count,false,nullptr,false);
    const int winner=evaluated.result==RtPathTraceRuntimeEvalBuildResult::Built?evaluated.selectedStageIndex:-1;
    primary=winner;
  }
  // Exact frame-kernel fallback: a selected stage without a matrix does NOT
  // donate identity; the original first diffuse fallback supplies the matrix.
  if(primary<0 || primary>=stages || !facts[primary].hasTexMatrix)primary=fallback;
  const auto &stage=*material->GetStage(primary);if(!stage.texture.hasMatrix)return true;
  for(unsigned r=0;r<2;++r)for(unsigned c=0;c<3;++c) {
    const int index=stage.texture.matrix[r][c];float value;
    if(index<0 || uint64_t(index)>=count)return false;
    value=values[index];
    if(!std::isfinite(value) ||
       (registers && material->ConstantRegisters() && std::memcmp(&registers[index],&material->ConstantRegisters()[index],sizeof(value))))return false;
    matrix[r*3+c]=value;
  }
  enabled=true;return true;
}
// The immutable validation receipt is minted only after this admission has
// inspected the actual completed native data. Native lifecycle invalidation
// revokes its source key before supported mutation; exposed arbitrary writes
// remain outside the tracked-source contract.
struct NativeGeometryValidation {
  static std::shared_ptr<const native_frontend::GeometryRevision>
  Create(const ResolvedNativeEntity &in, native_frontend::Geometry &&geometry,image_lease_audit::NativeReservation body={},
         uint64_t pointerExposureBefore=UINT64_MAX) {
    auto owned=image_lease_audit::MakeOwnedUnique<native_frontend::GeometryRevision>(std::move(body),[&] {
      return std::unique_ptr<native_frontend::GeometryRevision>(new native_frontend::GeometryRevision(in.instance.source,std::move(geometry)));
    });
    const auto *model =
        dynamic_cast<const idRenderModelStatic *>(in.entity->hModel);
    if (model && model->CompletedCleanSourceKey() == in.instance.source) {
      owned->nativeValidation_.resize(size_t(in.surfaceBindingCount));
      for (size_t s = 0; s < owned->nativeValidation_.size(); ++s)
        owned->nativeValidation_[s] =
            in.surfaceBindings[s].diagnosticSurfaceOmitted ? 1u : 3u;
    }
    if(auto *audit=activeNativeAllocationAudit) {
      const auto &data=owned->Data();audit->Record(NativeAllocationSite::GeometryConstructed,in.evaluationRoot.root,
        sizeof(native_frontend::GeometryRevision),data.vertices.capacity()*sizeof(native_frontend::Vertex),
        data.indices.capacity()*sizeof(uint32_t),data.skinInfluences.capacity()*sizeof(native_frontend::Geometry::SkinInfluence),
        data.surfaces.capacity()*sizeof(native_frontend::Geometry::SurfaceRange),owned->nativeValidation_.capacity());
    }
    // Include original vector backing, revision/control allocation and the
    // validation mask. Observers may keep writable aliases after uninstalling
    // themselves. Their delivery still occurs; only optional privacy authority
    // is withheld. The ordinary native validation bits above are unchanged.
    owned->privateNativeOrigin_=id_allocation_observer::SamePointerExposureEpoch(pointerExposureBefore);
    return owned;
  }
  static std::unique_ptr<native_frontend::GeometryRevision> FileBinary(
      SourceKey source,native_frontend::Geometry &&data) {
    auto revision=std::unique_ptr<native_frontend::GeometryRevision>(
        new native_frontend::GeometryRevision(source,std::move(data)));
    revision->nativeValidation_.assign(revision->Data().surfaces.size(),3u);
    revision->nativeValidation_.front()|=4u;
    revision->privateNativeOrigin_=true;
    return revision;
  }
  static std::shared_ptr<const native_frontend::GeometryRevision> Copy(const native_frontend::GeometryRevision &source) {
    if(!image_lease_audit::OwnedTrackingActive())return std::make_shared<const native_frontend::GeometryRevision>(source);
    const auto bytes=owned_output::Sum({owned_output::Geometry(source.Data()),image_lease_audit::PlanVectorBytes<uint8_t>(source.nativeValidation_.size())});
    return image_lease_audit::MakeSharedOwned<const native_frontend::GeometryRevision>(bytes,source);
  }
  static std::shared_ptr<const native_frontend::GeometryRevision> Uncertified(SourceKey source,native_frontend::Geometry &&geometry,image_lease_audit::NativeReservation body) {
    if(!image_lease_audit::OwnedTrackingActive())return native_frontend::GeometryRevision::FromOwned(source,std::move(geometry));
    if(!source.Valid() || geometry.vertices.empty() || geometry.indices.empty())return {};
    try {
      return image_lease_audit::MakeOwnedUnique<const native_frontend::GeometryRevision>(std::move(body),[&] {
        return std::unique_ptr<native_frontend::GeometryRevision>(new native_frontend::GeometryRevision(source,std::move(geometry)));
      });
    } catch(const std::bad_alloc &) {return {};}
  }
};
namespace {
bool CompactNativeVertexFrame(const idDrawVert &v) noexcept {
  const idVec3 vectors[]={v.xyz,v.GetNormal(),v.GetTangent(),v.GetBiTangent()};
  for(const auto &vec:vectors)
    for(int c=0;c<3;++c)
      if(!std::isfinite(vec[c]) || std::abs(vec[c])>65504)return false;
  return true;
}
bool CompactNativeVertexUv(idVec2 uv) noexcept {
  return std::isfinite(uv.x) && std::isfinite(uv.y) &&
      std::abs(uv.x)<=65504 && std::abs(uv.y)<=65504;
}
bool CompletedNativeVertexFrame(const idDrawVert &v) noexcept {
  const auto normal=v.GetNormal(),tangent=v.GetTangent();
  const auto sign=v.GetBiTangentSign();
  const auto expected=normal.Cross(tangent)*sign;
  const auto actual=v.GetBiTangent();
  return !(std::abs(normal.LengthSqr()-1)>=1e-3f || std::abs(tangent.LengthSqr()-1)>=1e-3f ||
      (sign!=1 && sign!=-1) || std::abs(expected.x-actual.x)>=1e-5f ||
      std::abs(expected.y-actual.y)>=1e-5f || std::abs(expected.z-actual.z)>=1e-5f);
}
// Binary finalization can precede attachment and its retained budget. This
// explicit startup ceiling covers producer allocations across native models
// and old roots. Retained recipes still charge the adopted canonical graph.
idCVar r_cleanFileMeshSnapshotMiB127("r_cleanFileMeshSnapshotMiB127","0",
    CVAR_RENDERER | CVAR_INIT | CVAR_INTEGER,"Limit loader-owned rigid mesh bytes in MiB (0 disables)",0,256);
std::atomic<uint64_t> fileMeshSnapshotBytes{0};
struct FileMeshReservation {
  uint64_t bytes=0;
  ~FileMeshReservation() {if(bytes)fileMeshSnapshotBytes.fetch_sub(bytes,std::memory_order_relaxed);}
};

bool AddBytes(uint64_t &total, uint64_t count, uint64_t stride) {
  if (count > UINT64_MAX / stride || count * stride > UINT64_MAX - total)
    return false;
  total += count * stride;
  return true;
}
bool PackedImageMatches(
    const idImage *native,
    const std::shared_ptr<const native_frontend::Image> &owned,
    native_frontend::ImageRevision revision,
    native_frontend::Image::Usage usage, const NativeAdmissionLimits &limits) {
  using I = native_frontend::Image;
  if (auto *p = activeNativeCaptureProfile) ++p->packedImageChecks;
  const bool intrinsic=native && owned && owned->nativeBlackSpecular && globalImages &&
      native==globalImages->blackImage && usage==I::Usage::Specular;
  if(owned && owned->nativeBlackSpecular && (!intrinsic || owned->width!=16 || owned->height!=16 ||
      owned->mips.size()!=5 || owned->binaryName!="native-intrinsic:R_BlackImage"))return false;
  const auto nativeUsage = native ? native->GetUsage() : TD_DEFAULT;
  const bool displacement = usage == I::Usage::Specular && nativeUsage == TD_SPECULAR_PBR_RMAOD;
  const bool rmao = displacement || (usage == I::Usage::Specular && nativeUsage == TD_SPECULAR_PBR_RMAO);
  const bool smallBlocks = !displacement && (usage == I::Usage::Specular || usage == I::Usage::Coverage);
  if (!native || !owned || !revision.Valid() || owned->nativeRmao != rmao ||
      !(owned->revision == revision) || owned->usage != usage ||
      owned->program != native->GetName() || native->IsDefaulted() ||
      (native->GetDeclaredRepeat() != TR_REPEAT &&
       !(native->GetDeclaredRepeat() == TR_CLAMP && usage != I::Usage::Coverage)) ||
      owned->address != (native->GetDeclaredRepeat() == TR_CLAMP
                            ? native_frontend::Address::Clamp
                            : native_frontend::Address::Repeat) ||
      (native->GetDeclaredFilter() != TF_DEFAULT &&
       native->GetDeclaredFilter() != TF_LINEAR) ||
      (!intrinsic && !rmao && nativeUsage != (usage == I::Usage::Diffuse  ? TD_DIFFUSE
                             : usage == I::Usage::Normal ? TD_BUMP
                             : usage == I::Usage::Coverage ? TD_COVERAGE : usage==I::Usage::Emission ? TD_DEFAULT : TD_SPECULAR)) ||
      (usage==I::Usage::Emission ? (owned->packedFormat!=I::PackedFormat::BC1 && owned->packedFormat!=I::PackedFormat::BC3) : owned->packedFormat != (smallBlocks ? I::PackedFormat::BC1
                                  : I::PackedFormat::BC3)) ||
      owned->encoding != (usage == I::Usage::Diffuse  ? I::Encoding::YCoCg
                          : usage == I::Usage::Normal ? I::Encoding::NormalWY
                          : usage == I::Usage::Coverage ? I::Encoding::GreenAlpha : I::Encoding::Rgba) ||
      !owned->width || !owned->height ||
      uint64_t(owned->width) * owned->height > limits.maxImagePixels ||
      !I::ValidMipCount(owned->width, owned->height, owned->mips.size()) ||
      owned->packed.empty() || !owned->rgba.empty())
    return false;
  const auto s = native->EffectiveSamplerDesc(
      float(cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering")));
  const auto &p = owned->sampler;
  const bool nativeRepeat = s.addressU == nvrhi::SamplerAddressMode::Wrap &&
                            s.addressV == nvrhi::SamplerAddressMode::Wrap &&
                            s.addressW == nvrhi::SamplerAddressMode::Wrap;
  if (p.minLinear != s.minFilter || p.magLinear != s.magFilter ||
      p.mipLinear != s.mipFilter || p.repeat != nativeRepeat ||
      p.anisotropy != s.maxAnisotropy || !owned->HasRetainedMaterialSampler())
    return false;
  uint64_t offset = 0;
  if (auto *p = activeNativeCaptureProfile) p->packedMipRecords += owned->mips.size();
  for (size_t level = 0; level < owned->mips.size(); ++level) {
    const auto &m = owned->mips[level];
    const uint64_t width = std::max(owned->width >> level, 1u),
                   height = std::max(owned->height >> level, 1u),
                   row = ((width + 3) / 4) *
                         (smallBlocks ? 8 : 16),
                   bytes = row * ((height + 3) / 4);
    if (m.width != width || m.height != height || m.rowPitch != row ||
        m.offset != offset || m.bytes != bytes ||
        bytes > owned->packed.size() - offset)
      return false;
    if(intrinsic)for(uint64_t b=offset;b<offset+bytes;++b)
      if(owned->packed[size_t(b)]!=uint8_t((b-offset)%8<4?0:255))return false;
    offset += bytes;
  }
  return offset == owned->packed.size();
}
// Successful facts only, scoped to this one serial admission. No native or
// owned pointer escapes, and a new root always starts empty. Dynamic material,
// identity, extent and current-root checks still run for every surface.
class PackedImageFacts {
  struct Key {
    const idImage *native;
    const native_frontend::Image *owned;
    native_frontend::ImageRevision revision;
    native_frontend::Image::Usage usage;
    bool operator<(const Key &b) const {
      if (native != b.native) return std::less<const idImage *>{}(native,b.native);
      if (owned != b.owned) return std::less<const native_frontend::Image *>{}(owned,b.owned);
      if (revision.identity != b.revision.identity) return revision.identity < b.revision.identity;
      if (revision.revision != b.revision.revision) return revision.revision < b.revision.revision;
      return usage < b.usage;
    }
  };
  static_assert(sizeof(Key) <= 64, "Covered by native capture scratch accounting");
  std::vector<Key> valid_;
  NativeMaterialCaptureSelections materials_;
  size_t limit_;
public:
  PackedImageFacts(size_t imageLimit,size_t materialLimit):materials_(materialLimit),limit_(imageLimit){}
  static uint64_t AuditScratchBytes(uint64_t images,uint64_t materials) noexcept {
    // Explicit reserve doubles, clamped to imageLimit; old and new requests
    // coexist during reallocation. Both full limits are conservative.
    return owned_output::Sum({container_audit::NativeRequest(image_lease_audit::PlanVectorBytes<Key>(images)),
      container_audit::NativeRequest(image_lease_audit::PlanVectorBytes<Key>(images)),
      NativeMaterialCaptureSelections::AuditScratchBytes(materials)});
  }
  void ClampImageLimit(size_t imageLimit) noexcept {limit_=std::min(limit_,imageLimit);}
  const PrototypeMaterialSelection &Material(const idMaterial *m) {
    const auto *value=currentMaterialSelections?currentMaterialSelections->FindOrInsert(m):nullptr;
    if(!value)value=materials_.FindOrInsert(m);
    // Legacy whole-entity products also have one material without a surface binding.
    // This cache is bounded above by current entities plus surface bindings.
    // A zero/exhausted bound cannot produce a partial accepted root.
    if(!value)throw std::bad_alloc();
    return *value;
  }
  bool Matches(const idImage *native,
               const std::shared_ptr<const native_frontend::Image> &owned,
               native_frontend::ImageRevision revision,
               native_frontend::Image::Usage usage,
               const NativeAdmissionLimits &limits) {
    const Key key{native,owned.get(),revision,usage};
    const auto found=std::lower_bound(valid_.begin(),valid_.end(),key);
    if(found!=valid_.end() && !(key < *found)) {
      if(auto *p=activeNativeCaptureProfile) ++p->imageFactReuses;
      return true;
    }
    bool imageMatches;
    { NativeCaptureCall imageTiming(&NativeCaptureProfile::admissionUniqueImageCalls,
                                    &NativeCaptureProfile::admissionUniqueImageNs);
      imageMatches=PackedImageMatches(native,owned,revision,usage,limits); }
    if(!imageMatches) return false;
    // At most three packed images per admitted surface. Exhausting this
    // optional accelerator can only cause full revalidation, never omission.
    if(valid_.size()<limit_) {
      const auto offset=found-valid_.begin();
      // Grow only after a successful image check; malformed advertised counts
      // cannot force an eager allocation. Capacity never exceeds the root bound.
      if(valid_.size()==valid_.capacity())
        valid_.reserve(std::min(limit_,valid_.capacity()?valid_.capacity()*2:size_t(16)));
      valid_.insert(valid_.begin()+offset,key);
    }
    return true;
  }
};
// Borrow the exact same operands as the dense leaf. Role pointers and shared
// handles refer to the sealed factory product for this attempt.
struct RetainedSurfaceOperands {
  const renderEntity_s *entity;
  const InstanceSnapshot &instance;
  const std::shared_ptr<const native_frontend::GeometryRevision> &readyGeometryRevision;
  const std::shared_ptr<const native_frontend::SkinPose> &skinPose;
  const NativeSurfaceView surface;
  const idMaterial *effectiveMaterial;
  const float *evaluatedRegisters;
  uint64_t registerCount;
  int64_t evaluationTimeMilliseconds;
  uint8_t checkedEvaluationStatus;
  bool diagnosticSurfaceOmitted;
  RootStamp evaluationRoot, imageRoot;
  const idImage *imageIdentity, *normalIdentity, *specularIdentity, *coverageIdentity, *emissionIdentity;
  const native_frontend::ImageRevision &requiredImageRevision, &requiredNormalRevision, &requiredSpecularRevision,
      &requiredCoverageRevision, &requiredEmissionRevision;
  const std::shared_ptr<const native_frontend::Image> &readyImage, &readyNormal, &readySpecular, &readyCoverage, &readyEmission;

  static constexpr bool completedEmptyStaticArea = false;
  static constexpr const ResolvedNativeEntity *surfaceBindings = nullptr;
  static constexpr uint64_t surfaceBindingCount = 0;
  static constexpr const idImage *skyIdentity = nullptr;
  inline static const std::shared_ptr<const NativeSkyImage> readySky;
  inline static const std::shared_ptr<const native_frontend::SourceRevision> readySourceRevision;
};
RetainedSurfaceOperands RetainedOperands(const ResolvedNativeEntity &owner, const NativeRetainedValueDraft &draft,
                                        RootStamp stamp, uint64_t ordinal) {
  static const native_frontend::SurfaceMaterial emptyBinding;
  static const native_frontend::OpaqueSurface emptyOrdinary;
  static constexpr NativeMaterialImages emptyImages{};
  const auto &leaf = draft.leaves[ordinal];
  const auto &binding = draft.recipe->surfaceMaterials[ordinal];
  const bool omitted = binding.diagnosticOmitted;
  const auto &image = omitted ? emptyBinding : binding;
  const auto &ordinary = leaf.ordinary != UINT32_MAX ? draft.recipe->opaqueSurfaces[leaf.ordinary] : emptyOrdinary;
  const auto &images = leaf.images ? *leaf.images : emptyImages;
  return {owner.entity, owner.instance, owner.readyGeometryRevision, owner.skinPose, leaf.surface, leaf.material,
      leaf.evaluatedRegisters, leaf.registerCount, leaf.evaluationTimeMilliseconds, leaf.checkedEvaluationStatus,
      omitted, stamp, omitted ? RootStamp{} : stamp,
      images[0], images[1], images[2], images[3], images[4],
      image.imageRevision, ordinary.normalRevision, ordinary.specularRevision, ordinary.coverageRevision, ordinary.emissionRevision,
      image.image, ordinary.normal, ordinary.specular, ordinary.coverage, ordinary.emission};
}
template<class Surface>
AdmissionCode BuildNativeSkyStage(const Surface &in,const SkySettings &settings,NativeSkyStage &out) {
  out={};const int index=NativeSkyStageIndex(in.effectiveMaterial);
  if(index<0 || !in.entity || !in.entity->hModel->IsStaticWorldModel())return AdmissionCode::UnsupportedMaterial;
  const auto &stage=*in.effectiveMaterial->GetStage(index);
  if(!settings.Valid() || !in.readySky || !in.readySky->gpu || !in.skyIdentity || in.skyIdentity!=stage.texture.image ||
      in.skyIdentity->IsDefaulted() || !in.skyIdentity->IsLoaded())return AdmissionCode::SourceRevisionUnready;
  const auto current=in.skyIdentity->GetCleanSkyGpuBinding();
  if(!current.write || !current.write->serial || current.identity!=in.readySky->identity || current.revision!=in.readySky->revision ||
      current.write->nativeDevice!=in.readySky->nativeDevice || in.readySky->copySerial<current.write->serial)
    return AdmissionCode::SourceRevisionUnready;
  auto valid=[&](int r){return r>=0 && uint64_t(r)<in.registerCount && std::isfinite(in.evaluatedRegisters[r]);};
  if(!in.evaluatedRegisters || !valid(stage.conditionRegister))return AdmissionCode::InvalidEvaluation;
  if(!settings.material && (!in.effectiveMaterial->ConstantRegisters() || in.evaluatedRegisters[stage.conditionRegister]!=1))
    return AdmissionCode::UnsupportedMaterial; // No invented dynamic fallback-provider behavior.
  out.stage=uint32_t(index);out.image=in.readySky;out.enabled=in.evaluatedRegisters[stage.conditionRegister]!=0;
  for(unsigned c=0;c<4;++c){if(!valid(stage.color.registers[c]))return AdmissionCode::InvalidEvaluation;
    out.color[c]=out.enabled?std::max(0.f,in.evaluatedRegisters[stage.color.registers[c]]):0;}
  idVec3 wobble[3]={idVec3(1,0,0),idVec3(0,1,0),idVec3(0,0,1)};
  if(stage.texture.texgen==TG_WOBBLESKY_CUBE) {
    const int *p=in.effectiveMaterial->GetTexGenRegisters();
    if(!p || !valid(p[0]) || !valid(p[1]) || !valid(p[2]))return AdmissionCode::InvalidEvaluation;
    EvaluateWobbleAxes(in.evaluatedRegisters,p,float(in.evaluationTimeMilliseconds)*.001f,wobble);
  }
  for(unsigned row=0;row<3;++row)for(unsigned col=0;col<3;++col) {
    out.rows[row*4+col]=wobble[row][col];out.localRows[row*4+col]=in.entity->axis[row][col];
    if(!std::isfinite(out.rows[row*4+col]) || !std::isfinite(out.localRows[row*4+col]))return AdmissionCode::InvalidEvaluation;
  }
  return AdmissionCode::Ok;
}
// One uninterrupted ValidateSurfaceBindings call owns this receipt. Its caller
// proves every leaf has the same native entity, instance/source, pose and frozen
// transform before reuse. Nothing survives the current parent or root.
struct NativeEntityValidation {
  bool complete = false, skin = false;
};
template<class Surface>
AdmissionError ValidateEntity(const ResolvedNativeRoot &root,
                              const Surface &in,
                              const NativeAdmissionLimits &limits,
                              uint64_t &bytes, PackedImageFacts &imageFacts,
                              int surfaceOrdinal = -1,
                              NativeEntityValidation *entityValidation = nullptr) {
  auto fail = [&](AdmissionCode c, const char *why, const char *action,
                  uint64_t observed = 0, uint64_t limit = 0) {
    return AdmissionError{c,   root.stamp, in.instance.handle, observed, limit,
                          why, action};
  };
  const bool leaf = surfaceOrdinal >= 0;
  if (in.diagnosticSurfaceOmitted)
    return fail(AdmissionCode::UnsupportedMaterial,
                "Surface omission is only valid inside an explicit diagnostic "
                "binding set",
                "Use normal complete admission outside the diagnostic");
  if (in.instance.completedEmptyStaticArea && !in.completedEmptyStaticArea)
    return fail(AdmissionCode::InvalidIdentity,
                "Nonempty entity carries a stale empty identity kind",
                "Capture the current explicit source kind");
  const auto *e = in.entity;
  if (!e || !e->hModel ||
      (!in.completedEmptyStaticArea && (!in.surface || !in.surface.Geometry())))
    return fail(AdmissionCode::MissingGeometry,
                "Required resolved native geometry is unavailable",
                "Provide the current resolved static model/surface; no load or "
                "callback is invoked");
  const bool reuseEntity = entityValidation && entityValidation->complete;
  const bool skin = reuseEntity ? entityValidation->skin :
      NativeMd5Model(e->hModel) && bool(in.skinPose) && limits.maxSkinJoints;
  const bool viewWeapon = !reuseEntity && skin &&
      NativeViewWeaponMatches(*e, root.viewId, root.rootView) &&
      in.skinPose->viewWeapon && in.skinPose->viewId == root.viewId;
  if (!reuseEntity) {
  if (auto *profile = activeNativeCaptureProfile) ++profile->admissionParentChecks;
  if ((!skin && (e->callback || e->numJoints || e->joints)) || e->callbackData || !NativeSkinReady(*e) || (e->weaponDepthHack && !viewWeapon) ||
      e->modelDepthHack != 0 ||
      e->remoteRenderView || e->timeGroup < 0 || e->timeGroup > 1 ||
      (e->xrayIndex != 0 && e->xrayIndex != 1) || e->suppressSurfaceInViewID ||
      (e->allowSurfaceInViewID && !viewWeapon) || e->suppressShadowInViewID ||
      e->suppressShadowInLightID ||
      e->noDynamicInteractions)
    return fail(AdmissionCode::UnsupportedEntity,
                "Entity requires an unsupported callback, skin, deformation, "
                "view/shadow restriction or depth hack",
                "Resolve a supported static entity or implement that required "
                "feature explicitly");
  for (auto *gui : e->gui)
    if (gui && !(root.completeDiagnosticSelection && root.omitEntityGuiLayers))
      return fail(AdmissionCode::UnsupportedEntity,
                  "Entity requires native GUI evaluation",
                  "Provide a supported material without GUI behavior");
  }
  if ((!reuseEntity && ((!skin && e->hModel->IsDynamicModel() != DM_STATIC) || e->hModel->IsDefaultModel())) ||
      (!in.completedEmptyStaticArea &&
       (NativeSurfaceCount(e->hModel) < 1 ||
        NativeSurface(e->hModel,leaf ? surfaceOrdinal : 0) != in.surface)))
    return fail(AdmissionCode::UnsupportedGeometry,
                "The complete model is not resolved real static geometry",
                "Supply all required supported geometry; do not submit a "
                "visible or partial surface prefix");
  if (!reuseEntity) {
  if(skin) {
    const auto &pose=*in.skinPose;
    if(pose.viewWeapon!=viewWeapon || (pose.viewWeapon && !e->weaponDepthHack))
      return fail(AdmissionCode::InvalidEvaluation,"Current weapon pose/view receipt is incoherent","Capture the matching current root view");
    if(!(pose.stamp==root.stamp) || !(pose.handle==in.instance.handle) || !(pose.source==in.instance.source) ||
       pose.jointCount!=uint32_t(e->numJoints) || pose.jointCount>limits.maxSkinJoints ||
       pose.joints.size()!=uint64_t(SIMD_ROUND_JOINTS(e->numJoints)))
      return fail(AdmissionCode::InvalidEvaluation,"Current MD5 pose receipt is incoherent","Capture the current native pose under the same serial lease");
    for(const auto &joint:pose.joints) {
      if (auto *profile = activeNativeCaptureProfile) ++profile->admissionPoseMatrices;
      for(const auto *row:{joint.row0,joint.row1,joint.row2})
        for(int k=0;k<4;++k)if(!std::isfinite(row[k]))return fail(AdmissionCode::InvalidEvaluation,"Nonfinite MD5 joint palette","Reject this current pose");
    }
  } else if(in.skinPose) return fail(AdmissionCode::UnsupportedEntity,"Unexpected MD5 pose on a static member","Supply the correct source category");
  if (in.instance.handle.world != root.stamp.world ||
      !in.instance.handle.generation || in.instance.handle.slot == UINT32_MAX ||
      !in.instance.source.Valid())
    return fail(
        AdmissionCode::InvalidIdentity,
        "Current instance identity/source is invalid",
        "Supply the frozen current generational handle and source identity");
  for (const auto *row :
       {in.instance.transform.row0, in.instance.transform.row1,
        in.instance.transform.row2})
    for (float f : std::array<float, 4>{row[0], row[1], row[2], row[3]})
      if (!std::isfinite(f))
        return fail(AdmissionCode::InvalidIdentity,
                    "Nonfinite frozen transform",
                    "Capture the current finite native instance transform");
  const float *rows[] = {in.instance.transform.row0, in.instance.transform.row1,
                         in.instance.transform.row2};
  for (int row = 0; row < 3; ++row) {
    for (int col = 0; col < 3; ++col)
      if (rows[row][col] != e->axis[col][row])
        return fail(AdmissionCode::InvalidIdentity,
                    "Frozen transform does not match current native entity",
                    "Capture the actual current native axis/origin");
    if (rows[row][3] != e->origin[row])
      return fail(AdmissionCode::InvalidIdentity,
                  "Frozen origin does not match current native entity",
                  "Capture the actual current native axis/origin");
  }
  if (entityValidation) {
    entityValidation->skin = skin;
    entityValidation->complete = true;
  }
  } else if (auto *profile = activeNativeCaptureProfile) {
    ++profile->admissionParentReuses;
  }
  if (in.completedEmptyStaticArea) {
    const auto *native = dynamic_cast<const idRenderModelStatic *>(e->hModel);
    if (!native || !native->IsCompletedCleanEmptyStaticArea() ||
        !(native->CleanEmptyAreaSource() == in.instance.source))
      return fail(AdmissionCode::SourceRevisionUnready,
                  "Required completed-empty area revision is unavailable",
                  "Complete the current native static area; no stale geometry");
    if (leaf || in.surface || in.effectiveMaterial || e->customShader ||
        in.evaluatedRegisters || in.registerCount || in.imageIdentity ||
        in.readyImage || in.readySourceRevision || in.readyGeometryRevision ||
        in.requiredImageRevision.identity ||
        in.requiredImageRevision.revision || in.surfaceBindings ||
        in.surfaceBindingCount || in.normalIdentity || in.specularIdentity ||
        in.readyNormal || in.readySpecular || in.readyCoverage || in.coverageIdentity ||
        in.requiredCoverageRevision.Valid() || in.readyEmission || in.emissionIdentity || in.requiredEmissionRevision.Valid() || in.readySky || in.skyIdentity ||
        in.requiredNormalRevision.identity ||
        in.requiredNormalRevision.revision ||
        in.requiredSpecularRevision.identity ||
        in.requiredSpecularRevision.revision)
      return fail(AdmissionCode::UnsupportedGeometry,
                  "Completed-empty area must carry membership only",
                  "Remove render payload, never required native membership");
    if (!(in.evaluationRoot == root.stamp) ||
        in.evaluationTimeMilliseconds != (e->timeGroup ? root.alternateViewTimeMilliseconds : root.viewTimeMilliseconds) ||
        (e->timeGroup && !root.alternateViewTimeValid))
      return fail(AdmissionCode::StaleCurrentRoot,
                  "Completed-empty area belongs to another current view",
                  "Capture its current identity and transform");
    if (!AddBytes(bytes, 1, sizeof(InstanceSnapshot)))
      return fail(AdmissionCode::ByteOverflow,
                  "Empty membership payload extent overflows",
                  "Correct complete-root accounting");
    return {};
  }
  uint64_t vertices = 0, indices = 0;
  const int surfaces = leaf ? 1 : NativeSurfaceCount(e->hModel);
  const int firstSurface = leaf ? surfaceOrdinal : 0;
  for (int s = 0; s < surfaces; ++s) {
    const auto surface = NativeSurface(e->hModel,firstSurface + s);
    const auto tri=surface.Geometry();
    const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();
    const auto *triVertices=tri.Vertices();const auto *triIndices=tri.Indices();
    if (!surface || !tri || !triVertices ||
        !triIndices || triVertexCount <= 0 ||
        triIndexCount <= 0 || triIndexCount % 3)
      return fail(AdmissionCode::MissingGeometry,
                  "A required native surface is incomplete",
                  "Supply every complete surface, including off-camera ranges",
                  s);
    vertices += uint64_t(triVertexCount);
    indices += uint64_t(triIndexCount);
    if (vertices > UINT32_MAX || indices > UINT32_MAX)
      return fail(AdmissionCode::ByteOverflow,
                  "Complete native geometry offsets exceed uint32 addressing",
                  "Reject this complete source; do not wrap offsets");
    if (vertices > limits.maxVertices || indices > limits.maxIndices)
      return fail(AdmissionCode::CapacityExceeded,
                  "Complete native model exceeds explicit geometry capacity",
                  "Provide aggregate model capacity or reject this root",
                  vertices > limits.maxVertices ? vertices : indices,
                  vertices > limits.maxVertices ? limits.maxVertices
                                                : limits.maxIndices);
  }
  const idMaterial *m = in.effectiveMaterial;
  if (!m || m->GetState()!=DS_PARSED || m->TestMaterialFlag(MF_DEFAULTED))
    return fail(AdmissionCode::MissingMaterial,
                "Required effective native material is missing/defaulted",
                "Resolve the actual current effective material; no default "
                "material is substituted");
  if (NativeMaterialNeedsReferenceEvaluation(*e, m))
    return fail(AdmissionCode::UnsupportedEntity,
                "Nonconstant material requires native reference shader/sound "
                "evaluation",
                "Implement current reference-driven evaluation; no reference "
                "is ignored");
  if (m != NativeEffectiveMaterial(*e,in.surface.Shader()))
    return fail(AdmissionCode::InvalidEvaluation,
                "Effective material does not match the resolved entity/surface",
                "Capture effective material after native remapping");
  for (int s = 0; s < surfaces; ++s) {
    const auto surface = NativeSurface(e->hModel,firstSurface + s);
    if (surface.Shader() && surface.Shader()->Deform() != DFRM_NONE)
      return fail(AdmissionCode::UnsupportedMaterial,
                  "Required source deformation cannot be remapped away",
                  "Implement the required native deformation", s);
    if (NativeEffectiveMaterial(*e,surface.Shader()) != m)
      return fail(
          AdmissionCode::UnsupportedMaterial,
          "Heterogeneous native surface materials are not implemented",
          "Provide a complete supported material table; do not omit a surface",
          s);
  }
  const auto &selected=imageFacts.Material(m);
  const int stageCount=NativeMaterialStageCount(*e,m,&selected);
  const bool dormant=NativeDormantAlphaMaterial(*e,m);
  const int emissionStage=selected.emissionStage;
  const bool sky=leaf && limits.allowNativeSky && NativeSkyStageIndex(m)>=0;
  const bool cutout = leaf && limits.allowOrdinaryOpaque &&
      selected.hasAlphaTest && !dormant;
  const bool ordinary = leaf && limits.allowOrdinaryOpaque &&
      in.readyImage && in.readyImage->encoding==native_frontend::Image::Encoding::YCoCg;
  if ((emissionStage>=0 && (!limits.allowOrdinaryEmission || NativeMd5Model(e->hModel))) ||
      (m->Coverage()!=MC_OPAQUE && m->Coverage()!=MC_PERFORATED) || m->HasSubview() || m->HasGui() ||
      m->Deform() != DFRM_NONE || m->GetCullType() != CT_FRONT_SIDED ||
      (stageCount != 2 && !ordinary && !sky) || m->TestMaterialFlag(MF_UNLIT) ||
      m->Spectrum() != 0)
    return fail(AdmissionCode::UnsupportedMaterial,
                "Required native material lighting/shadow/spectrum behavior is "
                "unsupported",
                "Provide supported opaque diffuse/flat-bump stages or "
                "implement the required behavior");
  if (!in.evaluatedRegisters ||
      in.registerCount != uint64_t(m->GetNumRegisters()) ||
      !(in.evaluationRoot == root.stamp) ||
      in.evaluationTimeMilliseconds != (e->timeGroup ? root.alternateViewTimeMilliseconds : root.viewTimeMilliseconds) ||
      (e->timeGroup && !root.alternateViewTimeValid))
    return fail(AdmissionCode::InvalidEvaluation,
                "Native evaluated registers are absent or belong to another "
                "root/time/material",
                "Provide the current entity/view/time evaluation; zero-time "
                "defaults are not used");
  if (in.registerCount > limits.maxRegisters)
    return fail(AdmissionCode::CapacityExceeded,
                "Material register capacity exceeded",
                "Provide the explicit register capacity", in.registerCount,
                limits.maxRegisters);
  if(limits.maxNativeTableSamples && in.checkedEvaluationStatus!=uint8_t(CleanMaterialEvalStatus::Complete))
    return fail(in.checkedEvaluationStatus==uint8_t(CleanMaterialEvalStatus::TableUnavailable)?AdmissionCode::SourceRevisionUnready:
                in.checkedEvaluationStatus==uint8_t(CleanMaterialEvalStatus::InvalidProgram)?AdmissionCode::UnsupportedMaterial:AdmissionCode::InvalidEvaluation,
                "Checked native expression evaluation failed",
                "Correct the current native table/modulo inputs; reject this complete attempt",
                in.checkedEvaluationStatus,0);
  for (uint64_t r = 0; r < in.registerCount; ++r)
    if (!std::isfinite(in.evaluatedRegisters[r]))
      return fail(AdmissionCode::InvalidEvaluation,
                  "Nonfinite native register result",
                  "Reject this evaluation and correct its source inputs");
  if(!sky && (selected.forceFallback || selected.absorbingBlack || selected.detailDecal || selected.additiveDecal))
    return fail(AdmissionCode::UnsupportedMaterial,"Selected prototype forced-albedo/opacity compatibility is not delivered by this bridge",
                "Connect the retained forced-fallback response and opacity fields; do not reinterpret the selected material");
  if(!m->ConstantRegisters() && selected.emissionChoices>1)
    return fail(AdmissionCode::UnsupportedMaterial,"Multiple runtime emissive choices need the prototype's live per-surface selection route",
                "Capture current evaluated selection before image binding; do not substitute the first declaration stage");
  if(selected.emissive && !selected.emission)
    return fail(AdmissionCode::UnsupportedMaterial,"Prototype selected constant emission without an image; clean emission delivery is unavailable",
                "Connect constant emissive response ownership; do not discard required emission");
  bool reuse=false;
  const bool geometryReuse=leaf?bool(in.readyGeometryRevision):bool(in.readySourceRevision);
  uint64_t pixels=0;
  if(cutout) {
    const auto *alpha=selected.alphaTestStage>=0?m->GetStage(selected.alphaTestStage):nullptr;
    if(!alpha || alpha->alphaTestRegister<0 || uint64_t(alpha->alphaTestRegister)>=in.registerCount)
      return fail(AdmissionCode::UnsupportedMaterial,"Selected prototype opacity cutoff requires an unsupported fallback source",
                  "Connect the exact selected opacity/cutoff fields; do not invent an opaque substitute");
  }
  if(sky) {
    if(!(in.imageRoot==root.stamp))return fail(AdmissionCode::StaleCurrentRoot,"Native sky snapshot belongs to another capture","Capture the current native image revision");
    NativeSkyStage value;const auto code=BuildNativeSkyStage(in,limits.sky,value);
    if(code!=AdmissionCode::Ok)return fail(code,"Current native sky stage/cube snapshot is unavailable or unsupported",
        "Supply the exact completed cube and current evaluated native stage; enable the material provider for dynamic stages");
    if(in.readyImage || in.imageIdentity || in.requiredImageRevision.Valid() || in.readySourceRevision || in.readyNormal || in.readySpecular ||
       in.readyCoverage || in.readyEmission || in.normalIdentity || in.specularIdentity || in.coverageIdentity || in.emissionIdentity ||
       in.requiredNormalRevision.Valid() || in.requiredSpecularRevision.Valid() || in.requiredCoverageRevision.Valid() || in.requiredEmissionRevision.Valid() ||
       (in.readyGeometryRevision && !(in.readyGeometryRevision->Source()==in.instance.source)))
      return fail(AdmissionCode::UnsupportedMaterial,"Sky carries unexpected ordinary image/material payload","Bind the current sky product only");
  } else {
  if(in.readySky || in.skyIdentity)return fail(AdmissionCode::UnsupportedMaterial,"Non-sky material carries a sky product","Bind only current required products");
  const shaderStage_t *diffuse = nullptr;
  const shaderStage_t *normal = nullptr, *specular = nullptr, *coverage = nullptr;
  unsigned bumps = 0;
  if(ordinary) {
    std::array<float,6> matrix;bool enabled=false;
    if(!NativeStaticNormalUv(*e,m,in.evaluatedRegisters,in.registerCount,matrix,enabled,&selected))
      return fail(AdmissionCode::UnsupportedMaterial,"Prototype matrix choice requires unsupported UV delivery",
                  "Supply certified constant static-area normal UVs and identity base UV; do not discard an unselected bump matrix");
    if(!NativeStaticPrimaryUv(*e,m,in.evaluatedRegisters,in.registerCount,matrix,enabled,&selected))
      return fail(AdmissionCode::UnsupportedMaterial,"Current primary UV winner requires unsupported delivery",
                  "Supply current native evaluated registers and a supported static or MD5 UV owner");
  }
  for (int s = 0; s < m->GetNumStages(); ++s) {
    const auto *stage = m->GetStage(s);
    if(s==emissionStage) {
      std::array<float,6> primary;bool enabled=false;
      if(!ordinary || !NativeStaticPrimaryUv(*e,m,in.evaluatedRegisters,in.registerCount,primary,enabled,&selected))
        return fail(AdmissionCode::UnsupportedMaterial,"Selected emissive primary UV matrix needs unsupported runtime/rigid delivery",
                    "Supply a proved original winner and literal static-area UVs, or connect runtime matrix storage; no untransformed substitute");
      for(int c=0;c<4;++c)if(stage->color.registers[c]<0 || uint64_t(stage->color.registers[c])>=in.registerCount)
        return fail(AdmissionCode::InvalidEvaluation,"Emissive stage color register is outside its native evaluation",
                    "Supply current native material registers");
      if(stage->conditionRegister<0 || uint64_t(stage->conditionRegister)>=in.registerCount ||
          !stage->texture.image || in.evaluatedRegisters[stage->color.registers[3]]!=1 ||
          in.emissionIdentity!=stage->texture.image ||
          !imageFacts.Matches(in.emissionIdentity,in.readyEmission,in.requiredEmissionRevision,
                             native_frontend::Image::Usage::Emission,limits))
        return fail(AdmissionCode::SourceRevisionUnready,"Required current emissive stage/image is unavailable",
                    "Supply the exact native evaluated emissive image revision and supported unit alpha");
      continue;
    }
    if(NativeDormantAlphaStage(*e,m,s)) {
      if(stage->conditionRegister<0 || uint64_t(stage->conditionRegister)>=in.registerCount ||
         in.evaluatedRegisters[stage->conditionRegister]!=0)
        return fail(AdmissionCode::InvalidEvaluation,"Dormant auxiliary stage has a stale/nonzero evaluated condition",
                    "Capture the exact current native entity registers");
      continue;
    }
    if(!selected.SurfaceStage(s))continue;
    if(stage->texture.hasMatrix) {
      if(!ordinary)
        return fail(AdmissionCode::UnsupportedMaterial,"Texture matrix requires certified constant static-area bump coordinates",
                    "Supply supported constant bump/specular matrices and identity base UV; no animated or rigid UV baking");
    }
    if ((stage->hasAlphaTest && !(cutout && stage->lighting==SL_COVERAGE && !stage->ignoreAlphaTest)) || stage->newStage || stage->stencilStage ||
        stage->vertexColor != SVC_IGNORE || stage->texture.cinematic ||
        stage->texture.dynamic || stage->texture.texgen != TG_EXPLICIT)
      return fail(AdmissionCode::UnsupportedMaterial,
                  "Required stage behavior is unsupported",
                  "Provide supported resolved diffuse/flat-bump stages");
    if (stage->conditionRegister < 0 ||
        uint64_t(stage->conditionRegister) >= in.registerCount ||
        in.evaluatedRegisters[stage->conditionRegister] != 1)
      return fail(AdmissionCode::InvalidEvaluation,
                  "Native stage is disabled or has invalid condition registers",
                  "Provide a supported enabled current stage evaluation");
    if (!stage->texture.image)
      return fail(AdmissionCode::MissingImage,
                  "Required native stage image is absent",
                  "Provide its ready image product");
    if(cutout && stage->lighting==SL_COVERAGE) {
      if(coverage || !stage->hasAlphaTest || stage->ignoreAlphaTest || !m->ConstantRegisters() ||
         stage->alphaTestRegister<0 || uint64_t(stage->alphaTestRegister)>=in.registerCount ||
         !std::isfinite(in.evaluatedRegisters[stage->alphaTestRegister]))
        return fail(AdmissionCode::UnsupportedMaterial,"Only one constant native alpha-test coverage stage is supported",
                    "Supply its exact authored coverage image and cutoff; no opaque/translucent fallback");
      for(int c=0;c<4;++c) {
        const int reg=stage->color.registers[c];
        if(reg<0 || uint64_t(reg)>=in.registerCount || in.evaluatedRegisters[reg]!=1)
          return fail(AdmissionCode::UnsupportedMaterial,"Scaled native coverage stage is unsupported","Represent the required coverage scale explicitly");
      }
      coverage=stage;continue;
    }
    if (s==selected.normalStage &&
        idStr::Icmp(stage->texture.image->GetName(), "_flat") == 0) {
      ++bumps;
      continue;
    }
    if (ordinary &&
        (s==selected.normalStage || s==selected.specularStage)) {
      auto &chosenMap = s==selected.normalStage ? normal : specular;
      if (chosenMap)
        return fail(AdmissionCode::UnsupportedMaterial,
                    "Duplicate ordinary stage",
                    "Supply exactly one diffuse/bump/specular stage");
      chosenMap = stage;
      continue;
    }
    if (s!=selected.diffuseStage || diffuse)
      return fail(AdmissionCode::UnsupportedMaterial,
                  "Required native lighting stage is unsupported",
                  "Provide one diffuse and one flat-bump stage");
    diffuse = stage;
  }
  if (!diffuse ||
      (ordinary ? ((unsigned(bool(normal))+bumps)>1 || bumps>1 ||
                   (cutout && !coverage)) : bumps != 1))
    return fail(AdmissionCode::UnsupportedMaterial,
                "Supported native stage set is incomplete",
                "Provide complete diffuse and flat-bump stages");
  for (int c = 0; c < 4; ++c) {
    int r = diffuse->color.registers[c];
    if (r < 0 || uint64_t(r) >= in.registerCount ||
        in.evaluatedRegisters[r] < 0 || in.evaluatedRegisters[r] > 1)
      return fail(AdmissionCode::InvalidEvaluation,
                  "Native evaluated color is unsupported",
                  "Provide finite color channels in [0,1]");
  }
  if (in.evaluatedRegisters[diffuse->color.registers[3]] != 1)
    return fail(AdmissionCode::UnsupportedMaterial,
                "Native evaluated opacity is unsupported",
                "Provide the required opaque material behavior");
  if (ordinary) {
    for(int c=0;c<4;++c)if(in.evaluatedRegisters[diffuse->color.registers[c]]!=1)
      return fail(AdmissionCode::UnsupportedMaterial,"Selected packed diffuse stage tint is not delivered by the current bridge",
                  "Connect the prototype's evaluated surface-color route; do not bake or approximate the selected material");
    using U = native_frontend::Image::Usage;
    if(cutout && (in.coverageIdentity!=coverage->texture.image ||
       !imageFacts.Matches(in.coverageIdentity,in.readyCoverage,in.requiredCoverageRevision,U::Coverage,limits)))
      return fail(AdmissionCode::SourceRevisionUnready,"Required native cutout coverage revision is unready",
                  "Preload the separate TD_COVERAGE/green-alpha image; diffuse YCoCg alpha is not opacity");
    if(!cutout && (in.coverageIdentity || in.readyCoverage || in.requiredCoverageRevision.Valid()))
      return fail(AdmissionCode::UnsupportedMaterial,"Unexpected coverage binding on opaque material","Bind only current authored surface inputs");
    auto extraMatches = [&](const idImage *expected,const idImage *identity,
                            const std::shared_ptr<const native_frontend::Image> &image,
                            native_frontend::ImageRevision revision,U usage) {
      return expected ? identity==expected &&
          imageFacts.Matches(identity,image,revision,usage,limits) :
          !identity && !image && !revision.identity && !revision.revision;
    };
    const auto dependencies=NativeSelectedMaterialImages(*e,m,selected,true,limits.allowOrdinaryEmission,false);
    if (in.imageIdentity != diffuse->texture.image ||
        !imageFacts.Matches(in.imageIdentity, in.readyImage,
                            in.requiredImageRevision, U::Diffuse, limits) ||
        !extraMatches(dependencies[1],in.normalIdentity,in.readyNormal,in.requiredNormalRevision,U::Normal) ||
        !extraMatches(dependencies[2],in.specularIdentity,in.readySpecular,in.requiredSpecularRevision,U::Specular))
      return fail(
          AdmissionCode::SourceRevisionUnready,
          "Required ordinary image/revision/sampler is unready or unsupported",
          "Preload all exact current supported native packaged images");
    if(emissionStage<0 && (in.readyEmission || in.emissionIdentity || in.requiredEmissionRevision.Valid()))
      return fail(AdmissionCode::UnsupportedMaterial,"Unexpected emissive binding on a non-emissive material",
                  "Bind only current authored surface inputs");
  } else if (in.readyEmission || in.emissionIdentity || in.requiredEmissionRevision.Valid() || in.readyNormal || in.readySpecular || in.normalIdentity ||
             in.specularIdentity || in.readyCoverage || in.coverageIdentity || in.requiredCoverageRevision.Valid())
    return fail(AdmissionCode::UnsupportedMaterial,
                "Unexpected non-diffuse bindings",
                "Supply the exact supported stage set");
  reuse = !leaf && (in.requiredImageRevision.identity ||
                               in.requiredImageRevision.revision ||
                               bool(in.readySourceRevision));
  if (reuse &&
      (!in.requiredImageRevision.Valid() || !in.readySourceRevision ||
       !(in.readySourceRevision->Source() == in.instance.source) ||
       !(in.readySourceRevision->ImageKey() == in.requiredImageRevision)))
    return fail(AdmissionCode::SourceRevisionUnready,
                "Required immutable geometry/image revision is not ready",
                "Supply the exact requested source and image revision; never "
                "use an older receipt");
  if (reuse &&
      (in.readySourceRevision->GeometryData().vertices.size() != vertices ||
       in.readySourceRevision->GeometryData().indices.size() != indices ||
       in.readyImage.get() != &in.readySourceRevision->ImageData()))
    return fail(AdmissionCode::SourceRevisionUnready,
                "Required source counts or owned image receipt do not match",
                "Publish the complete current immutable revision");
  if (reuse && surfaces > 1) {
    const auto &ranges = in.readySourceRevision->GeometryData().surfaces;
    if (ranges.size() != size_t(surfaces))
      return fail(AdmissionCode::SourceRevisionUnready,
                  "Required complete surface range receipt is unavailable",
                  "Publish all current source ranges");
    uint32_t v = 0, i = 0;
    for (int s = 0; s < surfaces; ++s) {
      const auto tri = NativeSurface(e->hModel,firstSurface + s).Geometry();
      const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();

      const auto &range = ranges[s];
      if (range.ordinal != uint32_t(s) || range.firstVertex != v ||
          range.firstIndex != i ||
          range.vertexCount != uint32_t(triVertexCount) ||
          range.indexCount != uint32_t(triIndexCount))
        return fail(AdmissionCode::SourceRevisionUnready,
                    "Current surface ranges do not match the immutable receipt",
                    "Publish the exact current complete geometry revision");
      v += triVertexCount;
      i += triIndexCount;
    }
  }
  if (leaf && (!in.requiredImageRevision.Valid() || !in.readyImage ||
               !(in.readyImage->revision == in.requiredImageRevision) ||
               in.readySourceRevision ||
               (in.readyGeometryRevision &&
                !(in.readyGeometryRevision->Source() == in.instance.source))))
    return fail(AdmissionCode::SourceRevisionUnready,
                "Exact independent geometry/image revision is unavailable",
                "Bind current native revisions without stale fallback");
  if (!in.readyImage || !(in.imageRoot == root.stamp) ||
      in.imageIdentity != diffuse->texture.image ||
      in.readyImage->program != diffuse->texture.image->GetName())
    return fail(AdmissionCode::MissingImage,
                "Required current ready CPU image product is unavailable",
                "Supply the matching ready native image; this admission call "
                "performs no image load");
  const bool defaultRgba =
      leaf && limits.allowOrdinaryOpaque && !ordinary &&
      diffuse->texture.image->GetDeclaredFilter() == TF_DEFAULT;
  if (!ordinary && !defaultRgba &&
      (diffuse->texture.image->GetDeclaredFilter() != TF_LINEAR ||
       diffuse->texture.image->GetDeclaredRepeat() != TR_REPEAT))
    return fail(AdmissionCode::UnsupportedImage,
                "Native resolved sampler is unsupported",
                "Provide linear-repeat native sampling state");
  const auto &image = *in.readyImage;
  if (defaultRgba) {
    const auto sampler = diffuse->texture.image->EffectiveSamplerDesc(
        float(cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering")));
    if (!image.sampler.repeat || !image.sampler.minLinear ||
        !image.sampler.magLinear || !image.sampler.mipLinear ||
        image.sampler.anisotropy != sampler.maxAnisotropy)
      return fail(AdmissionCode::SourceRevisionUnready,
                  "Current effective default sampler is not ready",
                  "Refresh the required native image sampler receipt");
  }
  if (!ordinary && (image.filter != native_frontend::Filter::Linear ||
                    image.address != native_frontend::Address::Repeat ||
                    diffuse->texture.image->GetUsage() != TD_DIFFUSE ||
                    diffuse->texture.image->IsDefaulted()))
    return fail(AdmissionCode::UnsupportedImage,
                "Required image/sampler/usage is unsupported",
                "Provide matching linear-repeat diffuse CPU image data");
  if (uint64_t(image.width) * image.height > UINT64_MAX / 4)
    return fail(AdmissionCode::ByteOverflow, "Image byte count overflows",
                "Correct image dimensions");
  pixels = uint64_t(image.width) * image.height;
  if (!pixels || pixels > limits.maxImagePixels)
    return fail(
        AdmissionCode::CapacityExceeded, "Image pixel capacity exceeded",
        "Provide the explicit image capacity", pixels, limits.maxImagePixels);
  if (!ordinary && image.rgba.size() != pixels * 4)
    return fail(AdmissionCode::MissingImage,
                "Ready image byte extent is incomplete",
                "Provide all required current RGBA8 image bytes",
                image.rgba.size(), pixels * 4);
  if (!ordinary)
    if (auto *p = activeNativeCaptureProfile) {
      ++p->rgbaImageChecks;
      p->rgbaAlphaPixels += image.rgba.size() / 4;
    }
  for (size_t p = 3; !ordinary && p < image.rgba.size(); p += 4)
    if (image.rgba[p] != 255)
      return fail(AdmissionCode::UnsupportedImage,
                  "Required source alpha behavior is unsupported",
                  "Provide opaque texels or implement required alpha coverage");
  }
  const auto *tracked = dynamic_cast<const idRenderModelStatic *>(e->hModel);
  const bool nativeReceipt = leaf && in.readyGeometryRevision &&
                             in.readyGeometryRevision->HasNativeValidation();
  if (nativeReceipt &&
      (!tracked || !(tracked->CompletedCleanSourceKey() == in.instance.source)))
    return fail(AdmissionCode::SourceRevisionUnready,
                "Native geometry validation revision was invalidated",
                "Complete the required tracked native source before capture");
  for (int surfaceOrdinal = 0; surfaceOrdinal < surfaces; ++surfaceOrdinal) {
    if (nativeReceipt && in.readyGeometryRevision->NativeSurfaceValidated(
                             uint32_t(firstSurface + surfaceOrdinal)))
      continue;
    const auto tri =
        NativeSurface(e->hModel,firstSurface + surfaceOrdinal).Geometry();
    const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();
    const auto *triVertices=tri.Vertices();
    const auto *triIndices=tri.Indices();

    for (int i = 0; i < triIndexCount; ++i)
      if (triIndices[i] >= triVertexCount)
        return fail(AdmissionCode::MissingGeometry,
                    "Native index references unavailable geometry",
                    "Provide the complete valid current index/vertex set");
    for (int i = 0; i < triVertexCount; ++i) {
      const auto &v = triVertices[i];
      if(!CompactNativeVertexFrame(v))
        return fail(AdmissionCode::UnsupportedGeometry,"Native vertex/frame is not representable",
                    "Provide finite geometry within the retained compact range");
      const auto uv=v.GetTexCoord();
      if(skin) {
        unsigned total=0;
        for(int influence=0;influence<4;++influence) {
          total+=v.color2[influence];
          if(v.color2[influence] && v.color[influence]>=e->numJoints)
            return fail(AdmissionCode::InvalidEvaluation,"MD5 bind joint index is outside the current palette","Reject this native source revision");
        }
        if(total!=255)return fail(AdmissionCode::InvalidEvaluation,"MD5 native bind weights do not sum to 255","Reject malformed bind data; do not renormalize");
      }
      if (!CompactNativeVertexUv(uv))
        return fail(
            AdmissionCode::UnsupportedGeometry,
            "Native UV is not representable",
            "Provide finite attributes within the retained compact range");
      if (!CompletedNativeVertexFrame(v))
        return fail(
            AdmissionCode::UnsupportedGeometry,
            "Native completed tangent frame is unsupported",
            "Provide completed normalized consistent native attributes");
    }
  }
  if ((!geometryReuse &&
       (!AddBytes(bytes, vertices, sizeof(native_frontend::Vertex)) ||
        (skin && !AddBytes(bytes, vertices, sizeof(native_frontend::Geometry::SkinInfluence))) ||
        !AddBytes(bytes, indices, 4) ||
        (!leaf && surfaces > 1 &&
         !AddBytes(bytes, surfaces,
                   sizeof(native_frontend::Geometry::SurfaceRange))))) ||
      (!leaf && !reuse &&
       (!AddBytes(bytes, pixels, 4) ||
        !AddBytes(bytes, in.readyImage?in.readyImage->program.size():0, 1))) ||
      !AddBytes(bytes, in.registerCount, 4) ||
      (!leaf && !AddBytes(bytes, 1, sizeof(InstanceSnapshot))) ||
      !AddBytes(bytes, std::strlen(m->GetFileName()), 1) ||
      (ordinary && !AddBytes(bytes, 1, sizeof(native_frontend::OpaqueSurface))) ||
      (sky && !AddBytes(bytes,1,sizeof(NativeSkyStage))))
    return fail(AdmissionCode::ByteOverflow, "Owned payload byte sum overflows",
                "Correct complete-root byte accounting");
  return {};
}
uint64_t GeometryCopyBound(const idRenderModel *model,bool ranges) noexcept {
  if(!image_lease_audit::OwnedTrackingActive())return 0;
  uint64_t vertices=0,indices=0;const auto count=NativeSurfaceCount(model);
  for(int i=0;i<count;++i){const auto surface=NativeSurface(model,i);if(!surface || !surface.Geometry() || surface.Geometry().NumVerts()<0 || surface.Geometry().NumIndexes()<0)return image_lease_audit::UnknownBytes;
    if(!NativeAuditAdd(vertices,uint64_t(surface.Geometry().NumVerts())) || !NativeAuditAdd(indices,uint64_t(surface.Geometry().NumIndexes())))return image_lease_audit::UnknownBytes;}
  return owned_output::Sum({image_lease_audit::PlanVectorBytes<native_frontend::Vertex>(vertices),image_lease_audit::PlanVectorBytes<uint32_t>(indices),
    NativeMd5Model(model)?image_lease_audit::PlanVectorBytes<native_frontend::Geometry::SkinInfluence>(vertices):0,
    ranges || count>1?image_lease_audit::PlanVectorBytes<native_frontend::Geometry::SurfaceRange>(uint64_t(count)):0});
}
uint64_t ProductInitialBound(const ResolvedNativeEntity &in) noexcept {
  if(!image_lease_audit::OwnedTrackingActive())return 0;
  if(in.completedEmptyStaticArea)return 0;
  if(in.surfaceBindingCount){uint64_t ordinary=0;for(uint64_t s=0;s<in.surfaceBindingCount;++s)if(in.surfaceBindings[s].readyImage && in.surfaceBindings[s].readyImage->encoding==native_frontend::Image::Encoding::YCoCg)++ordinary;
    return owned_output::Sum({image_lease_audit::PlanVectorBytes<native_frontend::SurfaceMaterial>(in.surfaceBindingCount),image_lease_audit::PlanVectorBytes<native_frontend::OpaqueSurface>(ordinary)});}
  return in.readySourceRevision?0:owned_output::Sum({GeometryCopyBound(in.entity->hModel,false),in.readyImage?owned_output::Image(*in.readyImage):image_lease_audit::UnknownBytes});
}
void CopyGeometry(const idRenderModel *model,
                  native_frontend::Geometry &geometry,
                  OwnedNativeRoot::CopyCosts &copies,
                  bool explicitRanges = false,
                  const std::vector<native_frontend::SurfaceMaterial> *selection = nullptr,
                  int onlySurface = -1) {
  uint32_t totalVertices = 0, totalIndices = 0;
  const int firstSurface = onlySurface < 0 ? 0 : onlySurface;
  const int surfaceCount = onlySurface < 0 ? NativeSurfaceCount(model) : 1;
  const int endSurface = firstSurface + surfaceCount;
  for (int ordinal = firstSurface; ordinal < endSurface; ++ordinal) {
    if(selection && (*selection)[ordinal].diagnosticOmitted)continue;
    const auto tri = NativeSurface(model,ordinal).Geometry();
    const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();

    totalVertices += triVertexCount;
    totalIndices += triIndexCount;
  }
  geometry.vertices.reserve(totalVertices);
  geometry.skinJointCount=NativeMd5Model(model)?uint32_t(model->NumJoints()):0;
  if(geometry.skinJointCount) {
    geometry.skinInfluences.reserve(totalVertices);
    ++copies.geometryPayloadAllocations;
    copies.geometryBytes+=uint64_t(totalVertices)*sizeof(native_frontend::Geometry::SkinInfluence);
  }
  geometry.indices.reserve(totalIndices);
  if (surfaceCount > 1 || explicitRanges) {
    geometry.surfaces.reserve(surfaceCount);
    copies.geometryPayloadAllocations += 1;
    copies.geometryBytes += uint64_t(surfaceCount) *
                            sizeof(native_frontend::Geometry::SurfaceRange);
  }
  for (int ordinal = firstSurface; ordinal < endSurface; ++ordinal) {
    if(selection && (*selection)[ordinal].diagnosticOmitted) {
      geometry.surfaces.push_back({uint32_t(ordinal),uint32_t(geometry.vertices.size()),0,
                                  uint32_t(geometry.indices.size()),0});
      continue;
    }
    const auto tri = NativeSurface(model,ordinal).Geometry();
    const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();
    const auto *triVertices=tri.Vertices();
    const auto *triIndices=tri.Indices();

    const auto firstVertex = uint32_t(geometry.vertices.size());
    const auto firstIndex = uint32_t(geometry.indices.size());
    if (surfaceCount > 1 || explicitRanges)
      geometry.surfaces.push_back({uint32_t(ordinal), firstVertex,
                                   uint32_t(triVertexCount), firstIndex,
                                   uint32_t(triIndexCount)});
    for (int v = 0; v < triVertexCount; ++v) {
      const auto &native = triVertices[v];
      native_frontend::Vertex copy{};
      auto vec = [](float *dst, idVec3 src) {
        for (int c = 0; c < 3; ++c)
          dst[c] = src[c];
      };
      vec(copy.position, native.xyz);
      vec(copy.normal, native.GetNormal());
      vec(copy.tangent, native.GetTangent());
      vec(copy.bitangent, native.GetBiTangent());
      const auto uv = native.GetTexCoord();
      copy.uv[0] = uv.x;
      copy.uv[1] = uv.y;
      copy.sign = native.GetBiTangentSign();
      geometry.vertices.push_back(copy);
      if(geometry.skinJointCount) {
        native_frontend::Geometry::SkinInfluence influence{};
        for(int k=0;k<4;++k) {
          influence.joints[k]=native.color[k];
          influence.weights[k]=native.color2[k]/255.f;
        }
        geometry.skinInfluences.push_back(influence);
      }
    }
    for (int j = 0; j < triIndexCount; ++j)
      geometry.indices.push_back(firstVertex + triIndices[j]);
  }
  copies.geometryBytes +=
      uint64_t(totalVertices) * sizeof(native_frontend::Vertex) +
      uint64_t(totalIndices) * 4;
  copies.geometryPayloadAllocations += 2;
}
AdmissionError ValidateSurfaceBindings(const ResolvedNativeRoot &root,
                                       const ResolvedNativeEntity &in,
                                       const NativeAdmissionLimits &limits,
                                       uint64_t &bytes,
                                       PackedImageFacts &imageFacts, const NativeRetainedValueDraft *draft) {
  auto fail = [&](AdmissionCode c, const char *reason) {
    return AdmissionError{
        c,
        root.stamp,
        in.instance.handle,
        in.surfaceBindingCount,
        limits.maxSurfaceBindings,
        reason,
        "Supply every current native surface, material and image"};
  };
  if (!in.entity || !in.entity->hModel || (!draft && !in.surfaceBindings) ||
      in.surfaceBindingCount != uint64_t(NativeSurfaceCount(in.entity->hModel)) ||
      !in.surfaceBindingCount)
    return fail(AdmissionCode::IncompleteScene,
                "Per-surface binding set is incomplete");
  const auto *tracked =
      dynamic_cast<const idRenderModelStatic *>(in.entity->hModel);
  const bool nativeReceipt = in.readyGeometryRevision &&
                             in.readyGeometryRevision->HasNativeValidation();
  if (nativeReceipt &&
      (!tracked || !(tracked->CompletedCleanSourceKey() == in.instance.source) ||
       (in.readyGeometryRevision->HasFileBinaryProducer() &&
        !(tracked->CleanOwnedFileBindingKey()==in.instance.source))))
    return fail(AdmissionCode::SourceRevisionUnready,
                "Native geometry validation revision was invalidated");
  uint64_t vertices = 0, indices = 0;
  NativeEntityValidation entityValidation;
  for (uint64_t ordinal = 0; ordinal < in.surfaceBindingCount; ++ordinal) {
    const auto native = NativeSurface(in.entity->hModel,int(ordinal));
    const auto nativeGeometry=native.Geometry();
    const int nativeVertexCount=nativeGeometry.NumVerts(),nativeIndexCount=nativeGeometry.NumIndexes();
    const auto *nativeVertices=nativeGeometry.Vertices();const auto *nativeIndices=nativeGeometry.Indices();
    auto validate = [&](const auto &leaf) -> AdmissionError {
      // Native importers can retain a zero-length non-drawing surface. Only an
      // explicitly omitted diagnostic surface may carry this exact empty range.
      const bool emptyOmitted =
          root.completeDiagnosticSelection && leaf.diagnosticSurfaceOmitted &&
          native && nativeGeometry && nativeVertexCount == 0 &&
          nativeIndexCount == 0 && !nativeVertices &&
          !nativeIndices;
      if (!native || !nativeGeometry || !nativeVertices ||
          !nativeIndices || nativeVertexCount <= 0 ||
          nativeIndexCount <= 0 || nativeIndexCount % 3) {
        if (!emptyOmitted)
          return fail(AdmissionCode::MissingGeometry,
                      "A required native surface is incomplete");
      }
      vertices += uint64_t(nativeVertexCount);
      indices += uint64_t(nativeIndexCount);
      if (vertices > UINT32_MAX || indices > UINT32_MAX)
        return fail(AdmissionCode::ByteOverflow,
                    "Aggregate geometry offsets overflow");
      if (vertices > limits.maxVertices || indices > limits.maxIndices)
        return fail(AdmissionCode::CapacityExceeded,
                    "Aggregate model geometry exceeds capacity");
      constexpr bool denseLeaf = std::is_same_v<std::decay_t<decltype(leaf)>, ResolvedNativeEntity>;
      if constexpr (denseLeaf) {
      if (!(leaf.instance.handle == in.instance.handle) ||
          !(leaf.instance.source == in.instance.source) ||
          leaf.entity != in.entity || leaf.surfaceBindings ||
          leaf.surfaceBindingCount ||
          leaf.readyGeometryRevision != in.readyGeometryRevision || leaf.skinPose != in.skinPose)
        return fail(
            AdmissionCode::InvalidIdentity,
            "Surface binding does not belong to this current entity/source");
      }
      // A compact leaf refers to the parent directly. Still refuse a NaN at
      // the first ordinal, where the original copied-transform check fails.
      if (denseLeaf || ordinal == 0) {
      const float *parentRows[] = {in.instance.transform.row0,
                                   in.instance.transform.row1,
                                   in.instance.transform.row2};
      const float *leafRows[] = {leaf.instance.transform.row0,
                                 leaf.instance.transform.row1,
                                 leaf.instance.transform.row2};
      for (unsigned row = 0; row < 3; ++row)
        if (!std::equal(parentRows[row], parentRows[row] + 4, leafRows[row]))
          return fail(AdmissionCode::InvalidIdentity,
                      "Surface transform does not match its frozen parent");
      }
      if (leaf.diagnosticSurfaceOmitted) {
        if (!root.completeDiagnosticSelection || leaf.surface != native ||
            !(leaf.evaluationRoot == root.stamp) ||
            leaf.evaluationTimeMilliseconds != (in.entity->timeGroup ? root.alternateViewTimeMilliseconds : root.viewTimeMilliseconds) ||
            (in.entity->timeGroup && !root.alternateViewTimeValid) ||
            leaf.evaluatedRegisters || leaf.registerCount || leaf.readyImage ||
            leaf.imageIdentity || leaf.readyNormal || leaf.readySpecular || leaf.readyCoverage || leaf.coverageIdentity || leaf.requiredCoverageRevision.Valid() || leaf.readyEmission || leaf.emissionIdentity || leaf.requiredEmissionRevision.Valid() || leaf.readySky || leaf.skyIdentity ||
            leaf.requiredImageRevision.Valid())
          return fail(AdmissionCode::UnsupportedMaterial,
                      "Surface omission requires explicit diagnostic selection "
                      "without render payload");
        for (int i = 0;
             !(nativeReceipt && in.readyGeometryRevision->NativeIndicesValidated(
                                    uint32_t(ordinal))) &&
             i < nativeIndexCount;
             ++i)
          if (nativeIndices[i] >= nativeVertexCount)
            return fail(AdmissionCode::MissingGeometry,
                        "Omitted surface still requires valid owned geometry");
        if (!in.readyGeometryRevision &&
            (!AddBytes(bytes, uint64_t(nativeVertexCount),
                       sizeof(native_frontend::Vertex)) ||
             (in.skinPose && !AddBytes(bytes,uint64_t(nativeVertexCount),sizeof(native_frontend::Geometry::SkinInfluence))) ||
             !AddBytes(bytes, uint64_t(nativeIndexCount), 4)))
          return fail(AdmissionCode::ByteOverflow,
                      "Diagnostic geometry extent overflows");
        return {};
      }
      return ValidateEntity(root, leaf, limits, bytes, imageFacts, int(ordinal), &entityValidation);
    };
    auto status = draft ? validate(RetainedOperands(in,*draft,root.stamp,ordinal)) : validate(in.surfaceBindings[ordinal]);
    if (status)
      return status;
  }
  if (in.readyGeometryRevision) {
    const auto &geometry = in.readyGeometryRevision->Data();
    if(geometry.skinJointCount!=(in.skinPose?in.skinPose->jointCount:0) ||
       (in.skinPose && geometry.skinInfluences.size()!=geometry.vertices.size()))
      return fail(AdmissionCode::SourceRevisionUnready,"MD5 bind source category/count differs from current pose");
    if (!(in.readyGeometryRevision->Source() == in.instance.source) ||
        geometry.vertices.size() != vertices ||
        geometry.indices.size() != indices ||
        geometry.surfaces.size() != in.surfaceBindingCount)
      return fail(AdmissionCode::SourceRevisionUnready,
                  "Exact complete geometry revision is unavailable");
    uint32_t v = 0, i = 0;
    for (uint32_t ordinal = 0; ordinal < geometry.surfaces.size(); ++ordinal) {
      const auto &range = geometry.surfaces[ordinal];
      const auto tri = NativeSurface(in.entity->hModel,ordinal).Geometry();
      const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();

      if (range.ordinal != ordinal || range.firstVertex != v ||
          range.firstIndex != i ||
          range.vertexCount != uint32_t(triVertexCount) ||
          range.indexCount != uint32_t(triIndexCount))
        return fail(AdmissionCode::SourceRevisionUnready,
                    "Complete geometry range receipt mismatches current model");
      v += triVertexCount;
      i += triIndexCount;
    }
  } else if (!AddBytes(bytes, in.surfaceBindingCount,
                       sizeof(native_frontend::Geometry::SurfaceRange) + 1))
    return fail(AdmissionCode::ByteOverflow, "Geometry range extent overflows");
  if ((in.skinPose && (!AddBytes(bytes,in.skinPose->joints.size(),sizeof(gpu::Affine)) || !AddBytes(bytes,1,sizeof(native_frontend::SkinPose)))) ||
      !AddBytes(bytes, 1, sizeof(InstanceSnapshot)) ||
      !AddBytes(bytes, in.surfaceBindingCount,
                sizeof(native_frontend::SurfaceMaterial)))
    return fail(AdmissionCode::ByteOverflow,
                "Surface binding payload extent overflows");
  return {};
}
template<class Surface>
bool StaticWorldAnchor(const Surface &in, const idMaterial *m) {
  if (!in.entity->hModel->IsStaticWorldModel() || !m->ConstantRegisters() ||
      m->Deform() != DFRM_NONE || m->HasSubview())
    return false;
  for (int i = 0; i < m->GetNumStages(); ++i) {
    const auto *s = m->GetStage(i);
    if (s->newStage || s->texture.cinematic ||
        s->texture.dynamic != DI_STATIC || s->texture.dynamicFrameCount > 0 ||
        s->texture.texgen == TG_SCREEN || s->texture.texgen == TG_SCREEN2 ||
        s->vertexColor != SVC_IGNORE)
      return false;
  }
  return true;
}
// Scoped to one uninterrupted admission. A native pointer is only a search
// key, never source identity or a freshness certificate. Every reuse compares
// the complete current evaluated bytes; dynamic values are always copied.
class MaterialPayloadCopies {
  std::map<const idMaterial*,native_frontend::MaterialRegisters,std::less<const idMaterial*>> copies_;
  std::map<std::string_view,native_frontend::MaterialDeclaration> declarations_;
public:
  static uint64_t AuditScratchBytes(uint64_t count) noexcept {
    return owned_output::Sum({container_audit::Tree<decltype(copies_)>(count),
      container_audit::Tree<decltype(declarations_)>(count)});
  }
  native_frontend::MaterialDeclaration Declaration(const char *name,OwnedNativeRoot::CopyCosts &cost) {
    const std::string_view key(name);if(key.empty())return {};
    const auto found=declarations_.find(key);
    if(found!=declarations_.end())return found->second;
    auto value=image_lease_audit::OwnedTrackingActive()?
      native_frontend::MaterialDeclaration::FromOwned(image_lease_audit::MakeSharedOwned<const std::string>(image_lease_audit::PlanStringBytes(key.size()),name,key.size())):
      native_frontend::MaterialDeclaration::Copy(name,key.size());
    if(auto *audit=activeNativeAllocationAudit)audit->Record(NativeAllocationSite::DeclarationConstructed,0,key.size(),
      value.Value().capacity(),NativeSharedRequestBytes<const std::string>());
    declarations_.emplace(key,value);cost.materialBytes+=key.size();++cost.materialDeclarationAllocations;return value;
  }
  template<class Surface>
  native_frontend::MaterialRegisters Copy(const Surface &in,OwnedNativeRoot::CopyCosts &cost) {
    const auto *constant=in.effectiveMaterial->ConstantRegisters();
    const auto bytes=size_t(in.registerCount)*sizeof(float);
    const bool exactConstant=constant && (constant==in.evaluatedRegisters ||
        !std::memcmp(constant,in.evaluatedRegisters,bytes));
    if(exactConstant) {
      const auto found=copies_.find(in.effectiveMaterial);
      if(found!=copies_.end() && found->second.size()==in.registerCount &&
          !std::memcmp(static_cast<const native_frontend::MaterialRegisters&>(found->second).data(),in.evaluatedRegisters,bytes)) {
        ++cost.materialPayloadReuses;return found->second;
      }
    }
    auto values=image_lease_audit::OwnedTrackingActive() && in.registerCount?
      native_frontend::MaterialRegisters::FromOwned(image_lease_audit::MakeSharedOwned<const std::vector<float>>(image_lease_audit::PlanVectorBytes<float>(in.registerCount),in.evaluatedRegisters,in.evaluatedRegisters+in.registerCount)):
      native_frontend::MaterialRegisters::FrozenCopy(in.evaluatedRegisters,size_t(in.registerCount));
    if(auto *audit=activeNativeAllocationAudit)audit->Record(NativeAllocationSite::RegistersConstructed,in.evaluationRoot.root,
      in.registerCount*sizeof(float),values.capacity()*sizeof(float),in.registerCount?NativeSharedRequestBytes<const std::vector<float>>():0);
    cost.materialBytes+=bytes;++cost.materialPayloadAllocations;
    if(exactConstant)copies_.insert_or_assign(in.effectiveMaterial,values);
    return values;
  }
};
template<class Surface>
void CopyMaterial(const Surface &in,
                  native_frontend::Material &material,
                  OwnedNativeRoot::CopyCosts &copies,MaterialPayloadCopies &registers,
                  const PrototypeMaterialSelection &selected,const NativeSurfaceValueOwners *current=nullptr) {
  const auto *m = in.effectiveMaterial;
  material.declaration = current?current->declaration:registers.Declaration(m->GetFileName(),copies);
  const int editorIndex = m->Index();
  if (DeclManagerOwnsMaterialAtIndex(m, editorIndex))
    material.editorMaterialKey = gpu::MaterialEditorKey(editorIndex);
  material.stages = m->GetNumStages();
  material.selectedStages = NativeMaterialStageCount(*in.entity,m,&selected);
  material.staticWorldAnchor = StaticWorldAnchor(in, m);
  material.sky=NativeSkyStageIndex(m)>=0;
  if(material.sky)material.staticWorldAnchor=false;
  material.registers=current?current->registers:registers.Copy(in,copies);
  if(material.sky) {
    material.diffuseStage=uint32_t(NativeSkyStageIndex(m));
    const auto &s=*m->GetStage(int(material.diffuseStage));material.conditionRegister=s.conditionRegister;
    for(unsigned c=0;c<4;++c)material.colorRegisters[c]=s.color.registers[c];return;
  }
  const int stage=selected.diffuseStage;
    if (stage>=0) {
      material.diffuseStage = stage;
      material.conditionRegister = m->GetStage(stage)->conditionRegister;
      for (int c = 0; c < 4; ++c)
        material.colorRegisters[c] = m->GetStage(stage)->color.registers[c];
    }
}
} // namespace
struct NativeMaterialValueCapture::Impl {
  PackedImageFacts imageFacts;
  MaterialPayloadCopies registerCopies;
  uint64_t ownerCapacity,surfaceCapacity,validated=0,validatedSurfaces=0,nextCopy=0,ownerCount=0;
  const ResolvedNativeEntity *ownerBase=nullptr;
  RootStamp stamp;
  bool pinned=false,poisoned=false;
  Impl(uint64_t owners,uint64_t surfaces):imageFacts(size_t(surfaces*5),size_t(owners+surfaces)),
      ownerCapacity(owners),surfaceCapacity(surfaces) {}
};
uint64_t NativeMaterialValueCapture::RequiredScratchBytes(uint64_t owners,uint64_t surfaces) noexcept {
  // Freeze the original one-unique_ptr shell contribution. Optional observer
  // receipts must not enlarge the existing admission/scratch charge.
  struct LegacyShell {std::unique_ptr<Impl> impl;};
  uint64_t bytes=sizeof(LegacyShell)+sizeof(Impl);
  if(owners>SIZE_MAX || surfaces>SIZE_MAX/640 || owners>SIZE_MAX-surfaces ||
      !AddBytes(bytes,owners,768) || !AddBytes(bytes,surfaces,768+5*128))return 0;
  return bytes;
}
uint64_t NativeMaterialCaptureSelections::AuditScratchBytes(uint64_t count) noexcept {
  return owned_output::Sum({container_audit::Hash<decltype(values_)>(count),
    container_audit::Hash<decltype(diagnostics_)>(count)});
}
uint64_t NativeMaterialValueCapture::AuditScratchBytes(uint64_t owners,uint64_t surfaces) noexcept {
  if(!owners && !surfaces)return 0;
  if(owners>UINT64_MAX-surfaces || surfaces>UINT64_MAX/5)return image_lease_audit::UnknownBytes;
  const auto count=owners+surfaces;
  return owned_output::Sum({container_audit::NativeRequest(sizeof(Impl)),
    PackedImageFacts::AuditScratchBytes(surfaces*5,count),MaterialPayloadCopies::AuditScratchBytes(count)});
}
NativeMaterialValueCapture::NativeMaterialValueCapture(uint64_t owners,uint64_t surfaces) {
  // Empty reference roots had no cache-node allocation or scratch allowance.
  if(!owners && !surfaces)return;
  if(!RequiredScratchBytes(owners,surfaces))throw std::bad_alloc();
  scratchAudit_=image_lease_audit::ReserveOwnedBody(image_lease_audit::OwnedTrackingActive()?AuditScratchBytes(owners,surfaces):0);
  impl_.reset(new Impl(owners,surfaces));
}
NativeMaterialValueCapture::~NativeMaterialValueCapture()=default;
AdmissionError NativeMaterialValueCapture::PreflightTables(RootStamp stamp,InstanceHandle handle,
    const idMaterial *material,const NativeAdmissionLimits &limits) {
  if(!limits.maxNativeTableSamples)return {};
  if(!limits.ValidNativeTableCapacity())
    return {AdmissionCode::CapacityUnconfigured,stamp,handle,limits.maxNativeTableSamples,uint64_t(INT_MAX),
      "Native table capacity must be zero or between two and INT_MAX stored samples","Configure the native table capacity before capture"};
  if(!material || DeclManagerMaterialIndex(material)<0)
    return {AdmissionCode::InvalidIdentity,stamp,handle,0,0,"Current checked material is outside its native declaration manager","Supply the current native material owner"};
  // Native cached constants bypass current table lookup even after table-only
  // reload. Readiness checks must not invent a constant-cache refresh.
  if(material->ConstantRegisters())return {};
  if(!material->CleanTablesReady(limits.maxNativeTableSamples)) {
    const auto detail=material->ExplainCleanTablesFailure(limits.maxNativeTableSamples);
    AdmissionError error{AdmissionCode::SourceRevisionUnready,stamp,handle,
      detail.sampleCountKnown?detail.storedSamples:0,limits.maxNativeTableSamples,
      "Current native TABLE input rejected",
      "Resolve the diagnosed current input within the configured sample bound"};
    char context[768];
    std::snprintf(context,sizeof(context),
      "table_status=%s sample_count_known=%u stored_samples=%llu sample_limit=%llu table_index=%d table_state=%d op=%d material='%.160s' table='%.160s'",
      detail.reason?detail.reason:"unclassified_readiness_failure",unsigned(detail.sampleCountKnown),
      static_cast<unsigned long long>(detail.storedSamples),static_cast<unsigned long long>(limits.maxNativeTableSamples),
      detail.tableIndex,detail.tableState,detail.operation,material->GetName(),detail.tableName?detail.tableName:"<unavailable>");
    error.context=std::make_shared<const std::string>(context);
    return error;
  }
  return {};
}
namespace {
template<class Surface>
void EvaluateNativeRegisters(RootStamp stamp,const renderView_s &view,
    uint32_t slot,uint32_t ordinal,const NativeAdmissionLimits &limits,const renderEntity_s &e,
    const idMaterial *m,Surface &leaf,std::vector<float> &scratch) {
  leaf.checkedEvaluationStatus=uint8_t(CleanMaterialEvalStatus::Complete);
  if(const float *constant=m->ConstantRegisters()) {
    leaf.evaluatedRegisters=constant;leaf.registerCount=m->GetNumRegisters();
    if(auto *p=activeNativeCaptureProfile)++p->constantMaterialBorrows;
  } else {
    scratch.resize(m->GetNumRegisters());
    if(auto *p=activeNativeCaptureProfile) {
      p->registerScratchAllocations+=!scratch.empty();p->registerScratchBytes+=scratch.size()*sizeof(float);
      ++p->materialEvaluations;p->materialEvaluatedRegisterWords+=scratch.size();
    }
    if(activeNativeMaterialRegisterWords)*activeNativeMaterialRegisterWords+=scratch.size();
    if(limits.maxNativeTableSamples)
      leaf.checkedEvaluationStatus=uint8_t(m->CleanEvaluateRegisters(scratch.data(),e.shaderParms,view.shaderParms,
          view.time[e.timeGroup]*.001f,nullptr,limits.maxNativeTableSamples));
    else m->EvaluateRegisters(scratch.data(),e.shaderParms,view.shaderParms,view.time[e.timeGroup]*.001f,nullptr);
    leaf.evaluatedRegisters=scratch.data();leaf.registerCount=scratch.size();
  }
  if constexpr (std::is_same_v<Surface, ResolvedNativeEntity>) leaf.evaluationRoot=stamp;leaf.evaluationTimeMilliseconds=view.time[e.timeGroup];
  if(auto *observer=activeNativeBoundaryObserver)
    observer->Record(BoundaryEventKind::SurfaceRegisters,int(slot),int(ordinal),view.time[e.timeGroup],
        m->ConstantRegisters()==nullptr,leaf.evaluatedRegisters,leaf.registerCount);
}
} // namespace
void NativeMaterialValueCapture::Evaluate(RootStamp stamp,const renderView_s &view,
    uint32_t slot,uint32_t ordinal,const NativeAdmissionLimits &limits,ResolvedNativeEntity &leaf,std::vector<float> &scratch) {
  EvaluateNativeRegisters(stamp,view,slot,ordinal,limits,*leaf.entity,leaf.effectiveMaterial,leaf,scratch);
}
void NativeMaterialValueCapture::Evaluate(RootStamp stamp,const renderView_s &view,
    uint32_t slot,uint32_t ordinal,const NativeAdmissionLimits &limits,const renderEntity_s &owner,
    NativeRetainedValueLeaf &leaf,std::vector<float> &scratch) {
  EvaluateNativeRegisters(stamp,view,slot,ordinal,limits,owner,leaf.material,leaf,scratch);
}
AdmissionError NativeMaterialValueCapture::Validate(const ResolvedNativeRoot &root,const ResolvedNativeEntity &in,
    const NativeAdmissionLimits &limits,uint64_t &bytes,const NativeRetainedValueDraft *draft) {
  if(auto *p=activeNativeCaptureProfile)++p->materialValidationCalls;
  if(activeNativeMaterialValidationCalls)++*activeNativeMaterialValidationCalls;
  if(!impl_)return {AdmissionCode::InvalidIdentity,root.stamp,in.instance.handle,0,0,
      "Empty material session has no owner rows","Use the complete bounded synchronous draft"};
  auto reject=[&](AdmissionCode code,const char *why) {
    impl_->poisoned=true;
    return AdmissionError{code,root.stamp,in.instance.handle,in.surfaceBindingCount,impl_->surfaceCapacity,
      why,"Use one stable bounded native draft for the complete synchronous material session"};
  };
  if(impl_->poisoned)return reject(AdmissionCode::InvalidIdentity,"Current material session was rejected");
  if(!impl_->pinned) {
    impl_->stamp=root.stamp;impl_->ownerBase=root.entities;impl_->ownerCount=root.entityCount;impl_->pinned=true;
    // Select the original four/five-role cache bound before the first insertion.
    impl_->imageFacts.ClampImageLimit(size_t(impl_->surfaceCapacity*(limits.allowOrdinaryEmission?5:4)));
  } else if(!(root.stamp==impl_->stamp) || root.entities!=impl_->ownerBase || root.entityCount!=impl_->ownerCount)
    return reject(AdmissionCode::StaleCurrentRoot,"Current material session cannot change its pinned root/draft");
  if(!impl_->ownerBase || impl_->ownerCount>impl_->ownerCapacity || impl_->validated>=impl_->ownerCount ||
     in.surfaceBindingCount>impl_->surfaceCapacity-impl_->validatedSurfaces)
    return reject(AdmissionCode::CapacityExceeded,"Current material session capacity exceeded");
  if(&in!=impl_->ownerBase+impl_->validated)
    return reject(AdmissionCode::InvalidIdentity,"Current material validation is outside its next exact owner row");
  AdmissionError status;
  try {
    status=in.surfaceBindingCount?ValidateSurfaceBindings(root,in,limits,bytes,impl_->imageFacts,draft):
        ValidateEntity(root,in,limits,bytes,impl_->imageFacts);
  } catch(...) {impl_->poisoned=true;throw;}
  if(status){impl_->poisoned=true;return status;}
  // Only successful validation extends the prefix authorized for copying.
  ++impl_->validated;impl_->validatedSurfaces+=in.surfaceBindingCount;
  return {};
}
bool FileBinaryGeometryEnabled() noexcept {
  return r_cleanFileMeshSnapshotMiB127.GetInteger()>0 && !image_lease_audit::OwnedTrackingActive();
}

static AdmissionError FreezeCompiledGeometry(const idRenderModel *model,RootStamp stamp,
    native_frontend::Products &product,uint64_t &bytes,uint64_t limit,bool area,bool selectedOnly=false) {
  auto fail=[&](AdmissionCode code,const char *reason) {
    return AdmissionError{code,stamp,product.instance.handle,bytes,limit,reason,"Complete the compiled area publication"};
  };
  if(!model || typeid(*model)!=typeid(idRenderModelStatic) ||
     model->IsStaticWorldModel()!=area)
    return fail(AdmissionCode::UnsupportedGeometry,"Compiled model is not the registered exact static source");
  const auto count=NativeSurfaceCount(model);
  if(count<=0)return fail(AdmissionCode::MissingGeometry,"Compiled area has no native geometry");
  const auto *selection=selectedOnly?&product.surfaceMaterials:nullptr;
  if(selection && selection->size()!=size_t(count))
    return fail(AdmissionCode::IncompleteScene,"Compiled prop selection lost an original ordinal");
  uint64_t vertices=0,indices=0;
  for(int i=0;i<count;++i) {
    if(selection && (*selection)[i].diagnosticOmitted)continue;
    const auto tri=NativeSurface(model,i).Geometry();
    if(!tri || !tri.Vertices() || !tri.Indices() || tri.NumVerts()<=0 ||
        tri.NumIndexes()<=0 || tri.NumIndexes()%3)
      return fail(AdmissionCode::UnsupportedGeometry,"Incomplete compiled area triangles");
    vertices+=uint64_t(tri.NumVerts());
    indices+=uint64_t(tri.NumIndexes());
    if(vertices>UINT32_MAX || indices>UINT32_MAX)
      return fail(AdmissionCode::ByteOverflow,"Compiled area triangles exceed ordinal space");
    for(int j=0;j<tri.NumIndexes();++j)
      if(uint64_t(tri.Indices()[j])>=uint64_t(tri.NumVerts()))
        return fail(AdmissionCode::UnsupportedGeometry,"Compiled area index escapes its native surface");
  }
  const auto additional=owned_output::Sum({
      owned_output::VectorRequest<native_frontend::Vertex>(vertices),
      owned_output::VectorRequest<uint32_t>(indices),
      owned_output::VectorRequest<native_frontend::Geometry::SurfaceRange>(uint64_t(count)),
      sizeof(native_frontend::GeometryRevision)+256});
  if(bytes>limit || additional>limit-bytes)
    return fail(AdmissionCode::CapacityExceeded,"Compiled area immutable geometry exceeds capacity");
  bytes+=additional;
  OwnedNativeRoot::CopyCosts copies;
  native_frontend::Geometry geometry;
  CopyGeometry(model,geometry,copies,true,selection);
  product.geometryRevision=native_frontend::GeometryRevision::FromOwned(product.instance.source,std::move(geometry));
  return product.geometryRevision ? AdmissionError{} :
      fail(AdmissionCode::AllocationExhausted,"Cannot own compiled area geometry");
}

AdmissionError FreezeCompiledActorGeometry(const idRenderModel *model,int ordinal,RootStamp stamp,
    native_frontend::Products &product,uint64_t &bytes,uint64_t limit) {
  const auto fail=[&](AdmissionCode code,const char *reason) {
    return AdmissionError{code,stamp,product.instance.handle,bytes,limit,reason,
        "Register one complete private native bind surface"};
  };
  if(!NativeMd5Model(model) || ordinal<0 || ordinal>=NativeSurfaceCount(model) ||
     !static_cast<const idRenderModelMD5*>(model)->HasPrivateCleanBind(product.instance.source))
    return fail(AdmissionCode::UnsupportedGeometry,"Compiled actor needs a private selected MD5 bind surface");
  const auto tri=NativeSurface(model,ordinal).Geometry();
  if(!tri || !tri.Vertices() || !tri.Indices() || tri.NumVerts()<=0 ||
     tri.NumIndexes()<=0 || tri.NumIndexes()%3)
    return fail(AdmissionCode::UnsupportedGeometry,"Incomplete compiled actor bind surface");
  for(int i=0;i<tri.NumIndexes();++i)
    if(uint32_t(tri.Indices()[i])>=uint32_t(tri.NumVerts()))
      return fail(AdmissionCode::UnsupportedGeometry,"Compiled actor local index escapes the bind surface");
  const auto request=owned_output::Sum({
      owned_output::VectorRequest<native_frontend::Vertex>(tri.NumVerts()),
      owned_output::VectorRequest<native_frontend::Geometry::SkinInfluence>(tri.NumVerts()),
      owned_output::VectorRequest<uint32_t>(tri.NumIndexes()),
      sizeof(native_frontend::Geometry::SurfaceRange)+sizeof(native_frontend::GeometryRevision)+256});
  if(bytes>limit || request>limit-bytes)
    return fail(AdmissionCode::CapacityExceeded,"Compiled actor bind payload exceeds capacity");
  bytes+=request;
  OwnedNativeRoot::CopyCosts copies;
  native_frontend::Geometry geometry;
  CopyGeometry(model,geometry,copies,true,nullptr,ordinal);
  product.geometryRevision=native_frontend::GeometryRevision::FromOwned(product.instance.source,std::move(geometry));
  return product.geometryRevision?AdmissionError{}:
      fail(AdmissionCode::AllocationExhausted,"Cannot own compiled actor bind geometry");
}

AdmissionError FreezeCompiledViewmodelGeometry(const idRenderModel *model,RootStamp stamp,
    native_frontend::Products &product,uint64_t &bytes,uint64_t limit) {
  const auto fail=[&](AdmissionCode code,const char *reason) {
    return AdmissionError{code,stamp,product.instance.handle,bytes,limit,reason,
        "Register complete private visible MD5 bind ranges"};
  };
  const int count=NativeSurfaceCount(model);
  if(!NativeMd5Model(model) || count<=0 ||
     product.surfaceMaterials.size()!=size_t(count) ||
     !static_cast<const idRenderModelMD5*>(model)->HasPrivateCleanBind(product.instance.source))
    return fail(AdmissionCode::UnsupportedGeometry,"Compiled viewmodel needs private authored ranges");
  uint64_t vertices=0,indices=0;
  for(int ordinal=0;ordinal<count;++ordinal) {
    if(product.surfaceMaterials[ordinal].diagnosticOmitted)continue;
    const auto tri=NativeSurface(model,ordinal).Geometry();
    if(!tri || !tri.Vertices() || !tri.Indices() || tri.NumVerts()<=0 ||
       tri.NumIndexes()<=0 || tri.NumIndexes()%3)
      return fail(AdmissionCode::UnsupportedGeometry,"Incomplete compiled viewmodel bind surface");
    for(int i=0;i<tri.NumIndexes();++i)
      if(uint32_t(tri.Indices()[i])>=uint32_t(tri.NumVerts()))
        return fail(AdmissionCode::UnsupportedGeometry,"Compiled viewmodel local index escapes bind range");
    vertices+=tri.NumVerts();indices+=tri.NumIndexes();
  }
  const auto request=owned_output::Sum({
      owned_output::VectorRequest<native_frontend::Vertex>(vertices),
      owned_output::VectorRequest<native_frontend::Geometry::SkinInfluence>(vertices),
      owned_output::VectorRequest<uint32_t>(indices),
      owned_output::VectorRequest<native_frontend::Geometry::SurfaceRange>(count),
      sizeof(native_frontend::GeometryRevision)+256});
  if(vertices>UINT32_MAX || indices>UINT32_MAX || bytes>limit || request>limit-bytes)
    return fail(AdmissionCode::CapacityExceeded,"Compiled viewmodel bind payload exceeds capacity");
  bytes+=request;
  OwnedNativeRoot::CopyCosts copies;
  native_frontend::Geometry geometry;
  CopyGeometry(model,geometry,copies,true,&product.surfaceMaterials);
  product.geometryRevision=native_frontend::GeometryRevision::FromOwned(product.instance.source,std::move(geometry));
  return product.geometryRevision?AdmissionError{}:
      fail(AdmissionCode::AllocationExhausted,"Cannot own compiled viewmodel bind geometry");
}

AdmissionError FreezeCompiledAreaGeometry(const idRenderModel *model,RootStamp stamp,
    native_frontend::Products &product,uint64_t &bytes,uint64_t limit) {
  return FreezeCompiledGeometry(model,stamp,product,bytes,limit,true);
}
AdmissionError FreezeCompiledMoverGeometry(const idRenderModel *model,RootStamp stamp,
    native_frontend::Products &product,uint64_t &bytes,uint64_t limit,bool selectedOnly) {
  return FreezeCompiledGeometry(model,stamp,product,bytes,limit,false,selectedOnly);
}

std::shared_ptr<const native_frontend::GeometryRevision>
ProduceFileBinaryGeometry(const idRenderModel *model,SourceKey key) noexcept {
  const auto cap=uint64_t(r_cleanFileMeshSnapshotMiB127.GetInteger())<<20;
  if(!FileBinaryGeometryEnabled() || !key.Valid() || !model || typeid(*model)!=typeid(idRenderModelStatic) ||
      id_allocation_observer::Active() || !retained_detail::NativeHalfConversion::SupportedContext())return {};
  struct RestoreFp {
    std::fenv_t environment;
    int savedErrno=errno;
    ~RestoreFp(){std::fesetenv(&environment);errno=savedErrno;}
  };
  std::fenv_t environment;
  if(std::fegetenv(&environment)!=0)return {};
  const RestoreFp restore{environment};

  const auto count=NativeSurfaceCount(model);
  uint64_t vertices=0,indices=0;
  if(count<=0)return {};
  for(int ordinal=0;ordinal<count;++ordinal) {
    const auto tri=NativeSurface(model,ordinal).Geometry();
    if(!tri || !tri.Vertices() || !tri.Indices() || tri.NumVerts()<=0 ||
        tri.NumIndexes()<=0 || tri.NumIndexes()%3)return {};
    vertices+=uint64_t(tri.NumVerts());
    indices+=uint64_t(tri.NumIndexes());
    if(vertices>UINT32_MAX || indices>UINT32_MAX)return {};
  }
  const uint64_t bytes=owned_output::Sum({
      owned_output::VectorRequest<native_frontend::Vertex>(vertices),
      owned_output::VectorRequest<uint32_t>(indices),
      owned_output::VectorRequest<native_frontend::Geometry::SurfaceRange>(uint64_t(count)),
      owned_output::VectorRequest<uint8_t>(uint64_t(count)),
      sizeof(native_frontend::GeometryRevision)+sizeof(NativeModelSourceLife)+512});
  if(bytes>cap)return {};
  auto current=fileMeshSnapshotBytes.load(std::memory_order_relaxed);
  do {if(current>cap-bytes)return {};}
  while(!fileMeshSnapshotBytes.compare_exchange_weak(current,current+bytes,std::memory_order_relaxed));
  FileMeshReservation reservation{bytes};
  const auto exposure=id_allocation_observer::PointerExposureEpoch();
  try {
    for(int ordinal=0;ordinal<count;++ordinal) {
      const auto tri=NativeSurface(model,ordinal).Geometry();
      for(int i=0;i<tri.NumIndexes();++i)
        if(tri.Indices()[i]>=tri.NumVerts())return {};
      for(int i=0;i<tri.NumVerts();++i) {
        const auto &v=tri.Vertices()[i];
        if(!CompactNativeVertexFrame(v) || !CompactNativeVertexUv(v.GetTexCoord()) || !CompletedNativeVertexFrame(v))
          return {};
      }
    }
    native_frontend::Geometry geometry;
    OwnedNativeRoot::CopyCosts copies;
    CopyGeometry(model,geometry,copies,true);
    auto revision=NativeGeometryValidation::FileBinary(key,std::move(geometry));
    if(!id_allocation_observer::SamePointerExposureEpoch(exposure))return {};
    auto release=[bytes](const native_frontend::GeometryRevision *owner) noexcept {
      delete owner;
      fileMeshSnapshotBytes.fetch_sub(bytes,std::memory_order_relaxed);
    };
    auto charged=std::unique_ptr<const native_frontend::GeometryRevision,decltype(release)>(revision.release(),release);
    reservation.bytes=0;
    return std::shared_ptr<const native_frontend::GeometryRevision>(std::move(charged));
  } catch(const std::bad_alloc &) {
    return {};
  }
}

std::shared_ptr<const native_frontend::GeometryRevision>
CopyNativeGeometryRevision(const native_frontend::GeometryRevision &source) {
  // An ordinary public FromOwned revision has no private native-validation
  // bits. Copying it cannot manufacture certification; certified copies retain
  // only the already-owned receipt and decoded data of the exact same source.
  return NativeGeometryValidation::Copy(source);
}
std::shared_ptr<const native_frontend::GeometryRevision>
OwnUncertifiedGeometryRevision(SourceKey source,native_frontend::Geometry &&geometry,image_lease_audit::NativeReservation body) {
  return NativeGeometryValidation::Uncertified(source,std::move(geometry),std::move(body));
}
AdmissionError NativeMaterialValueCapture::Copy(const ResolvedNativeEntity &in,const NativeAdmissionLimits &limits,
    native_frontend::Products &output,OwnedNativeRoot::CopyCosts &copies,const native_frontend::Products *sealedSource,
    const NativeSurfaceValueOwners *currentValues,uint64_t currentValueCount,const NativeRetainedValueDraft *draft) {
  if(!impl_)return {AdmissionCode::InvalidIdentity,{},in.instance.handle,0,0,
      "Empty material session has no copy authority","Validate the complete bounded synchronous draft"};
  struct CopyAttempt {
    bool &poisoned;bool complete=false;
    ~CopyAttempt(){if(!complete)poisoned=true;}
  } attempt{impl_->poisoned};
  auto fail=[&](AdmissionCode code,const char *why,const char *action) {
    impl_->poisoned=true;
    return AdmissionError{code,impl_->stamp,sealedSource?in.instance.handle:InstanceHandle{},0,0,why,action};
  };
  if(impl_->poisoned || !impl_->pinned || !impl_->validated)
    return fail(AdmissionCode::InvalidIdentity,"Current material session has no successful copy authority","Validate the stable native draft before copying");
  const auto address=reinterpret_cast<std::uintptr_t>(&in),base=reinterpret_cast<std::uintptr_t>(impl_->ownerBase);
  if(address<base || (address-base)%sizeof(ResolvedNativeEntity))
    return fail(AdmissionCode::InvalidIdentity,"Current material copy is outside its exact validated owner array","Copy only the pinned successful draft rows");
  const auto ordinal=(address-base)/sizeof(ResolvedNativeEntity);
  if(ordinal>=impl_->validated || ordinal<impl_->nextCopy || &in!=impl_->ownerBase+ordinal)
    return fail(AdmissionCode::InvalidIdentity,"Current material owner was not validated or was already consumed","Copy a forward subset of successful owner rows once");
  auto finish=[&]() {impl_->nextCopy=ordinal+1;attempt.complete=true;return AdmissionError{};};
  if(currentValues && (!sealedSource || currentValueCount!=in.surfaceBindingCount))
    return fail(AdmissionCode::InvalidIdentity,"Current material owners do not match the complete source",
        "Supply every current surface register/declaration owner");
  if(sealedSource) {
    if(!in.readyGeometryRevision || sealedSource->geometryRevision!=in.readyGeometryRevision ||
       !(sealedSource->instance.source==in.instance.source) || sealedSource->surfaceMaterials.size()!=in.surfaceBindingCount)
      return fail(AdmissionCode::InvalidIdentity,"Retained source does not match current material input","Use the exact checked structural source");
    output=*sealedSource;output.surfaceMaterials.clear();output.opaqueSurfaces.clear();
  } else output={};
  auto *product=&output;
  product->nativeStaticArea = in.entity->hModel->IsStaticWorldModel();
  product->instance = in.instance;
  product->skinPose = in.skinPose;
  if (in.completedEmptyStaticArea) {
    product->completedEmptyStaticArea = true;
    product->instance.completedEmptyStaticArea = true;
    return finish();
  }
  if (in.surfaceBindingCount) {
    product->geometryRevision = in.readyGeometryRevision;
    if (!product->geometryRevision) {
      const auto pointerExposureBefore=id_allocation_observer::PointerExposureEpoch();
      auto geometryBody=image_lease_audit::OwnedTrackingActive()?image_lease_audit::ReserveOwnedBody(owned_output::Sum({GeometryCopyBound(in.entity->hModel,true),
        sizeof(native_frontend::GeometryRevision),image_lease_audit::PlanVectorBytes<uint8_t>(in.surfaceBindingCount)})):image_lease_audit::NativeReservation{};
      native_frontend::Geometry geometry;
      CopyGeometry(in.entity->hModel, geometry, copies, true);
      product->geometryRevision =
          NativeGeometryValidation::Create(in, std::move(geometry),std::move(geometryBody),pointerExposureBefore);
      if (!product->geometryRevision)
        return fail(AdmissionCode::AllocationExhausted,
                    "Geometry revision allocation unavailable",
                    "Provide explicit capacity");
    } else {
      ++copies.sourceReuses;
      if (in.readyGeometryRevision->HasNativeValidation())
        ++copies.validatedGeometryReuses;
    }
    product->surfaceMaterials.reserve(size_t(in.surfaceBindingCount));
    copies.surfaceBindingBytes +=
        in.surfaceBindingCount * sizeof(native_frontend::SurfaceMaterial);
    ++copies.surfaceBindingAllocations;
    uint64_t ordinaryCount = 0;
    for (uint64_t ordinal = 0; ordinal < in.surfaceBindingCount; ++ordinal) {
      const auto &image = draft ? draft->recipe->surfaceMaterials[ordinal].image : in.surfaceBindings[ordinal].readyImage;
      if (image && image->encoding==native_frontend::Image::Encoding::YCoCg)
        ++ordinaryCount;
    }
    if (ordinaryCount) {
      product->opaqueSurfaces.reserve(size_t(ordinaryCount));
      copies.ordinaryBindingBytes +=
          ordinaryCount * sizeof(native_frontend::OpaqueSurface);
      ++copies.ordinaryBindingAllocations;
    }
    for (uint32_t ordinal = 0; ordinal < in.surfaceBindingCount;
         ++ordinal) {
      auto append = [&](const auto &leaf) -> AdmissionError {
        native_frontend::SurfaceMaterial binding;
        binding.ordinal = ordinal;
        if (leaf.diagnosticSurfaceOmitted) {
          binding.diagnosticOmitted = true;
          product->surfaceMaterials.push_back(std::move(binding));
          return {};
        }
        const auto &selected=impl_->imageFacts.Material(leaf.effectiveMaterial);
        if(currentValues) {
          const auto &values=currentValues[ordinal].registers;
          if(values.size()!=leaf.registerCount || (leaf.registerCount &&
             std::memcmp(values.data(),leaf.evaluatedRegisters,size_t(leaf.registerCount)*sizeof(float))) ||
             currentValues[ordinal].declaration.Value()!=leaf.effectiveMaterial->GetFileName())
            return fail(AdmissionCode::InvalidEvaluation,"Frozen current values differ from this native evaluation",
                "Freeze the exact current register/declaration values before copying");
        }
        CopyMaterial(leaf, binding.material, copies,impl_->registerCopies,selected,currentValues?currentValues+ordinal:nullptr);
        binding.imageRevision = leaf.requiredImageRevision;
        binding.image = leaf.readyImage;
        if(binding.material.sky) {
          auto sky=image_lease_audit::MakeSharedOwned<NativeSkyStage>(0);
          if(BuildNativeSkyStage(leaf,limits.sky,*sky)!=AdmissionCode::Ok)
            return fail(AdmissionCode::SourceRevisionUnready,"Native sky changed during serial admission","Capture current complete native products");
          binding.sky=std::move(sky);
        }
        product->surfaceMaterials.push_back(std::move(binding));
        if (leaf.readyImage && leaf.readyImage->encoding==native_frontend::Image::Encoding::YCoCg) {
          product->opaqueSurfaces.push_back(
              {ordinal, leaf.requiredNormalRevision,
               leaf.requiredSpecularRevision, leaf.readyNormal,
               leaf.readySpecular});
          auto &ordinary=product->opaqueSurfaces.back();
          ordinary.implicitSpecular=selected.specularStage<0 && leaf.readySpecular && leaf.readySpecular->nativeBlackSpecular;
          if(!NativeStaticNormalUv(*in.entity,leaf.effectiveMaterial,leaf.evaluatedRegisters,
                                  leaf.registerCount,ordinary.normalUvMatrix,ordinary.hasNormalUv,&selected))
            return fail(AdmissionCode::SourceRevisionUnready,"Static normal-UV certificate changed during capture",
                        "Capture complete current native material state");
          if(!NativeStaticPrimaryUv(*in.entity,leaf.effectiveMaterial,leaf.evaluatedRegisters,
                                   leaf.registerCount,ordinary.primaryUvMatrix,ordinary.hasPrimaryUv,&selected))
            return fail(AdmissionCode::SourceRevisionUnready,"Static primary-UV certificate changed during capture",
                        "Capture the exact current supported native primary matrix");
          ordinary.coverage=leaf.readyCoverage;
          ordinary.coverageRevision=leaf.requiredCoverageRevision;
          ordinary.emission=leaf.readyEmission;
          ordinary.emissionRevision=leaf.requiredEmissionRevision;
          ordinary.emissionLightCandidate=selected.lightCandidate;

          const int emissionStage=NativeEmissionEnabled()?selected.emissionStage:-1;
          if(emissionStage>=0) {
            ordinary.emissionStage=uint32_t(emissionStage);
            const auto &stage=*leaf.effectiveMaterial->GetStage(emissionStage);
            ordinary.emissionEnabled=leaf.evaluatedRegisters[stage.conditionRegister]!=0;
            if(ordinary.emissionEnabled)
              for(unsigned c=0;c<3;++c)
                ordinary.emissionColor[c]=NativeAdditiveStageRgb(stage.drawStateBits,
                    leaf.evaluatedRegisters[stage.color.registers[c]]);
          }
          if(ordinary.coverage && selected.alphaTestStage>=0) {
            const auto *v=leaf.effectiveMaterial->GetStage(selected.alphaTestStage);
            ordinary.alphaCutoff=std::clamp(leaf.evaluatedRegisters[v->alphaTestRegister],0.f,1.f);
          }
        }
        return {};
      };
      auto status = draft ? append(RetainedOperands(in,*draft,impl_->stamp,ordinal)) : append(in.surfaceBindings[ordinal]);
      if (status) return status;
    }
    return finish();
  }
  product->sourceRevision = in.readySourceRevision;
  if (product->sourceRevision)
    ++copies.sourceReuses;
  else {
    product->image = *in.readyImage;
    copies.imageBytes +=
        product->image.rgba.size() + product->image.program.size();
    ++copies.imagePayloadAllocations;
  }
  CopyMaterial(in,product->material,copies,impl_->registerCopies,impl_->imageFacts.Material(in.effectiveMaterial));
  product->material.selectedStages=0; // Preserve the legacy two-stage product representation.
  if (!product->sourceRevision)
    CopyGeometry(in.entity->hModel, product->geometry, copies);

  return finish();
}
bool NativeMaterialNeedsReferenceEvaluation(const renderEntity_s &e,
                                            const idMaterial *m) {
  return (!m || !m->ConstantRegisters()) &&
      (e.referenceShader || (e.referenceSound && (!m || m->UsesSoundExpressions())));
}
namespace {
bool DormantAlpha(const renderEntity_s &e,const shaderStage_t &s) {
  return s.lighting==SL_AMBIENT && s.hasAlphaTest && !s.ignoreAlphaTest &&
      s.conditionRegister==EXP_REG_PARM7 && e.shaderParms[7]==0 &&
      !s.newStage && !s.stencilStage && s.vertexColor==SVC_IGNORE &&
      !s.texture.cinematic && s.texture.dynamic==DI_STATIC &&
      s.texture.texgen==TG_EXPLICIT && !s.texture.hasMatrix;
}
}
bool NativeDormantAlphaMaterial(const renderEntity_s &e,const idMaterial *m) {
  if(!m || m->GetNumStages()<4 || m->Coverage()!=MC_PERFORATED || e.referenceShader)
    return false;
  unsigned diffuse=0,bump=0,specular=0,disabled=0;
  for(int i=0;i<m->GetNumStages();++i) {
    const auto &s=*m->GetStage(i);
    if(s.lighting==SL_DIFFUSE)++diffuse;
    else if(s.lighting==SL_BUMP)++bump;
    else if(s.lighting==SL_SPECULAR)++specular;
    else if(DormantAlpha(e,s))++disabled;
    else return false;
  }
  return diffuse==1 && bump==1 && specular==1 && disabled;
}
bool NativeDormantAlphaStage(const renderEntity_s &e,const idMaterial *m,int stage) {
  return NativeDormantAlphaMaterial(e,m) && stage>=0 && stage<m->GetNumStages() &&
      DormantAlpha(e,*m->GetStage(stage));
}
int NativeMaterialStageCount(const renderEntity_s &e,const idMaterial *m,const PrototypeMaterialSelection *selection) {
  if(!m)return 0;
  if(NativeSkyStageIndex(m)>=0)return 1;
  if(selection && !NativeDormantAlphaMaterial(e,m))return int(selection->SelectedSurfaceStageCount());
  auto selected=selection?*selection:SelectPrototypeMaterial(m);
  if(NativeDormantAlphaMaterial(e,m))selected.coverageStage=-1;
  return int(selected.SelectedSurfaceStageCount());
}
int NativeEmissionStage(const idMaterial *m) {
  return NativeEmissionEnabled() && m ? SelectPrototypeMaterial(m).emissionStage : -1;
}
int NativeSkyStageIndex(const idMaterial *m) {
  if(!NativeSkyEnabled() || !m || m->GetNumStages()!=1 || m->Coverage()!=MC_OPAQUE)return -1;
  const auto &s=*m->GetStage(0);
  return s.lighting==SL_AMBIENT && (s.texture.texgen==TG_SKYBOX_CUBE || s.texture.texgen==TG_WOBBLESKY_CUBE) &&
    !s.newStage && !s.stencilStage && !s.hasAlphaTest && !s.ignoreAlphaTest && !s.texture.hasMatrix &&
    !s.texture.cinematic && s.texture.dynamic==DI_STATIC && !s.texture.dynamicFrameCount &&
    s.vertexColor==SVC_IGNORE && (s.drawStateBits&(GLS_SRCBLEND_BITS|GLS_DSTBLEND_BITS))==(GLS_SRCBLEND_ONE|GLS_DSTBLEND_ONE) ? 0 : -1;
}
AdmissionError ValidateNativeLightRows(RootStamp stamp,const NativeSphereLight *lights,uint64_t count,
    const NativePortalDomain *portal,const NativeAdmissionLimits &limits,uint64_t &bytes) {
  auto fail = [&](AdmissionCode c,const char *why,const char *action,
                  uint64_t observed=0,uint64_t limit=0) {
    return AdmissionError{c,stamp,{},observed,limit,why,action};
  };
  if (count > UINT32_MAX)
    return fail(AdmissionCode::ByteOverflow,
                "Native light count exceeds the retained GPU extent",
                "Correct the complete light count");
  if (count > limits.maxNativeLights ||
      (count && !lights))
    return fail(AdmissionCode::CapacityExceeded,
                "Complete native light set exceeds explicit capacity",
                "Supply complete current light capacity", count,
                limits.maxNativeLights);
  if (count > SIZE_MAX / sizeof(NativeSphereLight) ||
      !AddBytes(bytes, count, sizeof(NativeSphereLight)))
    return fail(AdmissionCode::ByteOverflow, "Light payload extent overflows",
                "Correct explicit light count");
  for (uint64_t i = 0; i < count; ++i) {
    const auto &l = lights[i];
    if (!l.rectangle.Valid() || !l.projector.Valid(l.rectangle.width != 0) || l.identity.world != stamp.world || !l.identity.generation ||
        !l.revision || l.identity.slot == UINT32_MAX ||
        !std::isfinite(l.emitterRadius) || l.emitterRadius <= 0 ||
        !std::isfinite(l.influenceRadius) || l.influenceRadius <= 1 ||
        l.portalDepth < -1 || l.portalDepth > 8 || l.portalArea < -1 ||
        (!portal && (l.portalDepth != 0 || l.portalArea != 0)))
      return fail(AdmissionCode::InvalidIdentity,
                  "Invalid current native light snapshot",
                  "Capture current native lifecycle and source state");
    for (unsigned c = 0; c < 3; ++c)
      if (!std::isfinite(l.origin[c]) || !std::isfinite(l.radiance[c]) ||
          l.radiance[c] < 0)
        return fail(AdmissionCode::InvalidEvaluation,
                    "Non-finite native light state",
                    "Provide finite current evaluated light values");
  }

  return {};
}
namespace {
uint64_t DenseRootBound(uint64_t instances,uint64_t products,uint64_t lights) noexcept {
  return owned_output::Sum({image_lease_audit::PlanVectorBytes<InstanceSnapshot>(instances),
    image_lease_audit::PlanVectorBytes<std::shared_ptr<const native_frontend::Products>>(products),image_lease_audit::PlanVectorBytes<NativeSphereLight>(lights)});
}
}
std::shared_ptr<OwnedNativeRoot> MakeOwnedNativeRoot(uint64_t instances,uint64_t products,uint64_t lights) {
  if(!image_lease_audit::OwnedTrackingActive())return std::make_shared<OwnedNativeRoot>();
  auto context=image_lease_audit::CurrentOwnedContext();
  return image_lease_audit::TrackContext(image_lease_audit::MakeSharedOwned<OwnedNativeRoot>(context,DenseRootBound(instances,products,lights)),context);
}
std::shared_ptr<OwnedNativeRoot> CloneOwnedNativeRoot(const OwnedNativeRoot &source) {
  if(!image_lease_audit::OwnedTrackingActive())return std::make_shared<OwnedNativeRoot>(source);
  auto context=image_lease_audit::CurrentOwnedContext();
  return image_lease_audit::TrackContext(image_lease_audit::MakeSharedOwned<OwnedNativeRoot>(context,DenseRootBound(source.snapshot.instances.size(),source.products.size(),source.lights.size()),source),context);
}
std::shared_ptr<OwnedNativeRoot> CloneOwnedNativeRoot(const std::shared_ptr<const OwnedNativeRoot> &source) {
  const auto context=image_lease_audit::GetOwnedContext(source);
  if(context){image_lease_audit::OwnedContextScope inherited(context);return CloneOwnedNativeRoot(*source);}
  return CloneOwnedNativeRoot(*source);
}
AdmissionError
CaptureCurrentNativeRoot(const ResolvedNativeRoot &root,
                         const NativeAdmissionLimits &limits,
                         std::shared_ptr<const OwnedNativeRoot> &out,
                         bool collectCasingDiagnostic) {
  NativeCapturePhase phase(&NativeCaptureProfile::admissionValidateUs);
  NativeAdmissionCopyAttempt copyAttempt(activeNativeCaptureProfile);
  out.reset();
  auto fail = [&](AdmissionCode c, const char *why, const char *action,
                  uint64_t observed = 0, uint64_t limit = 0) {
    return AdmissionError{c, root.stamp, {}, observed, limit, why, action};
  };
  if(limits.allowOrdinaryEmission && (!NativeEmissionEnabled() || !limits.emission.Valid()))
    return fail(AdmissionCode::CapacityUnconfigured,"Emissive cohort requires explicit valid capacities and controls",
                "Supply triangle/combined-light capacities, scale, black floor and proposal mixture");
  if(limits.allowNativeSky && (!NativeSkyEnabled() || !limits.sky.Valid()))
    return fail(AdmissionCode::CapacityUnconfigured,"Native sky requires explicit valid capacities and current controls",
                "Supply sky source/version/byte bounds and current native sky controls");
  if (!root.stamp.Valid())
    return fail(AdmissionCode::InvalidRoot, "Invalid current root stamp",
                "Supply a valid current root");
  if(!limits.ValidNativeTableCapacity())
    return fail(AdmissionCode::CapacityUnconfigured,
                "Native table capacity must be zero or between two and INT_MAX stored samples",
                "Configure the native table capacity before admission",limits.maxNativeTableSamples,uint64_t(INT_MAX));
  if(root.omitEntityGuiLayers && !root.completeDiagnosticSelection)
    return fail(AdmissionCode::InvalidRoot,"GUI layer omission requires the explicit selected-subset preview contract",
                "Keep strict complete-scene admission or explicitly select the approved incomplete core preview");
  if (!root.completeSupportedScene && !root.completeDiagnosticSelection)
    return fail(AdmissionCode::IncompleteScene,
                "Membership is not explicitly complete",
                "Supply the complete supported RT scene set, not "
                "visibility-filtered raster surfaces");
  if (!limits.maxEntities || !limits.maxVertices || !limits.maxIndices ||
      !limits.maxImagePixels || !limits.maxRegisters ||
      !limits.ownedPayloadLimitBytes)
    return fail(AdmissionCode::CapacityUnconfigured,
                "Explicit native product capacities are missing",
                "Supply capacities and owned-payload limit; no production "
                "defaults are selected");
  if (!limits.availableRootSlots)
    return fail(AdmissionCode::CapacityExhausted,
                "No owned-root capacity is available",
                "Release completed retired roots or provide capacity; reject "
                "this attempt");
  if (root.entityCount > SIZE_MAX / sizeof(ResolvedNativeEntity))
    return fail(AdmissionCode::ByteOverflow, "Entity record extent overflows",
                "Correct complete-scene membership count", root.entityCount,
                SIZE_MAX / sizeof(ResolvedNativeEntity));
  if (root.entityCount > limits.maxEntities)
    return fail(AdmissionCode::CapacityExceeded,
                "Complete entity count exceeds capacity",
                "Provide capacity; no entity is silently omitted",
                root.entityCount, limits.maxEntities);
  if (root.entityCount && !root.entities)
    return fail(AdmissionCode::MissingGeometry,
                "Current entity records are missing",
                "Provide the complete native entity set");
  if (limits.allowOrdinaryOpaque && !limits.maxSurfaceBindings)
    return fail(AdmissionCode::CapacityUnconfigured,
                "Ordinary materials require explicit per-surface capacities",
                "Provide the current supported surface binding capacity");
  uint64_t bytes = 0;
  if (root.portalDomain) {
    const auto &p = *root.portalDomain;
    if (!(p.stamp == root.stamp) || !p.nativeAreaCount ||
        (!p.depthByArea.empty() && p.depthByArea.size() != p.nativeAreaCount))
      return fail(AdmissionCode::StaleCurrentRoot,
                  "Portal domain is not the complete current root",
                  "Capture native portal facts under the same serial lease");
    if (!AddBytes(bytes, 1, sizeof(NativePortalDomain)) ||
        !AddBytes(bytes, p.seeds.size(), sizeof(int32_t)) ||
        !AddBytes(bytes, p.depthByArea.size(), sizeof(int32_t)))
      return fail(AdmissionCode::ByteOverflow,
                  "Portal payload extent overflows",
                  "Correct explicit portal extents");
  }
  if(auto status=ValidateNativeLightRows(root.stamp,root.lights,root.lightCount,
      root.portalDomain.get(),limits,bytes))return status;
  uint64_t bindings = 0;
  for (uint64_t i = 0; i < root.entityCount; ++i) {
    const auto n = root.entities[i].surfaceBindingCount;
    if (n > limits.maxSurfaceBindings - bindings)
      return fail(AdmissionCode::CapacityExceeded,
                  "Complete surface binding count exceeds capacity",
                  "Provide explicit binding capacity");
    bindings += n;
  }
  const size_t imagesPerSurface=limits.allowOrdinaryEmission?5:4;
  if (bindings > SIZE_MAX / (imagesPerSurface * 128) ||
      root.entityCount>SIZE_MAX/256 || bindings>SIZE_MAX/256-root.entityCount)
    return fail(AdmissionCode::ByteOverflow,
                "Admission image-fact scratch extent overflows",
                "Correct explicit surface capacity");
  auto *const warm = NativeWarmReferenceReservation::Find(root.stamp);
  if (NativeWarmReferenceReservation::Active() && !warm)
    return fail(AdmissionCode::StaleCurrentRoot,"Warm reference changed before output admission",
                "Keep the previous root and pending writes");
  NativeWarmReferenceReservation::Loan valueLoan;
  if (warm) {
    const auto scratch = owned_output::Sum({
        NativeMaterialValueCapture::AuditScratchBytes(root.entityCount,bindings),
        owned_output::VectorRequest<uint32_t>(root.entityCount),
        owned_output::VectorRequest<uint32_t>(root.lightCount)});
    if (scratch == image_lease_audit::UnknownBytes)
      return fail(AdmissionCode::ByteOverflow,"Warm reference value scratch overflows","Keep the previous root");
    valueLoan.Reserve(*warm,scratch,NativeRetainedReservationSite::ReferenceValueScratch);
  }
  try {
    NativeMaterialValueCapture materialCapture(root.entityCount,bindings);
    { NativeCapturePhase entityTiming(&NativeCaptureProfile::admissionEntityChecksUs);
    for (uint64_t i = 0; i < root.entityCount; ++i) {
      const auto &in = root.entities[i];
      auto status=materialCapture.Validate(root,in,limits,bytes);
      if (status)
        return status;
    }
    }
    if (limits.allowOrdinaryOpaque) {
      NativeCapturePhase samplerTiming(&NativeCaptureProfile::admissionSamplerChecksUs);
      native_frontend::Image::Sampler common;
      bool hasCommon = false;
      for (uint64_t i = 0; i < root.entityCount; ++i) {
        const auto &entity = root.entities[i];
        for (uint64_t s = 0; s < entity.surfaceBindingCount; ++s) {
          const auto &leaf = entity.surfaceBindings[s];
          for (const auto &image :
               {leaf.readyImage, leaf.readyNormal, leaf.readySpecular, leaf.readyCoverage,leaf.readyEmission})
            if (image) {
              const auto sampler = image->RetainedMaterialSampler();
              if (!hasCommon) {
                common = sampler;
                hasCommon = true;
              }
              if (!image->HasRetainedMaterialSampler() ||
                  sampler.minLinear != common.minLinear ||
                  sampler.magLinear != common.magLinear ||
                  sampler.mipLinear != common.mipLinear ||
                  sampler.repeat != common.repeat ||
                  sampler.anisotropy != common.anisotropy)
                return {AdmissionCode::UnsupportedImage,
                        root.stamp,
                        entity.instance.handle,
                        0,
                        0,
                        "Current native samplers cannot share the retained "
                        "material sampler",
                        "Supply one compatible native sampler cohort or "
                        "implement explicit sampler bindings"};
            }
        }
      }
    }
    if (limits.retainedOwnedPayloadBytes > UINT64_MAX - bytes)
      return fail(AdmissionCode::ByteOverflow,
                  "Live plus retained owned payload sum overflows",
                  "Correct owned-payload accounting");
    const auto total = bytes + limits.retainedOwnedPayloadBytes;
    if (total > limits.ownedPayloadLimitBytes)
      return fail(AdmissionCode::CapacityExceeded,
                  "Live plus retained owned payload exceeds explicit limit",
                  "Provide capacity or reject the complete root", total,
                  limits.ownedPayloadLimitBytes);
    copyAttempt.Enter(bytes,root.entityCount,bindings);
    phase.Next(&NativeCaptureProfile::admissionCopyUs);
    // Reserve before either actual slot-vector allocation. The second reserve
    // can overlap the first backing; this loan dies after slots, even on reject.
    const auto slotPlan=image_lease_audit::OwnedTrackingActive()?owned_output::Sum({
      container_audit::NativeRequest(image_lease_audit::PlanVectorBytes<uint32_t>(root.entityCount)),
      container_audit::NativeRequest(image_lease_audit::PlanVectorBytes<uint32_t>(root.lightCount))}):0;
    auto slotAudit=image_lease_audit::ReserveOwnedBody(slotPlan);
    if(auto *audit=activeNativeAllocationAudit)audit->Record(NativeAllocationSite::CopyScratchPlan,root.stamp.root,
      NativeMaterialValueCapture::AuditScratchBytes(root.entityCount,bindings),slotPlan,
      NativeMaterialValueCapture::RequiredScratchBytes(root.entityCount,bindings),0,0,0,0,0,false);
    std::vector<uint32_t> slots;
    slots.reserve(size_t(root.entityCount));
    for (uint64_t i = 0; i < root.entityCount; ++i)
      slots.push_back(root.entities[i].instance.handle.slot);
    std::sort(slots.begin(), slots.end());
    if (std::adjacent_find(slots.begin(), slots.end()) != slots.end())
      return fail(AdmissionCode::InvalidIdentity,
                  "Duplicate current instance slot",
                  "Supply one current incarnation per slot");
    slots.clear();
    slots.reserve(size_t(root.lightCount));
    for (uint64_t i = 0; i < root.lightCount; ++i)
      slots.push_back(root.lights[i].identity.slot);
    std::sort(slots.begin(), slots.end());
    if (std::adjacent_find(slots.begin(), slots.end()) != slots.end())
      return fail(AdmissionCode::InvalidIdentity,
                  "Duplicate current light slot",
                  "Supply one current incarnation per light slot");
    if (warm) {
      // Logical output covers the row and payload lengths. Also reserve the
      // omitted backing/owner requests and native padding on the pinned STL.
      // Each product has at most one new geometry and pose. Each leaf can
      // introduce one register owner, one declaration and one sky stage.
      constexpr uint64_t paddedBacking = 80; // STL alignment + native padding + string rounding
      const auto productOwners = owned_output::Sum({
          container_audit::NativeRequest(NativeSharedRequestBytes<native_frontend::Products>()),
          container_audit::NativeRequest(NativeSharedRequestBytes<native_frontend::GeometryRevision>()),
          container_audit::NativeRequest(NativeSharedRequestBytes<native_frontend::SkinPose>()),
          8 * paddedBacking});
      const auto leafOwners = owned_output::Sum({
          container_audit::NativeRequest(NativeSharedRequestBytes<const std::vector<float>>()),
          container_audit::NativeRequest(NativeSharedRequestBytes<const std::string>()),
          container_audit::NativeRequest(NativeSharedRequestBytes<NativeSkyStage>()), 2 * paddedBacking});
      const auto peak = owned_output::Sum({bytes,
          container_audit::NativeRequest(NativeSharedRequestBytes<OwnedNativeRoot>()),
          owned_output::VectorRequest<std::shared_ptr<const native_frontend::Products>>(root.entityCount),
          owned_output::Multiply(root.entityCount,productOwners),
          owned_output::Multiply(bindings ? bindings : root.entityCount,leafOwners), 4 * paddedBacking});
      if (peak == image_lease_audit::UnknownBytes)
        return fail(AdmissionCode::ByteOverflow,"Warm reference output reservation overflows","Keep the previous root");
      warm->ReserveOutput(peak);
    }
    // Descriptive known allocation subset only. Legacy O+C and every admission
    // check above remain authoritative. This temporary shadow loan is not T,
    // an output-lifetime certificate, or work-domain credit.
    uint64_t knownRows=0;bool knownRowsValid=true;
    if(activeNativeAllocationAudit || image_lease_audit::Active()) {
      knownRows=NativeSharedRequestBytes<OwnedNativeRoot>();
      knownRowsValid=knownRows && NativeAuditAdd(knownRows,root.entityCount,NativeSharedRequestBytes<native_frontend::Products>()) &&
        NativeAuditAdd(knownRows,root.entityCount,sizeof(InstanceSnapshot)+sizeof(std::shared_ptr<const native_frontend::Products>)) &&
        NativeAuditAdd(knownRows,root.lightCount,sizeof(NativeSphereLight));
      if(auto *audit=activeNativeAllocationAudit) {
        if(!knownRowsValid)audit->arithmeticUnknown=true;
        audit->Record(NativeAllocationSite::CopyPlan,root.stamp.root,bytes,root.entityCount,bindings,
          knownRows,sizeof(OwnedNativeRoot),sizeof(native_frontend::Products),NativeSharedRequestBytes<OwnedNativeRoot>(),
          NativeSharedRequestBytes<native_frontend::Products>(),knownRowsValid);
      }
    }
    auto rowReservation=!image_lease_audit::OwnedTrackingActive() && knownRowsValid && knownRows?image_lease_audit::BorrowWork(knownRows,image_lease_audit::WorkKind::ReferenceCopy):image_lease_audit::NativeReservation{};
    copyAttempt.RootStarted();
    auto owned = MakeOwnedNativeRoot(root.entityCount,root.entityCount,root.lightCount);
    copyAttempt.RootCompleted();
    if(auto *audit=activeNativeAllocationAudit)audit->Record(NativeAllocationSite::RootConstructed,root.stamp.root,NativeSharedRequestBytes<OwnedNativeRoot>());
    NativeAdmissionOwnedObserver<OwnedNativeRoot> observeCopyCosts(copyAttempt,*owned);
    if(limits.allowOrdinaryEmission)owned->emission=limits.emission;
    if(limits.allowNativeSky)owned->sky=limits.sky;
    owned->filteredStaticDiagnostic = root.completeDiagnosticSelection;
    owned->portalDomain = root.portalDomain;
    owned->snapshot.stamp = root.stamp;
    if (limits.maxNativeLights) {
      owned->snapshot.requiredLightVersion = root.stamp.root;
      owned->snapshot.requiredLightCount =
          root.lightCount
              ? uint32_t(std::count_if(
                    root.lights, root.lights + root.lightCount, SphereActive))
              : 0;
    }
    owned->ownedPayloadBytes = bytes;
    if (root.lightCount)
      owned->lights.assign(root.lights, root.lights + root.lightCount);
    owned->currentEligibleLightCount = uint32_t(std::count_if(
        owned->lights.begin(), owned->lights.end(), SphereCurrentEligible));
    owned->copies.lightBytes = root.lightCount * sizeof(NativeSphereLight);
    owned->copies.lightPayloadAllocations = root.lightCount ? 1 : 0;
    owned->snapshot.instances.reserve(size_t(root.entityCount));
    owned->products.reserve(size_t(root.entityCount));
    for(uint64_t i=0;i<root.entityCount;++i) {
      const auto &in=root.entities[i];auto product=image_lease_audit::MakeSharedOwned<native_frontend::Products>(ProductInitialBound(in));
      if(auto *audit=activeNativeAllocationAudit)audit->Record(NativeAllocationSite::ProductConstructed,root.stamp.root,
        NativeSharedRequestBytes<native_frontend::Products>(),i);
      auto status=materialCapture.Copy(in,limits,*product,owned->copies);
      if(status)return status;
      for(const auto &surface:product->opaqueSurfaces)if(surface.emission)++owned->emissionMaterialCount;
      owned->snapshot.instances.push_back(product->instance);owned->products.push_back(std::move(product));
    }
    if(auto diagnostic=collectCasingDiagnostic?casing_diag::Capture(owned->snapshot.stamp):nullptr) {
      for(const auto &instance:owned->snapshot.instances)casing_diag::Member(*diagnostic,instance.handle,instance.source);
      owned->casingDiagnostic=std::move(diagnostic);
    }
    if(auto *audit=activeNativeAllocationAudit)audit->Record(NativeAllocationSite::CopyComplete,root.stamp.root,
      knownRows,owned->snapshot.instances.capacity()*sizeof(InstanceSnapshot),
      owned->products.capacity()*sizeof(std::shared_ptr<const native_frontend::Products>),
      owned->lights.capacity()*sizeof(NativeSphereLight),owned->copies.geometryBytes,owned->copies.materialBytes,
      owned->copies.surfaceBindingBytes,owned->copies.ordinaryBindingBytes,true);
    out = std::move(owned);
    copyAttempt.Complete();
    return {};
  } catch (const std::bad_alloc &) {
    return fail(AdmissionCode::AllocationExhausted,
                "Owned product allocation is unavailable",
                "Provide capacity; this attempt returns no partial root");
  }
}
} // namespace renderer_clean
