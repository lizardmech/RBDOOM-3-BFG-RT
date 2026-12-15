// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "ConnectedFramePreparation.h"
#include "NativeFrontendController.h"
#include "../../idlib/ParallelJobList.h"
#include "StaticWorldGpu.h"
#include "NativeOwnedAllocationPlans.h"
#include "NativeAllocationAudit.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cfenv>
#include <cerrno>
#include <cstring>
#include <thread>
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
#endif
namespace renderer_clean::connected {
namespace detail {
struct UvCategory89Access {
  static AdmissionError Build(std::shared_ptr<const OwnedNativeRoot> root,std::shared_ptr<const PreparedStaticWorld> previous,
      const StaticPrepareLimits &limits,std::unique_ptr<PreparedStaticUvDraft> &out) {return PreparedStaticUvDraft::Build(std::move(root),std::move(previous),limits,out);}
  static AdmissionError Metadata(std::shared_ptr<const OwnedNativeRoot> root,std::shared_ptr<const PreparedStaticWorld> previous,
      const StaticPrepareLimits &limits,std::shared_ptr<PreparedStaticWorld> &out) {return PreparedStaticUvDraft::Metadata(std::move(root),std::move(previous),limits,out);}
  static AdmissionError Finish(std::shared_ptr<const OwnedNativeRoot> root,std::shared_ptr<const PreparedStaticWorld> previous,
      const StaticPrepareLimits &limits,const std::shared_ptr<PreparedStaticWorld> &metadata,
      std::unique_ptr<PreparedStaticUvDraft> &draft,std::shared_ptr<const PreparedStaticWorld> &out) {
    return PreparedStaticUvDraft::Finish(std::move(root),std::move(previous),limits,metadata,draft,out);
  }
  static AdmissionError FinishSerial(std::shared_ptr<const OwnedNativeRoot> root,std::shared_ptr<const PreparedStaticWorld> previous,
      const StaticPrepareLimits &limits,const std::shared_ptr<PreparedStaticWorld> &metadata,std::shared_ptr<const PreparedStaticWorld> &out) {
    return PreparedStaticUvDraft::FinishSerial(std::move(root),std::move(previous),limits,metadata,out);
  }
  static bool Fill(PreparedStaticUvDraft &draft,uint32_t lane,uint32_t lanes,uint64_t &vertices) noexcept {
    return PreparedStaticUvDraft::Fill(draft,lane,lanes,vertices);
  }
};
}
namespace {
thread_local const MaterialUvWorkerDiagnostic *uvWorkerDiagnostic89=nullptr;
struct FpContext89 {
  std::fenv_t environment{};unsigned mxcsr=0;int error=0;bool valid=false;
  uint16_t x87Control=0,x87Status=0;
  static FpContext89 Read() noexcept {
    FpContext89 out;out.error=errno;out.valid=std::fegetenv(&out.environment)==0;
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    out.mxcsr=_mm_getcsr();
    alignas(16) unsigned char state[512];_fxsave64(state);
    std::memcpy(&out.x87Control,state,2);std::memcpy(&out.x87Status,state+2,2);
#endif
    errno=out.error;
    return out;
  }
  bool Apply() const noexcept {
    const bool ok=valid && std::fesetenv(&environment)==0;
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    _mm_setcsr(mxcsr);
#endif
    errno=error;
    return ok && Same(Read());
  }
  bool Same(const FpContext89 &other) const noexcept {
    return valid && other.valid && mxcsr==other.mxcsr && error==other.error &&
        x87Control==other.x87Control && x87Status==other.x87Status &&
        !std::memcmp(&environment,&other.environment,sizeof(environment));
  }
  bool Supported() const noexcept {
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
    return valid && CanonicalX87() && (mxcsr&0x1f80u)==0x1f80u;
#else
    return false;
#endif
  }
  bool CanonicalX87() const noexcept {return valid && x87Control==0x027fu && !x87Status;}
  bool PureKernelExit(const FpContext89 &input) const noexcept {
    return valid && input.valid && (mxcsr&~63u)==(input.mxcsr&~63u) && error==input.error &&
        x87Control==input.x87Control && x87Status==input.x87Status;
  }
};
struct FpScope89 {
  FpContext89 saved;bool active=false,installed=true,restoreOk=true;
  explicit FpScope89(const FpContext89 *input) noexcept {if(input){saved=FpContext89::Read();active=saved.valid;installed=active && input->Apply();if(!installed)Restore();}}
  bool Restore() noexcept {if(!active)return restoreOk;restoreOk=saved.Apply();active=false;return restoreOk;}
  ~FpScope89(){Restore();}
};
using Clock = std::chrono::steady_clock;
uint64_t Nanos() {return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count());}
uint64_t CountBits(uint64_t bits) {uint64_t count=0;for(;bits;bits&=bits-1)++count;return count;}
uint64_t Micros(Clock::time_point start) {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                      Clock::now() - start)
                      .count());
}
AdmissionError JobError(const OwnedNativeRoot *r, AdmissionCode code,
                        const char *why) {
  return {code,
          r ? r->snapshot.stamp : RootStamp{},
          {},
          0,
          0,
          why,
          "Supply current complete products and capacity; no stale reuse or "
          "automatic retry"};
}
struct SourceOwner {
  std::shared_ptr<const PreparedStaticWorld> prepared;
  std::shared_ptr<const PreparedStaticWorld> catalogue;
  std::shared_ptr<const PreparedStaticWorld> membership;
  std::shared_ptr<StaticGpuPlan> plan;
  std::shared_ptr<const PreparedEmission> emission;
  std::shared_ptr<const PreparedSky> sky;
  uint32_t width = 0, height = 0;
  std::atomic<uint64_t> bytes{0};
  std::vector<std::weak_ptr<const PreparedRgbaMaterialPayload>> rgbaPayloads;
  uint32_t rgbaVersionCapacity=0;
};
struct Work {
  uint64_t frame = 0;
  std::shared_ptr<const OwnedNativeRoot> input;
  std::shared_ptr<OwnedNativeRoot> output;
  SourceOwner *sources = nullptr;
  StaticPrepareLimits limits;
  uint32_t width = 0, height = 0;
  uint64_t ownedLimit = 0, retainedBytes = 0, lightReservation = 0;
  uint64_t queueSourceBytes=0,queueSlotBytes=0;
  AdmissionError sourceError, lightError;
  FrameCapacityReport capacity;
  uint32_t gpuSlots=0;
  bool measureDemand=false;
  NativeRootCopyStats thisQueueCopy;
  idParallelJobList *jobs = nullptr;
  bool consumed = true;
  bool nativeCapture = false;
  bool areaEnabled=false;
  uint64_t areaRows=0;
  bool instanceEnabled=false;
  uint64_t instanceBudget=0,meshBudget=0;
  std::unique_ptr<SceneInstancePreparation> instanceDraft;
  std::unique_ptr<SceneMeshPreparation> meshDraft;
  bool uvEnabled=false,uvFork=false,uvForceContextChange=false;
  uint64_t uvSourceBytesBefore=0;
  std::shared_ptr<const PreparedStaticWorld> uvPrevious,uvCatalogue;
  std::shared_ptr<PreparedStaticWorld> uvMetadata;
  std::unique_ptr<PreparedStaticUvDraft> uvDraft;
  AdmissionError uvError;
  FpContext89 uvInitialContext,uvMetadataContext,uvPlanContext,sourceTestContext;
  std::array<FpContext89,2> uvLaneContext{};
  std::array<bool,2> uvLaneReady{},uvLaneMiss{};
  bool uvMetadataMiss=false,uvPlanMiss=false;
  bool uvMetadataRestoreBad=false,uvPlanRestoreBad=false;
  std::array<bool,2> uvLaneRestoreBad{};
  PreparationExecutionTrace trace;
};
// Runs on every exit, including early rejected work and caught exceptions.
struct WorkerTimer {
  Work &work; Clock::time_point start; bool source;
  ~WorkerTimer() {
    if(source && work.uvFork)work.trace.sourcePreludeEndNs=Nanos();
    else if(source) {work.trace.sourceEndNs=Nanos();work.output->timings.sourcePrepareUs=Micros(start);work.output->timings.sourceWorker=!idLib::IsMainThread();}
    else {work.trace.lightEndNs=Nanos();work.output->timings.lightPrepareUs=Micros(start);work.output->timings.lightWorker=!idLib::IsMainThread();}
  }
};
bool ForkMaterialUvs(Work &w,const std::shared_ptr<const PreparedStaticWorld> &catalogue,
    const std::shared_ptr<const PreparedStaticWorld> &previous,uint64_t sourceBytesBefore) {
  if(!w.uvEnabled || Sys_GetCurrentThreadID()==w.trace.queueThread || !previous ||
      previous->RgbaMaterialReceipt() || previous->rgbaMaterials)return false;
  auto context=FpContext89::Read();if(!context.Supported())return false;
  uint64_t base=0,uv=0;
  if(!PreparedStaticUvDraft::Projection(w.input,previous,w.limits,base,uv))return false;
  const auto header=PreparedStaticUvDraft::RequiredBytes(w.input->products.size());
  // Earlier fallible sky/emission work can follow a cache pointer update but
  // precede s.bytes publication. Inspect the actual serialized pinned graph;
  // an atomic published extent alone cannot bound that failed-attempt residue.
  const auto &s=*w.sources;uint64_t oldBound=0;
  auto addOld=[&](uint64_t n){if(n>UINT64_MAX-oldBound)return false;oldBound+=n;return true;};
  const PreparedStaticWorld *seen[3]{};unsigned used=0;
  for(const auto &p:{s.prepared,s.catalogue,s.membership})if(p) {
    bool duplicate=false;for(unsigned i=0;i<used;++i)duplicate|=seen[i]==p.get();
    if(!duplicate){seen[used++]=p.get();if(!addOld(p->ownedPayloadBytes))return false;}
  }
  if((s.plan && !addOld(s.plan->ownedPayloadBytes)) || (s.emission && !addOld(s.emission->ownedBytes)) ||
      (s.sky && !addOld(s.sky->ownedBytes)) || s.rgbaPayloads.capacity()>UINT64_MAX/sizeof(s.rgbaPayloads[0]) ||
      !addOld(uint64_t(s.rgbaPayloads.capacity())*sizeof(s.rgbaPayloads[0])))return false;
  for(const auto &weak:s.rgbaPayloads)if(const auto p=weak.lock()) {
    // Conservative descendant charges deliberately allow repeated catalogue
    // reachability. An oversized estimate declines only this optional fork.
    if(!addOld(p->ownedPayloadBytes) || (p->catalogue && !addOld(p->catalogue->ownedPayloadBytes)))return false;
  }
  oldBound=std::max(oldBound,sourceBytesBefore);
  // An optional scheduling reservation, not a new admission policy. Include
  // the old live source owner, new complete layout/UV output and packet peak.
  // If conservative overlap does not fit, execute the original serial path.
  uint64_t available=w.ownedLimit;
  for(const auto n:{w.retainedBytes,w.input->ownedPayloadBytes,oldBound,base,uv,header,w.lightReservation}) {
    if(n>available)return false;available-=n;
  }
  w.uvPrevious=previous;w.uvCatalogue=catalogue;w.uvSourceBytesBefore=sourceBytesBefore;
  w.uvInitialContext=context;w.uvFork=true;w.trace.uvParallel=1;w.trace.uvDraftBytes=header;
  w.trace.uvOldOwnerBoundBytes=oldBound;w.trace.uvReservationUpperBytes=w.ownedLimit-available;
  return true;
}
void FinishSourceProducts(Work &w,std::shared_ptr<const PreparedStaticWorld> catalogue,
    std::shared_ptr<const PreparedStaticWorld> membership,bool reuse,uint64_t sourceOwnerBytesBefore) {
  auto &s=*w.sources;
    const auto rgba=membership->rgbaMaterials?membership->rgbaMaterials->payload:nullptr;
    if(rgba && std::none_of(s.rgbaPayloads.begin(),s.rgbaPayloads.end(),[&](const auto &p){return p.lock()==rgba;})) {
      if(s.rgbaPayloads.size()>=s.rgbaVersionCapacity) {w.sourceError=JobError(w.input.get(),AdmissionCode::CapacityExhausted,"Live immutable RGBA material payload versions exhausted");return;}
      s.rgbaPayloads.push_back(rgba); // Fixed capacity was reserved before packing.
    }
    auto &owned=w.capacity.owned;
    owned.stamp=w.input->snapshot.stamp;
    owned.certificates=membership->certificatePreparation;
    owned.ownedLimit=w.ownedLimit;owned.planBytes=s.plan->ownedPayloadBytes;
    owned.inputBytes=w.input->ownedPayloadBytes;owned.retainedBytes=w.retainedBytes;
    owned.lightReservation=w.lightReservation;
    owned.queueSourceBytes=w.queueSourceBytes;owned.queueSlotBytes=w.queueSlotBytes;
    owned.sourceOwnerBytesBefore=sourceOwnerBytesBefore;
    owned.catalogueIsBase=catalogue==s.prepared;owned.membershipIsBase=membership==s.prepared;
    owned.catalogueChanged=catalogue!=s.catalogue;owned.membershipChanged=membership!=s.membership;
    owned.catalogueBatches=catalogue->rigidBatches.size();
    uint64_t rgbaBytes=uint64_t(s.rgbaPayloads.capacity())*sizeof(s.rgbaPayloads[0]);
    owned.rgbaRegistryBytes=rgbaBytes;
    for(size_t i=0;i<s.rgbaPayloads.size();++i)if(const auto old=s.rgbaPayloads[i].lock()) {
      ++owned.liveRgbaPayloads;
      uint64_t extra=old==rgba?0:old->ownedPayloadBytes;
      uint64_t oldCatalogueBytes=0;bool oldCatalogueCharged=false;
      const auto &oldCatalogue=old->catalogue;
      if(oldCatalogue && oldCatalogue!=catalogue && oldCatalogue!=s.prepared) {
        bool first=true;for(size_t j=0;j<i;++j)if(const auto earlier=s.rgbaPayloads[j].lock())if(earlier->catalogue==oldCatalogue){first=false;break;}
        if(first) {
          if(oldCatalogue->ownedPayloadBytes>UINT64_MAX-extra) {w.sourceError=JobError(w.input.get(),AdmissionCode::ByteOverflow,"Old RGBA catalogue extent overflow");return;}
          oldCatalogueBytes=oldCatalogue->ownedPayloadBytes;oldCatalogueCharged=true;
          extra+=oldCatalogue->ownedPayloadBytes; // Existing public descendant accounting is conservative.
        }
      }
      if(extra>UINT64_MAX-rgbaBytes) {w.sourceError=JobError(w.input.get(),AdmissionCode::ByteOverflow,"Retained RGBA payload byte extent overflow");return;}
      rgbaBytes+=extra;
      // The original checked sum also bounds each diagnostic subset.
      owned.oldRgbaPayloadBytes+=old==rgba?0:old->ownedPayloadBytes;
      owned.oldRgbaCatalogueBytes+=oldCatalogueBytes;
      owned.oldRgbaCatalogues+=oldCatalogueCharged;
    }
    uint64_t preparedBytes=rgbaBytes;
    auto addPrepared=[&](uint64_t n){if(n>UINT64_MAX-preparedBytes)return false;preparedBytes+=n;return true;};
    if(!addPrepared(s.prepared->ownedPayloadBytes) || !addPrepared(catalogue==s.prepared?0:catalogue->ownedPayloadBytes) ||
       !addPrepared(membership==s.prepared?0:membership->ownedPayloadBytes)) {
      w.sourceError=JobError(w.input.get(),AdmissionCode::ByteOverflow,"Prepared RGBA/source owner extent overflow");return;
    }
    owned.preparedBytes=preparedBytes;owned.basePreparedBytes=s.prepared->ownedPayloadBytes;
    owned.catalogueBytes=catalogue==s.prepared?0:catalogue->ownedPayloadBytes;
    owned.membershipBytes=membership==s.prepared?0:membership->ownedPayloadBytes;
    // The diagnostic total saturates only when the mathematical sum cannot be
    // represented. Admission below retains its original checked differences.
    for(const auto bytes:{preparedBytes,s.plan->ownedPayloadBytes,w.input->ownedPayloadBytes,w.retainedBytes}) {
      if(bytes>UINT64_MAX-owned.totalBytes){owned.totalBytes=UINT64_MAX;owned.totalOverflow=true;}
      else owned.totalBytes+=bytes;
    }
    owned.measured=true;
    if (preparedBytes > w.ownedLimit ||
        s.plan->ownedPayloadBytes > w.ownedLimit - preparedBytes ||
        w.input->ownedPayloadBytes >
            w.ownedLimit - preparedBytes - s.plan->ownedPayloadBytes ||
        w.retainedBytes > w.ownedLimit - preparedBytes -
                              s.plan->ownedPayloadBytes -
                              w.input->ownedPayloadBytes) {
      w.sourceError =
          JobError(w.input.get(), AdmissionCode::CapacityExceeded,
                   "Complete owned CPU preparation exceeds explicit capacity");
      owned.rejected=true;
      if(preparedBytes>w.ownedLimit)owned.firstRejected=PreparationCapacityTerm::PreparedOwners;
      else if(s.plan->ownedPayloadBytes>w.ownedLimit-preparedBytes)owned.firstRejected=PreparationCapacityTerm::Plan;
      else if(w.input->ownedPayloadBytes>w.ownedLimit-preparedBytes-s.plan->ownedPayloadBytes)owned.firstRejected=PreparationCapacityTerm::Input;
      else owned.firstRejected=PreparationCapacityTerm::Retained;
      w.sourceError.observed=owned.totalBytes;w.sourceError.limit=w.ownedLimit;
      return;
    }
    const uint64_t remaining = w.ownedLimit - preparedBytes -
                               s.plan->ownedPayloadBytes -
                               w.input->ownedPayloadBytes - w.retainedBytes;
    if (w.lightReservation > remaining) {
      w.sourceError = JobError(
          w.input.get(), AdmissionCode::CapacityExceeded,
          "Complete source plus current light output exceeds CPU capacity");
      return;
    }
    s.catalogue=std::move(catalogue);s.membership=std::move(membership);
    const uint64_t skyAvailable=remaining-w.lightReservation;
    if(w.input->sky.Enabled()) {
      w.sourceError=RefreshNativeSky(*w.input,*s.membership,skyAvailable,s.sky);
      if(w.sourceError)return;
      if(s.sky->ownedBytes>skyAvailable){w.sourceError=JobError(w.input.get(),AdmissionCode::CapacityExceeded,"Sky CPU payload exceeds available capacity");return;}
      w.output->preparedSky=s.sky;w.output->ownedPayloadBytes+=s.sky->ownedBytes;
    }
    if(w.input->emission.Enabled()) {
      if(!s.emission || !NativeEmissionMatches(*w.input,*s.membership,*s.emission)) {
        w.sourceError=PrepareNativeEmission(*w.input,*s.membership,w.lightReservation,s.emission);
        if(w.sourceError)return;
      }
      w.output->preparedEmission=s.emission;
      w.output->ownedPayloadBytes+=s.emission->ownedBytes;
    }
    s.bytes.store(preparedBytes+s.plan->ownedPayloadBytes);
    if(s.emission)s.bytes.fetch_add(s.emission->ownedBytes);
    if(s.sky)s.bytes.fetch_add(s.sky->ownedBytes);
    w.output->preparedStatic = s.membership;
    w.output->preparedGpuInput = s.plan;
    w.output->timings.sourceReused = reuse;
    if(w.instanceEnabled) {
      w.trace.meshBeginNs=Nanos();
      // The source writer has completed this exact prepared output. Copy only
      // source keys and lifetime owners; the independent row job never reads
      // SourceOwner or any native/product payload.
      try {
        const auto &ready=*w.output->preparedStatic;
        const auto rows=w.output->snapshot.instances.size();
        if(ready.members.size()<=rows) {
          std::vector<PreparedMesh> candidates;candidates.reserve(ready.members.size());
          for(const auto &member:ready.members)if(member.triangleCount)
            candidates.push_back({member.instance.source,member.certificate});
          w.trace.meshCandidates=candidates.size();
          w.meshDraft=SceneMeshPreparation::Build(w.output->snapshot,std::move(candidates),w.limits.members,w.meshBudget);
          if(w.meshDraft)w.trace.meshWorkspaceBytes=w.meshDraft->WorkspaceBytes();
        }
      } catch (...) {w.meshDraft.reset();} // Optional miss retains owner sealing.
      w.trace.meshEndNs=Nanos();
    }
}
void PrepareSources(void *arg) {
  auto &w = *static_cast<Work *>(arg);
  const auto start = Clock::now();
  w.trace.sourceBeginNs=Nanos();w.trace.sourceThread=Sys_GetCurrentThreadID();
  image_lease_audit::OwnedContextScope ownedContext(image_lease_audit::GetOwnedContext(w.input));
  WorkerTimer timer{w,start,true};
  FpScope89 diagnosticContext(w.sourceTestContext.valid?&w.sourceTestContext:nullptr);
  if(!diagnosticContext.installed) {
    w.sourceError=JobError(w.input.get(),AdmissionCode::SourceRevisionUnready,"Diagnostic FP input cannot be installed exactly");return;
  }
  try {
    auto &s = *w.sources;
    const uint64_t sourceOwnerBytesBefore=s.bytes.load();
    const bool reuse = bool(s.prepared);
    if(w.limits.rgbaMaterialVersions && w.limits.rgbaMaterialVersions<3) {
      w.sourceError=JobError(w.input.get(),AdmissionCode::CapacityUnconfigured,"RGBA material versions must be zero or at least three");return;
    }
    if((reuse || s.rgbaVersionCapacity) && s.rgbaVersionCapacity!=w.limits.rgbaMaterialVersions) {
      w.sourceError=JobError(w.input.get(),AdmissionCode::SourceRevisionUnready,"RGBA material version capacity changed within the fixed source owner");return;
    }
    if(!reuse && w.limits.rgbaMaterialVersions) {
      const uint64_t bytes=uint64_t(w.limits.rgbaMaterialVersions)*sizeof(s.rgbaPayloads[0]);
      if(bytes>w.limits.payloadBytes || bytes>w.ownedLimit) {w.sourceError=JobError(w.input.get(),AdmissionCode::CapacityExceeded,"RGBA payload registry exceeds CPU metadata capacity");return;}
      if(s.rgbaPayloads.capacity()<w.limits.rgbaMaterialVersions) {
        std::vector<std::weak_ptr<const PreparedRgbaMaterialPayload>> registry;registry.reserve(w.limits.rgbaMaterialVersions);
        const uint64_t peak=uint64_t(registry.capacity()+s.rgbaPayloads.capacity())*sizeof(registry[0]);
        if(peak>w.limits.payloadBytes || peak>w.ownedLimit) {w.sourceError=JobError(w.input.get(),AdmissionCode::CapacityExceeded,"RGBA payload registry backing overlap exceeds CPU capacity");return;}
        s.rgbaPayloads.swap(registry);
      }
      s.rgbaVersionCapacity=w.limits.rgbaMaterialVersions;
    }
    if(s.plan && s.plan->rgbaMaterialVersions!=s.rgbaVersionCapacity) {
      w.sourceError=JobError(w.input.get(),AdmissionCode::InvalidIdentity,"Public GPU plan changed the fixed RGBA version capacity");return;
    }
    s.rgbaPayloads.erase(std::remove_if(s.rgbaPayloads.begin(),s.rgbaPayloads.end(),[](const auto &p){return p.expired();}),s.rgbaPayloads.end());
    if (reuse && (s.width != w.width || s.height != w.height)) {
      w.sourceError =
          JobError(w.input.get(), AdmissionCode::SourceRevisionUnready,
                   "Connected source catalogue extent changed");
      return; // Unsupported replacement must not repack an entire scene then
              // reject at GPU publication.
    }
    if (!reuse || w.measureDemand) {
      // Complete demand is measured before the first count rejection or any
      // packing/GPU allocation. Keep the report even if preparation rejects.
      w.capacity.allowed=w.limits.skin;
      w.capacity.capturedPayloadBytes=w.input->ownedPayloadBytes;
      w.capacity.sceneError=MeasureSceneDemand(*w.input,w.limits,w.gpuSlots,w.capacity.scene);
      w.sourceError=MeasureMd5Demand(*w.input,w.limits,w.capacity.md5);
      if(w.capacity.md5.complete && w.capacity.md5.owners && w.gpuSlots) {
        w.capacity.bufferError=PlanMd5Buffers(w.limits.skin,w.gpuSlots,w.capacity.buffers);
        const auto &d=w.capacity.md5;
        if(std::max(d.current.vertices,d.bind.vertices)<=UINT32_MAX &&
           std::max(d.current.indices,d.bind.indices)<=UINT32_MAX &&
           d.current.surfaces<=UINT32_MAX && d.current.joints<=UINT32_MAX) {
          auto required=w.limits.skin;
          required.vertices=uint32_t(std::max(d.current.vertices,d.bind.vertices));
          required.indices=uint32_t(std::max(d.current.indices,d.bind.indices));
          required.surfaces=uint32_t(d.current.surfaces);required.joints=uint32_t(d.current.joints);
          w.capacity.minimumBufferError=PlanMd5Buffers(required,w.gpuSlots,w.capacity.minimumBuffers);
        } else w.capacity.minimumBufferError=JobError(w.input.get(),AdmissionCode::ByteOverflow,"MD5 current demand exceeds uint32 arena addressing");
      }
      if(w.sourceError)return;
      if(w.capacity.sceneError){w.sourceError=w.capacity.sceneError;return;}
      // Every row has already been measured. Exact shortfalls reject before
      // geometry/texture payload packing; conservative bounds never reject a
      // root that might deduplicate or discard zero-area emitters successfully.
      for(const auto &d:w.capacity.scene.limits)if(!d.upperBound && d.required>d.allowed) {
        w.sourceError={AdmissionCode::CapacityExceeded,w.input->snapshot.stamp,{},d.required,d.allowed,
          d.name,"Supply explicit capacity for the complete measured root; see all consolidated demand rows"};
        return;
      }
      if(w.capacity.bufferError){w.sourceError=w.capacity.bufferError;w.sourceError.root=w.input->snapshot.stamp;return;}
    }
    if (!reuse) {
      // Reserve conservative space for both immutable packing and its CPU
      // upload plan within the caller's existing explicit owned-payload cap.
      if (w.input->ownedPayloadBytes > w.ownedLimit ||
          w.retainedBytes > w.ownedLimit - w.input->ownedPayloadBytes) {
        w.sourceError = JobError(
            w.input.get(), AdmissionCode::CapacityExceeded,
            "Captured plus retained CPU payload exceeds explicit capacity");
        return;
      }
      const uint64_t available =
          w.ownedLimit - w.input->ownedPayloadBytes - w.retainedBytes;
      if (w.lightReservation > available) {
        w.sourceError =
            JobError(w.input.get(), AdmissionCode::CapacityExceeded,
                     "Current light output exceeds explicit CPU capacity");
        return;
      }
      auto limits = w.limits;
      limits.payloadBytes =
          std::min(limits.payloadBytes, (available - w.lightReservation) / 3);
      if (!limits.payloadBytes) {
        w.sourceError =
            JobError(w.input.get(), AdmissionCode::CapacityExceeded,
                     "No capacity for immutable source and upload products");
        return;
      }
      std::shared_ptr<const PreparedStaticWorld> prepared;
      w.sourceError = PrepareStaticWorld(*w.input, limits, prepared, true);
      if (w.sourceError)
        return;
      if (w.limits.rigidArena.Enabled()) {
        w.sourceError=CheckRigidArena(w.input->snapshot.stamp,w.limits.rigidArena,
                                      prepared->compact.extent,prepared->indices.size());
        if(w.sourceError)return;
      }
      auto plan = std::make_shared<StaticGpuPlan>(*w.input, prepared, w.width,
                                                  w.height, &w.limits);
      s.prepared = std::move(prepared);
      s.catalogue = s.prepared;
      s.membership = s.prepared;
      s.plan = std::move(plan);
      s.width = w.width;
      s.height = w.height;
      s.bytes.store(s.prepared->ownedPayloadBytes + s.plan->ownedPayloadBytes);
    }
    auto catalogue=s.catalogue;
    auto membership=s.membership;
    if (!StaticPreparationMatches(*w.input, *membership)) {
      if(StaticPreparationUvVariantMatches(*w.input,*membership)) {
        if(ForkMaterialUvs(w,catalogue,membership,sourceOwnerBytesBefore))return;
        w.sourceError=PrepareStaticUvVariant(*w.input,membership,w.limits,membership);
        if(w.sourceError)return;
      } else {
      w.sourceError=PrepareRigidSources(*w.input,catalogue,w.limits,catalogue);
      if(w.sourceError)return;
      w.sourceError =
          PrepareStaticMembership(*w.input, catalogue, w.limits, membership,s.membership.get());
      if(w.sourceError && w.limits.rgbaMaterialVersions) {
        const bool share=s.membership && s.membership->rgbaMaterials &&
          s.membership->rgbaMaterials->payload->catalogue==catalogue &&
          StaticPreparationUvVariantMatches(*w.input,*s.membership);
        if(!share && s.rgbaPayloads.size()>=s.rgbaVersionCapacity) {
          w.sourceError=JobError(w.input.get(),AdmissionCode::CapacityExhausted,"Live immutable RGBA material payload versions exhausted");return;
        }
        auto rgbaLimits=w.limits;uint64_t available=w.ownedLimit;
        auto reserve=[&](uint64_t bytes){if(bytes>available)return false;available-=bytes;return true;};
        bool fits=reserve(w.retainedBytes) && reserve(w.input->ownedPayloadBytes) && reserve(w.lightReservation) &&
          reserve(s.prepared->ownedPayloadBytes) && reserve(s.plan->ownedPayloadBytes) &&
          reserve(catalogue==s.prepared?0:catalogue->ownedPayloadBytes) &&
          reserve(uint64_t(s.rgbaPayloads.capacity())*sizeof(s.rgbaPayloads[0]));
        // The old cache remains alive while the new root is constructed. Its
        // current payload is part of the membership charge; all other live
        // payloads are charged once through the fixed weak-owner registry.
        const auto oldCurrent=s.membership && s.membership->rgbaMaterials?s.membership->rgbaMaterials->payload:nullptr;
        if(s.membership!=s.prepared)fits=fits && reserve(s.membership->ownedPayloadBytes);
        if(s.catalogue!=catalogue && s.catalogue!=s.prepared)fits=fits && reserve(s.catalogue->ownedPayloadBytes);
        for(size_t i=0;i<s.rgbaPayloads.size();++i)if(const auto old=s.rgbaPayloads[i].lock()) {
          if(old->catalogue!=catalogue && old->catalogue!=s.prepared && old->catalogue!=s.catalogue) {
            bool first=true;for(size_t j=0;j<i;++j)if(const auto earlier=s.rgbaPayloads[j].lock())if(earlier->catalogue==old->catalogue){first=false;break;}
            if(first)fits=fits && reserve(old->catalogue->ownedPayloadBytes);
          }
        }
        for(const auto &p:s.rgbaPayloads)if(const auto old=p.lock())if(old!=oldCurrent)fits=fits && reserve(old->ownedPayloadBytes);
        if(!fits) {w.sourceError=JobError(w.input.get(),AdmissionCode::CapacityExceeded,"Live old owners leave no CPU RGBA preparation capacity");return;}
        rgbaLimits.payloadBytes=std::min(rgbaLimits.payloadBytes,available);
        w.sourceError=PrepareStaticRgbaMaterialVariant(*w.input,catalogue,rgbaLimits,membership,s.membership.get());
      }
      if (w.sourceError)return;
      }
    }
    FinishSourceProducts(w,std::move(catalogue),std::move(membership),reuse,sourceOwnerBytesBefore);
  } catch (const AdmissionError &e) {
    w.sourceError=e;
  } catch (const std::exception &) {
    w.sourceError = JobError(w.input.get(), AdmissionCode::AllocationExhausted,
                             "Immutable source preparation failed");
  }
}
void PrepareUvMetadata89(void *arg) {
  auto &w=*static_cast<Work*>(arg);if(!w.uvFork)return;
  w.trace.uvMetadataBeginNs=Nanos();w.trace.uvMetadataThread=Sys_GetCurrentThreadID();
  if(!FpContext89::Read().CanonicalX87()){w.uvMetadataMiss=true;w.trace.uvMetadataEndNs=Nanos();return;}
  FpScope89 context(&w.uvInitialContext);
  if(!context.installed){w.uvMetadataMiss=true;w.uvMetadataRestoreBad=!context.restoreOk;w.trace.uvMetadataEndNs=Nanos();return;}
  image_lease_audit::OwnedContextScope ownedContext(image_lease_audit::GetOwnedContext(w.input));
  try {w.sourceError=detail::UvCategory89Access::Metadata(w.input,w.uvPrevious,w.limits,w.uvMetadata);}
  catch(const AdmissionError &e){w.sourceError=e;}
  catch(const std::exception &){w.sourceError=JobError(w.input.get(),AdmissionCode::AllocationExhausted,"Current UV metadata category allocation failed");}
  if(w.uvForceContextChange && !w.sourceError)errno=EDOM==w.uvInitialContext.error?ERANGE:EDOM;
  w.uvMetadataContext=FpContext89::Read();w.trace.uvMetadataFpRestored=context.Restore();
  if(!w.trace.uvMetadataFpRestored)w.uvMetadataRestoreBad=true;
  w.trace.uvMetadataEndNs=Nanos();
}
void PrepareUvPlan89(void *arg) {
  auto &w=*static_cast<Work*>(arg);if(!w.uvFork)return;
  w.trace.uvBeginNs=w.trace.uvPlanBeginNs=Nanos();w.trace.uvThread=w.trace.uvPlanThread=Sys_GetCurrentThreadID();
  if(!FpContext89::Read().CanonicalX87()){w.uvPlanMiss=true;w.trace.uvEndNs=w.trace.uvPlanEndNs=Nanos();return;}
  FpScope89 context(&w.uvInitialContext);
  if(!context.installed){w.uvPlanMiss=true;w.uvPlanRestoreBad=!context.restoreOk;w.trace.uvEndNs=w.trace.uvPlanEndNs=Nanos();return;}
  image_lease_audit::OwnedContextScope ownedContext(image_lease_audit::GetOwnedContext(w.input));
  try {w.uvError=detail::UvCategory89Access::Build(w.input,w.uvPrevious,w.limits,w.uvDraft);}
  catch(const AdmissionError &e){w.uvError=e;}
  catch(const std::exception &){w.uvError=JobError(w.input.get(),AdmissionCode::AllocationExhausted,"Current UV plan category allocation failed");}
  w.uvPlanContext=FpContext89::Read();w.trace.uvPlanFpRestored=context.Restore();
  if(!w.trace.uvPlanFpRestored)w.uvPlanRestoreBad=true;
  w.trace.uvEndNs=w.trace.uvPlanEndNs=Nanos();
}
void PrepareUvLane89(Work &w,unsigned lane) {
  if(!w.uvFork || w.uvError || !w.uvDraft || w.uvPlanMiss)return;
  w.trace.uvLaneBeginNs[lane]=Nanos();w.trace.uvLaneThread[lane]=Sys_GetCurrentThreadID();
  if(!FpContext89::Read().CanonicalX87()){w.uvLaneMiss[lane]=true;w.trace.uvLaneEndNs[lane]=Nanos();return;}
  FpScope89 context(&w.uvInitialContext);
  if(!context.installed){w.uvLaneMiss[lane]=true;w.uvLaneRestoreBad[lane]=!context.restoreOk;w.trace.uvLaneEndNs[lane]=Nanos();return;}
  // Pure range kernel: no allocation, clock, native callback or owner change.
  // Each half preserves original surface and expression order at every vertex.
  w.uvLaneReady[lane]=detail::UvCategory89Access::Fill(*w.uvDraft,lane,2,w.trace.uvLaneVertices[lane]);
  w.uvLaneContext[lane]=FpContext89::Read();w.trace.uvLaneFpRestored[lane]=context.Restore();
  if(!w.trace.uvLaneFpRestored[lane])w.uvLaneRestoreBad[lane]=true;
  w.trace.uvLaneEndNs[lane]=Nanos();
}
void PrepareUvLane089(void *arg){PrepareUvLane89(*static_cast<Work*>(arg),0);}
void PrepareUvLane189(void *arg){PrepareUvLane89(*static_cast<Work*>(arg),1);}
void RestartSerialSources89(Work &w) {
  const auto begin=w.trace.sourceBeginNs,thread=w.trace.sourceThread;
  w.uvDraft.reset();w.uvMetadata.reset();w.uvPrevious.reset();w.uvCatalogue.reset();
  w.sourceError={};w.uvError={};w.uvFork=false;w.uvEnabled=false;w.sourceTestContext={};
  w.trace.uvParallel=0;w.trace.uvContextFallback=1;w.trace.uvSerialRestart=1;
  w.trace.uvCopiedBytes=w.trace.uvAllocatedPlanes=w.trace.uvReusedPlanes=0;
  // No failed context transport is reused. This is the complete original
  // algorithm on its actual executing worker under that worker's own state.
  // The warm prelude published no payload; weak-expiry cleanup is idempotent.
  PrepareSources(&w);w.trace.sourceBeginNs=begin;w.trace.sourceThread=thread;
}
void FinishUvSources89(void *arg) {
  auto &w=*static_cast<Work*>(arg);if(!w.uvFork)return;
  w.trace.sourceFinishBeginNs=Nanos();w.trace.sourceFinishThread=Sys_GetCurrentThreadID();
  w.trace.uvEndNs=std::max({w.trace.uvPlanEndNs,w.trace.uvLaneEndNs[0],w.trace.uvLaneEndNs[1]});
  w.trace.uvNumericFpRestored=w.trace.uvLaneFpRestored[0] && w.trace.uvLaneFpRestored[1];
  struct Timer {Work &w;~Timer(){w.trace.sourceEndNs=Nanos();w.output->timings.sourcePrepareUs=(w.trace.sourceEndNs-w.trace.sourceBeginNs)/1000;
    w.output->timings.sourceWorker=w.trace.sourceThread!=w.trace.queueThread;
    w.uvDraft.reset();w.uvMetadata.reset();w.uvPrevious.reset();w.uvCatalogue.reset();}} timer{w};
  if(w.uvMetadataRestoreBad || w.uvPlanRestoreBad || w.uvLaneRestoreBad[0] || w.uvLaneRestoreBad[1]) {
    w.sourceError=JobError(w.input.get(),AdmissionCode::SourceRevisionUnready,"Material category worker FP state could not be restored");return;
  }
  if(w.uvMetadataMiss || w.uvPlanMiss || w.uvLaneMiss[0] || w.uvLaneMiss[1] || !FpContext89::Read().CanonicalX87()) {
    RestartSerialSources89(w);return;
  }
  // Metadata is the original reached prefix. Its error always wins; any plan
  // or arithmetic error replays the original serial UV phase from this state.
  FpScope89 context(&w.uvMetadataContext);
  if(!context.installed){
    if(!context.restoreOk)w.sourceError=JobError(w.input.get(),AdmissionCode::SourceRevisionUnready,"Material continuation FP state could not be restored");
    else RestartSerialSources89(w);
    return;
  }
  struct ObserveRestore {
    Work &w;FpScope89 &context;
    ~ObserveRestore(){w.trace.uvFinishFpRestored=context.Restore();
      if(!w.trace.uvFinishFpRestored)w.sourceError=JobError(w.input.get(),AdmissionCode::SourceRevisionUnready,
          "Material continuation FP state could not be restored; prepared output was not published");}
  } observeRestore{w,context};
  image_lease_audit::OwnedContextScope ownedContext(image_lease_audit::GetOwnedContext(w.input));
  try {
    if(w.sourceError){w.uvDraft.reset();return;}
    const bool numeric=w.uvMetadataContext.Same(w.uvInitialContext) && w.uvPlanContext.Same(w.uvInitialContext) &&
        !w.uvError && w.uvDraft && w.uvLaneReady[0] && w.uvLaneReady[1] &&
        w.uvLaneContext[0].PureKernelExit(w.uvInitialContext) && w.uvLaneContext[1].PureKernelExit(w.uvInitialContext);
    std::shared_ptr<const PreparedStaticWorld> membership;
    if(!numeric) {
      w.trace.uvContextFallback=1;w.uvDraft.reset();
      w.sourceError=detail::UvCategory89Access::FinishSerial(w.input,w.uvPrevious,w.limits,w.uvMetadata,membership);
    } else {
#if defined(_WIN64) && defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
      // Only successful masked SSE kernels' sticky exception bits commute.
      // Every other control, errno and raw x87 state was required unchanged.
      _mm_setcsr(w.uvInitialContext.mxcsr | (w.uvLaneContext[0].mxcsr&63u) | (w.uvLaneContext[1].mxcsr&63u));
#endif
      w.sourceError=detail::UvCategory89Access::Finish(w.input,w.uvPrevious,w.limits,w.uvMetadata,w.uvDraft,membership);
      if(w.sourceError.code==AdmissionCode::InvalidIdentity) {
        w.trace.uvContextFallback=1;w.uvDraft.reset();
        if(!w.uvMetadataContext.Apply()){
          if(!context.Restore())w.sourceError=JobError(w.input.get(),AdmissionCode::SourceRevisionUnready,"Material continuation FP state could not be restored");
          else RestartSerialSources89(w);
          return;
        }
        w.sourceError=detail::UvCategory89Access::FinishSerial(w.input,w.uvPrevious,w.limits,w.uvMetadata,membership);
      }
    }
    if(w.sourceError)return;
    if(membership->materialUvs) {
      w.trace.uvCopiedBytes=membership->materialUvs->copiedBytes;
      w.trace.uvAllocatedPlanes=membership->materialUvs->allocatedPlanes;
      w.trace.uvReusedPlanes=membership->materialUvs->reusedPlanes;
    }
    // Close all extra mutable/old-layout pins before the fallible sky/emission
    // tail, matching the serial cache-replacement lifetime and allocation peak.
    auto catalogue=std::move(w.uvCatalogue);
    w.uvPrevious.reset();w.uvMetadata.reset();w.uvDraft.reset();
    const auto previousRetained=w.retainedBytes;
    struct Restore {uint64_t &value;uint64_t old;~Restore(){value=old;}} restore{w.retainedBytes,previousRetained};
    w.retainedBytes+=w.trace.uvDraftBytes;
    FinishSourceProducts(w,std::move(catalogue),std::move(membership),true,w.uvSourceBytesBefore);
  }catch(const AdmissionError &e){w.sourceError=e;}
  catch(const std::exception &){w.sourceError=JobError(w.input.get(),AdmissionCode::AllocationExhausted,"Current UV source continuation allocation failed");}
}
void PrepareLights(void *arg) {
  auto &w = *static_cast<Work *>(arg);
  const auto start = Clock::now();
  w.trace.lightBeginNs=Nanos();w.trace.lightThread=Sys_GetCurrentThreadID();
  image_lease_audit::OwnedContextScope ownedContext(image_lease_audit::GetOwnedContext(w.input));
  WorkerTimer timer{w,start,false};
  try {
    if (w.input->ownedPayloadBytes > w.ownedLimit ||
        w.retainedBytes > w.ownedLimit - w.input->ownedPayloadBytes ||
        w.lightReservation >
            w.ownedLimit - w.input->ownedPayloadBytes - w.retainedBytes) {
      w.lightError =
          JobError(w.input.get(), AdmissionCode::CapacityExceeded,
                   "Current light packing exceeds explicit CPU capacity");
      return;
    }
    const auto lightBody=image_lease_audit::OwnedTrackingActive()?owned_output::Sum({
        image_lease_audit::PlanVectorBytes<SphereLightRecord>(w.input->lights.size()),
        image_lease_audit::PlanVectorBytes<uint32_t>(w.input->lights.size())}):0;
    auto lights = image_lease_audit::MakeSharedOwned<SphereLightTable>(lightBody);
    if (!PackSphereLights(w.input->lights, {}, *lights))
      w.lightError = JobError(w.input.get(), AdmissionCode::InvalidEvaluation,
                              "Current immutable sphere preparation failed");
    else
      w.output->preparedLights = std::move(lights);
  } catch (const std::exception &) {
    w.lightError = JobError(w.input.get(), AdmissionCode::AllocationExhausted,
                            "Current light preparation allocation failed");
  }
}
void PrepareOwnedAreas(void *arg) {
  auto &w=*static_cast<Work*>(arg);
  w.trace.areaBeginNs=Nanos();w.trace.areaThread=Sys_GetCurrentThreadID();
  // Only the immutable queued input. In particular, no SourceOwner catalogue,
  // membership or plan may be observed while its ordered writer is running.
  for(size_t row=0;row<std::min<size_t>(64,w.input->products.size());++row)
    if(ValidateOwnedAreaStructure(w.input->products[row],w.input->filteredStaticDiagnostic))
      w.areaRows|=uint64_t(1)<<row;
  w.trace.areaRows=CountBits(w.areaRows);w.trace.areaEndNs=Nanos();
}
void PrepareCurrentInstances(void *arg) {
  auto &w=*static_cast<Work*>(arg);
  w.trace.instanceBeginNs=Nanos();w.trace.instanceThread=Sys_GetCurrentThreadID();
  // Queue deep-copied these plain snapshot values before dispatch. Other jobs
  // write only disjoint preparation/timing fields of the private output root.
  w.instanceDraft=SceneInstancePreparation::Build(w.output->snapshot,w.limits.members,w.instanceBudget);
  if(w.instanceDraft) {
    w.trace.instanceRows=w.instanceDraft->Rows();
    w.trace.instanceWorkspaceBytes=w.instanceDraft->WorkspaceBytes();
  }
  w.trace.instanceEndNs=Nanos();
}
REGISTER_PARALLEL_JOB(PrepareCurrentInstances, "clean current instance publication storage");
REGISTER_PARALLEL_JOB(PrepareSources,
                      "clean immutable geometry/material source owner");
