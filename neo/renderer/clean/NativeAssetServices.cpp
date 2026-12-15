// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "NativeAssetServices.h"
#include "NativeWarmReferenceReservation.h"
#include "NativeOwnedAllocationPlans.h"
#include <cstdio>
#include "NativeCohortShadow.h"
#include "NativeBoundaryObserver.h"
#include "../Model_gltf.h"
#include "../RenderCommon.h"
#include "../RenderWorld_local.h"
#include "NativeSourceProvider.h"
#include "StaticDiagnosticSelection.h"
#include "NativeSkyGpu.h"
#include "NativeCaptureGpuWindow.h"
#include "CaptureOwnerMemo.h"
#include "../../sys/DeviceManager.h"
#include <algorithm>
#include <functional>
#include <new>
extern DeviceManager *deviceManager;
namespace renderer_clean {
namespace {
AdmissionError Error(AdmissionCode code, const char *why, RootStamp root = {},
                     InstanceHandle entity = {}) {
  return {code,
          root,
          entity,
          0,
          0,
          why,
          "Supply the complete admitted native source set and explicit "
          "capacity; no stale fallback"};
}
bool OwnsImage(const idImageManager &service, const idImage *image) {
  for (auto *owned : service.ReadCleanImages())
    if (owned == image)
      return true;
  return false;
}
bool CompletedEmpty(const idRenderModel *model) {
  const auto *native = dynamic_cast<const idRenderModelStatic *>(model);
  return native && native->IsCompletedCleanEmptyStaticArea();
}
} // namespace
NativeAssetServices::~NativeAssetServices() {
  if (ownsProvider_)
    world_.sources_.reset();
}
AdmissionError NativeAssetServices::Attach(const SupportedNativeSource *sources,
                                           uint64_t count,
                                           const NativeAssetBudgets &budget) {
  if (&models_ != renderModelManager || &images_ != globalImages ||
      !fileSystem->IsInitialized() || !world_.world_ || world_.sources_)
    return Error(
        AdmissionCode::InvalidRoot,
        "Running native services and an unused attached world are required");
  const auto &a = budget.admission;
  if(!a.ValidNativeTableCapacity())
    return Error(AdmissionCode::CapacityUnconfigured,"Native table capacity must be zero or between two and INT_MAX stored samples");
  if (!budget.maxSources || !budget.metadataBytes || !budget.modelFileBytes ||
      !budget.imagePixels || !budget.imageBytes ||
      !budget.captureScratchBytes || !a.maxEntities || !a.maxVertices ||
      !a.maxIndices || !a.maxImagePixels || !a.maxRegisters ||
      !a.ownedPayloadLimitBytes || !a.availableRootSlots)
    return Error(AdmissionCode::CapacityUnconfigured,
                 "Explicit asset, image, capture and owned-payload budgets are "
                 "required");
  if (count > SIZE_MAX / sizeof(SupportedNativeSource) ||
      a.maxEntities > SIZE_MAX / sizeof(NativeWorldSource))
    return Error(AdmissionCode::ByteOverflow,
                 "Asset metadata extent overflows");
  if (count > budget.maxSources || (count && !sources))
    return Error(
        AdmissionCode::IncompleteScene,
        "Supported source membership is incomplete or exceeds capacity");
  const bool imageFree =
      count && sources &&
      std::all_of(sources, sources + size_t(count), [&](const auto &s) {
        return models_.OwnsModel(s.model) && CompletedEmpty(s.model) &&
               !s.image && s.materialImages.empty() && s.packagedImages.empty();
      });
  if (!budget.imageSlots && !imageFree)
    return Error(AdmissionCode::CapacityUnconfigured,
                 "Nonempty sources require explicit image capacity");
  uint64_t bytes = count * (sizeof(SupportedNativeSource) + sizeof(uint64_t) + sizeof(SourceSearch));
  const auto indexBytes = NativeSourceProvider::LookupIndexPayloadBytes(budget.maxSources, budget.imageSlots);
  if (indexBytes > UINT64_MAX - bytes)
    return Error(AdmissionCode::ByteOverflow, "Source lookup index extent overflows");
  bytes += indexBytes;
  const auto scratch = a.maxEntities * sizeof(NativeWorldSource);
  if (scratch > UINT64_MAX - bytes)
    return Error(AdmissionCode::ByteOverflow,
                 "Source binding metadata overflows");
  bytes += scratch;
  if (a.maxSurfaceBindings >
          SIZE_MAX / sizeof(NativeWorldSource::SurfaceImage) ||
      a.maxSurfaceBindings >
          (UINT64_MAX - bytes) / sizeof(NativeWorldSource::SurfaceImage))
    return Error(AdmissionCode::ByteOverflow,
                 "Surface image metadata extent overflows");
  bytes += a.maxSurfaceBindings * sizeof(NativeWorldSource::SurfaceImage);
  for (uint64_t i = 0; i < count; ++i) {
    const auto &s = sources[i];
    const bool empty = models_.OwnsModel(s.model) && CompletedEmpty(s.model);
    if (!empty && bool(a.maxSurfaceBindings) != !s.materialImages.empty())
      return Error(AdmissionCode::CapacityUnconfigured,
                   "Explicit per-surface mode requires image membership for "
                   "every source");
    if (s.materialImages.size() > budget.imageSlots ||
        s.materialImages.size() > (UINT64_MAX - bytes) / sizeof(idImage *))
      return Error(AdmissionCode::CapacityExceeded,
                   "Admitted image metadata exceeds capacity");
    bytes += s.materialImages.size() * sizeof(idImage *);
    if (s.packagedImages.size() > s.materialImages.size() ||
        s.packagedImages.size() > (UINT64_MAX - bytes) / sizeof(idImage *))
      return Error(AdmissionCode::CapacityExceeded,
                   "Packaged membership exceeds metadata capacity");
    bytes += s.packagedImages.size() * sizeof(idImage *);
    if(s.skyImages.size()>s.materialImages.size() || s.skyImages.size()>(UINT64_MAX-bytes)/sizeof(idImage *))
      return Error(AdmissionCode::CapacityExceeded,"Sky image membership exceeds metadata capacity");
    bytes+=s.skyImages.size()*sizeof(idImage *);
    for(size_t sky=0;sky<s.skyImages.size();++sky)
      if(!a.allowNativeSky || !budget.sky || std::find(s.materialImages.begin(),s.materialImages.end(),s.skyImages[sky])==s.materialImages.end() ||
         std::find(s.skyImages.begin(),s.skyImages.begin()+sky,s.skyImages[sky])!=s.skyImages.begin()+sky)
        return Error(AdmissionCode::InvalidIdentity,"Sky sources must be an explicit unique native GPU image subset");
    for (size_t p = 0; p < s.packagedImages.size(); ++p)
      if (!a.allowOrdinaryOpaque ||
          std::find(s.materialImages.begin(), s.materialImages.end(),
                    s.packagedImages[p]) == s.materialImages.end() ||
          std::find(s.packagedImages.begin(), s.packagedImages.begin() + p,
                    s.packagedImages[p]) != s.packagedImages.begin() + p)
        return Error(
            AdmissionCode::InvalidIdentity,
            "Packaged images must be an explicit unique admitted subset");
    for (size_t image = 0; image < s.materialImages.size(); ++image) {
      if (!OwnsImage(images_, s.materialImages[image]))
        return Error(AdmissionCode::InvalidIdentity,
                     "Required image is not owned by native services");
      if (std::find(s.materialImages.begin(), s.materialImages.begin() + image,
                    s.materialImages[image]) !=
          s.materialImages.begin() + image)
        return Error(AdmissionCode::InvalidIdentity,
                     "Duplicate admitted material image owner");
    }
    if (!s.model || !models_.OwnsModel(s.model) ||
        (s.image ? !OwnsImage(images_, s.image) : !empty) ||
        dynamic_cast<idRenderModelStatic *>(
            static_cast<idRenderModel *>(s.model)) != s.model)
      return Error(
          AdmissionCode::InvalidIdentity,
          "Required model/image is not owned by the running native services");
    if (!dynamic_cast<idRenderModelGLTF *>(s.model) &&
        ((!NativeMd5Model(s.model) && s.model->IsDynamicModel() != DM_STATIC) || s.model->IsDefaultModel()))
      return Error(AdmissionCode::UnsupportedGeometry,
                   "Registered source is not a real native static model");
    if (s.admittedModelName.empty() ||
        s.admittedModelName.size() >= MAX_OSPATH ||
        idStr::Icmp(s.model->Name(), s.admittedModelName.c_str()) != 0)
      return Error(AdmissionCode::InvalidIdentity,
                   "Declared preload name must identify this registered model");
    for (uint64_t j = 0; j < i; ++j)
      if (sources[j].model == s.model)
        return Error(AdmissionCode::InvalidIdentity,
                     "Duplicate supported native model owner");
    if (s.admittedModelName.size() + 1 > UINT64_MAX - bytes)
      return Error(AdmissionCode::ByteOverflow, "Source name extent overflows");
    bytes += s.admittedModelName.size() + 1;
  }
  if (bytes > budget.metadataBytes)
    return Error(AdmissionCode::CapacityExceeded,
                 "Asset metadata budget is exceeded");
  try {
    budgets_ = budget;
    if (count)
      supported_.assign(sources, sources + size_t(count));
    sourceIdentities_.reserve(size_t(count));
    sourceIndex_.reserve(size_t(count));
    auto status =
        world_.EnableSourceProvider(budget.maxSources, budget.imageSlots);
    if (status)
      return status;
    ownsProvider_ = true;
    for (auto &s : supported_) {
      status = world_.Sources()->Track(*s.model);
      if (status)
        return status;
      sourceIdentities_.push_back(world_.Sources()->ModelKey(s.model).asset);
      IndexSource(s.model, sourceIdentities_.size()-1);
      if (s.image) {
        status = world_.Sources()->Track(*s.image);
        if (status)
          return status;
      }
      for (auto *image : s.materialImages) {
        status = world_.Sources()->Track(*image);
        if (status)
          return status;
      }
    }
    metadataBytes_ = bytes;
    return {};
  } catch (const std::bad_alloc &) {
    return Error(AdmissionCode::AllocationExhausted,
                 "Asset attachment metadata is unavailable");
  }
}
void NativeAssetServices::IndexSource(const idRenderModel *model,size_t index) {
  const auto at=std::lower_bound(sourceIndex_.begin(),sourceIndex_.end(),model,
      [](const auto &entry,const idRenderModel *key){return std::less<const idRenderModel *>{}(entry.model,key);});
  if(at!=sourceIndex_.end() && at->model==model) at->index=index;
  else sourceIndex_.insert(at,{model,index});
}
size_t NativeAssetServices::SourceIndex(const idRenderModel *model) const {
  const auto key = world_.sources_->ModelKey(model);
  const auto at=std::lower_bound(sourceIndex_.begin(),sourceIndex_.end(),model,
      [](const auto &entry,const idRenderModel *value){return std::less<const idRenderModel *>{}(entry.model,value);});
  if(at!=sourceIndex_.end() && at->model==model && key.asset && key.asset==sourceIdentities_[at->index])
    return at->index;
  return supported_.size();
}
bool NativeAssetServices::SkyAttachmentMatches(const NativeAssetBudgets &other) const noexcept {
  if(other.admission.allowNativeSky!=budgets_.admission.allowNativeSky)return false;
  if(!budgets_.admission.allowNativeSky)return !other.admission.sky.Enabled();
  const auto &a=other.admission.sky,&b=budgets_.admission.sky;
  return a.sources==b.sources && a.versions==b.versions && a.gpuBytes==b.gpuBytes &&
      other.sky.get()==budgets_.sky.get() && !other.sky.owner_before(budgets_.sky) && !budgets_.sky.owner_before(other.sky);
}
AdmissionError NativeAssetServices::ValidateSkyBinding(const idRenderModel *model,const idImage *image,
    RootStamp stamp,InstanceHandle handle) const {
  if(!world_.sources_ || !model || !models_.OwnsModel(model) || !image || !OwnsImage(images_,image))
    return Error(AdmissionCode::SourceRevisionUnready,"Current sky source owner is outside native service membership",stamp,handle);
  const auto index=SourceIndex(model);
  if(index==supported_.size() || std::find(supported_[index].skyImages.begin(),supported_[index].skyImages.end(),image)==supported_[index].skyImages.end())
    return Error(AdmissionCode::IncompleteScene,"Current sky image is outside explicit native source membership",stamp,handle);
  return {};
}
AdmissionError NativeAssetServices::SnapshotCurrentSky(RootStamp stamp,const std::vector<const idImage *> &images,
    SkySettings &settings,std::vector<std::shared_ptr<const NativeSkyImage>> &out) {
  AcquireNativeCaptureGpuWindow(); // Private issued worker parks before device/pool access; serial is unchanged.
  out.clear();settings=CaptureNativeSkyControls(budgets_.admission.sky);
  if(!budgets_.admission.allowNativeSky || !budgets_.sky)
    return Error(AdmissionCode::CapacityUnconfigured,"Native sky GPU pool is unavailable",stamp);
  if(images.size()>settings.sources)return Error(AdmissionCode::CapacityExceeded,"Current native sky source capacity exceeded",stamp);
  for(const auto *image:images)if(!image || !OwnsImage(images_,image))
    return Error(AdmissionCode::SourceRevisionUnready,"Current sky image is outside running native services",stamp);
  if(!deviceManager)return Error(AdmissionCode::SourceRevisionUnready,"Native sky requires the running graphics service",stamp);
  return budgets_.sky->Snapshot(deviceManager->GetDevice(),images,settings,stamp,out);
}
AdmissionError NativeAssetServices::PrepareNewRigidOwners() {
  return PrepareNewRigidOwners(nullptr,0);
}
AdmissionError NativeAssetServices::PrepareNewRigidOwners(const uint32_t *work,uint32_t count) {
  if(auto *profile=activeNativeCaptureProfile)++profile->sourcePreparationCalls;
  NativeCapturePhase phase(&NativeCaptureProfile::sourceRegistrationUs);
  if (!world_.world_ || !world_.sources_ || !fileSystem->IsInitialized())
    return Error(AdmissionCode::SourceRevisionUnready,"Current native source services are unavailable");
  auto &provider=*world_.sources_;
  try {
    // A guarded worklist omits only published owners with a current source.
    // Other callers retain their complete, ascending native enumeration.
    for(uint32_t visit=0;work?visit<count:visit<uint32_t(world_.world_->CleanEntityDefCount());++visit) {
      const auto slot=work?work[visit]:visit;
      if(slot>=uint32_t(world_.world_->CleanEntityDefCount()))continue;
      auto *entity=world_.world_->ReadCleanEntityDef(int(slot));
      if(!entity)continue;
      const auto existing=SourceIndex(entity->ReadCleanParms().hModel);
      // Registration only discovers/prepares unseen sources. A currently ready
      // native lifetime needs no material filtering here. Capture below still
      // enumerates, filters, evaluates and admits every current member; this is
      // not a cached admission decision or an unready/stale fallback.
      if(existing!=supported_.size() && provider.ModelReady(entity->ReadCleanParms().hModel) && NativeSkinReady(entity->ReadCleanParms())) {
        if(auto *p=activeNativeCaptureProfile)++p->knownReadySources;
        continue;
      }
      if(world_.FilteredStaticDiagnostic() && StaticDiagnosticExclude(*entity, world_.CorePreview()))continue;
      const auto handle=world_.Identity(slot);
      auto fail=[&](AdmissionCode code,const char *why) {
        return Error(code,why,world_.CurrentStamp(0),handle);
      };
      if(!NativeSkinReady(entity->ReadCleanParms()))
        return fail(AdmissionCode::UnsupportedEntity,"Current native skin is unavailable/unparsed; no fallback");
      if (existing!=supported_.size()) {
        if (!provider.ModelReady(entity->ReadCleanParms().hModel))
          return fail(AdmissionCode::SourceRevisionUnready,"Registered native model revision is unready; no stale reuse");
        continue;
      }
      auto *model=dynamic_cast<idRenderModelStatic*>(entity->ReadCleanParms().hModel);
      const bool md5=budgets_.admission.maxSkinJoints && NativeMd5Model(model);
      if ((!md5 && entity->ReadCleanParms().callback) || !model || !models_.OwnsModel(model) ||
          (!md5 && model->IsDynamicModel()!=DM_STATIC) || model->IsStaticWorldModel())
        return fail(AdmissionCode::UnsupportedGeometry,"New owner is not a supported native rigid source");
      if (!model->IsLoaded() || model->IsDefaultModel() || NativeSurfaceCount(model)<=0)
        return fail(AdmissionCode::SourceRevisionUnready,"New rigid model must have completed native loading");
      if (!budgets_.admission.maxSurfaceBindings)
        return fail(AdmissionCode::CapacityUnconfigured,"Incremental owners require explicit per-surface capacity");
      if (supported_.size()>=budgets_.maxSources)
        return {AdmissionCode::CapacityExceeded,world_.CurrentStamp(0),handle,
                supported_.size()+1,budgets_.maxSources,"Native source registration capacity is full","Reset with an explicit larger capacity; no retry or omission"};
      SupportedNativeSource candidate;
      candidate.model=model;candidate.admittedModelName=model->Name();
      if(candidate.admittedModelName.empty() || candidate.admittedModelName.size()>=MAX_OSPATH)
        return fail(AdmissionCode::InvalidIdentity,"New native source name extent is invalid");
      const uint64_t fixedBytes=sizeof(SupportedNativeSource)+sizeof(uint64_t)+sizeof(SourceSearch)+candidate.admittedModelName.size()+1;
      if(metadataBytes_>budgets_.metadataBytes || fixedBytes>budgets_.metadataBytes-metadataBytes_)
        return fail(AdmissionCode::CapacityExceeded,"New source metadata exceeds explicit capacity");
      // Reserve catalogue capacity before native preparation. Only a genuinely
      // unseen glTF lacking a completion receipt uses the same bounded native
      // reload as initial Preload; resident and registered-unready sources never
      // enter this path. Discover dependencies from the completed new geometry.
      supported_.reserve(supported_.size()+1);sourceIdentities_.reserve(sourceIdentities_.size()+1);
      sourceIndex_.reserve(sourceIndex_.size()+1);
      auto status=provider.Track(*model);if(status)return status;
      if(auto *gltf=dynamic_cast<idRenderModelGLTF*>(model);gltf && !provider.ModelReady(model)) {
        if(!models_.ReloadCleanPreloadedModel(gltf,candidate.admittedModelName.c_str(),budgets_.modelFileBytes))
          return fail(AdmissionCode::SourceRevisionUnready,"New native model preload did not complete within the admitted file budget");
      }
      if(!provider.ModelReady(model) || !model->IsLoaded() || model->IsDefaultModel() ||
          (!md5 && model->IsDynamicModel()!=DM_STATIC) || model->IsStaticWorldModel() || NativeSurfaceCount(model)<=0)
        return fail(AdmissionCode::SourceRevisionUnready,"Native model completion receipt is unavailable");
      for(int ordinal=0;ordinal<NativeSurfaceCount(model);++ordinal) {
        if(world_.FilteredStaticDiagnostic() && StaticDiagnosticSurfaceExclude(*entity,ordinal,world_.CorePreview()))continue;
        const auto surface=NativeSurface(model,ordinal);
        if(!surface || !surface.Geometry())
          return fail(AdmissionCode::MissingGeometry,"New native surface is incomplete");
        const auto *material=NativeEffectiveMaterial(entity->ReadCleanParms(),surface.Shader());
        if(!material || material->GetState()!=DS_PARSED || material->TestMaterialFlag(MF_DEFAULTED))
          return fail(AdmissionCode::MissingMaterial,"New native surface material is unavailable");
        const auto selection=SelectPrototypeMaterial(material);
        const auto dependencies=NativeSelectedMaterialImages(entity->ReadCleanParms(),material,selection,
            budgets_.admission.allowOrdinaryOpaque,budgets_.admission.allowOrdinaryEmission,false);
        for(unsigned role=0;role<dependencies.size();++role) {
          auto *image=const_cast<idImage *>(dependencies[role]); // Checked native owner, serial preload only.
          if(!image)continue;
          if(role==unsigned(NativeImageRole::Diffuse) && !candidate.image)candidate.image=image;
          if(!OwnsImage(images_,image))return fail(AdmissionCode::MissingImage,"New image owner is outside running native services");
          if(std::find(candidate.materialImages.begin(),candidate.materialImages.end(),image)==candidate.materialImages.end()) {
            if(candidate.materialImages.size()>=budgets_.imageSlots)
              return fail(AdmissionCode::CapacityExceeded,"New source image dependencies exceed explicit capacity");
            candidate.materialImages.push_back(image);
            if(budgets_.admission.allowOrdinaryOpaque && image->GetName()[0]!='_')
              candidate.packagedImages.push_back(image);
          }
        }
      }
      if(!candidate.image)return fail(AdmissionCode::MissingImage,"New rigid source requires a supported diffuse image");
      const uint64_t bytes=sizeof(SupportedNativeSource)+sizeof(uint64_t)+sizeof(SourceSearch)+candidate.admittedModelName.size()+1+
        uint64_t(candidate.materialImages.size()+candidate.packagedImages.size())*sizeof(idImage*);
      if(metadataBytes_>budgets_.metadataBytes || bytes>budgets_.metadataBytes-metadataBytes_)
        return fail(AdmissionCode::CapacityExceeded,"New source metadata exceeds explicit capacity");
      // A failed decode may leave bounded tracked states, but never a
      // registered source or published root. Complete image metadata is checked
      // before decoding; catalogue commit remains after all images are ready.
      uint64_t loaded=0;
      for(auto *image:candidate.materialImages) {
        status=provider.Track(*image);if(status)return status;
        if(provider.ImageReady(image))continue; // Do not invalidate resident revisions.
        const bool packaged=std::find(candidate.packagedImages.begin(),candidate.packagedImages.end(),image)!=candidate.packagedImages.end();
        status=provider.LoadImageCpu(*image,budgets_.imagePixels,budgets_.imageBytes,packaged);
        if(status){status.entity=handle;status.root=world_.CurrentStamp(0);return status;}
        ++loaded;
      }
      sourceIdentities_.push_back(provider.ModelKey(model).asset);
      supported_.push_back(std::move(candidate));metadataBytes_+=bytes;
      IndexSource(model,supported_.size()-1);
      if(auto *p=activeNativeCaptureProfile){++p->registeredSources;p->loadedSourceImages+=loaded;}
    }
    return {};
  } catch(const std::bad_alloc &) {
    return Error(AdmissionCode::AllocationExhausted,"Incremental native source metadata is unavailable");
  }
}
AdmissionError NativeAssetServices::Preload(uint32_t source) {
  if (!fileSystem->IsInitialized() || source >= supported_.size() ||
      !world_.sources_)
    return Error(AdmissionCode::SourceRevisionUnready,
                 "No attached admitted native preload source");
  auto &s = supported_[source];
  if (SourceIndex(s.model)!=source || !models_.OwnsModel(s.model) ||
      (!CompletedEmpty(s.model) && !OwnsImage(images_, s.image)) ||
      dynamic_cast<idRenderModelStatic *>(
          static_cast<idRenderModel *>(s.model)) != s.model)
    return Error(AdmissionCode::SourceRevisionUnready,
                 "Native service no longer owns the required source");
  auto &provider = *world_.sources_;
  auto status = provider.Track(*s.model);
  if (status)
    return status;
  auto *gltf = dynamic_cast<idRenderModelGLTF *>(s.model);
  if (gltf && !models_.ReloadCleanPreloadedModel(
                  gltf, s.admittedModelName.c_str(), budgets_.modelFileBytes))
    return Error(AdmissionCode::SourceRevisionUnready,
                 "Selected native model preload did not complete within the "
                 "admitted file budget");
  if (!gltf) {
    // OwnsModel was checked above; completion comes only from the existing
    // native lifecycle receipt. Never load/reload a static filename here.
    if ((!NativeMd5Model(s.model) && s.model->IsDynamicModel() != DM_STATIC) || s.model->IsDefaultModel() ||
        !s.model->IsLoaded() || !provider.ModelReady(s.model))
      return Error(AdmissionCode::SourceRevisionUnready,
                   "Static source must already be completed by the running "
                   "native model service");
    // No filename-based static reload/default substitution is attempted.
  }
  if (CompletedEmpty(s.model))
    return {}; // Completion is native; no geometry/image preload is necessary.
  if (!s.image)
    return Error(AdmissionCode::SourceRevisionUnready,
                 "Nonempty source requires its explicit image owner");
  status = provider.Track(*s.image);
  if (status)
    return status;
  if (s.materialImages.empty()) {
    auto error = provider.LoadImageCpu(*s.image, budgets_.imagePixels,
                                       budgets_.imageBytes);
    if (error && world_.FilteredStaticDiagnostic())
      common->Printf("Clean diagnostic preload failed: model=%s image=%s "
                     "legacy-source-image path\n",
                     s.model->Name(), s.image->GetName());
    return error;
  }
  for (uint32_t i = 0; i < s.materialImages.size(); ++i) {
    auto status = PreloadImage(source, i);
    if (status)
      return status;
  }
  return {};
}
AdmissionError NativeAssetServices::PreloadImage(uint32_t source,
                                                 uint32_t image) {
  if (!world_.world_ || !world_.sources_ || source >= supported_.size())
    return Error(AdmissionCode::SourceRevisionUnready,
                 "No current admitted native image source");
  const auto &s = supported_[source];
  if (!models_.OwnsModel(s.model) || image >= s.materialImages.size() ||
      !OwnsImage(images_, s.materialImages[image]))
    return Error(AdmissionCode::SourceRevisionUnready,
                 "Required admitted image owner is unavailable");
  if(std::find(s.skyImages.begin(),s.skyImages.end(),s.materialImages[image])!=s.skyImages.end()) {
    const auto binding=s.materialImages[image]->GetCleanSkyGpuBinding();
    if(!binding.ownedAllocation || !binding.texture || !binding.write || !binding.write->serial || s.materialImages[image]->IsDefaulted())
      return Error(AdmissionCode::SourceRevisionUnready,"Required sky GPU upload must complete in the running native asset service; no CPU/disk substitute");
    return {};
  }
  const bool packaged =
      std::find(s.packagedImages.begin(), s.packagedImages.end(),
                s.materialImages[image]) != s.packagedImages.end();
  auto error = world_.sources_->LoadImageCpu(*s.materialImages[image],
                                             budgets_.imagePixels,
                                             budgets_.imageBytes, packaged);
  if (error && world_.FilteredStaticDiagnostic())
    common->Printf(
        "Clean diagnostic preload failed: model=%s image=%s packaged=%d\n",
        s.model->Name(), s.materialImages[image]->GetName(), packaged);
  return error;
}
AdmissionError NativeAssetServices::BindEntity122(RootStamp stamp,
    const idRenderEntityLocal &entity,NativeMaterialCaptureSelections &materialSelections,NativeWorldSource &binding,
    CaptureOwnerMemo &ownerMemo,uint64_t &bindingEntitySequence,uint64_t &bindingSurfaceSequence) {
  const auto *e=&entity;const auto root=stamp.root;
  auto *profile=activeNativeCaptureProfile;
      const auto handle = world_.Identity(e->index);
      if(!NativeSkinReady(e->ReadCleanParms()))
        return Error(AdmissionCode::UnsupportedEntity,"Current native skin is unavailable/unparsed",stamp,handle);
      const bool sampleEntity=profile && profile->bindingSamplingEnabled && (((bindingEntitySequence++ + root)&31u)==0);
      size_t selectedIndex;
      {
        NativeBindingSampleCall timing(NativeBindingSample::Owner,sampleEntity);
        selectedIndex=SourceIndex(e->ReadCleanParms().hModel);
        if (selectedIndex == supported_.size())
          return Error(AdmissionCode::IncompleteScene,
                       "Current entity is outside the explicit supported source "
                       "membership",
                       stamp, handle);
        const auto &owner=supported_[selectedIndex];
        if (!ownerMemo.Model(owner.model,[&]{return models_.OwnsModel(owner.model);}) ||
            (!CompletedEmpty(owner.model) &&
             !ownerMemo.Image(owner.image,[&]{return OwnsImage(images_,owner.image);})) ||
            dynamic_cast<idRenderModelStatic *>(e->ReadCleanParms().hModel) != owner.model)
          return Error(AdmissionCode::SourceRevisionUnready,
                       "Required native source owner has been removed", stamp,
                       handle);
      }
      const auto selected=supported_.begin()+selectedIndex;
      
      AdmissionError status;
      if (CompletedEmpty(selected->model))
        status = world_.sources_->Bind(handle, stamp, selected->model, nullptr,
                                       binding);
      else if (!selected->materialImages.empty()) {
        const auto surfaces = NativeSurfaceCount(e->ReadCleanParms().hModel);
        if (surfaces <= 0 ||
            uint64_t(surfaces) > budgets_.admission.maxSurfaceBindings)
          return Error(AdmissionCode::CapacityExceeded,
                       "Required surface bindings exceed explicit capacity",
                       stamp, handle);
        std::vector<const idImage *> required;
        std::vector<const idImage *> normals, specular, coverage, emission,sky;
        {
        NativeBindingSampleCall timing(NativeBindingSample::Reserve,sampleEntity);
        if(budgets_.admission.allowNativeSky)sky.reserve(surfaces);
        required.reserve(surfaces);
        if (profile && surfaces) ++profile->bindingScratchAllocations;
        if (budgets_.admission.allowOrdinaryOpaque) {
          normals.reserve(surfaces);
          specular.reserve(surfaces);
          coverage.reserve(surfaces);
          if (profile && surfaces) profile->bindingScratchAllocations += 3;
          if(budgets_.admission.allowOrdinaryEmission){emission.reserve(surfaces);if(profile && surfaces)++profile->bindingScratchAllocations;}
        }
        }
        auto append = [&](std::vector<const idImage *> &v, const idImage *image) {
          if (profile) {
            profile->bindingScratchBytes += sizeof(image);
            if (v.size()==v.capacity()) ++profile->bindingScratchAllocations;
          }
          v.push_back(image);
        };
        for (int ordinal = 0; ordinal < surfaces; ++ordinal) {
          const bool sampleSurface=profile && profile->bindingSamplingEnabled && (((bindingSurfaceSequence++ + root)&31u)==0);
          bool omitted;
          { NativeBindingSampleCall timing(NativeBindingSample::Filter,sampleSurface);
            omitted=world_.FilteredStaticDiagnostic() &&
              StaticDiagnosticSurfaceExclude(*e, ordinal, world_.CorePreview(),&materialSelections); }
          if (omitted) {
            append(required, nullptr);
            if(budgets_.admission.allowNativeSky)append(sky,nullptr);
            if (budgets_.admission.allowOrdinaryOpaque) {
              append(normals, nullptr);
              append(specular, nullptr);
              append(coverage, nullptr);
              if(budgets_.admission.allowOrdinaryEmission)append(emission,nullptr);
            }
            continue;
          }
          const auto surface = NativeSurface(e->ReadCleanParms().hModel,ordinal);
          const idMaterial *material;
          { NativeBindingSampleCall timing(NativeBindingSample::Remap,sampleSurface);
            material=NativeEffectiveMaterial(e->ReadCleanParms(),surface?surface.Shader():nullptr); }
          if (!material || material->GetState()!=DS_PARSED ||
              material->TestMaterialFlag(MF_DEFAULTED))
            return Error(AdmissionCode::MissingMaterial,
                         "Required surface material is unavailable", stamp,
                         handle);
          if(budgets_.admission.maxNativeTableSamples)
            if(auto tableStatus=NativeMaterialValueCapture::PreflightTables(stamp,handle,material,budgets_.admission)) {
              char context[1024];
              std::snprintf(context,sizeof(context),"model='%.160s' surface=%d %.768s",selected->model->Name(),ordinal,
                tableStatus.context?tableStatus.context->c_str():"");
              tableStatus.context=std::make_shared<const std::string>(context);
              return tableStatus;
            }
          const int skyStage=budgets_.admission.allowNativeSky?NativeSkyStageIndex(material):-1;
          if(skyStage>=0) {
            auto *image=material->GetStage(skyStage)->texture.image;
            if(auto skyStatus=ValidateSkyBinding(selected->model,image,stamp,handle))return skyStatus;
            append(required,nullptr);append(sky,image);
            if(budgets_.admission.allowOrdinaryOpaque) {
              append(normals,nullptr);append(specular,nullptr);append(coverage,nullptr);
              if(budgets_.admission.allowOrdinaryEmission)append(emission,nullptr);
            }
            continue;
          }
          if(budgets_.admission.allowNativeSky)append(sky,nullptr);
          PrototypeMaterialSelection selection;
          { NativeBindingSampleCall timing(NativeBindingSample::Selection,sampleSurface);
            selection=materialSelections.Select(material); }
          std::array<float,6> primaryUv;bool hasPrimaryUv=false;
          { NativeBindingSampleCall timing(NativeBindingSample::UvOpacity,sampleSurface);
          if(!NativeStaticPrimaryUv(e->ReadCleanParms(),material,nullptr,material->GetNumRegisters(),primaryUv,hasPrimaryUv,&selection))
            return Error(AdmissionCode::UnsupportedMaterial,
                         "Selected emissive primary UV matrix needs unsupported runtime/rigid delivery",
                         stamp,handle);
          // Discover the same authored opacity source as the prototype, then
          // reject delivery modes this bridge cannot represent before asking
          // the source provider for an unavailable effect image.
          if(selection.hasAlphaTest && !NativeDormantAlphaMaterial(e->ReadCleanParms(),material) &&
              (!material->ConstantRegisters() || selection.coverageStage<0 ||
               material->GetStage(selection.coverageStage)->lighting!=SL_COVERAGE))
            return Error(AdmissionCode::UnsupportedMaterial,
                         "Selected prototype opacity requires unsupported dynamic or ambient coverage delivery",
                         stamp,handle);
          }
          NativeMaterialImages dependencies;
          { NativeBindingSampleCall timing(NativeBindingSample::Dependencies,sampleSurface);
            dependencies=NativeSelectedMaterialImages(e->ReadCleanParms(),material,selection,
              budgets_.admission.allowOrdinaryOpaque,budgets_.admission.allowOrdinaryEmission,false); }
          const idImage *image=dependencies[0],*normal=dependencies[1],*spec=dependencies[2],*alpha=dependencies[3],*emitter=dependencies[4];
          auto missing=[&](unsigned role) {
            auto status=Error(AdmissionCode::MissingImage,"Selected native image is outside admitted source membership",stamp,handle);
            status.context=std::make_shared<const std::string>(std::string("model='")+selected->model->Name()+"' surface="+std::to_string(ordinal)+
              " material='"+material->GetName()+"' role="+NativeImageRoleName(role)+" image='"+(dependencies[role]?dependencies[role]->GetName():"<none>")+"'");
            return status;
          };
          if (!image)
            return Error(AdmissionCode::UnsupportedMaterial,
                         "Required supported diffuse image stage is absent",
                         stamp, handle);
          { NativeBindingSampleCall timing(NativeBindingSample::Membership,sampleSurface);
          if (std::find(selected->materialImages.begin(),
                        selected->materialImages.end(),
                        image) == selected->materialImages.end())
            return missing(0);
          append(required, image);
          for (unsigned role=1;role<5;++role) {
            const auto *extra=dependencies[role];
            if (extra && std::find(selected->materialImages.begin(),
                                   selected->materialImages.end(),
                                   extra) == selected->materialImages.end())
              return missing(role);
          }
          }
          if (budgets_.admission.allowOrdinaryOpaque) {
            append(normals, normal);
            append(specular, spec);
            append(coverage, alpha);
            if(budgets_.admission.allowOrdinaryEmission)append(emission,emitter);
          }
        }
        NativeCaptureCall providerTiming(&NativeCaptureProfile::assetProviderBindCalls,
                                         &NativeCaptureProfile::assetProviderBindNs);
        status = world_.sources_->BindSurfaces(
            handle, stamp, selected->model, required, binding,
            budgets_.admission.allowOrdinaryOpaque ? &normals : nullptr,
            budgets_.admission.allowOrdinaryOpaque ? &specular : nullptr,
            world_.FilteredStaticDiagnostic(),
            budgets_.admission.allowOrdinaryOpaque ? &coverage : nullptr,
            budgets_.admission.allowOrdinaryEmission ? &emission : nullptr,
            budgets_.admission.allowNativeSky ? &sky : nullptr);
      } else {
        if(budgets_.admission.maxNativeTableSamples) {
          const auto surface=NativeSurface(e->ReadCleanParms().hModel,0);
          const auto *material=surface && surface.Shader()?NativeEffectiveMaterial(e->ReadCleanParms(),surface.Shader()):nullptr;
          if(auto tableStatus=NativeMaterialValueCapture::PreflightTables(stamp,handle,material,budgets_.admission)) {
            char context[1024];
            std::snprintf(context,sizeof(context),"model='%.160s' surface=0 %.768s",selected->model->Name(),
              tableStatus.context?tableStatus.context->c_str():"");
            tableStatus.context=std::make_shared<const std::string>(context);
            return tableStatus;
          }
        }
        status = world_.sources_->Bind(handle, stamp, selected->model,
                                       selected->image, binding, true);
      }
      if (status)
        return status;
      if (auto *observer=activeNativeBoundaryObserver; observer && observer->detailEnabled) {
        observer->Binding({binding.handle.slot,binding.handle.world,binding.handle.generation,
                           binding.source.asset,binding.source.reload,binding.source.topology});
        auto image=[&](uint32_t ordinal,BoundaryImageRole role,const native_frontend::ImageRevision &revision) {
          observer->Image({binding.handle.slot,ordinal,role,binding.handle.world,binding.handle.generation,revision.identity,revision.revision});
        };
        if(binding.surfaceImages.empty())
          image(0,BoundaryImageRole::Diffuse,binding.requiredImageRevision);
        else for(size_t ordinal=0;ordinal<binding.surfaceImages.size();++ordinal) {
          const auto &s=binding.surfaceImages[ordinal];
          image(uint32_t(ordinal),BoundaryImageRole::Diffuse,s.revision);
          image(uint32_t(ordinal),BoundaryImageRole::Normal,s.normalRevision);
          image(uint32_t(ordinal),BoundaryImageRole::Specular,s.specularRevision);
          image(uint32_t(ordinal),BoundaryImageRole::Coverage,s.coverageRevision);
          image(uint32_t(ordinal),BoundaryImageRole::Emission,s.emissionRevision);
        }
      }
  return {};
}

AdmissionError
NativeAssetServices::Capture(uint64_t root, const renderView_s &view,
                             NativeAssetCaptureCapacity capacity,
                             std::shared_ptr<const OwnedNativeRoot> &out,
                             const NativeGameLightSet *gameLights,
                             const NativePortalRequest *portal) {
  NativeCohortShadow::AssetLease shadowLease(NativeCohortShadow::active_);
  NativeCapturePhase phase(&NativeCaptureProfile::assetPreflightUs);
  out.reset();
  const auto stamp = world_.CurrentStamp(root);
  if (world_.EntityMutationInProgress())
    return Error(AdmissionCode::InvalidRoot,
                 "Native entity mutation is incomplete", stamp);
  if (!capacity.availableRootSlots)
    return Error(AdmissionCode::CapacityExhausted,
                 "Caller has no available owned-root capacity", stamp);
  if (!world_.world_ || !fileSystem->IsInitialized() || !world_.sources_)
    return Error(AdmissionCode::SourceRevisionUnready,
                 "Attached native world/services are no longer available",
                 stamp);
  auto *const warm = NativeWarmReferenceReservation::Find(stamp);
  if (NativeWarmReferenceReservation::Active() && !warm)
    return Error(AdmissionCode::StaleCurrentRoot,"Warm reference changed before asset capture",stamp);
  NativeWarmReferenceReservation::Loan selectionLoan, bindingsLoan;
  if (warm)
    selectionLoan.Reserve(*warm, NativeMaterialCaptureSelections::AuditScratchBytes(budgets_.admission.maxSurfaceBindings),
                          NativeRetainedReservationSite::ReferenceBindingSelection);
  try {
  NativeMaterialCaptureSelections materialSelections(size_t(budgets_.admission.maxSurfaceBindings?budgets_.admission.maxSurfaceBindings:budgets_.admission.maxEntities));
  NativeMaterialCaptureSelectionScope selectionScope(materialSelections);
  uint64_t count = 0, surfaceBindings = 0;
  for (int slot=0;slot<world_.world_->CleanEntityDefCount();++slot)
    if (auto *e=world_.world_->ReadCleanEntityDef(slot)) {
      if(NativeViewWeaponOutside(e->ReadCleanParms(),view,capacity.rootView))continue;
      if (world_.FilteredStaticDiagnostic() && StaticDiagnosticExclude(*e, world_.CorePreview(),&materialSelections))
        continue;
      ++count;
      if (budgets_.admission.maxSurfaceBindings) {
        if (!e->ReadCleanParms().hModel || (NativeSurfaceCount(e->ReadCleanParms().hModel) <= 0 &&
                                 !CompletedEmpty(e->ReadCleanParms().hModel)))
          return Error(AdmissionCode::MissingGeometry,
                       "Required model/surfaces are missing", stamp);
        const auto n = uint64_t(NativeSurfaceCount(e->ReadCleanParms().hModel));
        if (n > budgets_.admission.maxSurfaceBindings - surfaceBindings)
          return Error(AdmissionCode::CapacityExceeded,
                       "Complete surface binding count exceeds capacity",
                       stamp);
        surfaceBindings += n;
      }
    }
  if (count > budgets_.admission.maxEntities)
    return Error(AdmissionCode::CapacityExceeded,
                 "Complete current native membership exceeds capacity", stamp);
  phase.Next(&NativeCaptureProfile::assetBindingsUs);
    if (warm) {
      // Child vectors reserve per entity. Charge their total element count
      // plus per-allocation padding, and all six image-pointer lanes for the
      // largest possible in-flight owner (the complete known row count bounds it).
      const auto bytes = owned_output::Sum({
          owned_output::VectorRequest<NativeWorldSource>(count),
          owned_output::Multiply(surfaceBindings,sizeof(NativeWorldSource::SurfaceImage)),
          owned_output::Multiply(count,64),
          owned_output::Multiply(6,owned_output::VectorRequest<const idImage *>(surfaceBindings))});
      if(bytes == image_lease_audit::UnknownBytes)
        return Error(AdmissionCode::ByteOverflow,"Warm reference binding reservation overflows",stamp);
      bindingsLoan.Reserve(*warm,bytes,NativeRetainedReservationSite::ReferenceBindingRows);
    }
    std::vector<NativeWorldSource> bindings;
    bindings.reserve(size_t(count));
    // Membership is stable only for this joined serial capture. SourceIndex
    // and every provider revision/readiness check below still run per entity.
    CaptureOwnerMemo ownerMemo;
    auto *profile=activeNativeCaptureProfile;
    uint64_t bindingEntitySequence=0,bindingSurfaceSequence=0;
    for (int slot = 0; slot < world_.world_->CleanEntityDefCount(); ++slot) {
      auto *e = world_.world_->ReadCleanEntityDef(slot);
      if (!e)
        continue;
      if(NativeViewWeaponOutside(e->ReadCleanParms(),view,capacity.rootView))continue;
      if (world_.FilteredStaticDiagnostic() && StaticDiagnosticExclude(*e, world_.CorePreview(),&materialSelections))
        continue;
      NativeWorldSource binding;
      if(auto status=BindEntity122(stamp,*e,materialSelections,binding,ownerMemo,bindingEntitySequence,bindingSurfaceSequence))return status;
      bindings.push_back(std::move(binding));
    }
    std::shared_ptr<const OwnedNativeRoot> candidate;
    auto limits=budgets_.admission;
    if(limits.allowNativeSky) {
      std::vector<const idImage *> images;
      for(const auto &binding:bindings)for(const auto &surface:binding.surfaceImages)if(surface.skyIdentity &&
          std::find(images.begin(),images.end(),surface.skyIdentity)==images.end()) {
        if(images.size()>=limits.sky.sources)return Error(AdmissionCode::CapacityExceeded,"Current native sky source capacity exceeded",stamp);
        images.push_back(surface.skyIdentity);
      }
      std::vector<std::shared_ptr<const NativeSkyImage>> copies;
      auto error=SnapshotCurrentSky(stamp,images,limits.sky,copies);if(error)return error;
      for(auto &binding:bindings)for(auto &surface:binding.surfaceImages)if(surface.skyIdentity)
        surface.sky=copies.at(size_t(std::find(images.begin(),images.end(),surface.skyIdentity)-images.begin()));
    }
    limits.retainedOwnedPayloadBytes = capacity.retainedOwnedPayloadBytes;
    limits.availableRootSlots = capacity.availableRootSlots;
    phase.Stop();
    shadowLease.Arm(&world_,this,root,&view,bindings.data(),bindings.size());
    auto status = world_.Capture(root, view, bindings.data(), bindings.size(),
                                 limits, budgets_.captureScratchBytes,
                                 candidate, gameLights, portal, capacity.rootView);
    if (status)
      return status;
    phase.Next(&NativeCaptureProfile::sourcePublishUs);
    for (size_t i = 0; i < candidate->products.size(); ++i)
      if (candidate->products[i]->completedEmptyStaticArea)
        continue;
      else if (!candidate->products[i]->surfaceMaterials.empty()) {
        const auto &geometry = candidate->products[i]->geometryRevision;
        // Bind supplied this exact current owner; whole-root admission has
        // validated its native revision during the uninterrupted serial lease.
        // An unchanged immutable receipt needs no provider write-back/search.
        if (geometry && geometry == bindings[i].readyGeometryRevision &&
            geometry->Source() == bindings[i].source) {
          if (auto *p = activeNativeCaptureProfile) ++p->geometryPublicationReuses;
          continue;
        }
        if (auto *p = activeNativeCaptureProfile) ++p->geometryPublications;
        status = world_.sources_->PublishGeometry(
            candidate->products[i]->geometryRevision);
        if (status) {
          status.root = stamp;
          status.entity = candidate->snapshot.instances[i].handle;
          return status;
        }
      } else if (!candidate->products[i]->sourceRevision) {
        status = world_.sources_->Publish(candidate->products[i],
                                          bindings[i].imageIdentity);
        if (status) {
          status.root = stamp;
          status.entity = candidate->snapshot.instances[i].handle;
          return status;
        }
      }
    out = std::move(candidate);
    shadowLease.Complete();
    return {};
  } catch (const std::bad_alloc &) {
    return Error(AdmissionCode::AllocationExhausted,
                 "Complete source binding allocation is unavailable", stamp);
  }
}
} // namespace renderer_clean