REGISTER_PARALLEL_JOB(PrepareLights, "clean current immutable sphere owner");
REGISTER_PARALLEL_JOB(PrepareOwnedAreas, "clean privately owned area records");
REGISTER_PARALLEL_JOB(PrepareUvMetadata89,"clean current UV membership metadata");
REGISTER_PARALLEL_JOB(PrepareUvPlan89,"clean current material UV plan");
REGISTER_PARALLEL_JOB(PrepareUvLane089,"clean material UV first vertex half");
REGISTER_PARALLEL_JOB(PrepareUvLane189,"clean material UV second vertex half");
REGISTER_PARALLEL_JOB(FinishUvSources89,"clean ordered UV source continuation");
} // namespace
MaterialUvWorkerDiagnosticScope::MaterialUvWorkerDiagnosticScope(const MaterialUvWorkerDiagnostic &value) noexcept
    :previous_(uvWorkerDiagnostic89){uvWorkerDiagnostic89=&value;}
MaterialUvWorkerDiagnosticScope::~MaterialUvWorkerDiagnosticScope(){uvWorkerDiagnostic89=previous_;}
struct FramePreparation::State {
  SourceOwner sources;
  std::array<Work, 2> slots;
  idParallelJobList *last = nullptr;
  bool measureNextRoot = false;
  bool cancelled = false;
  bool areaEnabled=true,instanceEnabled=true,uvEnabled=true;
  PreparationAttemptProfile profile;
  enum class Finish { Accepted, Rejected, Discarded, Cancelled };
  void Harvest(const Work &w,Finish finish) {
    if (!w.output || !w.output->timings.captureProfile.enabled) return;
    auto &p=profile;const auto &t=w.output->timings;
    switch(finish) {
      case Finish::Accepted: ++p.accepted;break;
      case Finish::Rejected: ++p.rejected;p.rejectedSourceUs+=t.sourcePrepareUs;p.rejectedLightUs+=t.lightPrepareUs;break;
      case Finish::Discarded: ++p.discarded;break;
      case Finish::Cancelled: ++p.cancelled;break;
    }
    p.sourceUs+=t.sourcePrepareUs;p.lightUs+=t.lightPrepareUs;
    p.queueCopies.Add(w.thisQueueCopy);
    const auto &x=w.trace;
    p.areaNs+=x.areaEndNs-x.areaBeginNs;p.areaRows+=x.areaRows;p.receiptRows+=x.receiptRows;
    p.queueOwnerNs+=x.queueOwnerNs;p.takeOwnerNs+=x.takeOwnerNs;p.joinNs+=x.joinNs;
    auto first=std::min(x.sourceBeginNs,x.lightBeginNs);
    if(x.areaBeginNs)first=std::min(first,x.areaBeginNs);
    if(x.instanceBeginNs)first=std::min(first,x.instanceBeginNs);
    const auto last=std::max({x.sourceEndNs,x.lightEndNs,x.areaEndNs,x.instanceEndNs});
    p.workerSpanNs+=last-first;p.queueToWorkersNs+=last-x.queueBeginNs;
    const auto overlapBegin=std::max(x.sourceBeginNs,x.areaBeginNs);
    const auto overlapEnd=std::min(x.sourceEndNs,x.areaEndNs);
    if(x.areaBeginNs && overlapEnd>overlapBegin)p.sourceAreaOverlapNs+=overlapEnd-overlapBegin;
    p.instanceNs+=x.instanceEndNs-x.instanceBeginNs;p.instanceRows+=x.instanceRows;
    p.instanceDeliveredRows+=x.instanceDeliveredRows;p.instanceBindNs+=x.instanceBindNs;
    p.meshIndexNs+=x.meshEndNs-x.meshBeginNs;
    const auto instanceOverlapBegin=std::max(x.sourceBeginNs,x.instanceBeginNs);
    const auto instanceOverlapEnd=std::min(x.sourceEndNs,x.instanceEndNs);
    if(x.instanceBeginNs && instanceOverlapEnd>instanceOverlapBegin)p.sourceInstanceOverlapNs+=instanceOverlapEnd-instanceOverlapBegin;
  }
};
FramePreparation::FramePreparation(bool ownedAreaWorkers,bool currentInstanceWorkers,bool materialUvWorkers) : state_(std::make_unique<State>()) {
  state_->areaEnabled=ownedAreaWorkers;state_->instanceEnabled=currentInstanceWorkers;state_->uvEnabled=materialUvWorkers;
  for (auto &w : state_->slots) {
    w.sources = &state_->sources;
    w.jobs = parallelJobManager->AllocJobList(
        JOBLIST_UTILITY, JOBLIST_PRIORITY_HIGH, 9, 3, nullptr);
  }
}
void FramePreparation::SetOwnedAreaWorkers(bool enabled) noexcept {state_->areaEnabled=enabled;}
void FramePreparation::SetCurrentInstanceWorkers(bool enabled) noexcept {state_->instanceEnabled=enabled;}
void FramePreparation::SetMaterialUvWorkers(bool enabled) noexcept {state_->uvEnabled=enabled;}
FramePreparation::~FramePreparation() {
  Cancel();
  for (auto &w : state_->slots)
    parallelJobManager->FreeJobList(w.jobs);
}
AdmissionError FramePreparation::Queue(
    uint64_t frame, std::shared_ptr<const OwnedNativeRoot> root,
    StaticPrepareLimits limits, uint32_t width, uint32_t height,
    uint64_t ownedLimit, uint64_t retainedBytes,uint32_t gpuSlots) {
  // A queue attempt may repopulate owned state after a prior cancellation.
  state_->cancelled = false;
  auto &w = state_->slots[frame % 2];
  const bool profiled=root && root->timings.captureProfile.enabled;
  auto rejectQueue=[&](AdmissionError error) {
    if(profiled)++state_->profile.queueRejected;
    return error;
  };
  if (!root || !w.consumed) {
    return rejectQueue(JobError(root.get(), AdmissionCode::CapacityExhausted,
                    "Two immutable CPU frame slots exhausted"));
  }
  if (!w.jobs->TryWait()) {
    return rejectQueue(JobError(root.get(), AdmissionCode::CapacityExhausted,
                    "CPU frame slot still has a preparation reader"));
  }
  // Reserve output by the captured count, including inactive-record capacity.
  // This is CPU payload accounting, separate from the GPU scope and native
  // data.
  if (root->lights.size() > UINT64_MAX / 120)
    return rejectQueue(JobError(root.get(), AdmissionCode::ByteOverflow,
                    "Current light output extent overflow"));
  w.lightReservation = uint64_t(root->lights.size()) * 120;
  if(root->emission.Enabled()) {
    const uint64_t count=root->emission.triangles;
    // Triangle, replay, remap/CDF/lookup and material preparation reservation.
    if(root->emissionMaterialCount>(UINT64_MAX-count*1024-sizeof(PreparedEmission))/sizeof(EmissionMaterialUpdate))
      return rejectQueue(JobError(root.get(),AdmissionCode::ByteOverflow,"Emissive material reservation overflow"));
    const uint64_t extra=count*1024+root->emissionMaterialCount*sizeof(EmissionMaterialUpdate)+sizeof(PreparedEmission);
    if(!root->emission.Valid() || extra>UINT64_MAX-w.lightReservation)
      return rejectQueue(JobError(root.get(),AdmissionCode::CapacityUnconfigured,"Invalid explicit emissive preparation capacity"));
    w.lightReservation+=extra;
  }
  // Observe only main-thread slot inputs and the atomic published source
  // extent. A dependency-ordered earlier worker may finish after this snapshot;
  // neither value is subtracted from the caller-supplied retained charge.
  w.queueSourceBytes=state_->sources.bytes.load();w.queueSlotBytes=0;
  for(const auto &slot:state_->slots)if(slot.input) {
    for(const auto bytes:{slot.input->ownedPayloadBytes,slot.lightReservation})
      w.queueSlotBytes=bytes>UINT64_MAX-w.queueSlotBytes?UINT64_MAX:w.queueSlotBytes+bytes;
  }
  w.input = std::move(root);
  const bool profileCopy=w.input->timings.captureProfile.enabled;
  const auto copyStart=profileCopy ? Clock::now() : Clock::time_point{};
  image_lease_audit::OwnedContextScope queueContext(image_lease_audit::GetOwnedContext(w.input));
  try { detail::CopyQueuedRoot(w.input,w.output,[](const OwnedNativeRoot &source) {
    return CloneOwnedNativeRoot(source);
  }); }
  catch (...) {if(profileCopy)++state_->profile.queueRejected;throw;}
  w.thisQueueCopy={};
  if(profileCopy) {
    NativeCaptureProfile cost;cost.enabled=true;
    RecordNativeRootCopy(cost,NativeRootCopyPhase::Queue,*w.input,
        uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-copyStart).count()));
    w.thisQueueCopy=cost.rootCopies[static_cast<size_t>(NativeRootCopyPhase::Queue)];
    w.output->timings.captureProfile.rootCopies[static_cast<size_t>(NativeRootCopyPhase::Queue)].Add(w.thisQueueCopy);
  }
  w.frame = frame;
  w.limits = limits;
  w.ownedLimit = ownedLimit;
  w.retainedBytes = retainedBytes;
  w.width = width;
  w.height = height;
  w.sourceError = {};
  w.lightError = {};
  w.capacity={};w.gpuSlots=gpuSlots;
  w.measureDemand=state_->measureNextRoot;
  state_->measureNextRoot=false;
  w.consumed = false;
  w.nativeCapture = false;
  w.areaRows=0;w.areaEnabled=state_->areaEnabled;
  w.trace={};w.trace.queueBeginNs=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(copyStart.time_since_epoch()).count());
  if(!profileCopy)w.trace.queueBeginNs=Nanos();
  w.trace.queueThread=Sys_GetCurrentThreadID();
  w.instanceDraft.reset();w.meshDraft.reset();
  w.uvFork=false;w.uvEnabled=false;w.uvPrevious.reset();w.uvCatalogue.reset();w.uvMetadata.reset();w.uvDraft.reset();w.uvError={};
  w.uvMetadataMiss=w.uvPlanMiss=false;w.uvLaneMiss={};w.uvLaneReady={};w.uvLaneContext={};
  w.uvMetadataRestoreBad=w.uvPlanRestoreBad=false;w.uvLaneRestoreBad={};
  w.sourceTestContext={};w.uvForceContextChange=false;
  if(uvWorkerDiagnostic89) {
    if(uvWorkerDiagnostic89->inheritOwnerFp)w.sourceTestContext=FpContext89::Read();
    w.uvForceContextChange=uvWorkerDiagnostic89->forceMetadataFpChange;
  }
  if(state_->uvEnabled && parallelJobManager->GetNumProcessingUnits()>1) {
    uint64_t vertices=0;
    for(const auto &p:w.input->products)if(p) {
      const auto count=p->GeometryData().vertices.size();
      if(count>UINT64_MAX-vertices){vertices=0;break;}vertices+=count;
    }
    w.uvEnabled=vertices>=16384;
  }
  w.instanceBudget=w.meshBudget=0;w.instanceEnabled=false;
  const auto rows=w.output->snapshot.instances.size();
  const auto currentBytes=SceneInstancePreparation::RequiredBytes(rows);
  const auto meshBytes=SceneMeshPreparation::RequiredBytes(rows);
  // A separate, explicit publication-workspace ceiling: two fixed slots, each
  // admitting both simultaneous jobs and all final/scratch capacities. It does
  // not deduct or expand the historical native root-payload accounting policy.
  if(state_->instanceEnabled && w.limits.members && rows<=w.limits.members && currentBytes && meshBytes &&
      currentBytes<=w.limits.payloadBytes && meshBytes<=w.limits.payloadBytes-currentBytes) {
    w.instanceEnabled=true;w.instanceBudget=currentBytes;w.meshBudget=meshBytes;
    w.trace.instanceBoundBytes=currentBytes+meshBytes;
  }
  w.jobs->AddJob(PrepareSources, &w);
  if(w.uvEnabled)w.jobs->InsertSyncPoint(SYNC_SIGNAL);
  w.jobs->AddJob(PrepareLights, &w);
  if(w.areaEnabled)w.jobs->AddJob(PrepareOwnedAreas,&w);
  if(w.instanceEnabled)w.jobs->AddJob(PrepareCurrentInstances,&w);
  if(w.uvEnabled) {
    // UV needs only the ordered source prelude. Analytic lights/area work may
    // remain active alongside the independent metadata and numeric categories.
    w.jobs->InsertSyncPoint(SYNC_SYNCHRONIZE);
    w.jobs->AddJob(PrepareUvMetadata89,&w);w.jobs->AddJob(PrepareUvPlan89,&w);
    w.jobs->InsertSyncPoint(SYNC_SIGNAL);w.jobs->InsertSyncPoint(SYNC_SYNCHRONIZE);
    w.jobs->AddJob(PrepareUvLane089,&w);w.jobs->AddJob(PrepareUvLane189,&w);
    w.jobs->InsertSyncPoint(SYNC_SIGNAL);w.jobs->InsertSyncPoint(SYNC_SYNCHRONIZE);
    w.jobs->AddJob(FinishUvSources89,&w);
  }
  // Lists are dependency ordered so the persistent source owner has one writer;
  // current light preparation and source work within each list run
  // independently.
  w.jobs->Submit(state_->last);
  state_->last = w.jobs;
  w.trace.queueOwnerNs=Nanos()-w.trace.queueBeginNs;
  if(profiled)++state_->profile.queued;
  return {};
}
AdmissionError FramePreparation::QueueNative(uint64_t frame,
    std::shared_ptr<const OwnedNativeRoot> root, StaticPrepareLimits limits,
    uint32_t width,uint32_t height,uint64_t ownedLimit,uint64_t retainedBytes,
    uint32_t gpuSlots) {
  const bool native=NativeFrontendController::OwnsEndCapture(frame,root);
  auto error=Queue(frame,std::move(root),limits,width,height,ownedLimit,retainedBytes,gpuSlots);
  if(!error)state_->slots[frame%2].nativeCapture=native;
  return error;
}
bool FramePreparation::PeekNativeReady(uint64_t frame,
    std::shared_ptr<const OwnedNativeRoot> &out) const noexcept {
  out.reset();
  const auto &w=state_->slots[frame%2];
  if(!frame || w.consumed || w.frame!=frame || !w.nativeCapture ||
      !w.jobs->TryWait() || w.sourceError || w.lightError || !w.output ||
      !w.output->preparedStatic || !w.output->preparedGpuInput ||
      !w.output->preparedLights)return false;
  out=w.output;
  return true;
}
AdmissionError
FramePreparation::Take(uint64_t frame, bool coldStart,
                       std::shared_ptr<const OwnedNativeRoot> &out,FrameCapacityReport *report,
                       std::shared_ptr<const OwnedAreaPreparationReceipt> *area,
                       PreparationExecutionTrace *trace,
                       std::unique_ptr<SceneInstancePreparation> *instances) {
  return Take(frame,coldStart,out,report,area,trace,instances,nullptr);
}
AdmissionError
FramePreparation::Take(uint64_t frame, bool coldStart,
                       std::shared_ptr<const OwnedNativeRoot> &out,FrameCapacityReport *report,
                       std::shared_ptr<const OwnedAreaPreparationReceipt> *area,
                       PreparationExecutionTrace *trace,
                       std::unique_ptr<SceneInstancePreparation> *instances,
                       NativeTakenFrame *native) {
  out.reset();
  if(native)native->root_.reset();
  if(instances)instances->reset();
  if(area)area->reset();
  if(trace)*trace={};
  if(report)*report={};
  auto &w = state_->slots[frame % 2];
  if (w.consumed || w.frame != frame)
    return JobError(nullptr, AdmissionCode::StaleCurrentRoot,
                    "Required one-frame input is missing");
  const auto start = Clock::now();
  if (coldStart)
    w.jobs->Wait();
  else if (!w.jobs->TryWait()) {
    if(w.input && w.input->timings.captureProfile.enabled)++state_->profile.notReadyPolls;
    return JobError(
        w.input.get(), AdmissionCode::SourceRevisionUnready,
        NotReadyReason);
  }
  w.output->timings.coldJoinUs = coldStart ? Micros(start) : 0;
  w.trace.joinNs=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count());
  const auto takeOwnerStart=Nanos();w.trace.takeThread=Sys_GetCurrentThreadID();
  if(report)*report=w.capacity;
  auto error = w.sourceError ? w.sourceError : w.lightError;
  if (!error) {
    const auto &l = *w.output->preparedLights;
    const uint64_t lightBytes =
        uint64_t(l.records.capacity()) * sizeof(SphereLightRecord) +
        uint64_t(l.previousToCurrent.capacity() +
                 l.currentToPrevious.capacity()) *
            4;
    const uint64_t sourceBytes = std::max(state_->sources.bytes.load(),
        w.output->preparedStatic->ownedPayloadBytes +
        w.output->preparedGpuInput->ownedPayloadBytes +
        (w.output->preparedStatic->catalogue
             ? w.output->preparedStatic->catalogue->ownedPayloadBytes
                   + (w.output->preparedStatic->catalogue->baseStorage
                          ? w.output->preparedStatic->catalogue->baseStorage->ownedPayloadBytes : 0)
             : 0));
    if (lightBytes > w.lightReservation || sourceBytes > w.ownedLimit ||
        w.output->ownedPayloadBytes > w.ownedLimit - sourceBytes ||
        w.retainedBytes >
            w.ownedLimit - sourceBytes - w.output->ownedPayloadBytes ||
        lightBytes > w.ownedLimit - sourceBytes - w.output->ownedPayloadBytes -
                         w.retainedBytes)
      error = JobError(w.input.get(), AdmissionCode::CapacityExceeded,
                       "Complete prepared CPU frame exceeds explicit owned "
                       "payload capacity");
    else {
      w.output->ownedPayloadBytes += sourceBytes + lightBytes;
      if(area && w.areaRows) {
        // Optional optimization only: lack of spare capacity/allocation keeps
        // the original complete validator, never rejects an otherwise valid root.
        const uint64_t bytes=NativeSharedRequestBytes<OwnedAreaPreparationReceipt>();
        const auto used=w.output->ownedPayloadBytes;
        if(bytes && used<=w.ownedLimit && w.retainedBytes<=w.ownedLimit-used &&
           bytes<=w.ownedLimit-used-w.retainedBytes)try {
          image_lease_audit::OwnedContextScope context(image_lease_audit::GetOwnedContext(w.input));
          auto receipt=image_lease_audit::MakeSharedOwned<OwnedAreaPreparationReceipt>(0);
          receipt->root_=w.output;receipt->prepared_=w.output->preparedStatic;receipt->rows_=w.areaRows;
          *area=std::move(receipt);w.output->ownedPayloadBytes+=bytes;
          w.trace.receiptRows=CountBits(w.areaRows);
        } catch(const std::bad_alloc &) {} // Full validation remains authoritative.
      }
    }
  }
  if(!error && instances && w.instanceDraft && w.meshDraft) {
    const auto bindStart=Nanos();
    if(w.instanceDraft->Bind(w.output,w.output->snapshot,w.output->preparedStatic,std::move(w.meshDraft))) {
      w.trace.instanceDeliveredRows=w.instanceDraft->Rows();
      *instances=std::move(w.instanceDraft);
    }
    w.trace.instanceBindNs=Nanos()-bindStart;
  }
  if(error && w.output && w.output->timings.captureProfile.enabled) {
    if(w.sourceError)++state_->profile.sourceFailures;
    else if(w.lightError)++state_->profile.lightFailures;
    else ++state_->profile.postJoinCapacityFailures;
  }
  w.trace.takeOwnerNs=Nanos()-takeOwnerStart;
  if(trace)*trace=w.trace;
  state_->Harvest(w,error?State::Finish::Rejected:State::Finish::Accepted);
  if(!error) {
    out=std::move(w.output);
    if(native && w.nativeCapture && out->sky.Enabled() && out->preparedSky)
      native->root_=out;
  }
  w.input.reset();
  w.output.reset();
  w.instanceDraft.reset();w.meshDraft.reset();
  w.uvDraft.reset();w.uvMetadata.reset();w.uvPrevious.reset();w.uvCatalogue.reset();
  w.instanceBudget=w.meshBudget=0;
  w.consumed = true;
  return error;
}
bool FramePreparation::DiscardCompletedFrames() {
  for (auto &w:state_->slots) if(!w.jobs->TryWait())return false;
  for (auto &w:state_->slots) {
    if(!w.consumed)state_->Harvest(w,State::Finish::Discarded);
    w.input.reset();w.output.reset();w.consumed=true;w.lightReservation=0;
    w.instanceDraft.reset();w.meshDraft.reset();w.instanceBudget=w.meshBudget=0;
    w.uvDraft.reset();w.uvMetadata.reset();w.uvPrevious.reset();w.uvCatalogue.reset();
  }
  state_->last=nullptr;
  // Re-measure the next fresh capture, not the discarded cold frame: its
  // membership and demand may have changed while preparation was pending.
  state_->measureNextRoot=true;
  return true;
}
void FramePreparation::Cancel() {
  // Shutdown may explicitly join to report completed work before destruction.
  // The destructor's subsequent Cancel must not join the same lists twice.
  if(state_->cancelled)return;
  for (auto &w : state_->slots) {
    w.jobs->Wait();
    if(!w.consumed)state_->Harvest(w,State::Finish::Cancelled);
    w.input.reset();
    w.output.reset();
    w.instanceDraft.reset();w.meshDraft.reset();w.instanceBudget=w.meshBudget=0;
    w.uvDraft.reset();w.uvMetadata.reset();w.uvPrevious.reset();w.uvCatalogue.reset();
    w.consumed = true;
    w.lightReservation = 0;
  }
  state_->last = nullptr;
  state_->measureNextRoot = false;
  state_->sources.prepared.reset();
  state_->sources.catalogue.reset();
  state_->sources.membership.reset();
  state_->sources.plan.reset();
  state_->sources.width = state_->sources.height = 0;
  state_->sources.rgbaPayloads.clear();state_->sources.rgbaVersionCapacity=0;
  state_->sources.bytes.store(0);
  state_->cancelled = true;
}
uint64_t FramePreparation::PublicationWorkspaceBoundBytes() const noexcept {
  uint64_t bytes=0;
  for(const auto &w:state_->slots)if(!w.consumed) {
    const auto bound=w.instanceBudget+w.meshBudget;
    if(bound>UINT64_MAX-bytes)return UINT64_MAX;
    bytes+=bound;
  }
  return bytes;
}
uint64_t FramePreparation::RetainedBytes() const {
  uint64_t bytes = state_->sources.bytes.load();
  for (const auto &w : state_->slots)
    if (w.input)
      bytes += w.input->ownedPayloadBytes + w.lightReservation;
  return bytes;
}
uint32_t FramePreparation::RetainedRoots() const {
  uint32_t n = 0;
  for (const auto &w : state_->slots)
    n += !w.consumed;
  return n;
}
const PreparationAttemptProfile &FramePreparation::AttemptProfile() const {return state_->profile;}
void FramePreparation::ResetAttemptProfile() {state_->profile={};}
#include "PrivateFramePreparation.inl"
} // namespace renderer_clean::connected
