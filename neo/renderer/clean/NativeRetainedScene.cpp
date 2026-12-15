// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "NativeRetainedScene.h"
#include "NativeWarmReferenceReservation.h"
#include "NativeAllocationAudit.h"
#include "CaptureDiagnostic127.h"
#include "PortalEligibility127.h"
#include "NativeDeclEpoch121.h"
#include "NativeOwnedInstanceDiagnostic.h"
#include "NativeSceneTraversalDiagnostic.h"
#include "NativeOwnedAreaDiagnostic.h"
#include "AreaProof127.h"
#include "NativeRetainedDependencies.h"
#include "NativeAreaMaterialInputs.h"
#include "RetainedNativeHalfConversion.h"
#include "RetainedBitangentReuse.h"
#include "NativeOwnedAllocationPlans.h"
#include "NativeGameFrontend.h"
#include "NativeEscapedPose.h"
#include "NativeSourceProvider.h"
#include "NativeModelManagerRevision.h"
#include "NativeSkyGpu.h"
#include "NativeCohortShadow.h"
#include "StaticDiagnosticSelection.h"
#include "CaptureOwnerMemo.h"
#include "CheckedRecipeOrdinals127.h"
#include "CasingDiagnostic.h"
#include "../RenderCommon.h"
#include "../Model_local.h"
#if !defined(DMAP)
#include "../Model_gltf.h"
#endif
#include "../../d3xp/Game_local.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstring>
#include <new>
#include <optional>
#include <map>
#include <thread>
idCVar r_cleanRegisteredStaticCensus("r_cleanRegisteredStaticCensus","0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,"Use registered ordinary static bindings in post-preparation census");

namespace renderer_clean {
thread_local int writerPoseGameEntity121 = -1;
namespace {
struct WriterEndpointSlot121 {
  std::atomic_flag lock = ATOMIC_FLAG_INIT;
  uint64_t watch = 0;
  WriterEndpoint121 endpoint;
};
WriterEndpointSlot121 writerEndpoints121[16];
std::atomic<const NativeWriterInbox121 *> watchedWriterInbox121{nullptr};
std::atomic<uint64_t> writerWatch121{0};
uint64_t nextWriterWatch121 = 0; // Joined capture owner only.
thread_local uint64_t writerCaptureRoot121 = 0, refusedWriterRoot121 = 0;
thread_local WriterEndpoint121 refusedWriterEndpoint121;

class WriterEndpointWatch121 {
  const uint64_t previousRoot_ = writerCaptureRoot121;
  uint64_t watch_ = 0;
public:
  explicit WriterEndpointWatch121(uint64_t root) {
    writerCaptureRoot121 = root;
    refusedWriterRoot121 = 0;
    refusedWriterEndpoint121 = {};
  }
  void Arm(const NativeWriterInbox121 *inbox) noexcept {
    if (!inbox || previousRoot_ || nextWriterWatch121 == UINT64_MAX)
      return;
    watch_ = ++nextWriterWatch121;
    watchedWriterInbox121.store(inbox, std::memory_order_relaxed);
    writerWatch121.store(watch_, std::memory_order_release);
  }
  ~WriterEndpointWatch121() {
    if (watch_)
      writerWatch121.store(0, std::memory_order_release);
    writerCaptureRoot121 = previousRoot_;
  }
  void Refuse(uint64_t sequence) const noexcept {
    if (!watch_ || !sequence)
      return;
    auto &slot = writerEndpoints121[sequence % std::size(writerEndpoints121)];
    if (slot.lock.test_and_set(std::memory_order_acquire))
      return;
    if (slot.watch == watch_ && slot.endpoint.sequence == sequence) {
      refusedWriterRoot121 = writerCaptureRoot121;
      refusedWriterEndpoint121 = slot.endpoint;
    }
    slot.lock.clear(std::memory_order_release);
  }
};
} // namespace

void RecordWriterEndpoint121(const NativeWriterInbox121 *inbox, WriterEndpoint121 endpoint) noexcept {
  const auto watch = writerWatch121.load(std::memory_order_acquire);
  if (!watch || watchedWriterInbox121.load(std::memory_order_relaxed) != inbox)
    return;
  auto &slot = writerEndpoints121[endpoint.sequence % std::size(writerEndpoints121)];
  if (slot.lock.test_and_set(std::memory_order_acquire))
    return; // Attribution may be absent. The inbox publication already completed.
  if (writerWatch121.load(std::memory_order_relaxed) == watch &&
      (slot.watch != watch || slot.endpoint.sequence < endpoint.sequence)) {
    endpoint.thread = std::hash<std::thread::id>{}(std::this_thread::get_id());
    endpoint.writerCaptureRoot = writerCaptureRoot121;
    slot.watch = watch;
    slot.endpoint = endpoint;
  }
  slot.lock.clear(std::memory_order_release);
}

WriterEndpoint121 RefusedWriterEndpoint121(uint64_t root, uint64_t sequence) noexcept {
  return root == refusedWriterRoot121 && sequence == refusedWriterEndpoint121.sequence
      ? refusedWriterEndpoint121 : WriterEndpoint121{};
}

const char *WriterCallName121(WriterCall121 call) noexcept {
  switch (call) {
    case WriterCall121::EntityAlias: return "entity_parameter_alias";
    case WriterCall121::LegacyMd5Pose: return "retained_legacy_md5_pose_export";
    case WriterCall121::EntityChanged: return "native_entity_changed";
    case WriterCall121::EntityRemoved: return "native_entity_removed";
    case WriterCall121::ModelRevoked: return "model_source_revoked";
    case WriterCall121::ModelLoadCompleted: return "model_source_load_completed";
    case WriterCall121::ImageInvalidated: return "image_source_invalidated";
    case WriterCall121::MaterialChanged: return "material_binding_changed";
    case WriterCall121::SkinChanged: return "skin_binding_changed";
    default: return "unspecified_call";
  }
}
using CaptureReason127 = capture_diagnostic127::Reason;
// This translation unit is the only issuer/consumer of native owned-geometry
// canonical authority. It binds the installed revision's control block and Data
// address to this private factory's immutable alias; public equal-looking
// products and copied revisions cannot satisfy that binding.
struct NativeOwnedGeometryValidation final {
private:
  using Reason = area_proof127::Refusal;
  static NativeModelSourceLife* Refused(Reason* observation, Reason reason) noexcept {
    if(observation)*observation=reason;
    return nullptr;
  }
  static NativeModelSourceLife *Eligible(const idRenderModel *model,SourceKey key,Reason* observation=nullptr) noexcept {
    if(activeNativeOwnedAreaDiagnostic && activeNativeOwnedAreaDiagnostic->forceLegacyReconciliation)return Refused(observation,Reason::FpOrTest);
    if(!model || typeid(*model)!=typeid(idRenderModelStatic) || !key.Valid())return Refused(observation,Reason::Source);
    const auto &area=*static_cast<const idRenderModelStatic*>(model);
    const auto &life=area.cleanSourceLife;
    const bool ownedArea=area.cleanOwnedProcArea.load(std::memory_order_relaxed) && area.isStaticWorldModel;
    const bool binaryOrigin=area.cleanOwnedBinaryGeometry.load(std::memory_order_relaxed);
    const auto manager=ModelManagerMembershipSnapshot(renderModelManager);
    if(binaryOrigin && (!manager.manager || !manager.valid || manager.pending || manager.poisoned))return Refused(observation,Reason::Manager);
    const bool ownedBinary=binaryOrigin &&
        !area.cleanBinaryAliasEscaped.load(std::memory_order_relaxed);
    if(!ownedArea && !ownedBinary)return Refused(observation,Reason::NoAuthority);
    if(!area.cleanNativeSourceCompleted ||
       area.defaulted || area.purged || !life || !life->owner_ || !life->CaptureUsable() ||
       !(life->Key()==key) || !life->geometry_ || !life->geometry_->HasNativeValidation() || !life->geometry_->HasPrivateNativeOrigin() ||
       life->geometry_->retainedGeometry_ || !life->geometry_->geometry_.completedDrawVertexBytes.empty() ||
       !(life->geometry_->Source()==key))return Refused(observation,Reason::Source);
    return life.get();
  }
  static NativeModelSourceLife *Bound(const idRenderModel *model,SourceKey key,
      const native_frontend::Geometry &geometry,const std::shared_ptr<const native_frontend::Geometry> &owner,Reason* observation=nullptr) noexcept {
    auto *life=Eligible(model,key,observation);
    if(!life)return nullptr;
    if(!owner || owner.get()!=&geometry || &life->geometry_->Data()!=&geometry ||
       owner.owner_before(life->geometry_) || life->geometry_.owner_before(owner) ||
       geometry.vertices.empty() || geometry.indices.empty())return Refused(observation,Reason::Binding);
    return life;
  }
public:
  static std::shared_ptr<const native_frontend::Geometry> Alias(const idRenderModel *model,SourceKey key,
      const std::shared_ptr<const native_frontend::GeometryRevision> &revision) noexcept {
    auto *life=Eligible(model,key);
    if(!life || !revision || revision.get()!=life->geometry_.get() ||
       revision.owner_before(life->geometry_) || life->geometry_.owner_before(revision))return {};
    return std::shared_ptr<const native_frontend::Geometry>(revision,&revision->Data());
  }
  static bool IsBound(const idRenderModel *model,SourceKey key,const native_frontend::Geometry &geometry,
      const std::shared_ptr<const native_frontend::Geometry> &owner) noexcept {
    return Bound(model,key,geometry,owner)!=nullptr;
  }
  static bool Reuse(const idRenderModel *model,SourceKey key,const native_frontend::Geometry &geometry,
      const std::shared_ptr<const native_frontend::Geometry> &owner) noexcept {
    auto *life=Bound(model,key,geometry,owner);
    return life && life->ownedAreaCanonicalValidated_.load(std::memory_order_relaxed) && retained_detail::NativeHalfConversion::SupportedContext();
  }
  static bool CanValidate(const idRenderModel *model,SourceKey key,const native_frontend::Geometry &geometry,
      const std::shared_ptr<const native_frontend::Geometry> &owner,Reason* observation=nullptr) noexcept {
    if(!Bound(model,key,geometry,owner,observation))return false;
    if(retained_detail::NativeHalfConversion::SupportedContext())return true;
    if(observation)*observation=Reason::FpOrTest;
    return false;
  }
  static void Validated(const idRenderModel *model,SourceKey key,const native_frontend::Geometry &geometry,
      const std::shared_ptr<const native_frontend::Geometry> &owner) noexcept {
    if(!retained_detail::NativeHalfConversion::SupportedContext())return;
    if(auto *life=Bound(model,key,geometry,owner))life->ownedAreaCanonicalValidated_.store(true,std::memory_order_relaxed);
  }
};
namespace {
constexpr uint64_t OwnerBytes=256; // Logical owner allowance, never allocator/heap bytes.
bool SameNativeParameters(const renderEntity_t &a,const renderEntity_t &b) noexcept {
  if(activeNativeOwnedInstanceDiagnostic){++activeNativeOwnedInstanceDiagnostic->compares;activeNativeOwnedInstanceDiagnostic->comparedBytes+=sizeof(a);}
  return !std::memcmp(&a,&b,sizeof(a));
}
bool Add(uint64_t &sum,uint64_t count,uint64_t width=1) {
  if(width && count>(UINT64_MAX-sum)/width)return false;
  sum+=count*width;return true;
}
// Allocation-free detail; still a bad_alloc for existing external Clone
// callers. Capture catches this subtype before actual allocator failures.
template<size_t N> void CopyDiagnosticText(char (&output)[N],bool &truncated,const char *input) noexcept {
  size_t i=0;if(input)for(;i+1<N && input[i];++i)output[i]=input[i];
  output[i]=0;truncated=input && input[i]!=0;
}
struct ReservationRefused final : std::bad_alloc {
  NativeRetainedReservationFailure failure;
  explicit ReservationRefused(NativeRetainedReservationFailure value) noexcept:failure(value){}
  const char *what() const noexcept override {return "retained logical reservation refused";}
};
// Reference producers translate allocation failures into their own errors.
// Keep the staged ledger's exact refusal separate until Capture unwinds it.
struct WarmReferenceRefused {
  NativeRetainedReservationFailure failure;
};
struct Budget final : NativeRetainedBudgetObservation {
  const uint64_t limit;
  const uint32_t maxVersions;
  std::atomic<uint64_t> bytes{0};
  std::atomic<uint32_t> versions{0};
  Budget(uint64_t l,uint32_t v):limit(l),maxVersions(v){}
  uint64_t LogicalBytes() const noexcept override {return bytes.load(std::memory_order_relaxed);}
  uint32_t LiveVersions() const noexcept override {return versions.load(std::memory_order_relaxed);}
  bool Take(uint64_t n,bool frame,NativeRetainedReservationFailure &failure) noexcept {
    failure.requestedBytes=n;failure.limitBytes=limit;failure.limitVersions=maxVersions;failure.frame=frame;
    uint32_t versionBefore=0;
    if(frame) {
      auto v=versions.load(std::memory_order_relaxed);
      do {if(v>=maxVersions) {
        failure.kind=NativeRetainedReservationRefusal::Versions;
        failure.beforeVersions=v;failure.beforeBytes=bytes.load(std::memory_order_relaxed);return false;
      }}
      while(!versions.compare_exchange_weak(v,v+1,std::memory_order_relaxed));
      versionBefore=v;
    }
    auto b=bytes.load(std::memory_order_relaxed);
    do {
      if(n>limit || b>limit-n) {
        failure.kind=NativeRetainedReservationRefusal::Bytes;failure.beforeBytes=b;
        failure.beforeVersions=frame?versionBefore:versions.load(std::memory_order_relaxed);
        if(frame)versions.fetch_sub(1,std::memory_order_relaxed);
        return false;
      }
    }while(!bytes.compare_exchange_weak(b,b+n,std::memory_order_relaxed));
    return true;
  }
  void Release(uint64_t n,bool frame) noexcept {
    bytes.fetch_sub(n,std::memory_order_relaxed);
    if(frame)versions.fetch_sub(1,std::memory_order_relaxed);
  }
};
struct Charge final : NativeRetainedRootReservation {
  std::shared_ptr<Budget> budget;
  uint64_t bytes;
  bool frame;
  Charge(std::shared_ptr<Budget> b,uint64_t n,bool f):budget(std::move(b)),bytes(n),frame(f){}
  Charge(const Charge &) = delete;
  Charge &operator=(const Charge &) = delete;
  ~Charge() override {budget->Release(bytes,frame);}
  static void Admit(const std::shared_ptr<Budget> &b,uint64_t n,bool frame,NativeRetainedReservationSite site) {
    NativeRetainedReservationFailure failure;failure.site=site;failure.requestedBytes=n;failure.frame=frame;
    if(!b) {failure.kind=NativeRetainedReservationRefusal::MissingBudget;throw ReservationRefused(failure);}
    if(!b->Take(n,frame,failure))throw ReservationRefused(failure);
  }
  static std::shared_ptr<const Charge> Reserve(const std::shared_ptr<Budget> &b,uint64_t n,bool frame=false,
      NativeRetainedReservationSite site=NativeRetainedReservationSite::None) {
    // Both the payload and its logical owner allowance are admitted first.
    Admit(b,n,frame,site);
    Charge *raw=nullptr;
    try {raw=new Charge(b,n,frame);} catch(...) {b->Release(n,frame);throw;}
    return std::shared_ptr<const Charge>(raw);
  }
  std::shared_ptr<const NativeRetainedRootReservation> Clone() const override {
    return Reserve(budget,bytes,true,NativeRetainedReservationSite::RootClone);
  }
};
idCVar r_cleanWriterPoseReceipt127("r_cleanWriterPoseReceipt127","0",CVAR_RENDERER|CVAR_BOOL,
    "Write bounded private retained pose acceptance receipts");

struct FreeEscapedJoints {
  void operator()(idJointMat *joints) const noexcept {Mem_Free16(joints);}
};
static_assert(std::is_trivially_destructible_v<idJointMat>);
struct EscapedPoseAttempt {
  struct Entry {
    std::unique_ptr<Entry> next;
    std::shared_ptr<const Charge> charge;
    std::unique_ptr<idJointMat[],FreeEscapedJoints> inputAndScratch;
    renderEntity_t header;
    InstanceHandle handle;
    SourceKey source;
    const idRenderEntityLocal *definition;
    const idEntity *owner;
    idAnimator *animator;
    int spawn;
    size_t padded;
  };

  idRenderWorldLocal &world;
  NativeWorldMembership &membership;
  RootStamp stamp;
  const std::shared_ptr<Budget> &budget;
  uint64_t remaining;
  uint64_t serial;
  std::unique_ptr<Entry> head;

  ~EscapedPoseAttempt() {
    while(head) {
      auto current=std::move(head);
      head=std::move(current->next);
    }
  }

  const renderEntity_t *Live(const idRenderEntityLocal *definition, InstanceHandle handle,
      SourceKey source, const idEntity *owner, int spawn, idAnimator *animator) const {
    if(!serial || serial!=NativeFrontendSerialIdentity() || !idLib::IsMainThread() ||
       membership.EntityMutationInProgress() || gameRenderWorld!=&world ||
       world.cleanMembership!=&membership || !(membership.CurrentStamp(stamp.root)==stamp) ||
       !handle.generation || !(membership.Identity(handle.slot)==handle))
      return nullptr;
    const auto *def=world.ReadCleanEntityDef(int(handle.slot));
    if(!def || def!=definition || def->world!=&world || def->index!=int(handle.slot) ||
       !def->HasCleanWritableParmsAlias120())
      return nullptr;
    const auto &header=def->ReadCleanParms();
    const int number=header.entityNum;
    if(!owner || !animator || spawn<0 || number<0 || number>=MAX_GENTITIES ||
       gameLocal.entities[number]!=owner || gameLocal.spawnIds[number]!=spawn ||
       header.callback!=idEntity::ModelCallback || header.callbackData ||
       !header.joints || header.numJoints<=0 ||
       !membership.Sources() || !membership.Sources()->ModelReady(header.hModel) ||
       !(membership.Sources()->ModelKey(header.hModel)==source) || !NativeMd5Model(header.hModel) ||
       (reinterpret_cast<uintptr_t>(header.joints)&15u) ||
       header.numJoints!=header.hModel->NumJoints())
      return nullptr;
    // The game definition and animator establish the palette allocation. The
    // parameter address alone cannot establish lifetime or extent.
    auto *liveOwner=gameLocal.entities[number];
    if(liveOwner->GetModelDefHandle()!=int(handle.slot) || liveOwner->GetAnimator()!=animator ||
       animator->ModelHandle()!=header.hModel)
      return nullptr;
    const auto *native=liveOwner->GetRenderEntity();
    idJointMat *joints=nullptr;
    int count=0;
    animator->GetJoints(&count,&joints);
    if(!native || native->hModel!=header.hModel || native->joints!=joints ||
       native->numJoints!=count || header.joints!=joints || header.numJoints!=count)
      return nullptr;
    return &header;
  }

  bool Current(RootStamp current) const {return serial && current==stamp;}

  AdmissionError Save(const idRenderEntityLocal *definition, InstanceHandle handle,
      SourceKey source, const idEntity *owner, int spawn, idAnimator *animator,
      const idJointMat *&input) {
    const auto *header=Live(definition,handle,source,owner,spawn,animator);
    if(!header)
      return Failure(handle,"Escaped MD5 owner or live palette changed during callback");
    for(auto *entry=head.get();entry;entry=entry->next.get())
      if(entry->handle==handle)
        return Failure(handle,"Duplicate escaped MD5 capture in one retained attempt");
    const auto count=uint64_t(header->numJoints), padded=(count+1)&~uint64_t(1);
    uint64_t bytes=sizeof(Entry)+3*OwnerBytes;
    if(!Add(bytes,padded,2*sizeof(idJointMat)) || padded>SIZE_MAX/(2*sizeof(idJointMat)) ||
       bytes>remaining)
      return {AdmissionCode::CapacityExceeded,stamp,handle,bytes,remaining,
              "Escaped MD5 snapshot exceeds the existing capture scratch limit","Keep the current pose and its validation scratch within capacity"};
    auto charge=Charge::Reserve(budget,bytes,false,NativeRetainedReservationSite::CurrentScratch);
    auto entry=std::make_unique<Entry>();
    entry->charge=std::move(charge);
    void *storage=Mem_Alloc16(size_t(2*padded)*sizeof(idJointMat),TAG_RENDER_ENTITY);
    if(!storage)throw std::bad_alloc();
    auto *joints=::new (storage) idJointMat[size_t(2*padded)];
    entry->inputAndScratch.reset(joints);
    std::memcpy(&entry->header,header,sizeof(*header));
    std::memcpy(joints,header->joints,size_t(count)*sizeof(*joints));
    SIMD_INIT_LAST_JOINT(joints,header->numJoints);
    entry->handle=handle;
    entry->source=source;
    entry->definition=definition;
    entry->owner=owner;
    entry->animator=animator;
    entry->spawn=spawn;
    entry->padded=size_t(padded);
    entry->next=std::move(head);
    head=std::move(entry);
    remaining-=bytes;
    input=joints;
    return {};
  }

  AdmissionError Failure(InstanceHandle handle, const char *why) const {
    return {AdmissionCode::StaleCurrentRoot,stamp,handle,0,0,why,
            "Keep the previous root and pending writes when native pose inputs change"};
  }

  bool CurrentPose(const Entry &entry, const native_frontend::SkinPose &pose) const {
    const auto *native=Live(entry.definition,entry.handle,entry.source,entry.owner,entry.spawn,entry.animator);
    if(!native || !SameNativeParameters(entry.header,*native) ||
       !(pose.stamp==stamp) || !(pose.handle==entry.handle) || !(pose.source==entry.source) ||
       !pose.gameOwner || pose.nativeOwnerSpawn!=entry.spawn ||
       pose.jointCount!=uint32_t(entry.header.numJoints) || pose.joints.size()!=entry.padded)
      return false;
    const auto *joints=entry.inputAndScratch.get();
    if(std::memcmp(joints,native->joints,size_t(native->numJoints)*sizeof(*joints)))
      return false;
    auto *scratch=entry.inputAndScratch.get()+entry.padded;
    const auto *model=static_cast<const idRenderModelMD5*>(native->hModel);
    return model->CleanSkinMatrices(joints,native->numJoints,scratch) &&
        !std::memcmp(scratch,pose.joints.data(),entry.padded*sizeof(*scratch));
  }

  void ReportPublished() const {
    if(!r_cleanWriterPoseReceipt127.GetBool() || !head)return;
    // At most one receipt for each of the first 64 owner identities per world.
    struct Reported { InstanceHandle handle; int spawn; };
    static thread_local uint64_t worldEpoch=0;
    static thread_local std::array<Reported,64> reported;
    static thread_local size_t count=0;
    if(worldEpoch!=stamp.world) {worldEpoch=stamp.world;count=0;}
    for(auto *entry=head.get();entry && count<reported.size();entry=entry->next.get()) {
      const auto end=reported.begin()+count;
      if(std::find_if(reported.begin(),end,[&](const Reported &prior) {
           return prior.handle==entry->handle && prior.spawn==entry->spawn;
         })!=end)continue;
      reported[count++]={entry->handle,entry->spawn};
      common->Printf("Clean escaped MD5 pose checked: root=%llu slot=%u incarnation=%llu game_entity=%d spawn=%d name=%s model=%s\n",
          (unsigned long long)stamp.root,entry->handle.slot,(unsigned long long)entry->handle.generation,
          entry->header.entityNum,entry->spawn,entry->owner->GetName(),entry->header.hModel->Name());
    }
  }
};

thread_local EscapedPoseAttempt *activeEscapedPose=nullptr;
class EscapedPoseScope {
public:
  explicit EscapedPoseScope(EscapedPoseAttempt &attempt) : prior(activeEscapedPose) {
    activeEscapedPose=prior?nullptr:&attempt;
  }
  ~EscapedPoseScope() {activeEscapedPose=prior;}
private:
  EscapedPoseAttempt *prior;
};
template<class T> struct OwnedFrozen {
  std::shared_ptr<const Charge> charge;T value;
  OwnedFrozen(T &&v,const std::shared_ptr<const Charge> &c):charge(c),value(std::move(v)){}
};
template<class T> std::shared_ptr<const T> Freeze(T value,const std::shared_ptr<const Charge> &charge) {
  if(image_lease_audit::OwnedTrackingActive()) {
    // The existing factory charge covered construction of value. This adopts
    // its moved backing for escaped lifetime; it is not an advance copy plan.
    auto owned=image_lease_audit::MakeSharedOwned<OwnedFrozen<T>>(owned_output::MovedBody(value),std::move(value),charge);
    return std::shared_ptr<const T>(owned,&owned->value);
  }
  return std::shared_ptr<const T>(new const T(std::move(value)),
      [held=std::shared_ptr<const Charge>(charge)](const T *p) mutable {
        delete p;held.reset();
      });
}
template<class T> std::shared_ptr<const T> FreezeReserved(T value,const std::shared_ptr<const Charge> &charge,
    image_lease_audit::NativeReservation body) {
  if(!image_lease_audit::OwnedTrackingActive())return Freeze(std::move(value),charge);
  auto owned=image_lease_audit::MakeSharedOwnedReserved<OwnedFrozen<T>>(std::move(body),std::move(value),charge);
  return std::shared_ptr<const T>(owned,&owned->value);
}
template<class T,class Deleter> std::shared_ptr<const T> ChargedAlias(const T *address,Deleter owner) {
  if(image_lease_audit::OwnedTrackingActive()) {
    // Copy the owner into the attempt: a failed shared_ptr constructor calls
    // its deleter. The untouched local still pins backing for one fallback.
    try {return std::shared_ptr<const T>(address,owner,image_lease_audit::detail::OwnedAllocator<const T>(image_lease_audit::CurrentOwnedContext()));}
    catch(const image_lease_audit::detail::AuditRefused &) {}
  }
  return std::shared_ptr<const T>(address,std::move(owner));
}
uint64_t ProductBytes(const native_frontend::Products &p) {
  uint64_t bytes=sizeof(p)+OwnerBytes;
  if(!Add(bytes,p.surfaceMaterials.size(),sizeof(native_frontend::SurfaceMaterial)) ||
     !Add(bytes,p.opaqueSurfaces.size(),sizeof(native_frontend::OpaqueSurface)))throw std::bad_alloc();
  return bytes;
}
uint64_t RootBytes(uint64_t n,uint64_t portalAreas,uint64_t lights) {
  uint64_t bytes=sizeof(OwnedNativeRoot)+OwnerBytes;
  if(!Add(bytes,n,sizeof(InstanceSnapshot)+sizeof(std::shared_ptr<const native_frontend::Products>)) ||
     !Add(bytes,lights,sizeof(NativeSphereLight)) ||
     (portalAreas && (!Add(bytes,sizeof(NativePortalDomain)+OwnerBytes+9*sizeof(int32_t)) ||
                      !Add(bytes,portalAreas,sizeof(int32_t)))))throw std::bad_alloc();
  return bytes;
}
uint32_t InlineAreaOrdinal(const char *name,uint32_t areas) {
  // Native AddWorldModelEntities uses the canonical _area<ordinal> name.
  // The name locates an entry only inside this world's actual localModels;
  // matching the entity later still requires that exact native model owner.
  if(!name || idStr::Icmpn(name,"_area",5) || !name[5])return UINT32_MAX;
  const char *digit=name+5;
  if(digit[0]=='0' && digit[1])return UINT32_MAX;
  uint32_t ordinal=0;
  for(;*digit;++digit) {
    if(*digit<'0' || *digit>'9')return UINT32_MAX;
    const auto value=uint32_t(*digit-'0');
    if(ordinal>(UINT32_MAX-value)/10)return UINT32_MAX;
    ordinal=ordinal*10+value;
  }
  return ordinal<areas?ordinal:UINT32_MAX;
}
template<class T> bool SameArray(const std::vector<T> &a,const std::vector<T> &b) {
  return a.size()==b.size() && (a.empty() || !std::memcmp(a.data(),b.data(),a.size()*sizeof(T)));
}
bool SameGeometry(const native_frontend::Geometry &a,const native_frontend::Geometry &b) {
  return a.skinJointCount==b.skinJointCount && SameArray(a.vertices,b.vertices) && SameArray(a.indices,b.indices) &&
      SameArray(a.surfaces,b.surfaces) && SameArray(a.skinInfluences,b.skinInfluences) &&
      SameArray(a.completedDrawVertexBytes,b.completedDrawVertexBytes);
}
// Preview omission can retain zero/uncertified attribute ranges. Compare their
// complete authoritative CopyGeometry representation without upgrading those
// ranges to the strict cohort's validated tangent-frame certificate.
bool RetainedGeometryBytesMatch(const idRenderModel *model,const native_frontend::Geometry &geometry,
    uint64_t &vertices,uint64_t &indices) {
  const int surfaces=NativeSurfaceCount(model);const bool skin=NativeMd5Model(model);
  if(surfaces<=0 || geometry.surfaces.size()!=size_t(surfaces) ||
     geometry.skinJointCount!=(skin?uint32_t(model->NumJoints()):0) ||
     (skin?geometry.skinInfluences.size()!=geometry.vertices.size():!geometry.skinInfluences.empty()) ||
     !geometry.completedDrawVertexBytes.empty())return false;
  constexpr bool useNativeHalfConversion=true;
  uint64_t vertex=0,index=0;
  for(int ordinal=0;ordinal<surfaces;++ordinal) {
    const auto surface=NativeSurface(model,ordinal);if(!surface || !surface.Geometry())return false;
    const auto tri=surface.Geometry();
    const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();
    const auto *triVertices=tri.Vertices();
    const auto *triIndices=tri.Indices();

    if(triVertexCount<0 || triIndexCount<0 || (triVertexCount && !triVertices) || (triIndexCount && !triIndices) ||
       uint64_t(triVertexCount)>geometry.vertices.size()-std::min<uint64_t>(vertex,geometry.vertices.size()) ||
       uint64_t(triIndexCount)>geometry.indices.size()-std::min<uint64_t>(index,geometry.indices.size()))return false;
    const auto &range=geometry.surfaces[ordinal];
    if(range.ordinal!=uint32_t(ordinal) || range.firstVertex!=vertex || range.firstIndex!=index ||
       range.vertexCount!=uint32_t(triVertexCount) || range.indexCount!=uint32_t(triIndexCount))return false;
    const bool nativeHalf=useNativeHalfConversion && retained_detail::NativeHalfConversion::SupportedContext();
    for(int n=0;n<triVertexCount;++n) {
      const auto &v=triVertices[n];native_frontend::Vertex copy{};
      const idVec3 position=v.xyz,normal=v.GetNormal(),tangent=v.GetTangent();
      const idVec3 vectors[]={position,normal,tangent,retained_detail::RetainedBitangent(v,normal,tangent,nativeHalf)};
      float *fields[]={copy.position,copy.normal,copy.tangent,copy.bitangent};
      for(unsigned field=0;field<4;++field)for(unsigned c=0;c<3;++c)fields[field][c]=vectors[field][c];
      const auto uv=nativeHalf?retained_detail::NativeHalfConversion::TexCoord(v):v.GetTexCoord();copy.uv[0]=uv.x;copy.uv[1]=uv.y;copy.sign=v.GetBiTangentSign();++vertices;
      if(std::memcmp(&copy,&geometry.vertices[size_t(vertex)+n],sizeof(copy)))return false;
      if(skin) {
        native_frontend::Geometry::SkinInfluence influence{};
        for(unsigned k=0;k<4;++k){influence.joints[k]=v.color[k];influence.weights[k]=v.color2[k]/255.f;}
        if(std::memcmp(&influence,&geometry.skinInfluences[size_t(vertex)+n],sizeof(influence)))return false;
      }
    }
    for(int n=0;n<triIndexCount;++n) {
      ++indices;
      if(triIndices[n]>=uint32_t(triVertexCount) || geometry.indices[size_t(index)+n]!=vertex+triIndices[n])return false;
    }
    vertex+=uint64_t(triVertexCount);index+=uint64_t(triIndexCount);
  }
  return vertex==geometry.vertices.size() && index==geometry.indices.size();
}
// Optional whole-model proof over this factory's certified, privately copied
// bind snapshot. No projection or observable FP operation occurs in the probe.
// A miss retries the COMPLETE original matcher with its counters untouched;
// only a complete success publishes the original vertex/index work totals.
bool RetainedGeometryBytesMatchWithWitness(const idRenderModel *model,const native_frontend::Geometry &geometry,
    uint64_t &vertices,uint64_t &indices,const idDrawVert *copiedBind,uint64_t copiedVertices,
    NativeGeometryWitnessSite site,SourceKey ownedKey={},
    const std::shared_ptr<const native_frontend::Geometry> &ownedGeometry={},bool privateMd5Bind=false) {
  auto *registration117=activeRegistrationCoverage117;
  const bool exact117=registration117 && model && typeid(*model)==typeid(idRenderModelStatic);
  const auto origin117=exact117?static_cast<const idRenderModelStatic*>(model)->LastSuccessfulStaticLoad117():StaticLoadOrigin117::Unknown;
  const RegistrationSourceKey117 key117{ownedKey.asset,ownedKey.reload,ownedKey.topology};
  const auto beforeProof117=vertices;
  if(exact117)registration117->Source(size_t(site),origin117,geometry.vertices.size(),key117);
  area_proof127::Site* observed=nullptr;
  unsigned number=0;
  if(auto* session=area_proof127::active; session && session->open && model && typeid(*model)==typeid(idRenderModelStatic)) {
    const auto* native=static_cast<const idRenderModelStatic*>(model);
    if(native->IsStaticWorldModel() && native->LastSuccessfulStaticLoad117()==StaticLoadOrigin117::MapBinary) {
      const int parsed=area_proof127::Number(native->Name());
      if(parsed<0)++session->pending.unknown;
      else {number=unsigned(parsed); observed=&session->pending.sites[size_t(site)];}
    }
  }
  area_proof127::Refusal refusal=area_proof127::Refusal::Source;
  using AreaPath=area_proof127::Path;
  auto noteArea=[&](AreaPath path,bool success,uint64_t requested=0) {
    if(observed)observed->Note(number,path,success,refusal,geometry.vertices.size()*uint64_t(sizeof(idDrawVert)),
                               geometry.indices.size(),requested);
  };
  if(NativeOwnedGeometryValidation::Reuse(model,ownedKey,geometry,ownedGeometry)) {
    noteArea(AreaPath::Reused,true);
    vertices+=geometry.vertices.size();indices+=geometry.indices.size();
    if(exact117)registration117->Work(size_t(site),origin117,0,0,true,key117);
    if(activeNativeOwnedAreaDiagnostic){auto &d=activeNativeOwnedAreaDiagnostic->sites[size_t(site)];
      ++d.reusedModels;d.reusedVertices+=geometry.vertices.size();d.reusedIndices+=geometry.indices.size();}
    return true;
  }
  const bool ownedContext=NativeOwnedGeometryValidation::CanValidate(model,ownedKey,geometry,ownedGeometry,observed?&refusal:nullptr);
  auto validated=[&](bool result) {
    if(result && ownedContext){NativeOwnedGeometryValidation::Validated(model,ownedKey,geometry,ownedGeometry);
      if(activeNativeOwnedAreaDiagnostic)++activeNativeOwnedAreaDiagnostic->sites[size_t(site)].firstMatches;}
    return result;
  };
  // The first owned-area proof executes the complete original matcher. Later
  // exact owner/context probes may reuse it; an older raw witness is not the
  // issuer of this stronger ownership authority.
  if(ownedContext) {
    const auto before117=vertices;const bool result=validated(RetainedGeometryBytesMatch(model,geometry,vertices,indices));
    noteArea(AreaPath::Initial,result);
    if(exact117)registration117->Work(size_t(site),origin117,0,vertices-before117,false,key117);
    return result;
  }
  const bool diagnosticEnabled=activeNativeGeometryWitnessDiagnostic!=nullptr;
  const uint64_t diagnosticBefore=diagnosticEnabled?vertices:0,
      diagnosticVertexDomain=diagnosticEnabled?geometry.vertices.size():0;
  // Unknown fallback accessors are not attested read-only. Snapshot diagnostics
  // before calling them; reporting afterward reads only these scalar values.
  const auto diagnosticFamily=!diagnosticEnabled?NativeGeometryWitnessFamily::Other:
      NativeMd5Model(model)?NativeGeometryWitnessFamily::Md5:
      model && typeid(*model)==typeid(idRenderModelStatic)?NativeGeometryWitnessFamily::Static:NativeGeometryWitnessFamily::Other;
  auto record=[site,diagnosticFamily,diagnosticVertexDomain,diagnosticBefore,&vertices,registration117,exact117,origin117,key117,beforeProof117](bool probe,bool hit,uint64_t bytes) {
    if(exact117)registration117->Work(size_t(site),origin117,bytes,hit?0:vertices-beforeProof117,false,key117);
    if(!activeNativeGeometryWitnessDiagnostic)return;
    RecordNativeGeometryWitnessProof(site,diagnosticFamily,diagnosticVertexDomain,probe,hit,bytes,
        hit?0:vertices-diagnosticBefore);
  };
  // Keep unknown and uncertified sources on the original hot path with
  // no per-vertex diagnostic work or change to original matcher counters.
  if(!copiedBind || (!NativeMd5Model(model) && typeid(*model)!=typeid(idRenderModelStatic))) {
    const bool result=RetainedGeometryBytesMatch(model,geometry,vertices,indices);
    noteArea(AreaPath::Direct,result);record(false,false,0);return validated(result);
  }
  const bool skin=NativeMd5Model(model);
  if(skin && privateMd5Bind && retained_detail::NativeHalfConversion::SupportedContext()) {
    vertices+=geometry.vertices.size();indices+=geometry.indices.size();
    if(activeNativeCaptureProfile && activeNativeCaptureProfile->enabled)
      activeNativeCaptureProfile->geometryWitnessHits+=geometry.vertices.size();
    record(true,true,0);
    return true;
  }
  uint64_t vertex=0,index=0,bytes=0;
  const bool matches=[&]() {
    const int surfaces=NativeSurfaceCount(model);
    if(surfaces<=0 || geometry.surfaces.size()!=size_t(surfaces) ||
       geometry.skinJointCount!=(skin?uint32_t(model->NumJoints()):0) ||
       (skin?geometry.skinInfluences.size()!=geometry.vertices.size():!geometry.skinInfluences.empty()) ||
       !geometry.completedDrawVertexBytes.empty() || copiedVertices!=geometry.vertices.size())return false;
    for(int ordinal=0;ordinal<surfaces;++ordinal) {
      const auto surface=NativeSurface(model,ordinal);if(!surface || !surface.Geometry())return false;
      const auto tri=surface.Geometry();
      const int triVertexCount=tri.NumVerts(),triIndexCount=tri.NumIndexes();
      const auto *triVertices=tri.Vertices();
      const auto *triIndices=tri.Indices();

      if(triVertexCount<0 || triIndexCount<0 || (triVertexCount && !triVertices) || (triIndexCount && !triIndices) ||
         uint64_t(triVertexCount)>geometry.vertices.size()-std::min<uint64_t>(vertex,geometry.vertices.size()) ||
         uint64_t(triIndexCount)>geometry.indices.size()-std::min<uint64_t>(index,geometry.indices.size()))return false;
      const auto &range=geometry.surfaces[ordinal];
      if(range.ordinal!=uint32_t(ordinal) || range.firstVertex!=vertex || range.firstIndex!=index ||
         range.vertexCount!=uint32_t(triVertexCount) || range.indexCount!=uint32_t(triIndexCount))return false;
      // Both enabled native families require the exact concrete type. Their surface
      // accessors are read-only, so a failed probe may safely repeat them below.
      // Recheck the existing executing-thread context after EACH current surface.
      if(!retained_detail::NativeHalfConversion::SupportedContext())return false;
      if(skin)for(int n=0;n<triVertexCount;++n) {
        bytes+=sizeof(idDrawVert);
        if(std::memcmp(&triVertices[n],copiedBind+size_t(vertex)+n,sizeof(idDrawVert)))return false;
      } else {
        const uint64_t span=uint64_t(triVertexCount)*sizeof(idDrawVert);bytes+=span;
        if(span && std::memcmp(triVertices,copiedBind+size_t(vertex),size_t(span)))return false;
      }
      for(int n=0;n<triIndexCount;++n)
        if(triIndices[n]>=uint32_t(triVertexCount) || geometry.indices[size_t(index)+n]!=vertex+triIndices[n])return false;
      vertex+=uint64_t(triVertexCount);index+=uint64_t(triIndexCount);
    }
    return vertex==geometry.vertices.size() && index==geometry.indices.size();
  }();
  if(matches) {
    vertices+=vertex;indices+=index;
    if(activeNativeCaptureProfile && activeNativeCaptureProfile->enabled) {
      activeNativeCaptureProfile->geometryWitnessHits+=vertex;activeNativeCaptureProfile->geometryWitnessBytes+=bytes;
    }
    noteArea(AreaPath::Witness,true,bytes);record(true,true,bytes);
    return validated(true);
  }
  const uint64_t before=vertices;
  const bool result=RetainedGeometryBytesMatch(model,geometry,vertices,indices);
  if(activeNativeCaptureProfile && activeNativeCaptureProfile->enabled) {
    activeNativeCaptureProfile->geometryWitnessBytes+=bytes;
    activeNativeCaptureProfile->geometryWitnessFallbackVertices+=vertices-before;
  }
  noteArea(AreaPath::WitnessThenFull,result,bytes);record(true,false,bytes);
  return validated(result);
}

void Transform(const renderEntity_t &e,InstanceSnapshot &instance) {
  float *rows[]={instance.transform.row0,instance.transform.row1,instance.transform.row2};
  for(unsigned row=0;row<3;++row) {
    for(unsigned col=0;col<3;++col)rows[row][col]=e.axis[col][row];
    rows[row][3]=e.origin[row];
  }
}
bool Finite(const renderEntity_t &e) {
  for(unsigned i=0;i<3;++i) {
    if(!std::isfinite(e.origin[i]) || !std::isfinite(e.bounds[0][i]) || !std::isfinite(e.bounds[1][i]))return false;
    for(unsigned j=0;j<3;++j) {
      const float dot=e.axis[i]*e.axis[j];
      if(!std::isfinite(dot) || std::abs(dot-(i==j?1.f:0.f))>=1e-4f)return false;
    }
  }
  for(float f:e.shaderParms)if(!std::isfinite(f))return false;
  return std::isfinite(e.modelDepthHack);
}
bool EntitySupported(const idRenderEntityLocal &def,bool pose,bool weapon,bool preview) {
  const auto &e=def.ReadCleanParms();
  if((!pose && (e.callback || e.numJoints || e.joints)) ||
     e.callbackData ||
     e.remoteRenderView || (e.weaponDepthHack && !weapon) ||
     e.modelDepthHack!=0 || e.timeGroup<0 || e.timeGroup>1 ||
     (e.xrayIndex!=0 && e.xrayIndex!=1) || e.suppressSurfaceInViewID ||
     (e.allowSurfaceInViewID && !weapon) || e.suppressShadowInViewID || e.suppressShadowInLightID ||
     e.noDynamicInteractions || (!preview && (def.decals || def.overlays)) || def.needsPortalSky)return false;
  for(auto *gui:e.gui)if(gui && !preview)return false;
  return true;
}
uint64_t ChangedEntityFields(const renderEntity_t &current,const renderEntity_t &old) noexcept {
  uint64_t fields=0;renderEntity_t remainder;
  std::memcpy(&remainder,&current,sizeof(remainder));
#define RETAINED_FIELD(member,category) \
  if(std::memcmp(&current.member,&old.member,sizeof(current.member)))fields|=uint64_t(NativeRetainedEntityFields::category); \
  std::memcpy(&remainder.member,&old.member,sizeof(remainder.member))
  RETAINED_FIELD(hModel,Model);RETAINED_FIELD(entityNum,Identity);RETAINED_FIELD(bodyId,Identity);
  RETAINED_FIELD(bounds,Bounds);RETAINED_FIELD(callback,Callback);RETAINED_FIELD(callbackData,Callback);
  RETAINED_FIELD(suppressSurfaceInViewID,ViewPolicy);RETAINED_FIELD(suppressShadowInViewID,ViewPolicy);
  RETAINED_FIELD(suppressShadowInLightID,ViewPolicy);RETAINED_FIELD(allowSurfaceInViewID,ViewPolicy);
  RETAINED_FIELD(origin,Transform);RETAINED_FIELD(axis,Transform);
  RETAINED_FIELD(customShader,Material);RETAINED_FIELD(referenceShader,Material);RETAINED_FIELD(customSkin,Material);
  RETAINED_FIELD(referenceSound,ReferenceSound);RETAINED_FIELD(shaderParms,ShaderParms);RETAINED_FIELD(gui,Gui);
  RETAINED_FIELD(remoteRenderView,ViewPolicy);RETAINED_FIELD(numJoints,Joints);RETAINED_FIELD(joints,Joints);
  RETAINED_FIELD(modelDepthHack,ViewPolicy);RETAINED_FIELD(weaponDepthHack,ViewPolicy);
  RETAINED_FIELD(noSelfShadow,RenderFlags);RETAINED_FIELD(noShadow,RenderFlags);RETAINED_FIELD(noDynamicInteractions,RenderFlags);
  RETAINED_FIELD(noOverlays,RenderFlags);RETAINED_FIELD(skipMotionBlur,RenderFlags);
  RETAINED_FIELD(forceUpdate,ForceUpdate);RETAINED_FIELD(timeGroup,TimeGroup);RETAINED_FIELD(xrayIndex,Xray);
#undef RETAINED_FIELD
  if(std::memcmp(&remainder,&old,sizeof(old)))fields|=uint64_t(NativeRetainedEntityFields::Unclassified);
  return fields;
}
// Eligibility for the finite-bounds-only fast path; this never rejects a
// root. Nonfinite bounds retain the original cold/reseed failure precedence.
bool CurrentBoundsFinite(const renderEntity_t &entity) noexcept {
  for(unsigned side=0;side<2;++side)for(unsigned axis=0;axis<3;++axis)
    if(!std::isfinite(entity.bounds[side][axis]))return false;
  return true;
}
uint64_t ChangedFactoryInputFields(const renderEntity_t &current,const renderEntity_t &old,bool values,bool currentMd5Bounds=false,bool currentReferenceSound=false) noexcept {
  renderEntity_t normalized;std::memcpy(&normalized,&current,sizeof(normalized));
  normalized.origin=old.origin;normalized.axis=old.axis;
  if(currentMd5Bounds)normalized.bounds=old.bounds;
  if(currentReferenceSound)normalized.referenceSound=old.referenceSound;
  if(values){std::memcpy(normalized.shaderParms,old.shaderParms,sizeof(normalized.shaderParms));normalized.timeGroup=old.timeGroup;}
  return ChangedEntityFields(normalized,old);
}
bool SameExceptCurrentInputs(const renderEntity_t &current,const renderEntity_t &old,bool values,bool currentMd5Bounds=false,bool currentReferenceSound=false) {
  renderEntity_t normalized;
  std::memcpy(&normalized,&current,sizeof(normalized));
  normalized.origin=old.origin;normalized.axis=old.axis;
  if(currentMd5Bounds)normalized.bounds=old.bounds;
  if(currentReferenceSound)normalized.referenceSound=old.referenceSound;
  if(values){std::memcpy(normalized.shaderParms,old.shaderParms,sizeof(normalized.shaderParms));normalized.timeGroup=old.timeGroup;}
  return std::memcmp(&normalized,&old,sizeof(old))==0;
}
bool OnlyCurrentMd5ShotInputs(const renderEntity_t &current,const renderEntity_t &old) {
  const auto &parms=current.shaderParms;
  if(!std::isfinite(parms[SHADERPARM_TIMEOFFSET]) || !std::isfinite(parms[SHADERPARM_DIVERSITY]))return false;
  if(!std::memcmp(&parms[SHADERPARM_TIMEOFFSET],&old.shaderParms[SHADERPARM_TIMEOFFSET],sizeof(float)) &&
     !std::memcmp(&parms[SHADERPARM_DIVERSITY],&old.shaderParms[SHADERPARM_DIVERSITY],sizeof(float)))return false;
  renderEntity_t normalized;
  std::memcpy(&normalized,&current,sizeof(normalized));
  normalized.origin=old.origin;
  normalized.axis=old.axis;
  normalized.bounds=old.bounds; // The caller already required current finite MD5 bounds.
  std::memcpy(&normalized.shaderParms[SHADERPARM_TIMEOFFSET],&old.shaderParms[SHADERPARM_TIMEOFFSET],sizeof(float));
  std::memcpy(&normalized.shaderParms[SHADERPARM_DIVERSITY],&old.shaderParms[SHADERPARM_DIVERSITY],sizeof(float));
  return SameNativeParameters(normalized,old);
}
bool ChangedTransform(const renderEntity_t &current,const renderEntity_t &old) {
  return std::memcmp(&current.origin,&old.origin,sizeof(current.origin)) ||
      std::memcmp(&current.axis,&old.axis,sizeof(current.axis));
}
uint64_t ValueBytes(uint64_t registers) {
  uint64_t bytes=sizeof(std::vector<float>)+OwnerBytes;
  if(!Add(bytes,registers,sizeof(float)))throw std::bad_alloc();return bytes;
}
uint64_t PoseBytes(uint64_t matrices) {
  uint64_t bytes=sizeof(native_frontend::SkinPose)+OwnerBytes;
  if(!Add(bytes,matrices,sizeof(gpu::Affine)))throw std::bad_alloc();return bytes;
}
uint64_t SkyStageBytes() {return sizeof(NativeSkyStage)+OwnerBytes;}
uint64_t SkyCubeBytes() {
  // CPU headers only. Real texture/source-read bytes remain in the sky pool.
  return 2*sizeof(NativeSkyImage)+sizeof(NativeSkyGpuImage)+3*OwnerBytes;
}
std::shared_ptr<const NativeSkyImage> SealSkyCube(std::shared_ptr<const NativeSkyImage> original,
    const std::shared_ptr<const Charge> &charge) {
  NativeSkyImage image=*original;
  const auto *gpu=original->gpu.get();
  image.gpu=ChargedAlias(gpu,
      [poolImage=std::move(original),held=std::shared_ptr<const Charge>(charge)](const NativeSkyGpuImage *) mutable {
        poolImage.reset();held.reset();
      });
  // The GPU alias pins the exact pool receipt and its weak-cache control block.
  // The original image points only to its original GPU owner, never this alias.
  return Freeze(std::move(image),charge);
}
std::shared_ptr<const native_frontend::SkinPose> SealPose(
    std::shared_ptr<const native_frontend::SkinPose> pose,const std::shared_ptr<const Charge> &charge) {
  struct Owner {
    std::shared_ptr<const Charge> charge;
    std::shared_ptr<const native_frontend::SkinPose> payload;
    // Release the actual payload while this deleter still owns its reservation.
    void operator()(const native_frontend::SkinPose *) noexcept {payload.reset();charge.reset();}
  };
  const auto *address=pose.get();
  return ChargedAlias(address,Owner{charge,std::move(pose)});
}
std::shared_ptr<const native_frontend::Image> SealImage(
    std::shared_ptr<const native_frontend::Image> image,const std::shared_ptr<const Charge> &charge) {
  struct Owner {
    std::shared_ptr<const Charge> charge;
    std::shared_ptr<const native_frontend::Image> payload;
    // The provider publishes immutable snapshots; tracked replacement swaps its
    // owner. Keep that exact snapshot alive, releasing it before its full charge.
    void operator()(const native_frontend::Image *) noexcept {payload.reset();charge.reset();}
  };
  const auto *address=image.get();
  return ChargedAlias(address,Owner{charge,std::move(image)});
}
// A directory entry never holds pixels or a reservation strongly. The sealed
// alias itself owns its charge until the final strong reader releases it.
struct FrozenImageEntry {
  const native_frontend::Image *address;
  unsigned role;
  std::weak_ptr<const native_frontend::Image> provider, sealed;
};
bool FrozenImageAddressLess(const native_frontend::Image *a, const native_frontend::Image *b) noexcept {
  return std::less<const native_frontend::Image *>{}(a,b);
}
std::shared_ptr<const native_frontend::Image> FindFrozenImage(
    const std::vector<FrozenImageEntry> &directory,
    const std::shared_ptr<const native_frontend::Image> &input, unsigned role) {
  auto it=std::lower_bound(directory.begin(),directory.end(),input.get(),
      [](const auto &entry,const auto *address){return FrozenImageAddressLess(entry.address,address);});
  for(;it!=directory.end() && it->address==input.get();++it) {
    if(it->role!=role || it->provider.owner_before(input) || input.owner_before(it->provider))continue;
    auto sealed=it->sealed.lock();
    if(sealed && sealed.get()==input.get() && sealed->revision==input->revision)return sealed;
  }
  return {};
}
void SealDeclaration(native_frontend::Material &m,const std::shared_ptr<const Charge> &charge) {
  auto body=image_lease_audit::ReserveOwnedBody(image_lease_audit::OwnedTrackingActive()?image_lease_audit::PlanStringBytes(m.declaration.size()):0);
  auto value=std::string(m.declaration.Value());
  m.declaration=native_frontend::MaterialDeclaration::FromOwned(FreezeReserved(std::move(value),charge,std::move(body)));
}
void SealMaterial(native_frontend::Material &m,const std::shared_ptr<const Charge> &charge) {
  const auto &r=static_cast<const native_frontend::MaterialRegisters&>(m.registers);
  auto body=image_lease_audit::ReserveOwnedBody(image_lease_audit::OwnedTrackingActive()?image_lease_audit::PlanVectorBytes<float>(r.size()):0);
  auto value=std::vector<float>(r.begin(),r.end());
  m.registers=native_frontend::MaterialRegisters::FromOwned(
      FreezeReserved(std::move(value),charge,std::move(body)));
  SealDeclaration(m,charge);
}
}
namespace {
// Snapshot indices over the existing retained rows. No native pointer or owner
// is copied; the caller pins the private directory revision through CPU commit.
struct RetainedRowVisits {
  const uint32_t *slots;uint32_t count;
  struct Cursor {
    const uint32_t *slots;uint32_t index;
    uint32_t operator*() const noexcept {return slots?slots[index]:index;}
    Cursor &operator++() noexcept {++index;return *this;}
    bool operator!=(const Cursor &other) const noexcept {return index!=other.index;}
  };
  Cursor begin() const noexcept {
    // One arithmetic observation per requested span, not a TLS counter update
    // on every empty legacy row. Exact for completed warm loops; early-error
    // or cold recipe-prefix paths may request more than they actually visit.
    if(activeNativeSceneTraversalDiagnostic)activeNativeSceneTraversalDiagnostic->postCensusRowVisits+=count;
    return {slots,0};
  }
  Cursor end() const noexcept {return {slots,count};}
};
}
namespace {
idCVar r_cleanPortalStatic127("r_cleanPortalStatic127", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Use writer-certified exact rigid factory recipes in the connected portal-scoped profile");
idCVar r_cleanWarmPortalEligibility127("r_cleanWarmPortalEligibility127", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Record bounded Stage127 portal candidate eligibility evidence");
idCVar r_cleanRigidRemaps127("r_cleanRigidRemaps127", "0", CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Reuse constant file-binary remaps from current retained recipes");
idCVar r_cleanCheckedRecipeIndex127("r_cleanCheckedRecipeIndex127", "0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Index native checked factory recipe ordinals for a single capture attempt");
bool PortalCandidate127(const NativeFrontendConfig &config) noexcept {
  return config.portal.fullMap == 0 && config.corePreview && !config.filteredStaticDiagnostic &&
      r_cleanPortalStatic127.GetBool();
}
idCVar r_cleanCompactWarmValues("r_cleanCompactWarmValues","0", CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Use compact per-surface operands for matched warm factory recipes");
idCVar r_cleanCensusMask127("r_cleanCensusMask127","0", CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Write exact built-in checked selection directly into the current census mask");
idCVar r_cleanCensusMaterialReuse127("r_cleanCensusMaterialReuse127","0", CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Reuse eligible diagnostic material classifications within the checked census");
idCVar r_cleanOwnedRigidPartition127("r_cleanOwnedRigidPartition127","0", CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,
    "Use published binary rigid rows before preparation and capture");
bool OwnedRigidPartition127(const NativeFrontendConfig &config) noexcept {
  return config.eventFedStatic121 && config.portal.fullMap==0 && config.corePreview &&
      !config.filteredStaticDiagnostic && !PortalCandidate127(config) &&
      r_cleanOwnedRigidPartition127.GetBool() && !image_lease_audit::OwnedTrackingActive();
}
namespace eligibility = portal_eligibility127;
idCVar r_cleanUseFactoryBindingRanges("r_cleanUseFactoryBindingRanges","0",
    CVAR_RENDERER | CVAR_INIT | CVAR_BOOL,"Reuse complete ordered retained binding ranges");
}

struct NativeRetainedScene::Impl {
  bool reportedAirlockHeader=false;
  struct Source;
  struct Row {
    std::shared_ptr<Source> local122;
    bool pending122=false;
    const idRenderEntityLocal *definition=nullptr;
    InstanceHandle handle;
    // Existing two per-slot snapshots are factored out of the row directory.
    // Certified unchanged rows share the current cell; no native pointer escapes.
    const renderEntity_t *parms=nullptr;
    uint64_t parameterRevision=0;
    const renderEntity_t &Parms() const noexcept {assert(parms);return *parms;}
    uint32_t dense=UINT32_MAX,source=UINT32_MAX,recipe=UINT32_MAX;
    uint32_t factorySource121=UINT32_MAX,nextSource121=UINT32_MAX,prevSource121=UINT32_MAX,surfaces121=0;
    bool closed121=false;
    uint64_t rigidSelectionScratch=0;
    uint64_t certifiedInputRevision127=0, certifiedInstanceRoot127=0;
    uint32_t value=UINT32_MAX; // Current draft only; never read from an applied row.
    uint32_t poseMatrices=0; // Validated signed-safe native padding for this draft.
    bool live=false,included=false,pose=false,sky=false,transformChanged=false,valueChanged=false;
    bool transformOnly121=false; // Attempt-local. The normal writer record is still acknowledged.
    void StageAbsent(InstanceHandle identity) noexcept {
      // Dead parameter bytes have no authority: all readers require live, and
      // a later native definition receives complete Row{} initialization.
      // Reset every other field even after a failed partially staged attempt.
      local122.reset();pending122=false;
      definition=nullptr;handle=identity;parms=nullptr;parameterRevision=0;
      dense=source=recipe=value=UINT32_MAX;
      certifiedInputRevision127=certifiedInstanceRoot127=rigidSelectionScratch=0;poseMatrices=0;
      live=included=pose=sky=transformChanged=valueChanged=closed121=transformOnly121=false;
      factorySource121=nextSource121=prevSource121=UINT32_MAX;surfaces121=0;
    }
  };
  struct Binding {
    const idMaterial *material=nullptr;
    PrototypeMaterialSelection selection;
    NativeMaterialImages images{};
    uint32_t ordinary=UINT32_MAX,registerCount=0;
    uint64_t materialIdentity=0,materialVersion=0;
    bool dynamic=false,sky=false;
  };
  struct RegisteredCensusStage {
    enum Kind { Assignments, Recipes, Materials, Images, Subscribers, Count };
    std::array<uint64_t,Count> live{}, requested{}, peak{};
    std::array<uint64_t,4> ordinary{}, exceptions{};
    uint64_t available=0, requestedTotal=0, peakTotal=0, recipesBuilt=0;
    const char *first=nullptr, *result="gated";
    void Decline(const char *reason) noexcept {
      if(!first)first=reason;
    }
    void Report(uint64_t root,bool selectors) const {
      common->Printf("  registered_census_cold root=%llu enabled=%d selectors=%d result=%s first=%s "
          "available=%llu requested=%llu peak=%llu "
          "assignments=%llu/%llu recipes=%llu/%llu materials=%llu/%llu images=%llu/%llu subscribers=%llu/%llu "
          "ordinary_area=%llu ordinary_inline=%llu ordinary_file=%llu ordinary_other=%llu "
          "exception_area=%llu exception_inline=%llu exception_file=%llu exception_other=%llu\n",
          root,r_cleanRegisteredStaticCensus.GetBool(),selectors,result,first?first:"none",available,requestedTotal,peakTotal,
          requested[Assignments],peak[Assignments],requested[Recipes],peak[Recipes],requested[Materials],peak[Materials],
          requested[Images],peak[Images],requested[Subscribers],peak[Subscribers],
          ordinary[0],ordinary[1],ordinary[2],ordinary[3],exceptions[0],exceptions[1],exceptions[2],exceptions[3]);
    }
  };
  static size_t RegisteredCensusFamily(const idRenderModelStatic &model) noexcept {
    if(model.IsStaticWorldModel())return 0;
    const auto origin=model.LastSuccessfulStaticLoad117();
    if(origin==StaticLoadOrigin117::MapText || origin==StaticLoadOrigin117::MapBinary)return 1;
    return origin==StaticLoadOrigin117::FileBinary?2:3;
  }
  struct RegisteredCensusRecipe {
    std::atomic<bool> valid{true};
    std::unique_ptr<uint32_t[]> exceptions;
    uint32_t exceptionCount=0,ordinary=0;
    const idDeclSkin *skin=nullptr;
    static void Withdraw(void *context) noexcept {
      static_cast<RegisteredCensusRecipe *>(context)->valid.store(false,std::memory_order_release);
    }
    NativeDeclBindingLink skinLink; // Unlinks before the validity flag is destroyed.
  };
  struct RegisteredCensusMaterial {
    std::shared_ptr<const NativeOpaqueMaterial> authored;
    std::mutex mutex;
    bool valid=true;
    std::unique_ptr<RegisteredCensusRecipe *[]> recipes;
    uint32_t recipeCount=0,recipeCapacity=0;
    // Link destruction joins the corresponding native writer before the
    // subscriber vector and mutex go away.
    NativeDeclBindingLink declaration;
    std::unique_ptr<NativeImageSelectorDependency[]> images;
    std::array<const idImage *,NativeOpaqueMaterial::MaxStages+3> imageKeys{};
    uint32_t imageCount=0;
    static void Withdraw(void *context) noexcept {
      auto &group=*static_cast<RegisteredCensusMaterial *>(context);
      const std::lock_guard lock(group.mutex);
      group.valid=false;
      for(uint32_t i=0;i<group.recipeCount;++i)RegisteredCensusRecipe::Withdraw(group.recipes[i]);
    }
  };
  struct Source {
    // Serial recipe/dependency metadata is attached to the existing row.
    // Roots pin only the independently charged immutable Product graph.
    std::shared_ptr<const Charge> metadataLease122,outputLease122;
    std::unique_ptr<NativeRetainedDependencySet> facts122;
    std::unique_ptr<NativeWorldSource> draft122;
    uint64_t outputBytes122=0;
    const idRenderModelStatic *model=nullptr;
    SourceKey key;
    std::shared_ptr<const native_frontend::Products> product;
    std::vector<Binding> bindings;
    const idDeclSkin *remapSkin=nullptr;
    const idMaterial *remapShader=nullptr;
    uint64_t remapDeclEpoch=0,rigidSelectionScratch=0;
    static const idMaterial *EffectiveRemap(const void *recipe,int ordinal) noexcept {
      return static_cast<const Source*>(recipe)->bindings[size_t(ordinal)].material;
    }
    uint32_t ownerSlot=UINT32_MAX; // Current directory search witness only.
    uint32_t head121=UINT32_MAX,proofPosition121=UINT32_MAX,providerSlot121=UINT32_MAX;
    bool geometryClosed121=false,bindingsClosed121=false;
    StaticLoadOrigin117 origin121=StaticLoadOrigin117::Unknown;
    eligibility::SourceEvidence meshEvidence127;
    eligibility::BindingEvidence bindingEvidence127;
    static const idMaterial *Effective121(const void *p,uint32_t i) noexcept {return static_cast<const Source*>(p)->bindings[i].material;}
    static bool Omitted121(const void *p,uint32_t i) noexcept {return static_cast<const Source*>(p)->product->surfaceMaterials[i].diagnosticOmitted;}
    bool dynamic=false,sky=false,dependencyRetired=false;
    // A model-wide assignment record. Ordinals are implicit in the vector.
    struct Assignment { const idMaterial *original; bool hasGeometry; };
    std::unique_ptr<Assignment[]> authoredAssignments;
    std::unique_ptr<RegisteredCensusRecipe> registeredCensus;
    // Nonzero only when the complete ordered recipe has original/effective,
    // skin and image writer links. The source cell covers even omitted leaves.
    uint64_t selectorFootprint=0;
    const idDeclSkin *selectorSkin=nullptr;
    NativeWriterInbox121::Event selectorSource{};
    mutable bool geometryOwnedUsedThisAttempt=false; // Private serial staging only; no root authority.
  };
#if defined(_WIN64)
  static_assert(sizeof(Source)>=80,"New producer index metadata must be charged by the actual Source extent");
#endif
  struct Factory {
    struct SelectorKey {
      enum class Kind { Image, Material, Skin };
      uint32_t source;
      Kind kind;
      const void *native;
      bool operator<(const SelectorKey &other) const {
        if(source!=other.source)return source<other.source;
        if(kind!=other.kind)return kind<other.kind;
        return std::less<const void*>{}(native,other.native);
      }
      bool operator==(const SelectorKey &other) const {return source==other.source && kind==other.kind && native==other.native;}
    };
    struct SelectorImages {
      struct Entry {
        SelectorKey key{};
        NativeImageSelectorDependency dependency;
      };
      struct Declaration {
        SelectorKey key{};
        NativeDeclBindingLink dependency;
      };
      std::shared_ptr<const Charge> charge; // Released after its stable links unlink.
      std::unique_ptr<Entry[]> links;
      std::unique_ptr<Declaration[]> declarations;
      uint32_t count=0,declarationCount=0;
    };
    std::shared_ptr<const Charge> charge;
    std::optional<Charge> registeredCensusCharge;
    std::vector<Source> sources; // Unique native sources, separate from selection recipes.
    std::vector<Source> recipes;
    std::vector<uint32_t> proofSources121; // Compact fallback geometry indices only.
    std::unique_ptr<NativeRetainedDependencySet> dependencies;
    std::vector<FrozenImageEntry> frozenImages; // Address sorted, weak even for older held revisions.
    std::unique_ptr<SelectorImages> selectorImages;
    // Material subscribers must unlink before the recipes they point into.
    std::map<const idMaterial *,std::unique_ptr<RegisteredCensusMaterial>> registeredMaterials;
    uint64_t registeredBulk=0;
    int registeredAnisotropy=-1;
    uint64_t selectorBulk=0;
    uint64_t outputBytes=0, publicationRoot127=0;
  };
  void StageFactoryImageSelectors(Factory &,NativeWorldMembership &,uint64_t);
  void CompleteFactoryBindingRanges(Factory &,NativeWorldMembership &);
  void StageRegisteredCensus(Factory &,NativeWorldMembership &,uint64_t ordinals,RegisteredCensusStage &);
  struct BindingPassContext;
  static const Source *RegisteredCensus(const BindingPassContext &,uint32_t,
      NativeMaterialCaptureSelections &);
  struct BindingPassContext {
    const Impl *state;
    const idRenderWorldLocal *world;
    NativeWorldMembership *membership;
    const NativeWriterInbox121 *inbox;
    uint64_t sequence,decl;
    mutable bool used=false;
  };
  bool BindingRangesEnabled(idRenderWorldLocal &,NativeWorldMembership &,const NativeFrontendConfig &) const;
  static const Source *BindingRange(const BindingPassContext &,uint32_t);
  static bool BindingFootprint(const void *opaque,uint32_t slot,uint64_t &surfaces,uint64_t &bytes) {
    const auto &pass=*static_cast<const BindingPassContext*>(opaque);
    const auto *receipt=BindingRange(pass,slot);
    if(!receipt)return false;
    pass.used=true;
    surfaces=receipt->bindings.size();bytes=receipt->selectorFootprint;
    return true;
  }
  static bool HasRecipe122(const Row &row,const Factory *factory) noexcept {
    return bool(row.local122) || (factory && row.recipe<factory->recipes.size());
  }
  static const Source &Recipe122(const Row &row,const Factory *factory) noexcept {
    assert(HasRecipe122(row,factory));
    return row.local122?*row.local122:factory->recipes[row.recipe];
  }
  struct ProjectionContext123 {
    const Impl *state=nullptr;const NativeRetainedSelection *selection=nullptr;
    const NativeRetainedDependencySet *base=nullptr;const NativeWorldMembership *membership=nullptr;
    const uint32_t *work=nullptr;uint32_t workCount=0;uint64_t *checks=nullptr;
  };
  static bool CurrentProjectionOwner123(const void *opaque,uint32_t slot) noexcept {
    const auto &ctx=*static_cast<const ProjectionContext123*>(opaque);
    if(slot>=ctx.state->slots)return false;
    const auto &row=ctx.state->staged[slot];
    const auto &owner=ctx.selection->owners[slot];
    return row.live && owner.entity && owner.inputs123_ && owner.entity==row.definition &&
        row.handle==owner.identity123_ && owner.identity123_==ctx.membership->Identity(slot) &&
        owner.inputs123_==row.parms;
  }
  static uint32_t ProjectionWitness123(const void *opaque,const idRenderModel *anchor,uint32_t preferred,
      NativeRetainedDependencies::WitnessKind123 kind,uint64_t index,uint64_t checkedOrder) noexcept {
    const auto &ctx=*static_cast<const ProjectionContext123*>(opaque);const auto &state=*ctx.state;
    uint32_t best=UINT32_MAX;
    uint64_t order=UINT64_MAX;
    auto candidate=[&](uint32_t slot) {
      if(slot>=state.slots)return;
      if(ctx.checks)++*ctx.checks;
      if(!CurrentProjectionOwner123(opaque,slot))return;
      const auto rank=NativeRetainedDependencies::OwnerReferenceOrder123(*ctx.base,ctx.selection->owners[slot],kind,index);
      if(rank<order){best=slot;order=rank;}
    };
    candidate(preferred);
    if(checkedOrder<order){best=uint32_t(checkedOrder>>32);order=checkedOrder;}
    if(best!=UINT32_MAX && order<=NativeRetainedDependencies::WitnessBound123(*ctx.base,kind,index))return best;
    // Recover a lost/possibly moved witness inside its one existing source
    // cohort. This is private record lookup, never native geometry/selection.
    if(state.factory)for(const auto &source:state.factory->sources)if(source.model==anchor) {
      uint32_t hops=0;
      for(uint32_t slot=source.head121;slot<state.slots;slot=state.rows[slot].nextSource121) {
        if(++hops>state.slots)return UINT32_MAX;
        candidate(slot);
      }
      break;
    }
    return best;
  }
  static bool UsageOwner124(const Row &row,const Factory &f,NativeRetainedSelectionOwner &out) noexcept {
    if(!row.closed121 || !row.live || !row.included || row.local122 || row.recipe>=f.recipes.size() ||
        !row.parms || !row.definition)return false;
    const auto &recipe=f.recipes[row.recipe];
    if(!recipe.product || recipe.bindings.size()!=recipe.product->surfaceMaterials.size())return false;
    out.entity=row.definition;out.included=out.trackSource=true;out.surfaces=uint32_t(recipe.bindings.size());
    out.Cached121(&recipe,Source::Effective121,Source::Omitted121);
    out.Captured123(row.parms,row.handle,recipe.key,false,nullptr);return true;
  }
  // Row::source is a current-census ordinal, not a permanent factory index.
  // An omitted no-Product source can disappear without moving the surviving
  // factory payloads. Resolve the old association with saved pointer equality;
  // never inspect a removed native model or trust a compacted census ordinal.
  const Source *TrackedSource(const Row &row) const noexcept {
    if(!factory || !row.live || !row.parms || row.source==UINT32_MAX)return nullptr;
    auto matches=[&](const Source &source) noexcept {
      return !source.dependencyRetired && source.model==row.Parms().hModel;
    };
    if(row.source<factory->sources.size() && matches(factory->sources[row.source]))return &factory->sources[row.source];
    for(const auto &source:factory->sources)if(matches(source))return &source;
    return nullptr;
  }
  const Source *CoveredSource(const idRenderModel *model,const SourceKey &key) const noexcept {
    if(!factory)return nullptr;
    for(const auto &source:factory->sources)
      if(!source.dependencyRetired && source.model==model && source.key==key)return &source;
    return nullptr;
  }
  std::shared_ptr<Budget> budget;
  std::shared_ptr<const Charge> metadataCharge;
  std::unique_ptr<Row[]> rows,staged;
  std::unique_ptr<renderEntity_t[]> parameters;
  std::unique_ptr<NativeChangeRecord[]> records;
  std::unique_ptr<uint32_t[]> activeSlots;
  std::unique_ptr<int32_t[]> pending;
  uint32_t pendingEntries=0;
  std::unique_ptr<const idRenderModelStatic *[]> models;
  std::unique_ptr<SourceKey[]> keys;
  std::unique_ptr<bool[]> empty,dynamic;
  std::unique_ptr<const idRenderModelStatic *[]> areaModels;
  std::unique_ptr<uint8_t[]> areaSeen;
  std::unique_ptr<Factory> factory;
  std::shared_ptr<const OwnedNativeRoot> current;
  NativeRetainedLimits limits;
  uint32_t slots=0,maxSources=0,imageSlots=0,areaCount=0;
  uint64_t tableSamples=0;
  bool skyEnabled=false;
  SkySettings skyCaps;
  std::weak_ptr<NativeSkyPool> skyPool;
  uint64_t cpuVersion=0,journalIdentity=0,lastRoot=0;
  uint64_t writerManager120=0,writerManagerRevision120=0;
  std::unique_ptr<uint64_t[]> closedWords121;
  std::unique_ptr<uint32_t[]> workSlots121,proofWork121,sourceMap121;
  uint32_t transformWorkBegin121=0; // The unused tail of workSlots121, in reverse slot order.
  std::unique_ptr<NativeWriterInbox121::Event[]> inboxEvents121;
  uint32_t workCount121=0,proofCount121=0,inboxCount121=0;
  uint64_t declEpoch121=0,managerEpoch121=0,closedSurfaces121=0,closedScratch121=0,closedMembers121=0,
      attemptSequence121=0,attemptDecl121=0;
  bool enabled121=false,fast121=false;
  NativeProducerProfile121 guard121;
  NativeRetainedWork121 work121;
  AdmissionError Collect121(idRenderWorldLocal &,NativeWorldMembership &,const NativeFrontendConfig &,capture_diagnostic127::Attempt &);
  void BuildWork121(idRenderWorldLocal &,NativeWorldMembership &,const NativeFrontendConfig &,capture_diagnostic127::Attempt &);
  static bool CopyRigidTransform121(idRenderWorldLocal &,NativeWorldMembership &,
      const Row &,const NativeChangeRecord &,renderEntity_t &);
  void CommitLinks121(bool cold,uint32_t pendingCount);
  struct SourceClosure121 {
    uint32_t index,providerSlot;
    eligibility::SourceEvidence evidence;
  };
  struct RowClosure121 {
    eligibility::Row result;
    NativeWriterRoute120 route=NativeWriterRoute120::Unavailable;
  };
  struct Certification127 {
    std::vector<SourceClosure121> sources;
    std::vector<eligibility::BindingEvidence> bindings;
    std::vector<RowClosure121> rows;
  };
  uint32_t FactorySource121(const Row &,const Factory &) const noexcept;
  SourceClosure121 CheckSourceClosure121(NativeWorldMembership &,const Factory &,uint32_t,
                                         uint64_t,bool publishing=false) const;
  static eligibility::BindingEvidence CheckBindingClosure121(const Source &,uint64_t,bool);
  static RowClosure121 CheckRowClosure121(NativeWorldMembership &,Row &,const Factory &,
      uint32_t,bool,bool,bool,uint64_t,bool);
  void ApplySourceClosure121(const SourceClosure121 &,bool,eligibility::Root *,bool allowGeometry=true);
  static void ApplyBindingClosure121(Source &,const eligibility::BindingEvidence &,bool,eligibility::Root *);
  void ApplyRowClosure121(uint32_t,bool,const RowClosure121 &,eligibility::Root *);
  bool StageCertification127(NativeWorldMembership &,const Factory &,bool,uint32_t,uint64_t,
                             bool,bool,Certification127 &);
  void ApplyCertification127(bool,uint32_t,bool,const Certification127 &,eligibility::Root *);
  void ResetClosedRows121();
  void RebuildProviderSlots121();
  void Certify121(NativeWorldMembership &,bool cold,uint32_t pendingCount,
                  bool portalCandidate,bool ownedRigid,bool recordFacts,eligibility::Root *);
  void RecordEligibility127(eligibility::Root &,const Row &,eligibility::Row,uint8_t) const noexcept;

};
#include "NativeProducer121.inl"

#include "NativeFactoryBindings.inl"

const char *NativeRetainedReservationSiteName(NativeRetainedReservationSite site) noexcept {
  switch(site) {
#define RETAINED_SITE(name) case NativeRetainedReservationSite::name:return #name
    RETAINED_SITE(None);RETAINED_SITE(Metadata);RETAINED_SITE(SelectionScratch);RETAINED_SITE(CurrentScratch);
    RETAINED_SITE(Factory);RETAINED_SITE(SkyCube);RETAINED_SITE(DenseRoot);RETAINED_SITE(CurrentPose);
    RETAINED_SITE(InstanceProduct);RETAINED_SITE(CurrentValue);RETAINED_SITE(ColdPose);RETAINED_SITE(ColdSkyStage);RETAINED_SITE(RootClone);
    RETAINED_SITE(ReferenceBindingSelection);RETAINED_SITE(ReferenceBindingRows);RETAINED_SITE(FrozenImage);
    RETAINED_SITE(ReferenceResolveSelection);RETAINED_SITE(ReferenceValueScratch);RETAINED_SITE(ReferenceOutput);
#undef RETAINED_SITE
  }return "Unknown";
}
const char *NativeRetainedReservationRefusalName(NativeRetainedReservationRefusal kind) noexcept {
  switch(kind) {
    case NativeRetainedReservationRefusal::None:return "None";
    case NativeRetainedReservationRefusal::Bytes:return "Bytes";
    case NativeRetainedReservationRefusal::Versions:return "Versions";
    case NativeRetainedReservationRefusal::MissingBudget:return "MissingBudget";
  }return "Unknown";
}
const char *NativeRetainedReseedReasonName(NativeRetainedReseedReason reason) noexcept {
  switch(reason) {
#define RETAINED_REASON(name) case NativeRetainedReseedReason::name:return #name
    RETAINED_REASON(None);RETAINED_REASON(Initial);RETAINED_REASON(EntityRemoved);RETAINED_REASON(OmittedInput);
    RETAINED_REASON(EntityIncarnation);RETAINED_REASON(ExcludedSourceTransition);RETAINED_REASON(SourceChanged);
    RETAINED_REASON(CurrentEntityInput);RETAINED_REASON(RecipeMissing);RETAINED_REASON(DependencyChanged);RETAINED_REASON(NonfiniteOpacity);
#undef RETAINED_REASON
  }return "Unknown";
}
const char *NativeRetainedEntityEventName(NativeRetainedEntityEvent event) noexcept {
  switch(event) {
#define RETAINED_EVENT(name) case NativeRetainedEntityEvent::name:return #name
    RETAINED_EVENT(None);RETAINED_EVENT(Input);RETAINED_EVENT(Added);RETAINED_EVENT(Removed);RETAINED_EVENT(Replaced);
#undef RETAINED_EVENT
  }return "Unknown";
}
const char *NativeRetainedDiagnosticModelKindName(NativeRetainedDiagnosticModelKind kind) noexcept {
  switch(kind) {
#define RETAINED_MODEL(name) case NativeRetainedDiagnosticModelKind::name:return #name
    RETAINED_MODEL(None);RETAINED_MODEL(Temporary);RETAINED_MODEL(RegisteredMd5);
    RETAINED_MODEL(RegisteredReusable);RETAINED_MODEL(RegisteredOther);RETAINED_MODEL(Removed);
#undef RETAINED_MODEL
  }return "Unknown";
}
NativeRetainedScene::NativeRetainedScene()=default;
NativeRetainedScene::~NativeRetainedScene()=default;
bool NativeRetainedScene::ConfigurationSupported(const NativeFrontendConfig &config) noexcept {
  const auto &admission=config.assets.admission;
  return (!config.filteredStaticDiagnostic || config.corePreview) &&
      admission.ValidNativeTableCapacity() &&
      (admission.allowNativeSky ? (config.assets.sky && admission.sky.sources && admission.sky.sources<=16 &&
         admission.sky.versions>=admission.sky.sources && admission.sky.gpuBytes) : !admission.sky.Enabled());
}
uint64_t NativeRetainedScene::LogicalBytes() const noexcept {
  return impl_ && impl_->budget ? impl_->budget->bytes.load(std::memory_order_relaxed):0;
}
uint64_t NativeRetainedScene::CpuVersion() const noexcept {return impl_?impl_->cpuVersion:0;}
uint64_t NativeRetainedScene::UseRevision124() const noexcept {
  return impl_ && impl_->factory?NativeRetainedDependencies::ClosedUseRevision124(*impl_->factory->dependencies):0;
}
RootStamp NativeRetainedScene::CurrentStamp() const noexcept {
  return impl_ && impl_->current ? impl_->current->snapshot.stamp:RootStamp{};
}
std::shared_ptr<const NativeRetainedBudgetObservation> NativeRetainedScene::ObserveBudget() const noexcept {
  return impl_?impl_->budget:nullptr;
}
AdmissionError NativeRetainedScene::ValidateBeforePreparation(idRenderWorldLocal &world,
    NativeWorldMembership &membership,const NativeFrontendConfig &config) const {
  capture_diagnostic127::Attempt diagnostic(capture_diagnostic127::Site::Guard,config.eventFedStatic121,config.portal.fullMap);
  NativeCapturePhase retainedPhase(&NativeCaptureProfile::retainedGuardCensusUs);
  const auto stamp=membership.CurrentStamp(0);
  const auto journal=membership.journal_;
  if(!NativeFrontendHasSerialOwner() || membership.EntityMutationInProgress() ||
     membership.world_!=&world || world.cleanMembership!=&membership || membership.exhausted_ ||
     !journal || journal->Status()!=NativeJournalStatus::Ready || journal->SlotCapacity()!=config.nativeSlots ||
     (impl_ && impl_->journalIdentity && impl_->journalIdentity!=journal->Identity()))
    return {AdmissionCode::InvalidIdentity,stamp,{},0,0,"Retained preparation requires its healthy joined journal namespace","Activate a fresh native owner"};
  if(config.eventFedStatic121) {
    diagnostic.Outcome(CaptureReason127::GuardNoRetainedState);
    if(auto e=membership.EnableWriterInbox121(config.retained.journalMetadataBytes)) {
      diagnostic.Outcome(CaptureReason127::InboxEnableFailed);
      return e;
    }
    if(impl_) {
      if(auto e=impl_->Collect121(world,membership,config,diagnostic))return e;
      impl_->BuildWork121(world,membership,config,diagnostic);
    }
  } else diagnostic.Outcome(CaptureReason127::ProfileDisabled);
  uint32_t workGuard121=0;
  const bool fastGuard121=impl_ && impl_->fast121;
  NativeRetainedWorkScope121 producerScope121(fastGuard121?&impl_->work121:nullptr);
  bool sparse=NativeSparseTraversalEnabled() && journal->SparseDirectoryAvailable(world);
  const bool initiallySparse=sparse;
  const auto directoryRevision=sparse?world.CleanEntityDirectoryRevision():0;
  auto nextGuardSlot=[&](uint32_t first) {
    if(fastGuard121)return workGuard121<impl_->workCount121?impl_->workSlots121[workGuard121++]:config.nativeSlots;
    if(sparse && (!journal->SparseDirectoryAvailable(world) || world.CleanEntityDirectoryRevision()!=directoryRevision))sparse=false;
    return sparse?journal->NextCandidateSlot(first,true):first;
  };
  const uint32_t censusEnd=std::max(config.nativeSlots,uint32_t(world.CleanEntityDefCount()));
  auto validateGuardSlot=[&](uint32_t slot)->AdmissionError {
    if(activeNativeSceneTraversalDiagnostic) {
      if(sparse)++activeNativeSceneTraversalDiagnostic->guardSparseSlots;
      else ++activeNativeSceneTraversalDiagnostic->guardLegacySlots;
    }
    if(config.eventFedStatic121 && impl_) {
      auto &p=impl_->guard121;p.enabled=true;p.fast=fastGuard121;
      if(slot<impl_->slots && impl_->rows[slot].closed121) {
        if(journal->cells_[slot].touchedIndex!=UINT32_MAX)++p.guardDirty;else ++p.epochCold;
      } else ++p.guardFallback;
    }
    CountNativeDependencyEntityVisit();
    const auto *definition=slot<uint32_t(world.CleanEntityDefCount())?world.ReadCleanEntityDef(int(slot)):nullptr;
    if(slot>=config.nativeSlots) {
      if(definition)return {AdmissionCode::CapacityExceeded,stamp,{},slot,config.nativeSlots,"Current native entity exceeds journal slot capacity","Supply a complete explicit native slot domain"};
      return {};
    }
    const auto &cell=journal->cells_[slot];const auto &record=cell.record;
    const auto identity=membership.Identity(slot);
    if(definition && (!identity.generation || definition->world!=&world || definition->index!=int(slot) ||
        !record.live || !(record.handle==identity)))
      return {AdmissionCode::InvalidIdentity,stamp,{},0,0,"Current native incarnation lacks exact journal history before preparation","Use tracked native mutation"};
    if(!definition && (identity.generation || record.live))
      return {AdmissionCode::InvalidIdentity,stamp,{},0,0,"Current native removal disagrees with journal membership","Use tracked native mutation"};
    if(impl_ && impl_->current && slot<impl_->slots) {
      const auto &old=impl_->rows[slot];
      if(old.live && definition && old.handle==identity) {
        const bool owned=NativeOwnedInstanceReuseEnabled() && old.definition==definition && old.parameterRevision &&
            world.CleanAreaDirectoryOwned() && definition->CleanOwnedAreaInputs() &&
            definition->CleanAreaInputRevision()==old.parameterRevision;
        if(owned && activeNativeOwnedInstanceDiagnostic)++activeNativeOwnedInstanceDiagnostic->guardHits;
        if(old.definition!=definition || (!owned && !SameNativeParameters(old.Parms(),definition->ReadCleanParms()) && cell.touchedIndex==UINT32_MAX))
          return {AdmissionCode::InvalidIdentity,stamp,{},0,0,"Native entity changed without journal invalidation before preparation","Use tracked native mutation"};
      } else if((old.live || definition) && cell.touchedIndex==UINT32_MAX)
        return {AdmissionCode::InvalidIdentity,stamp,{},0,0,"Native membership changed without pending journal history before preparation","Use tracked native mutation"};
    }
    return {};
  };
  for(uint32_t slot=nextGuardSlot(0);slot<censusEnd;slot=nextGuardSlot(slot+1)) {
    if(sparse && slot>=config.nativeSlots)break;
    if(auto error=validateGuardSlot(slot))return error;
  }
  retainedPhase.Next(&NativeCaptureProfile::retainedGuardLifetimesUs);
  if(impl_ && impl_->factory) {
    auto status=NativeRetainedDependencies::ValidateLifetimes(*impl_->factory->dependencies,world,membership,config);
    if(status)return status;
    status=NativeRetainedDependencies::ValidateCurrentBindFacts(*impl_->factory->dependencies,world,membership,config);
    if(status)return status;
  }
  retainedPhase.Next(&NativeCaptureProfile::retainedGuardGeometryUs);
  if(!config.assets.admission.ValidNativeTableCapacity())
    return {AdmissionCode::CapacityUnconfigured,stamp,{},config.assets.admission.maxNativeTableSamples,uint64_t(INT_MAX),
      "Native table capacity must be zero or between two and INT_MAX stored samples","Configure the native table capacity before attachment"};
  if(!membership.Assets() || membership.Assets()->NativeTableSampleCapacity()!=config.assets.admission.maxNativeTableSamples ||
     (impl_ && impl_->tableSamples!=config.assets.admission.maxNativeTableSamples))
    return {AdmissionCode::InvalidRoot,stamp,{},config.assets.admission.maxNativeTableSamples,
      membership.Assets()?membership.Assets()->NativeTableSampleCapacity():0,
      "Retained checked-table mode or capacity differs from native attachment","Activate a fresh serial store with the same native table capacity"};
  if(!membership.Assets()->SkyAttachmentMatches(config.assets) || (impl_ &&
      (impl_->skyEnabled!=config.assets.admission.allowNativeSky || (impl_->skyEnabled &&
       (impl_->skyCaps.sources!=config.assets.admission.sky.sources || impl_->skyCaps.versions!=config.assets.admission.sky.versions ||
        impl_->skyCaps.gpuBytes!=config.assets.admission.sky.gpuBytes || impl_->skyPool.owner_before(config.assets.sky) || config.assets.sky.owner_before(impl_->skyPool))))))
    return {AdmissionCode::InvalidRoot,stamp,{},0,0,"Retained sky mode/capacity/pool differs from native attachment","Activate a fresh serial store and native sky pool"};
  if(!config.assets.imageSlots)
    return {AdmissionCode::CapacityUnconfigured,stamp,{},0,0,"Explicit retained attachment image capacity is required","Configure the native image provider before attachment"};
  if(impl_ && impl_->imageSlots!=config.assets.imageSlots)
    return {AdmissionCode::InvalidRoot,stamp,{},config.assets.imageSlots,impl_->imageSlots,"Retained attachment image capacity changed","Activate a fresh serial store and native provider"};
  if(impl_ && impl_->factory)for(uint32_t proof121=0;
      proof121<(impl_->fast121?impl_->proofCount121:impl_->factory->sources.size());++proof121) {
    const auto &source=impl_->factory->sources[impl_->fast121?impl_->proofWork121[proof121]:proof121];
    if(config.eventFedStatic121)++impl_->guard121.guardGeometrySources;
    if(source.dependencyRetired)continue;
    if(!NativeRetainedDependencies::HasCurrentModelOwner(world,source.model,source.ownerSlot))continue;
    if(!membership.Sources()->ModelReady(source.model))
      return {AdmissionCode::SourceRevisionUnready,stamp,{},0,0,"Current retained source is incomplete before preparation","Complete the native source revision"};
    if(!source.product || source.product->completedEmptyStaticArea)continue;
    const auto key=membership.Sources()->ModelKey(source.model);
    if(!(key==source.key))continue;
    uint64_t vertices=0,indices=0,copiedVertices=0;const idDrawVert *copiedBind=nullptr;
    bool privateMd5Bind=false;
    std::shared_ptr<const native_frontend::Geometry> ownedGeometry;
    // Source entries and their canonical GeometryData are private immutable
    // products of THIS factory; its dependency set certified only this pair.
    if(source.product->geometryRevision && source.product->geometryRevision->Source()==source.key && source.product->instance.source==source.key) {
      ownedGeometry=source.product->geometryRevision->retainedGeometry_;
      if(NativeMd5Model(source.model))
        copiedBind=NativeRetainedDependencies::CertifiedMd5Vertices(*impl_->factory->dependencies,source.model,source.key,copiedVertices,privateMd5Bind);
      else if(typeid(*source.model)==typeid(idRenderModelStatic))
        copiedBind=NativeRetainedDependencies::CertifiedStaticVertices(*impl_->factory->dependencies,source.model,source.key,copiedVertices,
            uint64_t(&source-impl_->factory->sources.data()));
    }
    if(!RetainedGeometryBytesMatchWithWitness(source.model,source.product->GeometryData(),vertices,indices,copiedBind,copiedVertices,NativeGeometryWitnessSite::Guard,source.key,ownedGeometry,privateMd5Bind))
      return {AdmissionCode::SourceRevisionUnready,stamp,{},0,0,"Unchanged retained source bytes changed before preparation","Complete a new native source revision"};
  }
  retainedPhase.Next(&NativeCaptureProfile::retainedGuardSelectionInputsUs);
  uint64_t surfaces=0,scratch=0;
  NativeAreaInputScope inputSite(NativeAreaInputSite::Guard);
  const auto rangeInbox=impl_ && impl_->BindingRangesEnabled(world,membership,config)?membership.WriterInbox121():nullptr;
  const Impl::BindingPassContext bindingContext{impl_.get(),&world,&membership,rangeInbox.get(),
      rangeInbox?impl_->attemptSequence121:0,rangeInbox?impl_->attemptDecl121:0};
  auto selectionStatus=NativeRetainedDependencies::SelectionInputs(world,membership,config,surfaces,scratch,
      impl_ && impl_->factory ? impl_->factory->dependencies.get():nullptr,fastGuard121?&impl_->work121:nullptr,
      config.eventFedStatic121 && impl_?&impl_->guard121.guardSelection:nullptr,
      rangeInbox?NativeRetainedBindingPass{&bindingContext,Impl::BindingFootprint}:NativeRetainedBindingPass{});
  if(selectionStatus)return selectionStatus;
  if(((fastGuard121 && OwnedRigidPartition127(config)) || bindingContext.used) &&
      (membership.WriterInbox121()->Sequence()!=impl_->attemptSequence121 ||
       NativeDeclEpoch121::Ready()!=impl_->attemptDecl121))
    return {AdmissionCode::StaleCurrentRoot,stamp,{},0,0,
      "Rigid inputs changed during preparation guard","Retry after native writers join"};
  if(initiallySparse) {
    if(journal->Status()!=NativeJournalStatus::Ready || membership.EntityMutationInProgress() ||
       membership.exhausted_ || membership.world_!=&world || world.cleanMembership!=&membership)
      return {AdmissionCode::InvalidIdentity,stamp,{},0,0,"Native namespace changed during sparse preparation guard","Use a healthy joined current namespace"};
    if(world.CleanEntityDirectoryRevision()!=directoryRevision)
      return {AdmissionCode::StaleCurrentRoot,stamp,{},0,0,"Native directory changed during sparse preparation guard","Use a fresh complete current attempt"};
    if(!journal->SparseDirectoryAvailable(world)) {
      // No producer has run: replay only original directory/parameter checks,
      // admitting harmless legacy exposure while proving the complete domain.
      sparse=false;
      const uint32_t fallbackEnd=std::max(config.nativeSlots,uint32_t(world.CleanEntityDefCount()));
      for(uint32_t slot=0;slot<fallbackEnd;++slot)if(auto error=validateGuardSlot(slot))return error;
    }
  }
  return {};
}
AdmissionError NativeRetainedScene::PrepareNewRigidOwners(idRenderWorldLocal &world,
    NativeWorldMembership &membership,const NativeFrontendConfig &config) const {
  auto *assets=membership.Assets();
  if(!impl_ || !impl_->fast121 || !OwnedRigidPartition127(config))
    return assets->PrepareNewRigidOwners();
  const auto stamp=membership.CurrentStamp(0);
  const auto inbox=membership.WriterInbox121();
  const auto journal=membership.Journal();
  const auto stale=[&] {return AdmissionError{AdmissionCode::StaleCurrentRoot,stamp,{},0,0,
      "Rigid preparation work is stale","Use a fresh joined capture attempt"};};
  if(!inbox || !journal || !journal->SparseDirectoryAvailable(world) ||
      impl_->work121.world_!=&world || impl_->work121.membership_!=&membership ||
      impl_->work121.journalIdentity_!=journal->Identity() ||
      inbox->Sequence()!=impl_->attemptSequence121 || NativeDeclEpoch121::Ready()!=impl_->attemptDecl121)
    return stale();
  if(auto e=assets->PrepareNewRigidOwners(impl_->workSlots121.get(),impl_->workCount121))return e;
  // Source/image/declaration writers are gathered again in Capture. A
  // membership writer during preparation can change which source needs it.
  if(!(stamp==membership.CurrentStamp(0)) || !journal->SparseDirectoryAvailable(world) ||
      membership.EntityMutationInProgress())return stale();
  return {};
}

bool CanStageEscapedPose(const idRenderEntityLocal &definition, RootStamp stamp,
    InstanceHandle handle, SourceKey source, const idEntity &owner, int spawn, idAnimator &animator) {
  return activeEscapedPose && activeEscapedPose->Current(stamp) &&
      activeEscapedPose->Live(&definition,handle,source,&owner,spawn,&animator);
}

AdmissionError StageEscapedPose(const idRenderEntityLocal *definition, RootStamp stamp,
    InstanceHandle handle, SourceKey source, const idEntity *owner, int spawn, idAnimator *animator,
    const idJointMat *&input) {
  if(!activeEscapedPose || !activeEscapedPose->Current(stamp))
    return {AdmissionCode::StaleCurrentRoot,stamp,handle,0,0,
            "Escaped MD5 attempt lost its serial capture scope","Keep the previous root and pending writes"};
  return activeEscapedPose->Save(definition,handle,source,owner,spawn,animator,input);
}

AdmissionError NativeRetainedScene::Capture(idRenderWorldLocal &world,NativeWorldMembership &membership,
    const NativeFrontendConfig &config,uint64_t root,const renderView_s &view,
    NativeAssetCaptureCapacity capacity,uint64_t ownerCapacity,
    std::shared_ptr<const OwnedNativeRoot> &out,const NativePortalRequest *portal,NativeRetainedFault *fault) {
  out.reset();profile_={};if(fault)fault->hit=false;
  const bool traceImageLeases=activeNativeCaptureProfile && activeNativeCaptureProfile->enabled;
  const auto imageLeaseStart=traceImageLeases?std::chrono::steady_clock::now():
      std::chrono::steady_clock::time_point{};
  uint64_t imageLeaseSharedBytes=0,imageLeaseNewBytes=0,imageLeaseFactoryBytes=0;
  bool independentImages=false;
  InstanceHandle firstShotInputOwner{};
  uint32_t matchedShotInputs=0;
  WriterEndpointWatch121 writerEndpoint(root);
  capture_diagnostic127::Attempt diagnostic(capture_diagnostic127::Site::Capture,config.eventFedStatic121,config.portal.fullMap);
  NativeCapturePhase retainedPhase(&NativeCaptureProfile::retainedLifetimeUs);
  NativeLightCaptureProfileScope lightProfile(profile_.lights);
  NativeDependencyVisitProfileScope dependencyProfile(profile_.dependencyEntityVisits,
      profile_.dependencyBindVertexSpanBytes,profile_.dependencyBindIndexSpanBytes,profile_.dependencyBindSnapshotBytes);
  NativeMaterialRegisterProfileScope registerProfile(profile_.evaluatedRegisterWords,profile_.materialValidationCalls);
  const auto stamp=membership.CurrentStamp(root);
  const auto ownershipManager112=ModelManagerMembershipSnapshot(renderModelManager);
  auto &accounting=profile_.accounting;
  accounting.attemptedRoot=stamp;
  const bool portalCandidate127=PortalCandidate127(config);
  const bool ownedRigid127=OwnedRigidPartition127(config);
  eligibility::Attempt eligibleAttempt(stamp,portalCandidate127,config.eventFedStatic121);
  auto *const eligibilitySample=eligibleAttempt.sample;
  accounting.callerRetainedBytes=capacity.retainedOwnedPayloadBytes;
  accounting.ownedLimitBytes=config.assets.admission.ownedPayloadLimitBytes;
  auto fail=[&](AdmissionCode code,const char *why,uint64_t observed=0,uint64_t limit=0) {
    return AdmissionError{code,stamp,{},observed,limit,why,
      "Use the complete supported current native domain and release retained readers or supply explicit capacity"};
  };
  struct Finish {
    NativeRetainedScene &scene;
    ~Finish() {
      scene.profile_.cpuVersion=scene.CpuVersion();scene.profile_.logicalBytes=scene.LogicalBytes();
      scene.profile_.gameOwnerSlots=scene.profile_.lights.gameOwnerSlots;
      scene.profile_.gameOwnerEntities=scene.profile_.lights.gameOwnerEntities;
      if(scene.impl_ && scene.impl_->budget)
        scene.profile_.liveVersions=scene.impl_->budget->versions.load(std::memory_order_relaxed);
    }
  } finish{*this};
  if(!NativeFrontendHasSerialOwner() || membership.EntityMutationInProgress() ||
     membership.world_!=&world || world.cleanMembership!=&membership || membership.exhausted_ || !stamp.Valid() ||
     root<=membership.lastAttempt_ || (impl_ && root<=impl_->lastRoot))
    return fail(AdmissionCode::InvalidRoot,"Retained capture requires the current joined world and increasing root");
  const auto journal=membership.journal_;
  if(!journal || journal->Status()!=NativeJournalStatus::Ready || journal->SlotCapacity()!=config.nativeSlots)
    return fail(AdmissionCode::InvalidIdentity,"Retained entity journal is unavailable, incomplete or revoked");
  profile_.journalIdentity=journal->Identity();
  if(impl_ && impl_->journalIdentity && impl_->journalIdentity!=journal->Identity())
    return fail(AdmissionCode::InvalidIdentity,"Retained journal namespace changed; previous identity history is unavailable");
  if(config.eventFedStatic121) {
    diagnostic.Outcome(CaptureReason127::DeferredBuildNotReached);
    if(auto e=membership.EnableWriterInbox121(config.retained.journalMetadataBytes)) {
      diagnostic.Outcome(CaptureReason127::InboxEnableFailed);
      return e;
    }
    writerEndpoint.Arm(membership.WriterInbox121().get());
    if(impl_) {
      if(auto e=impl_->Collect121(world,membership,config,diagnostic))return e;
      impl_->BuildWork121(world,membership,config,diagnostic);
    }
  } else diagnostic.Outcome(CaptureReason127::ProfileDisabled);
  const bool producerCollected121=config.eventFedStatic121 && bool(impl_);
  NativeRetainedWorkScope121 producerScope121(impl_ && impl_->fast121?&impl_->work121:nullptr);
  if(impl_ && impl_->factory)for(auto &source:impl_->factory->sources)source.geometryOwnedUsedThisAttempt=false;
  // Losing an allocation identity cannot be adopted through a membership,
  // binding or policy reseed shortcut. Check the old factory first, even when
  // the current census will no longer contain its last native consumer.
  if(impl_ && impl_->factory) {
    ++profile_.lifetimePasses;
    auto status=NativeRetainedDependencies::ValidateLifetimes(
        *impl_->factory->dependencies,world,membership,config);
    if(status)return status;
  }
  retainedPhase.Next(&NativeCaptureProfile::retainedGeometryUs);
  if(!config.assets.admission.ValidNativeTableCapacity())
    return fail(AdmissionCode::CapacityUnconfigured,"Native table capacity must be zero or between two and INT_MAX stored samples",
        config.assets.admission.maxNativeTableSamples,uint64_t(INT_MAX));
  if(!membership.Assets() || membership.Assets()->NativeTableSampleCapacity()!=config.assets.admission.maxNativeTableSamples ||
     (impl_ && impl_->tableSamples!=config.assets.admission.maxNativeTableSamples))
    return fail(AdmissionCode::InvalidRoot,"Retained checked-table mode or capacity differs from native attachment",
        config.assets.admission.maxNativeTableSamples,membership.Assets()?membership.Assets()->NativeTableSampleCapacity():0);
  if(!membership.Assets()->SkyAttachmentMatches(config.assets) || (impl_ &&
      (impl_->skyEnabled!=config.assets.admission.allowNativeSky || (impl_->skyEnabled &&
       (impl_->skyCaps.sources!=config.assets.admission.sky.sources || impl_->skyCaps.versions!=config.assets.admission.sky.versions ||
        impl_->skyCaps.gpuBytes!=config.assets.admission.sky.gpuBytes || impl_->skyPool.owner_before(config.assets.sky) || config.assets.sky.owner_before(impl_->skyPool))))))
    return fail(AdmissionCode::InvalidRoot,"Retained sky mode/capacity/pool differs from native attachment");
  // Every known current source is proved before any reseed/classification
  // shortcut can discard its old unchanged-key geometry facts.
  if(impl_ && impl_->factory)for(uint32_t proof121=0;
      proof121<(impl_->fast121?impl_->proofCount121:impl_->factory->sources.size());++proof121) {
    const auto &source=impl_->factory->sources[impl_->fast121?impl_->proofWork121[proof121]:proof121];
    if(config.eventFedStatic121)++profile_.producer121.currentGeometrySources;
    if(source.dependencyRetired)continue;
    if(!NativeRetainedDependencies::HasCurrentModelOwner(world,source.model,source.ownerSlot))continue;
    const auto key=membership.Sources()->ModelKey(source.model);
    if(!membership.Sources()->ModelReady(source.model))
      return fail(AdmissionCode::SourceRevisionUnready,"Current retained source is incomplete before classification");
    if(!(key==source.key) || !source.product || source.product->completedEmptyStaticArea)continue;
    uint64_t copiedVertices=0;const idDrawVert *copiedBind=nullptr;
    bool privateMd5Bind=false;
    std::shared_ptr<const native_frontend::Geometry> ownedGeometry;
    if(source.product->geometryRevision && source.product->geometryRevision->Source()==source.key && source.product->instance.source==source.key) {
      ownedGeometry=source.product->geometryRevision->retainedGeometry_;
      if(NativeMd5Model(source.model))
        copiedBind=NativeRetainedDependencies::CertifiedMd5Vertices(*impl_->factory->dependencies,source.model,source.key,copiedVertices,privateMd5Bind);
      else if(typeid(*source.model)==typeid(idRenderModelStatic))
        copiedBind=NativeRetainedDependencies::CertifiedStaticVertices(*impl_->factory->dependencies,source.model,source.key,copiedVertices,
            uint64_t(&source-impl_->factory->sources.data()));
    }
    source.geometryOwnedUsedThisAttempt=typeid(*source.model)==typeid(idRenderModelStatic) &&
        source.model->IsCleanOwnedBinaryGeometry() &&
        NativeOwnedGeometryValidation::Reuse(source.model,source.key,source.product->GeometryData(),ownedGeometry);
    if(!RetainedGeometryBytesMatchWithWitness(source.model,source.product->GeometryData(),profile_.geometryVertices,profile_.geometryIndices,copiedBind,copiedVertices,NativeGeometryWitnessSite::Current,source.key,ownedGeometry,privateMd5Bind))
      return fail(AdmissionCode::SourceRevisionUnready,"Current native geometry differs from its unchanged completed source revision");
  }
  retainedPhase.Next(&NativeCaptureProfile::retainedSetupUs);
  const auto &limits=config.retained;
  auto admission=config.assets.admission;
  if(!config.retainedConstantRigid || !config.nativeSlots || !limits.metadataBytes || !limits.logicalBytes ||
     !limits.maxVersions || !config.assets.maxSources || !config.assets.imageSlots || !admission.maxSurfaceBindings ||
     !admission.maxEntities || !capacity.availableRootSlots || !ownerCapacity ||
     ownerCapacity>SIZE_MAX/sizeof(NativeGameLightOwner))
    return fail(AdmissionCode::CapacityUnconfigured,"Explicit retained metadata, payload, version and surface capacities are required");
  if(!ConfigurationSupported(config) || (membership.FilteredStaticDiagnostic() && !config.corePreview) || casing_diag::Active())
    return fail(AdmissionCode::UnsupportedEntity,"Retained capture requires complete native membership with exact supported preview/material selection");
  if(world.numPortalAreas<1 || !world.portalAreas)
    return fail(AdmissionCode::IncompleteScene,"Current native portal-area domain is unavailable");
  const auto nativeAreas=uint32_t(world.numPortalAreas);
  if(!config.portal.areaCapacity)
    return fail(AdmissionCode::CapacityUnconfigured,"Explicit complete portal-area capacity is required");
  if(nativeAreas>config.portal.areaCapacity)
    return fail(AdmissionCode::CapacityExceeded,"Complete native area set exceeds portal capacity",nativeAreas,config.portal.areaCapacity);
  if(nativeAreas>config.assets.maxSources)
    return fail(AdmissionCode::CapacityExceeded,"Every native inline area requires its own retained source slot",nativeAreas,config.assets.maxSources);
  if(nativeAreas>1 && !portal)
    return fail(AdmissionCode::CapacityUnconfigured,"Multi-area retained capture requires a complete current portal request");
  if(portal && !(portal->stamp==stamp))
    return fail(AdmissionCode::StaleCurrentRoot,"Portal request does not belong to the current retained root");
  for(uint32_t area=0;area<nativeAreas;++area) {
    ++profile_.nativeAreaVisits;++profile_.auxiliarySlots;
    if(world.portalAreas[area].areaNum!=int(area))
      return fail(AdmissionCode::InvalidIdentity,"Native portal-area ordinal ownership is inconsistent",area,nativeAreas);
    if(world.portalAreas[area].lightGrid.irradianceImage && !config.corePreview)
      return fail(AdmissionCode::UnsupportedEntity,"Retained capture does not represent required baked area lighting",area,nativeAreas);
  }
  uint64_t observedLights=0;
  for(int i=0;i<world.lightDefs.Num();++i) {
    ++profile_.auxiliarySlots;
    if(world.lightDefs[i])++observedLights;
  }
  for(auto *p:world.envprobeDefs) {
    ++profile_.auxiliarySlots;
    if(p && !config.corePreview)return fail(AdmissionCode::UnsupportedEntity,"Retained capture does not represent native environment probes");
  }
  if(view.globalMaterial || view.rdflags || view.cramZNear || view.flipProjection || view.viewEyeBuffer ||
     view.stereoScreenSeparation!=0 || r_materialOverride.GetString()[0] ||
     r_singleEntity.GetInteger()!=-1 || r_skipUpdates.GetBool())
    return fail(AdmissionCode::UnsupportedEntity,"Current native view/debug override is outside the retained domain");
  for(unsigned i=0;i<3;++i)if(!std::isfinite(view.vieworg[i]))
    return fail(AdmissionCode::InvalidEvaluation,"Current native view origin is nonfinite");
  try {
    if(!impl_) {
      uint64_t metadata=sizeof(Impl)+sizeof(Budget)+OwnerBytes*3;
      if(!Add(metadata,config.nativeSlots,2*(sizeof(Impl::Row)+sizeof(renderEntity_t))+sizeof(NativeChangeRecord)+sizeof(int32_t)+sizeof(uint32_t)) ||
         !Add(metadata,config.assets.maxSources,sizeof(const idRenderModelStatic*)+sizeof(SourceKey)+2*sizeof(bool)) ||
         !Add(metadata,nativeAreas,sizeof(const idRenderModelStatic*)+sizeof(uint8_t)))
        return fail(AdmissionCode::ByteOverflow,"Retained metadata extent overflows");
      if(config.eventFedStatic121 &&
          (!Add(metadata,(uint64_t(config.nativeSlots)+63)/64,sizeof(uint64_t)) ||
           !Add(metadata,config.nativeSlots,sizeof(uint32_t)) ||
           !Add(metadata,config.assets.maxSources,2*sizeof(uint32_t)) ||
           !Add(metadata,uint64_t(config.nativeSlots)+config.assets.maxSources,sizeof(NativeWriterInbox121::Event))))
        return fail(AdmissionCode::ByteOverflow,"Producer work index metadata overflows");
      if(metadata>limits.metadataBytes || metadata>limits.logicalBytes)
        return fail(AdmissionCode::CapacityExceeded,"Retained fixed metadata exceeds explicit capacity",metadata,limits.metadataBytes);
      auto candidate=std::make_unique<Impl>();
      candidate->budget=std::make_shared<Budget>(limits.logicalBytes,limits.maxVersions);
      candidate->metadataCharge=Charge::Reserve(candidate->budget,metadata,false,NativeRetainedReservationSite::Metadata);
      candidate->rows=std::make_unique<Impl::Row[]>(config.nativeSlots);
      candidate->staged=std::make_unique<Impl::Row[]>(config.nativeSlots);
      candidate->parameters=std::make_unique<renderEntity_t[]>(size_t(config.nativeSlots)*2);
      candidate->records=std::make_unique<NativeChangeRecord[]>(config.nativeSlots);
      candidate->activeSlots=std::make_unique<uint32_t[]>(config.nativeSlots);
      candidate->pending=std::make_unique<int32_t[]>(config.nativeSlots);
      std::fill_n(candidate->pending.get(),config.nativeSlots,-1);
      candidate->models=std::make_unique<const idRenderModelStatic*[]>(config.assets.maxSources);
      candidate->keys=std::make_unique<SourceKey[]>(config.assets.maxSources);
      candidate->empty=std::make_unique<bool[]>(config.assets.maxSources);
      candidate->dynamic=std::make_unique<bool[]>(config.assets.maxSources);
      candidate->areaModels=std::make_unique<const idRenderModelStatic*[]>(nativeAreas);
      candidate->areaSeen=std::make_unique<uint8_t[]>(nativeAreas);
      candidate->slots=config.nativeSlots;candidate->maxSources=config.assets.maxSources;
      candidate->enabled121=config.eventFedStatic121;
      if(config.eventFedStatic121) {
        candidate->closedWords121=std::make_unique<uint64_t[]>((uint64_t(config.nativeSlots)+63)/64);
        candidate->workSlots121=std::make_unique<uint32_t[]>(config.nativeSlots);
        candidate->proofWork121=std::make_unique<uint32_t[]>(config.assets.maxSources);
        candidate->sourceMap121=std::make_unique<uint32_t[]>(config.assets.maxSources);
        std::fill_n(candidate->sourceMap121.get(),config.assets.maxSources,UINT32_MAX);
        candidate->inboxEvents121=std::make_unique<NativeWriterInbox121::Event[]>(uint64_t(config.nativeSlots)+config.assets.maxSources);
      }
      candidate->imageSlots=config.assets.imageSlots;candidate->tableSamples=admission.maxNativeTableSamples;
      candidate->skyEnabled=admission.allowNativeSky;candidate->skyCaps=admission.sky;candidate->skyPool=config.assets.sky;
      candidate->areaCount=nativeAreas;candidate->limits=limits;
      impl_=std::move(candidate);
    }
    auto &state=*impl_;
    if(state.enabled121!=config.eventFedStatic121)return fail(AdmissionCode::InvalidRoot,"Producer route changed without reactivation");
    if(state.areaCount!=nativeAreas)
      return fail(AdmissionCode::InvalidIdentity,"Native area topology changed without a fresh retained world namespace");
    if(state.slots!=config.nativeSlots || state.maxSources!=config.assets.maxSources || state.imageSlots!=config.assets.imageSlots || state.tableSamples!=admission.maxNativeTableSamples ||
       state.limits.logicalBytes!=limits.logicalBytes || state.limits.metadataBytes!=limits.metadataBytes ||
       state.limits.maxVersions!=limits.maxVersions)
      return fail(AdmissionCode::InvalidRoot,"Retained allocation policy changed; activate a fresh serial store");
    if(state.enabled121) {
      if(!producerCollected121) {
        if(auto e=state.Collect121(world,membership,config,diagnostic))return e;
        state.BuildWork121(world,membership,config,diagnostic);
      }
      if(membership.WriterInbox121()->Sequence()!=state.attemptSequence121 ||
          NativeDeclEpoch121::Ready()!=state.attemptDecl121)
        return fail(AdmissionCode::StaleCurrentRoot,"Writer changed after work construction");
      const auto currentProofs121=profile_.producer121.currentGeometrySources;
      profile_.producer121=state.guard121;state.guard121={};profile_.producer121.currentGeometrySources=currentProofs121;
      profile_.producer121.enabled=true;profile_.producer121.fast=state.fast121;
    }
    const bool auditAttempt123=state.enabled121 && config.auditEventFed121 &&
        (!config.auditEventFedRoots123 || state.cpuVersion<config.auditEventFedRoots123);
    NativeRetainedWorkScope121 captureScope121(state.fast121?&state.work121:nullptr);
    state.lastRoot=root;
    // Retain the copied snapshot's inverse, not live mutable touchedIndex.
    // Clear only represented slots from the preceding attempt; cold init alone
    // clears full capacity. Failed partial copies leave an exact cleanup prefix.
    for(uint32_t i=0;i<state.pendingEntries;++i)state.pending[state.records[i].handle.slot]=-1;
    state.pendingEntries=0;
    const uint32_t pendingCount=journal->PendingCount();
    for(uint32_t i=0;i<pendingCount;++i) {
      auto &r=state.records[i];
      if(!journal->ReadPending(i,r) || r.journalIdentity!=journal->Identity() || !r.eventSerial ||
         r.handle.world!=stamp.world || r.handle.slot>=state.slots || !r.handle.generation ||
         state.pending[r.handle.slot]!=-1 || journal->cells_[r.handle.slot].touchedIndex!=i)
        return fail(AdmissionCode::InvalidIdentity,"Retained pending journal records are stale or incomplete");
      state.pending[r.handle.slot]=int32_t(i);state.pendingEntries=i+1;
    }
    retainedPhase.Next(&NativeCaptureProfile::retainedSelectionInputsUs);
    uint64_t candidateSurfaces=0,selectionScratch=0;
    const auto rangeInbox=capacity.rootView && state.BindingRangesEnabled(world,membership,config)?membership.WriterInbox121():nullptr;
    const auto registeredCensusInbox=r_cleanRegisteredStaticCensus.GetBool() && !rangeInbox &&
        NativeFactoryImageSelectorsEnabled() && capacity.rootView && state.current && state.factory &&
        state.enabled121 && !state.fast121 && config.corePreview && membership.FilteredStaticDiagnostic() &&
        NativeFrontendHasSerialOwner() && !NativeFrontendHasBorrowedViewOwner96() &&
        !id_allocation_observer::Active() && state.factory->registeredBulk &&
        state.factory->registeredBulk==NativeDeclEpoch121::bulk.load(std::memory_order_acquire) &&
        state.factory->registeredAnisotropy==cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering") &&
        NativeRetainedDependencies::PolicyMatches121(*state.factory->dependencies,world,membership,config)?
        membership.WriterInbox121():nullptr;
    profile_.producer121.registeredWarmRequested=state.current && r_cleanRegisteredStaticCensus.GetBool();
    profile_.producer121.registeredWarmReady=bool(registeredCensusInbox);
    Impl::BindingPassContext registeredCensusContext{&state,&world,&membership,registeredCensusInbox.get(),
        state.attemptSequence121,state.attemptDecl121};
    const Impl::BindingPassContext bindingContext{&state,&world,&membership,rangeInbox.get(),
        state.attemptSequence121,state.attemptDecl121};
    {
      NativeAreaInputScope inputSite(NativeAreaInputSite::Current);
      if(auto status=NativeRetainedDependencies::SelectionInputs(world,membership,config,candidateSurfaces,selectionScratch,
          state.factory ? state.factory->dependencies.get():nullptr,state.fast121?&state.work121:nullptr,
          state.enabled121?&profile_.producer121.currentSelection:nullptr,
          rangeInbox?NativeRetainedBindingPass{&bindingContext,Impl::BindingFootprint}:NativeRetainedBindingPass{}))return status;
    }
    retainedPhase.Next(&NativeCaptureProfile::retainedSelectionScratchUs);
    // Include complete native candidate maps, their rehash/header allowance,
    // omitted masks and cold dedup table overlap, not merely selected leaves.
    if(!Add(selectionScratch,candidateSurfaces,sizeof(const idMaterial*)) || !Add(selectionScratch,candidateSurfaces,5*(2*sizeof(std::shared_ptr<const native_frontend::Image>)+32)))
      return fail(AdmissionCode::ByteOverflow,"Complete diagnostic selection scratch overflows");
    if(selectionScratch>config.assets.captureScratchBytes)
      return fail(AdmissionCode::CapacityExceeded,"Complete diagnostic selection scratch exceeds explicit capacity",selectionScratch,config.assets.captureScratchBytes);
    profile_.selectionScratchBytes=selectionScratch;
    auto selectionCharge=Charge::Reserve(state.budget,selectionScratch,false,NativeRetainedReservationSite::SelectionScratch);
    auto selectionOwners=std::make_unique<NativeRetainedSelectionOwner[]>(state.slots);
    auto omitted=std::make_unique<uint8_t[]>(size_t(candidateSurfaces));
    auto effective=std::make_unique<const idMaterial*[]>(size_t(candidateSurfaces));
    NativeRetainedSelection selection{selectionOwners.get(),state.slots};
    NativeMaterialCaptureSelections selectionMemo(size_t(candidateSurfaces+state.slots));
    NativeMaterialCaptureSelectionScope selectionScope(selectionMemo);
    uint64_t omittedOffset=0;
    uint32_t recipeCount=0;bool bindingInputsChanged123=false;
    // A conservative namespace/policy fallback uses the original checked
    // producer and Poll. It is not itself evidence that the factory changed.
    bool reseed=!state.current,materializeSource=false,projectOmittedRemoval=false,projectMembership=false;
    InstanceHandle projectedRemovalEntity;
    uint64_t membershipReasons=0;
    NativeRetainedReseedReason membershipFirstReason=NativeRetainedReseedReason::None;
    InstanceHandle membershipFirstEntity;
    NativeRetainedDependencies::OmittedRemovalProjection removalProjection;
    std::shared_ptr<const Charge> removalProjectionCharge;
    struct ProjectionRelease {
      NativeRetainedDependencies::OmittedRemovalProjection &projection;
      std::shared_ptr<const Charge> &charge;
      void Clear() const noexcept {
        const int saved=errno;projection={};charge.reset();errno=saved;
      }
      ~ProjectionRelease(){Clear();}
    } projectionRelease{removalProjection,removalProjectionCharge};
    auto flushMembershipReasons=[&] {
      profile_.reseedReasons|=membershipReasons;
      if(profile_.reseedFirstReason==NativeRetainedReseedReason::None && membershipReasons) {
        profile_.reseedFirstReason=membershipFirstReason;profile_.reseedFirstEntity=membershipFirstEntity;
      }
      membershipReasons=0;
    };
    auto deferMembership=[&](NativeRetainedReseedReason reason,InstanceHandle entity) {
      if(!membershipReasons){membershipFirstReason=reason;membershipFirstEntity=entity;}
      membershipReasons|=uint64_t(reason);projectMembership=true;
    };
    auto noteReseed=[&](NativeRetainedReseedReason reason,InstanceHandle entity=InstanceHandle{},
        uint64_t rawFields=0,uint64_t factoryFields=0) {
      flushMembershipReasons();
      profile_.reseedReasons|=uint64_t(reason);
      if(profile_.reseedFirstReason==NativeRetainedReseedReason::None) {
        profile_.reseedFirstReason=reason;profile_.reseedFirstEntity=entity;
        profile_.reseedFirstRawFields=rawFields;profile_.reseedFirstFactoryFields=factoryFields;
      }
    };
    if(reseed)noteReseed(NativeRetainedReseedReason::Initial);
    auto entityDiagnostic=[&](NativeRetainedEntityDiagnostic &detail,NativeRetainedEntityEvent event,
        const Impl::Row &old,const Impl::Row *current,InstanceHandle identity,bool currentTracked,bool bypassed,
        uint64_t rawFields,uint64_t factoryFields,NativeRetainedDiagnosticModelKind modelKind,
        const idRenderModel *model,const char *omissionReason,bool skinFactMatched=false) {
      if(detail.present)return;
      detail.present=true;detail.entity=identity;detail.event=event;detail.rawFields=rawFields;detail.factoryFields=factoryFields;
      detail.oldIncluded=old.live && old.included;detail.currentIncluded=current && current->included;
      detail.oldTracked=old.live && (old.source!=UINT32_MAX || old.recipe!=UINT32_MAX);detail.currentTracked=currentTracked;
      detail.oldCustomSkin=old.live && old.Parms().customSkin;detail.currentCustomSkin=current && current->Parms().customSkin;
      detail.bypassed=bypassed;detail.skinFactMatched=skinFactMatched;detail.modelKind=modelKind;
      // A live model is supplied only after this same census established its
      // registered or exact temporary ownership. Removed pointers stay unread.
      if(model){detail.modelAvailable=true;CopyDiagnosticText(detail.modelName,detail.nameTruncated,model->Name());}
      CopyDiagnosticText(detail.omissionReason,detail.reasonTruncated,omissionReason);
    };
    uint64_t entities=0,areas=0;
    uint32_t sources=0;
    if(state.fast121) {
      sources=uint32_t(state.factory->sources.size());
      for(uint32_t i=0;i<sources;++i) {
        const auto &s=state.factory->sources[i];state.models[i]=s.model;state.keys[i]=s.key;
        state.empty[i]=s.product && s.product->completedEmptyStaticArea;
      }
    }
    CaptureOwnerMemo ownerMemo;
    for(uint32_t area=0;area<nativeAreas;++area) {
      state.areaModels[area]=nullptr;state.areaSeen[area]=0;
    }
    for(const auto *rawModel:world.localModels) {
      ++profile_.inlineAreaModelVisits;
      if(!rawModel || !renderModelManager || !ownerMemo.Model(rawModel,[&] {
           ++profile_.sourceCensusChecks;
           return renderModelManager->OwnsModel(rawModel);
         }))
        return fail(AdmissionCode::SourceRevisionUnready,"Current native world-local model is outside its live manager");
      if(!rawModel->IsStaticWorldModel())continue;
      const auto area=InlineAreaOrdinal(rawModel->Name(),nativeAreas);
      const auto *model=dynamic_cast<const idRenderModelStatic*>(rawModel);
      if(area==UINT32_MAX || !model || state.areaModels[area])
        return fail(AdmissionCode::InvalidIdentity,"Native world-local static area is foreign, duplicated or lacks its exact ordinal");
      state.areaModels[area]=model;
    }
    for(uint32_t area=0;area<nativeAreas;++area)
      if(!state.areaModels[area])
        return fail(AdmissionCode::IncompleteScene,"Required native inline area owner is missing from this world",area,nativeAreas);
    bool sparse=NativeSparseTraversalEnabled() && journal->SparseDirectoryAvailable(world);
    const bool initiallySparse=sparse;
    const auto directoryRevision=sparse?world.CleanEntityDirectoryRevision():0;
    uint32_t activeCount=0;
    if(sparse)for(uint32_t slot=journal->NextCandidateSlot(0,true);slot<state.slots;slot=journal->NextCandidateSlot(slot+1,true))
      state.activeSlots[activeCount++]=slot;
    RetainedRowVisits rowVisits{sparse?state.activeSlots.get():nullptr,sparse?activeCount:state.slots};
    if(sparse)selection.SetSparseVisits(state.activeSlots.get(),activeCount);
    if(activeNativeSceneTraversalDiagnostic) {
      activeNativeSceneTraversalDiagnostic->activeRows+=sparse?activeCount:state.slots;
      activeNativeSceneTraversalDiagnostic->slotCapacity+=state.slots;
    }
    uint32_t transformVisit=state.slots;
    if(state.fast121)for(const uint32_t slot:rowVisits) {
      const auto &old=state.rows[slot];
      const bool transformOnly=transformVisit>state.transformWorkBegin121 &&
          state.workSlots121[transformVisit-1]==slot;
      if(!old.closed121 || (!transformOnly && journal->cells_[slot].touchedIndex!=UINT32_MAX))continue;
      auto &row=state.staged[slot];row=old;row.source=old.factorySource121;
      row.transformChanged=row.valueChanged=false;row.value=UINT32_MAX;
      row.transformOnly121=transformOnly;
      if(transformOnly) {
        --transformVisit;
        auto *first=state.parameters.get()+size_t(slot)*2;
        auto *cell=old.parms==first?first+1:first;
        const int32_t pending=state.pending[slot];
        if(pending<0 || !Impl::CopyRigidTransform121(world,membership,old,state.records[pending],*cell))
          return fail(AdmissionCode::StaleCurrentRoot,"Writer changed a published rigid transform before staging");
        row.parms=cell;
        row.certifiedInputRevision127=old.definition->CleanAreaInputRevision();
        row.certifiedInstanceRoot127=root;
        row.transformChanged=ChangedTransform(row.Parms(),old.Parms());
        if(row.transformChanged)++profile_.changedInstances;
      }
      if(row.included)row.dense=uint32_t(entities++);
      auto &owner=selectionOwners[slot];owner.entity=old.definition;
      owner.included=old.included;owner.trackSource=true;owner.surfaces=old.surfaces121;
      const auto &recipe=Impl::Recipe122(old,state.factory.get());
      owner.Cached121(&recipe,Impl::Source::Effective121,Impl::Source::Omitted121);
      owner.Captured123(row.parms,row.handle,state.factory->sources[row.factorySource121].key,false,
          row.local122?row.local122->facts122.get():nullptr);
      ++profile_.producer121.cachedRecipes;
      if(eligibilitySample)state.RecordEligibility127(*eligibilitySample,row,eligibility::Row::Reused,
          static_cast<uint8_t>(NativeWriterRoute120::Published));
    }
    if(state.fast121 && transformVisit!=state.transformWorkBegin121)
      return fail(AdmissionCode::StaleCurrentRoot,"Published rigid transform is absent from current native membership");
    retainedPhase.Next(&NativeCaptureProfile::retainedCensusUs);
    const uint32_t census=std::max(state.slots,uint32_t(world.CleanEntityDefCount()));
    uint32_t activeVisit=0;
    uint32_t dirtyVisit121=0;
    auto nextCensusSlot=[&](uint32_t first) {
      if(state.fast121)return dirtyVisit121<state.workCount121?state.workSlots121[dirtyVisit121++]:census;
      if(sparse && (!journal->SparseDirectoryAvailable(world) || world.CleanEntityDirectoryRevision()!=directoryRevision)) {
        // A reentrant/unknown reader may revoke directory authority. Continue
        // the original ascending capacity scan from this exact native ordinal;
        // never replay earlier native work or read a newly minted pending index.
        sparse=false;rowVisits={nullptr,state.slots};selection.SetSparseVisits(nullptr,0);
      }
      if(!sparse)return first;
      while(activeVisit<activeCount && state.activeSlots[activeVisit]<first)++activeVisit;
      return activeVisit<activeCount?state.activeSlots[activeVisit++]:census;
    };
    capture_diagnostic127::CensusSpan censusTiming(diagnostic,state.fast121,state.enabled121,
        profile_.censusSlots,profile_.censusEntities,profile_.producer121.censusFallback);
    CheckedRecipeOrdinals127 checkedRecipeOrdinals;
    const bool indexCheckedRecipes=r_cleanCheckedRecipeIndex127.GetBool() && (!state.fast121 || ownedRigid127) &&
        !portalCandidate127 && state.current && state.factory;
    // Startup-only evidence. A later CPU-applied/receipt row can join this
    // attempted stamp. No added logging when the capture is warm.
    static bool reportedCheckedRecipeIndex127=false; // Serial frontend owner.
    const bool observeCheckedRecipeIndex=indexCheckedRecipes && state.cpuVersion==1 && !reportedCheckedRecipeIndex127;
    bool usedCheckedRecipeIndex=false;
    const bool rigidRemaps=state.enabled121 && (!state.fast121 || ownedRigid127) && !portalCandidate127 &&
        config.corePreview && !config.filteredStaticDiagnostic && r_cleanRigidRemaps127.GetBool();
    if(indexCheckedRecipes) {
      checkedRecipeOrdinals.Build(state.factory->recipes);
    }
    // The native census only reads these built-in models and the material/image
    // managers. Preparation is complete and pose/value producers run later.
    const bool reuseCensusMaterial = r_cleanCensusMaterialReuse127.GetBool();
    const bool directCensusMask = r_cleanCensusMask127.GetBool() && state.current && !state.fast121 &&
        !auditAttempt123 && !reuseCensusMaterial && membership.FilteredStaticDiagnostic() &&
        ModelManagerMembershipSnapshot(renderModelManager).manager;
    CensusMaterialProfile127 censusMaterialProfile(activeNativeCaptureProfile && activeNativeCaptureProfile->enabled,
        reuseCensusMaterial);
    selectionMemo.EnableMaterialDiagnosticReuse(reuseCensusMaterial && !state.fast121 && membership.FilteredStaticDiagnostic() &&
        ModelManagerMembershipSnapshot(renderModelManager).manager);
    InstanceHandle airlockHeader;
    for(uint32_t slot=nextCensusSlot(0);slot<census;slot=nextCensusSlot(slot+1)) {
      if(activeNativeSceneTraversalDiagnostic) {
        if(sparse)++activeNativeSceneTraversalDiagnostic->captureSparseSlots;
        else ++activeNativeSceneTraversalDiagnostic->captureLegacySlots;
      }
      ++profile_.censusSlots;
      if(state.enabled121) {
        if(slot<state.slots && state.rows[slot].closed121) {
          if(state.pending[slot]>=0)++profile_.producer121.censusDirty;else ++profile_.producer121.epochCold;
        } else ++profile_.producer121.censusFallback;
      }
      if(activeRegistrationCoverage117)++activeRegistrationCoverage117->censusVisited;
      const auto *def=slot<uint32_t(world.CleanEntityDefCount())?world.ReadCleanEntityDef(int(slot)):nullptr;
      if(slot>=state.slots) {
        if(def)return fail(AdmissionCode::CapacityExceeded,"Current native entity exceeds retained slot capacity",slot,state.slots);
        continue;
      }
      auto &row=state.staged[slot];const auto &old=state.rows[slot];
      ++profile_.directoryRows;profile_.directoryBytes+=sizeof(Impl::Row);
      const auto pendingIndex=state.pending[slot];
      const auto *record=pendingIndex>=0?&state.records[pendingIndex]:nullptr;
      const auto identity=membership.Identity(slot);
      if(!def) {
        if(identity.generation)return fail(AdmissionCode::InvalidIdentity,"Native and retained registry membership disagree");
        if(record && record->live)return fail(AdmissionCode::InvalidIdentity,"Live journal incarnation has no native definition");
        if(old.live) {
          // The healthy journal retains the latest removed incarnation, which
          // may follow several free/add pairs since the applied CPU row.
          if(!record || !(record->handle==record->retired) ||
             record->retired.world!=old.handle.world || record->retired.slot!=old.handle.slot ||
             record->retired.generation<old.handle.generation)
            return fail(AdmissionCode::InvalidIdentity,"Native removal lacks monotonic journal identity history");
          // Untracked rows have no factory contribution. A tracked source
          // that NEVER owned a Product may instead project its now-unused
          // dependency closure, after the complete current census. All old
          // lifetime checks above remain; unsupported drafts reseed normally.
          const auto *oldSource=state.TrackedSource(old);
          const bool untracked=!old.included && old.source==UINT32_MAX && old.recipe==UINT32_MAX && !old.Parms().customSkin;
          const bool projected=!old.included && old.recipe==UINT32_MAX && oldSource && !oldSource->product &&
              (!old.Parms().customSkin || NativeRetainedDependencies::HasSkinFact(*state.factory->dependencies,old.Parms().customSkin));
          const bool bypass=untracked || projected;
          if(bypass) {
            ++profile_.omittedRemovals;projectOmittedRemoval|=projected;
            if(projected && !projectedRemovalEntity.generation)projectedRemovalEntity=old.handle;
          }
          else if(old.included && !(fault && fault->disableMembershipReuse101)) {
            deferMembership(NativeRetainedReseedReason::EntityRemoved,old.handle);++profile_.membershipReuseCandidates;
          } else {reseed=true;noteReseed(NativeRetainedReseedReason::EntityRemoved,old.handle);}
          entityDiagnostic(profile_.firstMembershipChange,NativeRetainedEntityEvent::Removed,
              old,nullptr,old.handle,false,bypass,0,0,NativeRetainedDiagnosticModelKind::Removed,nullptr,nullptr);
          if(!old.included)entityDiagnostic(profile_.firstOmittedChange,NativeRetainedEntityEvent::Removed,
              old,nullptr,old.handle,false,bypass,0,0,NativeRetainedDiagnosticModelKind::Removed,nullptr,"omitted owner removed");
        }
        // Retain the exact last freed incarnation, but do not rewrite the
        // unused renderEntity_t block for every empty capacity slot.
        if(old.live)bindingInputsChanged123=true;
        row.StageAbsent(record?record->handle:old.handle);
        row.factorySource121=old.factorySource121;row.nextSource121=old.nextSource121;row.prevSource121=old.prevSource121;
        continue;
      }
      row={};row.handle=old.handle;
      row.factorySource121=old.factorySource121;row.nextSource121=old.nextSource121;row.prevSource121=old.prevSource121;
      ++profile_.censusEntities;
      if(!identity.generation || def->world!=&world || def->index!=int(slot) ||
         (record && (!record->live || !(record->handle==identity))))
        return fail(AdmissionCode::InvalidIdentity,"Current native incarnation disagrees with journal and membership");
      const bool reuseParameters=NativeOwnedInstanceReuseEnabled() && slot<state.areaCount && state.current && old.live &&
          old.definition==def && old.handle==identity && !record && old.parameterRevision &&
          world.CleanAreaDirectoryOwned() && def->CleanOwnedAreaInputs() &&
          def->CleanAreaInputRevision()==old.parameterRevision;
      if(activeNativeOwnedInstanceDiagnostic && def->CleanOwnedAreaInputs())++activeNativeOwnedInstanceDiagnostic->closedRows;
      const auto *rawModel=def->ReadCleanParms().hModel;
      // A native entity can retain a removed model address. Prove same-capture
      // registered membership or temporary lifetime before any model read.
      const bool registered=renderModelManager && rawModel && ownerMemo.Model(rawModel,[&] {
           ++profile_.sourceCensusChecks;
           return renderModelManager->OwnsModel(rawModel);
         });
      if (selectionMemo.MaterialDiagnosticReuseEnabled()) {
        // Only inspect a currently registered model. The unregistered route
        // still owns its original temporary-lifetime check.
        const auto &modelType = registered ? typeid(*rawModel) : typeid(void);
        if (modelType != typeid(idRenderModelStatic) && modelType != typeid(idRenderModelMD5) &&
            modelType != typeid(idRenderModelMD3) && modelType != typeid(idRenderModelLiquid) &&
            modelType != typeid(idRenderModelPrt) && modelType != typeid(idRenderModelBeam) &&
            modelType != typeid(idRenderModelTrail) && modelType != typeid(idRenderModelLightning) &&
            modelType != typeid(idRenderModelSprite)
#if !defined(DMAP)
            && modelType != typeid(idRenderModelGLTF)
#endif
            ) {
          // An unclassified virtual reader can break the read-only interval.
          selectionMemo.EnableMaterialDiagnosticReuse(false);
        }
      }
      const bool temporaryOmitted=!registered &&
          NativeRetainedDependencies::OmittedTemporaryOwner(*def,membership,config);
      if(!registered && !temporaryOmitted)
        return AdmissionError{AdmissionCode::SourceRevisionUnready,stamp,identity,0,0,
          "Current native model is outside registered ownership and has no live temporary omission proof",
          "Keep required models registered and temporary callback owners alive under the joined lease"};
      row.pose=registered && NativeMd5Model(rawModel);
      const bool outside=registered && NativeViewWeaponOutside(def->ReadCleanParms(),view,capacity.rootView);
      if(outside)++profile_.excludedViewOwners;
      auto &selectedOwner=selectionOwners[slot];selectedOwner.entity=temporaryOmitted?nullptr:def;
      ++profile_.selectionOwners;
      // Preserve the original short-circuit order and exactly one current
      // selector call. Its bounded diagnostic text is copied only if needed.
      const auto &inputs=def->ReadCleanParms();
      const auto *registeredBinding=registered && !outside && registeredCensusInbox?
          Impl::RegisteredCensus(registeredCensusContext,slot,selectionMemo):nullptr;
      const auto *ownedBindings=registeredBinding?registeredBinding:
          registered && !outside && rangeInbox?Impl::BindingRange(bindingContext,slot):nullptr;
      const Impl::Source *remapped=nullptr;
      if(!ownedBindings && rigidRemaps && registered && !outside && old.live && old.included && old.handle==identity &&
          old.definition==def && !def->HasCleanWritableParmsAlias120() && !def->decals && !def->overlays &&
          !def->needsPortalSky && !inputs.callback && !inputs.callbackData && !inputs.numJoints && !inputs.joints &&
          !inputs.referenceSound && !inputs.referenceShader && !inputs.remoteRenderView &&
          !inputs.gui[0] && !inputs.gui[1] && !inputs.gui[2] && (inputs.customSkin || inputs.customShader) &&
          !old.local122 && Impl::HasRecipe122(old,state.factory.get())) {
        const auto &recipe=Impl::Recipe122(old,state.factory.get());
        if(recipe.remapDeclEpoch && recipe.remapDeclEpoch==NativeDeclEpoch121::Ready() &&
            recipe.remapSkin==inputs.customSkin && recipe.remapShader==inputs.customShader &&
            recipe.model==rawModel && recipe.key.Valid() &&
            membership.Sources()->FileBinaryBindingSource(rawModel)==recipe.key &&
            recipe.bindings.size()==size_t(NativeSurfaceCount(rawModel)))
          remapped=&recipe;
      }
      const NativeResolvedRemaps resolution{remapped,Impl::Source::EffectiveRemap};
      // The exact static/MD5 surface and count readers do not export writable
      // storage or invoke callbacks here. Pose/value producers run later.
      const bool directMask = !ownedBindings && directCensusMask && registered && !outside &&
          (row.pose || typeid(*rawModel)==typeid(idRenderModelStatic));
      const auto *currentRemaps = remapped ? &resolution : nullptr;
      const auto diagnostic = directMask ?
          StaticDiagnosticCensus(*def,config.corePreview,selectionMemo,currentRemaps) : CensusDiagnosticSelection{};
      const char *omissionReason=temporaryOmitted?"current temporary callback/effect omission":
          outside?"outside current root view":
          ownedBindings?nullptr:
          directMask?diagnostic.reason:
          membership.FilteredStaticDiagnostic()?
              (remapped?StaticDiagnosticExcludeResolved(*def,config.corePreview,&selectionMemo,resolution):
                        StaticDiagnosticExclude(*def,config.corePreview,&selectionMemo)):nullptr;
      row.included=omissionReason==nullptr;
      selectedOwner.included=row.included;
      const bool reusable=registered && dynamic_cast<const idRenderModelStatic*>(rawModel) &&
          (row.pose || rawModel->IsDynamicModel()==DM_STATIC);
      const auto modelKind=temporaryOmitted?NativeRetainedDiagnosticModelKind::Temporary:
          row.pose?NativeRetainedDiagnosticModelKind::RegisteredMd5:
          reusable?NativeRetainedDiagnosticModelKind::RegisteredReusable:NativeRetainedDiagnosticModelKind::RegisteredOther;
      bool omittedInputsChanged=false,incarnationChanged=false;
      const int nativeSurfaces=ownedBindings?int(ownedBindings->bindings.size()):reusable?NativeSurfaceCount(rawModel):0;
      if(nativeSurfaces<0 || uint64_t(nativeSurfaces)>candidateSurfaces-omittedOffset)
        return fail(AdmissionCode::SourceRevisionUnready,"Current diagnostic surface extent changed under the joined lease");
      row.surfaces121=uint32_t(nativeSurfaces);
      selectedOwner.surfaces=uint32_t(nativeSurfaces);selectedOwner.omitted=omitted.get()+omittedOffset;selectedOwner.effective=effective.get()+omittedOffset;
      const Impl::Source *closedBindings=nullptr;
      if(!ownedBindings && reuseParameters && typeid(*rawModel)==typeid(idRenderModelStatic) &&
          static_cast<const idRenderModelStatic*>(rawModel)->IsCleanOwnedProcArea() &&
          Impl::HasRecipe122(old,state.factory.get())) {
        const auto &recipe=Impl::Recipe122(old,state.factory.get());
        if(recipe.model==rawModel && recipe.key==membership.Sources()->ModelKey(rawModel) &&
           recipe.bindings.size()==uint32_t(nativeSurfaces))closedBindings=&recipe;
      }
      if(ownedBindings) {
        selectedOwner.Cached121(ownedBindings,Impl::Source::Effective121,Impl::Source::Omitted121);
        if(registeredBinding) {
          const auto family=Impl::RegisteredCensusFamily(*registeredBinding->model);
          ++profile_.producer121.registeredOwners[family];
          profile_.producer121.registeredOrdinals[family]+=registeredBinding->registeredCensus->ordinary;
        }
        if(auto *traversal=activeNativeSceneTraversalDiagnostic) {
          if(registeredBinding) {
            ++traversal->registeredCensusOwners;
            traversal->registeredCensusOrdinals+=registeredBinding->registeredCensus->ordinary;
            traversal->registeredCensusExceptions+=registeredBinding->registeredCensus->exceptionCount;
          } else {
            ++traversal->censusRangeHits;traversal->censusRangeOrdinals+=uint32_t(nativeSurfaces);
          }
        }
      } else for(int ordinal=0;ordinal<nativeSurfaces;++ordinal) {
        // Closed params exclude remaps/overrides. The model's private surface
        // assignment is stable, while current material/selection checks remain.
        effective[omittedOffset+ordinal]=remapped?remapped->bindings[ordinal].material:
            closedBindings?closedBindings->bindings[ordinal].material:
            NativeEffectiveMaterial(inputs,NativeSurface(rawModel,ordinal).Shader());
        if(closedBindings && activeNativeOwnedInstanceDiagnostic)++activeNativeOwnedInstanceDiagnostic->baseBindingHits;
        ++profile_.effectiveBindings;
        if(state.enabled121)++profile_.producer121.bindingsVisited;
        bool omit = !row.included;
        if (!omit && membership.FilteredStaticDiagnostic()) {
          if (directMask) {
            if (diagnostic.scan == CensusDiagnosticSelection::Scan::FirstSupported &&
                ordinal <= diagnostic.firstSupported)
              omit = ordinal < diagnostic.firstSupported;
            else
              omit = StaticDiagnosticCensusSurface(*def,ordinal,config.corePreview,selectionMemo,currentRemaps) != nullptr;
          } else {
            omit = remapped ?
                StaticDiagnosticSurfaceExcludeResolved(*def,ordinal,config.corePreview,&selectionMemo,resolution) != nullptr :
                StaticDiagnosticSurfaceExclude(*def,ordinal,config.corePreview,&selectionMemo) != nullptr;
          }
        }
        omitted[omittedOffset+ordinal]=omit;
        ++profile_.selectionSurfaces;
        if(activeRegistrationCoverage117)++activeRegistrationCoverage117->selectionBindingsVisited;
        if(!omitted[omittedOffset+ordinal] && !effective[omittedOffset+ordinal])
          return fail(AdmissionCode::MissingMaterial,"Required effective native material is unavailable after exact selection");
        if(!omitted[omittedOffset+ordinal] && admission.allowNativeSky && NativeSkyStageIndex(effective[omittedOffset+ordinal])>=0) {
          row.sky=true;++profile_.skySurfaces;
        }
      }
      omittedOffset+=uint64_t(nativeSurfaces);
      if(row.sky)++profile_.skyOwners;
      if(activeRegistrationCoverage117 && row.included) {
        const bool exactStatic117=registered && typeid(*rawModel)==typeid(idRenderModelStatic) && !row.pose;
        // Observe here while the current census already owns this definition.
        // No later diagnostic may follow its borrowed native pointer.
        activeRegistrationCoverage117->ObserveAuxiliary(slot,
          exactStatic117 && (def->decals || def->overlays || def->needsPortalSky));
      }
      const bool weapon=NativeViewWeaponMatches(def->ReadCleanParms(),view.viewID,capacity.rootView);
      if(row.included && !EntitySupported(*def,row.pose,weapon,config.corePreview))
        return fail(AdmissionCode::UnsupportedEntity,"Current native entity has unsupported rigid/pose/auxiliary requirements");
      if(row.included && row.pose) {
        if(!admission.maxSkinJoints)return fail(AdmissionCode::CapacityUnconfigured,"Explicit current MD5 joint capacity is required");
        if(def->ReadCleanParms().numJoints<=0 || def->ReadCleanParms().numJoints!=rawModel->NumJoints() ||
           uint64_t(def->ReadCleanParms().numJoints)>admission.maxSkinJoints)
          return fail(AdmissionCode::CapacityExceeded,"Current MD5 joint count differs from its completed model or exceeds explicit capacity");
        uint64_t padded=uint64_t(def->ReadCleanParms().numJoints);
        if(!Add(padded,1))return fail(AdmissionCode::ByteOverflow,"Current MD5 padded joint extent overflows");
        padded&=~uint64_t(1);
        if(padded>uint64_t(INT_MAX))
          return fail(AdmissionCode::CapacityExceeded,"Current MD5 padded joint count exceeds native signed capacity");
        row.poseMatrices=uint32_t(padded);
        ++profile_.includedPoseOwners;
        if(!Add(profile_.poseJointCount,uint64_t(def->ReadCleanParms().numJoints)) ||
           !Add(profile_.poseMatrixCount,padded))
          return fail(AdmissionCode::ByteOverflow,"Current MD5 palette extent overflows");
      }
      if(state.current) {
        if(old.live && old.handle==identity) {
          if(old.definition!=def)return fail(AdmissionCode::InvalidIdentity,"Native definition changed without a new incarnation");
          const bool differs=!reuseParameters && !SameNativeParameters(old.Parms(),def->ReadCleanParms());
          if(differs && !record)return fail(AdmissionCode::InvalidIdentity,"Native entity bytes changed without a pending journal update");
          if(differs) {
            // Included owners resolve their exact current known recipe below
            // before classifying permitted current-value input differences.
            // Omitted differences are classified below, after the unchanged
            // current no-source gate proves whether a factory fact exists.
            if(!row.included) {
              const bool values=Impl::HasRecipe122(old,state.factory.get()) && Impl::Recipe122(old,state.factory.get()).dynamic;
              if(!SameExceptCurrentInputs(def->ReadCleanParms(),old.Parms(),values))omittedInputsChanged=true;
            }
            if(ChangedTransform(def->ReadCleanParms(),old.Parms())){row.transformChanged=true;++profile_.changedInstances;}
          }
        } else {
          // Namespace/status checks above prove complete journal transitions;
          // compare the final live generation with our applied CPU incarnation,
          // rather than requiring the latest retired generation to equal it.
          if(!record || (old.handle.generation &&
             (identity.world!=old.handle.world || identity.slot!=old.handle.slot ||
              identity.generation<=old.handle.generation)))
            return fail(AdmissionCode::InvalidIdentity,"Native replacement lacks exact generational journal history");
          incarnationChanged=true; // Factory relevance follows exact current classification below.
        }
      }
      row.live=true;row.handle=identity;row.definition=def;
      if(row.included)row.dense=uint32_t(entities++);
      if(reuseParameters) {
        row.parms=old.parms;row.parameterRevision=old.parameterRevision;
        if(activeNativeOwnedInstanceDiagnostic)++activeNativeOwnedInstanceDiagnostic->currentHits;
      } else {
        auto *first=state.parameters.get()+size_t(slot)*2;
        auto *cell=old.parms==first?first+1:first;
        std::memcpy(cell,&def->ReadCleanParms(),sizeof(*cell));row.parms=cell;
        row.parameterRevision=slot<state.areaCount && world.CleanAreaDirectoryOwned() && def->CleanOwnedAreaInputs()?def->CleanAreaInputRevision():0;
        if(activeNativeOwnedInstanceDiagnostic){++activeNativeOwnedInstanceDiagnostic->copies;activeNativeOwnedInstanceDiagnostic->copiedBytes+=sizeof(*cell);}
      }
      selectedOwner.Captured123(row.parms,row.handle,{},false,nullptr);
      // Validate the already existing native area incarnation independently of
      // whether preview selects it or a source template has been prepared.
      // This creates no source, geometry, topology or preparation authority.
      if(registered && rawModel->IsStaticWorldModel()) {
        ++profile_.areaMembershipChecks;
        const auto area=InlineAreaOrdinal(rawModel->Name(),nativeAreas);
        if(area==UINT32_MAX || state.areaModels[area]!=rawModel || state.areaSeen[area])
          return fail(AdmissionCode::InvalidIdentity,"Static-area entity is foreign or duplicates another required inline area");
        state.areaSeen[area]=1;++areas;
      }
      if(!row.included && (!reusable || (!membership.Sources()->ModelKey(rawModel).Valid() && !static_cast<const idRenderModelStatic*>(rawModel)->IsCompletedCleanEmptyStaticArea()))) {
        if(incarnationChanged)entityDiagnostic(profile_.firstMembershipChange,old.live?NativeRetainedEntityEvent::Replaced:NativeRetainedEntityEvent::Added,
            old,&row,identity,false,false,0,0,modelKind,rawModel,omissionReason);
        // Exact whole-owner omission grants no reusable source authority.
        // The native incarnation/raw census remains mandatory every root.
        // No current reusable source/recipe exists at this exact gate. Reuse
        // only a previously untracked omitted/absent row with no skin fact;
        // dead old parameter bytes are never inspected. Raw/journal identity,
        // current model lifetime and authoritative omission were proved first.
        // A registered unmaterialized MD5 may already contribute a skin fact.
        // Reuse that exact fact only for the same incarnation/model/skin; the
        // complete unchanged Poll below still proves its lifetime/version.
        const bool sameSkinFact=omittedInputsChanged && !incarnationChanged && old.live && old.handle==identity &&
            old.definition==def && registered && row.pose && old.pose && old.Parms().hModel==row.Parms().hModel &&
            old.Parms().customSkin && old.Parms().customSkin==row.Parms().customSkin &&
            NativeRetainedDependencies::HasSkinFact(*state.factory->dependencies,row.Parms().customSkin);
        const bool bypass=!old.included && old.source==UINT32_MAX && old.recipe==UINT32_MAX &&
            (((!old.live || !old.Parms().customSkin) && !row.Parms().customSkin) || sameSkinFact);
        if(omittedInputsChanged || incarnationChanged) {
          const bool values=Impl::HasRecipe122(old,state.factory.get()) && Impl::Recipe122(old,state.factory.get()).dynamic;
          if(bypass) {
            if(incarnationChanged)old.live?++profile_.omittedReplacements:++profile_.omittedAdds;
            else {++profile_.omittedInputReuses;if(sameSkinFact)++profile_.omittedSkinInputReuses;}
          } else if(incarnationChanged) {
            reseed=true;noteReseed(NativeRetainedReseedReason::EntityIncarnation,identity);
          } else {
            reseed=true;noteReseed(NativeRetainedReseedReason::OmittedInput,identity,
                ChangedEntityFields(def->ReadCleanParms(),old.Parms()),ChangedFactoryInputFields(def->ReadCleanParms(),old.Parms(),values));
          }
          entityDiagnostic(profile_.firstOmittedChange,incarnationChanged?(old.live?NativeRetainedEntityEvent::Replaced:NativeRetainedEntityEvent::Added):NativeRetainedEntityEvent::Input,
              old,&row,identity,false,bypass,omittedInputsChanged?ChangedEntityFields(def->ReadCleanParms(),old.Parms()):0,
              omittedInputsChanged?ChangedFactoryInputFields(def->ReadCleanParms(),old.Parms(),values):0,modelKind,rawModel,omissionReason,sameSkinFact);
        }
        if(state.current && old.included) {reseed=true;noteReseed(NativeRetainedReseedReason::ExcludedSourceTransition,identity);}
        continue;
      }
      selectedOwner.trackSource=true;
      // An included new owner may use a factory recipe only after the complete
      // current closure proves that EVERY old fact remains represented. Tracked
      // omitted incarnations retain their original conservative invalidation.
      const bool membershipCandidate=incarnationChanged && row.included && !(fault && fault->disableMembershipReuse101) && [&] {
        // A new owner's reference input can alter native evaluation without
        // changing its model, mask or effective material. The original binder
        // rejects that unsupported requirement before ANY current producer;
        // decline reuse rather than discovering it in late warm validation.
        for(uint32_t ordinal=0;ordinal<selectedOwner.surfaces;++ordinal) {
          if(selectedOwner.Omitted(ordinal))continue;
          const auto *material=selectedOwner.Effective(ordinal);
          if(NativeMaterialNeedsReferenceEvaluation(row.Parms(),material))return false;
          // Reuse only the binder's exact current-owner dormant-alpha proof.
          // Active/unsupported opacity still takes authoritative cold admission;
          // matching a recipe alone cannot establish current alpha eligibility.
          if(!material->ConstantRegisters() && material->Coverage()!=MC_OPAQUE &&
             !NativeDormantAlphaMaterial(row.Parms(),material))return false;
        }
        return true;
      }();
      if(incarnationChanged) {
        entityDiagnostic(profile_.firstMembershipChange,old.live?NativeRetainedEntityEvent::Replaced:NativeRetainedEntityEvent::Added,
            old,&row,identity,true,false,0,0,modelKind,rawModel,nullptr);
        if(membershipCandidate) {deferMembership(NativeRetainedReseedReason::EntityIncarnation,identity);++profile_.membershipReuseCandidates;}
        else {reseed=true;noteReseed(NativeRetainedReseedReason::EntityIncarnation,identity);}
      }
      // Decide tracked omitted input relevance only after the unchanged
      // source enumeration proves its exact old/current key and model.
      uint32_t source=0;
      while(source<sources && state.models[source]!=def->ReadCleanParms().hModel)++source;
      if(source==sources) {
        if(sources>=state.maxSources)return fail(AdmissionCode::CapacityExceeded,"Current unique source count exceeds retained capacity",sources+1,state.maxSources);
        const auto *model=dynamic_cast<const idRenderModelStatic*>(def->ReadCleanParms().hModel);
        if(!model || model->IsDefaultModel() || (!row.pose && model->IsDynamicModel()!=DM_STATIC))
          return fail(AdmissionCode::UnsupportedGeometry,"Retained source is not completed static or MD5 bind geometry");
        const bool empty=model->IsCompletedCleanEmptyStaticArea();
        const auto key=empty?model->CleanEmptyAreaSource():model->CompletedCleanSourceKey();
        if(!key.Valid() || (!empty && NativeSurfaceCount(model)<=0))
          return fail(AdmissionCode::SourceRevisionUnready,"Current native source is incomplete");
        state.models[source]=model;state.keys[source]=key;state.empty[source]=empty;++sources;
      }
      if(state.fast121 && source<sources) {
        const auto *model=state.models[source];
        const bool empty=model->IsCompletedCleanEmptyStaticArea();
        state.keys[source]=empty?model->CleanEmptyAreaSource():model->CompletedCleanSourceKey();
        state.empty[source]=empty;
      }
      row.source=source;
      const auto *oldSource=state.TrackedSource(old);
      const bool sameSource=state.current && oldSource && old.Parms().hModel==state.models[source] &&
          oldSource->key==state.keys[source] && oldSource->model==state.models[source];
      if(sameSource && uint64_t(oldSource-state.factory->sources.data())!=old.source)
        ++profile_.sourceOrdinalReuses;
      // Retain every tracked dependency. Only finite Bounds plus the already
      // permitted Transform bytes can avoid rebuilding an omitted MD5 source;
      // a full comparison preserves skin/material/view/joint/padding changes.
      const bool trackedBounds=omittedInputsChanged && !incarnationChanged && old.live && old.handle==identity &&
          old.definition==def && !old.included && !row.included && registered && old.pose && row.pose &&
          old.Parms().hModel==row.Parms().hModel && sameSource && CurrentBoundsFinite(old.Parms()) && CurrentBoundsFinite(def->ReadCleanParms()) &&
          SameExceptCurrentInputs(def->ReadCleanParms(),old.Parms(),false,true);
      if(omittedInputsChanged) {
        const bool values=Impl::HasRecipe122(old,state.factory.get()) && Impl::Recipe122(old,state.factory.get()).dynamic;
        if(trackedBounds)++profile_.omittedTrackedBoundsReuses;
        else {
          reseed=true;noteReseed(NativeRetainedReseedReason::OmittedInput,identity,
              ChangedEntityFields(def->ReadCleanParms(),old.Parms()),ChangedFactoryInputFields(def->ReadCleanParms(),old.Parms(),values));
        }
      }
      if(!row.included && (omittedInputsChanged || incarnationChanged)) {
        const bool values=Impl::HasRecipe122(old,state.factory.get()) && Impl::Recipe122(old,state.factory.get()).dynamic;
        entityDiagnostic(profile_.firstOmittedChange,incarnationChanged?(old.live?NativeRetainedEntityEvent::Replaced:NativeRetainedEntityEvent::Added):NativeRetainedEntityEvent::Input,
            old,&row,identity,true,trackedBounds,omittedInputsChanged?ChangedEntityFields(def->ReadCleanParms(),old.Parms()):0,
            omittedInputsChanged?ChangedFactoryInputFields(def->ReadCleanParms(),old.Parms(),values):0,modelKind,rawModel,omissionReason);
      }
      if(state.current && !sameSource) {
        entityDiagnostic(profile_.firstMembershipChange,incarnationChanged?(old.live?NativeRetainedEntityEvent::Replaced:NativeRetainedEntityEvent::Added):NativeRetainedEntityEvent::Input,
            old,&row,identity,true,false,0,0,modelKind,rawModel,nullptr);
        if(membershipCandidate && state.CoveredSource(state.models[source],state.keys[source]))
          deferMembership(NativeRetainedReseedReason::SourceChanged,identity);
        else {reseed=true;noteReseed(NativeRetainedReseedReason::SourceChanged,identity);}
      }
      if(row.included) {
        auto sameMask=[&](const native_frontend::Products &product) {
          if(product.surfaceMaterials.size()!=selectedOwner.surfaces)return state.empty[source] && product.completedEmptyStaticArea;
          for(uint32_t ordinal=0;ordinal<selectedOwner.surfaces;++ordinal)
            if(product.surfaceMaterials[ordinal].diagnosticOmitted!=bool(selectedOwner.Omitted(ordinal)))return false;
          return true;
        };
        if(state.current) {
          auto matches122=[&](const Impl::Source &known) {
            return known.model==state.models[source] && known.key==state.keys[source] && sameMask(*known.product) && known.bindings.size()==selectedOwner.surfaces && [&] {
              for(uint32_t ordinal=0;ordinal<selectedOwner.surfaces;++ordinal)if(known.bindings[ordinal].material!=selectedOwner.Effective(ordinal) ||
                  (selectedOwner.Effective(ordinal) && (known.bindings[ordinal].materialIdentity!=selectedOwner.Effective(ordinal)->CleanLifetimeIdentity() ||
                  known.bindings[ordinal].materialVersion!=selectedOwner.Effective(ordinal)->CleanMutationVersion())))return false;
              return true;}();
          };
          if(ownedBindings) {
            row.recipe=old.recipe;
            if(registeredBinding && activeNativeSceneTraversalDiagnostic)
              activeNativeSceneTraversalDiagnostic->registeredRecipeComparisonsSkipped+=registeredBinding->registeredCensus->ordinary;
          } else if(!indexCheckedRecipes || !checkedRecipeOrdinals.TryFind(state.factory->recipes,state.models[source],
                matches122,[&]{},row.recipe)) {
            for(uint32_t recipe=0;recipe<state.factory->recipes.size();++recipe)
              if(matches122(state.factory->recipes[recipe])) {row.recipe=recipe;break;}
          } else if(observeCheckedRecipeIndex && row.recipe!=UINT32_MAX)usedCheckedRecipeIndex=true;
          if(row.recipe==UINT32_MAX && old.local122 && old.handle==identity && matches122(*old.local122)) {
            row.local122=old.local122;row.recipe=old.recipe;
          }
          const bool matched=Impl::HasRecipe122(row,state.factory.get());
          if(state.enabled121){if(!matched)++profile_.producer121.recipeMisses;else ++profile_.producer121.recipeHits;}
          if(eligibilitySample)eligibilitySample->ObserveLookup({row.handle,state.keys[source],
              state.factory->publicationRoot127,row.recipe,
              matched?selectedOwner.surfaces:0,
              !matched?eligibility::Lookup::Miss:row.local122?eligibility::Lookup::Local:eligibility::Lookup::Factory});
          if(!Impl::HasRecipe122(row,state.factory.get())) {
            // Same registered static source; classification may be checked
            // OBJ/aliased even when it cannot join the event-fed cohort.
            bool local=state.enabled121 && !image_lease_audit::OwnedTrackingActive() && !row.pose && !row.sky && selectedOwner.surfaces &&
                typeid(*state.models[source])==typeid(idRenderModelStatic) &&
                !row.Parms().callback && !row.Parms().callbackData && !row.Parms().joints && !row.Parms().numJoints &&
                state.CoveredSource(state.models[source],state.keys[source]);
            for(uint32_t ordinal=0;local && ordinal<selectedOwner.surfaces;++ordinal) {
              const auto *m=selectedOwner.Effective(ordinal);
              local=m && (selectedOwner.Omitted(ordinal) || m->ConstantRegisters()) &&
                  m->Deform()==DFRM_NONE && !NativeMaterialNeedsReferenceEvaluation(def->ReadCleanParms(),m);
            }
            row.pending122=local;
            if(!local){materializeSource=true;noteReseed(NativeRetainedReseedReason::RecipeMissing,identity);}
          }
        }
        const bool currentInputsChanged=state.current && old.live && old.handle==identity &&
            (!reuseParameters && !SameNativeParameters(old.Parms(),def->ReadCleanParms()));
        if(currentInputsChanged) {
          const bool oldValues=Impl::HasRecipe122(old,state.factory.get()) && Impl::Recipe122(old,state.factory.get()).dynamic;
          const bool currentValues=Impl::HasRecipe122(row,state.factory.get()) && Impl::Recipe122(row,state.factory.get()).dynamic;
          // Included same-incarnation MD5 owners capture and validate their
          // actual current callback/palette every warm root. Animator bounds
          // are a current input, not a factory/source fact. The full raw-byte
          // journal check above and ordered current Finite check below remain.
          const bool currentMd5Bounds=row.pose && old.pose && old.included && CurrentBoundsFinite(def->ReadCleanParms());
          // Native selection has just checked every current effective surface.
          // Only an unchanged known recipe may reuse its factory when the sole
          // additional input is an emitter unused by all required surfaces.
          // Constants bypass reference evaluation natively; dynamic supported
          // programs have no sound operations. Poll still proves their full
          // current structure, and callbacks/values still run once this root.
          const bool currentReferenceSound=def->ReadCleanParms().referenceSound!=old.Parms().referenceSound && old.included && old.recipe==row.recipe &&
              Impl::HasRecipe122(row,state.factory.get()) && selectedOwner.surfaces && [&] {
                for(uint32_t ordinal=0;ordinal<selectedOwner.surfaces;++ordinal) {
                  if(selectedOwner.Omitted(ordinal))continue;
                  const auto *material=selectedOwner.Effective(ordinal);
                  if(!material || !material->CleanHasArithmeticOrTableExpressions() || material->UsesSoundExpressions() ||
                      NativeMaterialNeedsReferenceEvaluation(def->ReadCleanParms(),material))return false;
                }
                return true;
              }();
          const bool constantEdit121=state.enabled121 && sameSource &&
              (row.pending122 || (Impl::HasRecipe122(row,state.factory.get()) && !Impl::Recipe122(row,state.factory.get()).dynamic)) && [&] {
                auto normalized=def->ReadCleanParms();const auto &before=old.Parms();
                // A local recipe can have the same ordinal as a different recipe.
                const bool unusedEmitterOnSameRecipe=currentReferenceSound && !row.pending122 &&
                    Impl::HasRecipe122(old,state.factory.get()) &&
                    &Impl::Recipe122(old,state.factory.get())==&Impl::Recipe122(row,state.factory.get());
                if(unusedEmitterOnSameRecipe)normalized.referenceSound=before.referenceSound;
                normalized.origin=before.origin;normalized.axis=before.axis;
                normalized.customSkin=before.customSkin;normalized.customShader=before.customShader;
                normalized.timeGroup=before.timeGroup;
                std::memcpy(normalized.shaderParms,before.shaderParms,sizeof(normalized.shaderParms));
                if(!SameNativeParameters(normalized,before))return false;
                if(unusedEmitterOnSameRecipe && !state.reportedAirlockHeader && r_cleanWriterPoseReceipt127.GetBool() &&
                    std::memcmp(def->ReadCleanParms().shaderParms,before.shaderParms,sizeof(normalized.shaderParms)) &&
                    !idStr::Icmp(state.models[source]->Name(),"models/md5/environments/airlockdoor.md5mesh"))
                  airlockHeader=identity;
                return true;
              }();
           const bool sameCurrentInputs=constantEdit121 || SameExceptCurrentInputs(def->ReadCleanParms(),old.Parms(),
               oldValues || currentValues,currentMd5Bounds,currentReferenceSound);
           bool shotInputsOnly=false;
           if(!sameCurrentInputs && config.corePreview && capacity.rootView && idLib::IsMainThread() &&
              state.enabled121 && currentMd5Bounds && sameSource && !row.sky && !old.sky && !row.pending122 &&
              !old.local122 && !row.local122 && old.recipe==row.recipe && row.recipe<state.factory->recipes.size() &&
              !currentValues && OnlyCurrentMd5ShotInputs(def->ReadCleanParms(),old.Parms())) {
             // The exact current recipe matched the effective materials, their
             // lifetime/version, and the omission mask above. Constant registers
             // exclude every expression that reads these two parms, including
             // stage conditions, UV, alpha, emission and reference evaluation.
             // The direct dormant-opacity input is parm7, unchanged by this test.
             const auto &e=def->ReadCleanParms();
             bool selected=false;
             shotInputsOnly=!e.callback || e.callback==idEntity::ModelCallback;
             for(uint32_t ordinal=0;shotInputsOnly && ordinal<selectedOwner.surfaces;++ordinal) {
               if(selectedOwner.Omitted(ordinal))continue;
               selected=true;
               const auto *m=selectedOwner.Effective(ordinal);
               shotInputsOnly=m && m->GetState()==DS_PARSED && m->CleanMutationComplete() &&
                   m->ConstantRegisters() && m->Deform()==DFRM_NONE;
             }
             shotInputsOnly&=selected;
             if(shotInputsOnly && matchedShotInputs++==0)firstShotInputOwner=identity;
           }
           if(!sameCurrentInputs && !shotInputsOnly) {
            entityDiagnostic(profile_.firstCurrentEntityInput,NativeRetainedEntityEvent::Input,
                old,&row,identity,true,false,ChangedEntityFields(def->ReadCleanParms(),old.Parms()),
                ChangedFactoryInputFields(def->ReadCleanParms(),old.Parms(),oldValues || currentValues,currentMd5Bounds,currentReferenceSound),modelKind,rawModel,nullptr);
            reseed=true;noteReseed(NativeRetainedReseedReason::CurrentEntityInput,identity,
                ChangedEntityFields(def->ReadCleanParms(),old.Parms()),ChangedFactoryInputFields(def->ReadCleanParms(),old.Parms(),oldValues || currentValues,currentMd5Bounds,currentReferenceSound));
          } else if(currentReferenceSound && def->ReadCleanParms().referenceSound!=old.Parms().referenceSound)
            ++profile_.ignoredReferenceSoundInputs;
        }
        // A cold draft's recipe indices are assigned later, after all old facts
        // have passed and reseeding is known. No mask can fabricate a receipt.
      }
      // A skin-only dependency change can preserve the exact effective recipe
      // while still requiring a fresh local native dependency contribution.
      if(state.enabled121 && state.current && row.included && !row.pose && !row.sky &&
          row.Parms().customSkin && !NativeRetainedDependencies::HasSkinFact(*state.factory->dependencies,row.Parms().customSkin) &&
          (!row.local122 || !NativeRetainedDependencies::HasSkinFact(*row.local122->facts122,row.Parms().customSkin))) {
        bool constant=true;
        for(uint32_t o=0;o<selectedOwner.surfaces;++o)
          constant&=selectedOwner.Omitted(o) || selectedOwner.Effective(o)->ConstantRegisters()!=nullptr;
        if(constant && typeid(*state.models[source])==typeid(idRenderModelStatic) && !row.Parms().callback &&
            !row.Parms().callbackData && !image_lease_audit::OwnedTrackingActive())row.pending122=true;
      }
      selectedOwner.Captured123(row.parms,row.handle,state.keys[source],row.pending122,
          row.local122?row.local122->facts122.get():nullptr);
      bindingInputsChanged123|=!old.live || !(old.handle==row.handle) || old.recipe!=row.recipe || old.local122!=row.local122 ||
          old.included!=row.included || (old.parms && old.Parms().customSkin!=row.Parms().customSkin);
    }
    censusTiming.Finish();
    if(usedCheckedRecipeIndex) {
      reportedCheckedRecipeIndex127=true;
      common->Printf("  checked_recipe_index127 world=%llu config=%llu history=%llu root=%llu membership=%llu recipes=%llu indexed_hit=1\n",
          (unsigned long long)stamp.world,(unsigned long long)stamp.config,(unsigned long long)stamp.history,
          (unsigned long long)stamp.root,(unsigned long long)stamp.membership,(unsigned long long)state.factory->recipes.size());
    }
    if(areas!=nativeAreas)
      return fail(AdmissionCode::IncompleteScene,"Retained capture is missing a required native inline-area incarnation",areas,nativeAreas);
    for(uint32_t area=0;area<nativeAreas;++area)
      if(!state.areaSeen[area])
        return fail(AdmissionCode::IncompleteScene,"Required native inline-area incarnation is absent",area,nativeAreas);
    if(entities>admission.maxEntities)return fail(AdmissionCode::CapacityExceeded,"Complete retained entity set exceeds capacity",entities,admission.maxEntities);
    if(activeRegistrationCoverage117)activeRegistrationCoverage117->censusComplete=true;
    selectionMemo.EnableMaterialDiagnosticReuse(false);
    censusMaterialProfile.Finish();
    retainedPhase.Next(&NativeCaptureProfile::retainedDependencyPollUs);
    if(reseed || materializeSource)flushMembershipReasons();
    if(state.current && (projectOmittedRemoval || projectMembership) && !reseed && !materializeSource) {
      const int projectionErrno=errno;
      Impl::ProjectionContext123 context123{&state,&selection,state.factory->dependencies.get(),&membership,
          state.fast121?state.workSlots121.get():state.activeSlots.get(),
          state.fast121?state.workCount121:(sparse?activeCount:0),&profile_.generationCandidateChecks123};
      NativeRetainedDependencies::GenerationLocalProof123 proof123;
      // With zero certified owners, the work list is a subset of the active
      // directory with the same live and pending slots. Matching counts after
      // census establish complete checked inputs for the existing projection.
      bool preferCheckedProjection=!auditAttempt123 && sparse &&
          state.workCount121==activeCount && profile_.censusSlots==activeCount;
      const bool portalNeedsCheckedProjection=portalCandidate127 && !state.closedMembers121 &&
          (preferCheckedProjection ||
              !NativeRetainedDependencies::GenerationWitnessesReady123(*state.factory->dependencies));
      const bool useProof123=state.enabled121 && projectMembership && !projectOmittedRemoval &&
          state.fast121 && !portalNeedsCheckedProjection && !ownedRigid127;
      if(useProof123) {
        proof123.base=state.factory->dependencies.get();proof123.selection=&selection;proof123.context=&context123;
        proof123.currentOwner=Impl::CurrentProjectionOwner123;
        proof123.find=Impl::ProjectionWitness123;proof123.work=context123.work;proof123.workCount=context123.workCount;
        proof123.stamp=stamp;proof123.audit=auditAttempt123;
        proof123.certifiedOccurrences127=portalCandidate127;
        proof123.appliedStamp127=state.current->snapshot.stamp;
        proof123.witnessChecks=&profile_.generationWitnessChecks123;proof123.candidateChecks=&profile_.generationCandidateChecks123;
        proof123.obligations=&profile_.generationObligations123;proof123.permutationCycle=&profile_.generationPermutationCycle123;
      }
      uint64_t bytes=NativeRetainedDependencies::OmittedRemovalProjectionBytes(*state.factory->dependencies);
      if(useProof123) {
        const auto extra=NativeRetainedDependencies::ProjectionExtraBytes123(*state.factory->dependencies,proof123.workCount);
        if(!extra || !Add(bytes,extra))return fail(AdmissionCode::ByteOverflow,"Generational projection scratch extent overflows");
        if(proof123.audit && !Add(bytes,NativeRetainedDependencies::OmittedRemovalProjectionBytes(*state.factory->dependencies)))
          return fail(AdmissionCode::ByteOverflow,"Generational projection oracle scratch extent overflows");
      }
      const auto useBytes124=useProof123?NativeRetainedDependencies::CurrentUseBytes124(*state.factory->dependencies):0;
      if(useBytes124 && (!Add(bytes,useBytes124) || !Add(bytes,sizeof(NativeRetainedDependencies::CurrentUse124))))
        return fail(AdmissionCode::ByteOverflow,"Current dependency-use proof scratch overflows");
      bool ready=bytes && Add(bytes,sizeof(removalProjection)+OwnerBytes);
      // This is optional scratch under the EXISTING logical/scratch limits.
      // Reserve before allocating; any refusal releases the whole draft and
      // restores the original cold route before callbacks/evaluators/lights.
      ready=ready && selectionScratch<=config.assets.captureScratchBytes &&
          bytes<=config.assets.captureScratchBytes-selectionScratch;
      if(ready) {
        try {
          removalProjectionCharge=Charge::Reserve(state.budget,bytes,false,NativeRetainedReservationSite::SelectionScratch);
          if(fault && fault->projectionAllocationFailure){errno=ENOMEM;throw std::bad_alloc();}
          NativeRetainedDependencies::CurrentUse124 use124;
          if(useBytes124 && NativeRetainedDependencies::PrepareCurrentUse124(*state.factory->dependencies,use124)) {
            bool complete=true;
            for(uint32_t i=0;i<context123.workCount && complete;++i) {
              ++profile_.useProofWorkVisits124;
              const auto slot=context123.work[i];if(slot>=state.slots){complete=false;break;}
              if(state.rows[slot].closed121) {
                NativeRetainedSelectionOwner oldOwner;
                complete=Impl::UsageOwner124(state.rows[slot],*state.factory,oldOwner) &&
                    NativeRetainedDependencies::AdjustCurrentUse124(*state.factory->dependencies,use124,oldOwner,true);
              }
              if(complete)complete=NativeRetainedDependencies::AdjustCurrentUse124(*state.factory->dependencies,use124,selectionOwners[slot],false);
            }
            if(complete && NativeRetainedDependencies::FinishCurrentUse124(*state.factory->dependencies,use124,stamp))
              {proof123.currentUse124=&use124;proof123.absent124=&profile_.certifiedAbsentFacts124;}
          }
          ready=NativeRetainedDependencies::PrepareOmittedRemovalProjection(*state.factory->dependencies,selection,removalProjection,useProof123?&proof123:nullptr);
          if(removalProjection.occurrenceRefusal127)
            return fail(AdmissionCode::InvalidIdentity,removalProjection.occurrenceRefusal127);
          if(removalProjection.auditMismatch123)return fail(AdmissionCode::InvalidIdentity,"Generational dependency projection disagrees with checked oracle");
          profile_.generationProjection123=ready && removalProjection.generational123;
          // Membership reuse is deliberately a keep-all permutation. Retiring
          // a Product source/recipe would need a wider lifetime policy. Even a
          // simultaneous omitted removal conservatively restores cold capture
          // when it would discard one fact. Stage99 alone may still prune.
          if(ready && projectMembership)ready=removalProjection.sources==removalProjection.keptSources &&
              removalProjection.skins==removalProjection.keptSkins && removalProjection.materials==removalProjection.keptMaterials &&
              removalProjection.images==removalProjection.keptImages;
        } catch(const std::bad_alloc &) {ready=false;}
      }
      if(ready) {
        if(projectMembership)profile_.membershipProjectionScratchBytes=bytes;
        else profile_.omittedProjectionScratchBytes=bytes;
      }
      else {
        projectionRelease.Clear();
        reseed=true;
        if(projectMembership)flushMembershipReasons();
        if(projectOmittedRemoval)noteReseed(NativeRetainedReseedReason::EntityRemoved,projectedRemovalEntity);
      }
      errno=projectionErrno; // Optional allocation/refusal is not native evaluation.
    }
    if(state.current && reseed) {
      // Independent native membership/input changes may skip the ordinary
      // content poll, but cannot discard known current dormant bind facts.
      auto status=NativeRetainedDependencies::ValidateCurrentBindFacts(*state.factory->dependencies,world,membership,config);
      if(status)return status;
    }
    if(state.current && !reseed) {
      bool changed=false;
      ++profile_.lifetimePasses; // Poll begins with a complete lifetime validation.
      NativeRetainedDependencyChange change;
      if(state.fast121 && !removalProjection.owner)selection.SetSparseVisits(state.workSlots121.get(),state.workCount121);
      auto status=removalProjection.owner?
          NativeRetainedDependencies::PollProjected(*state.factory->dependencies,world,membership,config,selection,removalProjection,changed,&change):
          NativeRetainedDependencies::Poll(*state.factory->dependencies,world,membership,config,selection,changed,&change);
      if(sparse)selection.SetSparseVisits(state.activeSlots.get(),activeCount);else selection.SetSparseVisits(nullptr,0);
      accounting.dependencyChange=change;
      if(status)return status;
      profile_.sourcePolls=state.factory->dependencies->SourceCount();
      profile_.materialPolls=state.factory->dependencies->MaterialCount();
      profile_.imagePolls=state.factory->dependencies->ImageCount();
      profile_.skinPolls=state.factory->dependencies->SkinCount();
      reseed|=changed;if(changed)noteReseed(NativeRetainedReseedReason::DependencyChanged);
    }
    for(const uint32_t slot:rowVisits) {
      auto &row=state.staged[slot];if(!row.live || !row.included)continue;
      if(state.fast121 && row.closed121 && state.pending[slot]<0)continue;
      if(!row.pending122 && !row.local122)continue;
      NativeRetainedSelection localSelection(selectionOwners.get(),state.slots);
      localSelection.SetLocalScope123(&slot,1);
      if(auto status=NativeRetainedDependencies::Preflight(world,membership,config,localSelection))return status;
      if(row.local122) {
        bool changed=false;
        if(auto status=NativeRetainedDependencies::Poll(*row.local122->facts122,world,membership,config,localSelection,changed))return status;
        // Coarse epochs retain the original cold reconciliation. A local
        // recipe miss itself never discards the complete factory.
        if(changed){reseed=true;noteReseed(NativeRetainedReseedReason::DependencyChanged);}
      }
    }
    // A first inclusion alone must not bypass the old unchanged-key bind poll.
    // Its source is materialized only after all previously known facts pass.
    reseed|=materializeSource;
    retainedPhase.Next(&NativeCaptureProfile::retainedDemandUs);
    // The native asset bridge rejects non-dormant dynamic/ambient opacity
    // before surface/pose/light producers. A nonfinite parm7 can keep the same
    // preview mask while invalidating that binding requirement. Re-enter the
    // authoritative cold binder rather than treating it as a late value error.
    // Preflight below still proves the required nonconstant opcode family
    // before this path can reach any native evaluator.
    for(const uint32_t slot:rowVisits) {
      const auto &owner=selectionOwners[slot];
      if(state.fast121 && state.staged[slot].closed121 &&
          (state.pending[slot]<0 || state.staged[slot].transformOnly121))continue;
      if(!owner.included || std::isfinite(owner.entity->ReadCleanParms().shaderParms[7]))continue;
      for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal) {
        if(owner.Omitted(ordinal))continue;
        const auto *material=owner.Effective(ordinal);
        if(material->Coverage()!=MC_PERFORATED)continue;
        for(int stage=0;stage<material->GetNumStages();++stage)
          if(material->GetStage(stage)->conditionRegister==EXP_REG_PARM7) {
            reseed=true;noteReseed(NativeRetainedReseedReason::NonfiniteOpacity,state.staged[slot].handle);break;
          }
      }
    }
    if(reseed) {
      // A later independent change may select the original cold path. Optional
      // scratch must not reduce its admission headroom or survive its fallback.
      projectionRelease.Clear();
      auto status=NativeRetainedDependencies::Preflight(world,membership,config,selection);
      if(status)return status;
    }
    if(reseed)for(const uint32_t slot:rowVisits) {
      auto &row=state.staged[slot];row.local122.reset();row.pending122=false;if(!row.live || !row.included)continue;
      row.recipe=UINT32_MAX;
      for(const uint32_t prior:rowVisits) {
        if(prior>=slot)break;
        const auto &peer=state.staged[prior];if(!peer.live || !peer.included || peer.source!=row.source)continue;
        const auto &a=selectionOwners[slot],&b=selectionOwners[prior];
        if(a.surfaces==b.surfaces && [&]{for(uint32_t o=0;o<a.surfaces;++o)if(a.Omitted(o)!=b.Omitted(o) || a.Effective(o)!=b.Effective(o))return false;return true;}()) {row.recipe=peer.recipe;break;}
      }
      if(row.recipe==UINT32_MAX)row.recipe=recipeCount++;
    }
    // Dense order is packet assembly over private records, separate from native
    // census. Closed unchanged rows never re-enter the native producer walks.
    entities=0;
    for(const uint32_t slot:rowVisits)if(state.staged[slot].live && state.staged[slot].included)
      state.staged[slot].dense=uint32_t(entities++);
    profile_.selectedRecipes=reseed?recipeCount:state.factory->recipes.size();
    for(uint32_t source=0;source<sources;++source)state.dynamic[source]=false;
    // Every occurrence's original ordinal mask controls required producers.
    uint64_t valueParents=0,valueLeaves=0,registerWords=0,allBindings=0,compactLeaves=0;
    bool compactWarmValues = !reseed && r_cleanCompactWarmValues.GetBool() &&
        !image_lease_audit::OwnedTrackingActive() && !activeNativeAllocationAudit;
    const auto useCompact = [&](const Impl::Row &row) {
      return compactWarmValues && !row.pending122 && !row.local122 && !row.sky &&
          row.recipe < state.factory->recipes.size() && !state.factory->recipes[row.recipe].sky;
    };
    for(const uint32_t slot:rowVisits)if(state.staged[slot].live && state.staged[slot].included) {
      const bool cached121=state.fast121 && state.staged[slot].closed121 &&
          (state.pending[slot]<0 || state.staged[slot].transformOnly121);
      const auto source=state.staged[slot].source;
      const auto count=cached121?uint64_t(state.staged[slot].surfaces121):uint64_t(NativeSurfaceCount(state.models[source]));
      if(!Add(allBindings,count))return fail(AdmissionCode::ByteOverflow,"Complete retained binding count overflows");
      if(allBindings>admission.maxSurfaceBindings)
        return fail(AdmissionCode::CapacityExceeded,"Complete retained surface binding set exceeds capacity",allBindings,admission.maxSurfaceBindings);
      if(cached121) {profile_.producer121.assemblyBindings+=count;continue;}
      bool dynamic=false;
      uint64_t selectedBindings117=0,constantBindings117=0;
      for(uint32_t ordinal=0;ordinal<count;++ordinal)if(!selectionOwners[slot].Omitted(ordinal)) {
        const bool nonconstant117=selectionOwners[slot].Effective(ordinal)->ConstantRegisters()==nullptr;
        dynamic|=nonconstant117;
        if(activeRegistrationCoverage117){++selectedBindings117;constantBindings117+=!nonconstant117;}
      }
      if(activeRegistrationCoverage117) {
        const auto &row=state.staged[slot];const auto *rawModel=state.models[source];
        RegistrationMemberFacts117 observed117;
        observed117.exactStatic=typeid(*rawModel)==typeid(idRenderModelStatic) && !row.pose;
        observed117.pose=row.pose;observed117.empty=observed117.exactStatic && count==0;
        observed117.area=observed117.exactStatic && static_cast<const idRenderModelStatic*>(rawModel)->IsStaticWorldModel();
        if(observed117.exactStatic)observed117.origin=static_cast<const idRenderModelStatic*>(rawModel)->LastSuccessfulStaticLoad117();
        const auto &e117=row.Parms();
        if(e117.callback || e117.callbackData || e117.joints || e117.numJoints)observed117.blockers|=CallbackPose117;
        if(e117.referenceShader || e117.referenceSound || e117.remoteRenderView || activeRegistrationCoverage117->ObservedAuxiliary(slot))
          observed117.blockers|=Auxiliary117;
        for(auto *gui117:e117.gui)if(gui117)observed117.blockers|=Auxiliary117;
        if(e117.customSkin || e117.customShader || e117.weaponDepthHack || e117.modelDepthHack!=0 ||
           e117.suppressSurfaceInViewID || e117.allowSurfaceInViewID || e117.suppressShadowInViewID ||
           e117.suppressShadowInLightID || e117.noDynamicInteractions || (e117.xrayIndex!=0 && e117.xrayIndex!=1))
          observed117.blockers|=RemapView117;
        observed117.selectedBindings=selectedBindings117;observed117.constantBindings=constantBindings117;
        const auto sourceKey117=state.keys[source];
        activeRegistrationCoverage117->Member(observed117,{sourceKey117.asset,sourceKey117.reload,sourceKey117.topology});
      }
      state.dynamic[source]|=dynamic;
      if(!dynamic && !state.staged[slot].pose && !state.staged[slot].sky && !state.staged[slot].pending122)continue;
      ++valueParents;
      if(!Add(valueLeaves,count))return fail(AdmissionCode::ByteOverflow,"Current material leaf count overflows");
      if (useCompact(state.staged[slot])) compactLeaves += count;
      for(uint32_t ordinal=0;ordinal<count;++ordinal) {
        const auto *m=selectionOwners[slot].Effective(ordinal);
        if(selectionOwners[slot].Omitted(ordinal) || m->ConstantRegisters())continue;
        ++profile_.dynamicSurfaces;
        if(!Add(registerWords,uint64_t(m->GetNumRegisters())))return fail(AdmissionCode::ByteOverflow,"Current register scratch count overflows");
      }
    }
    if(activeRegistrationCoverage117)activeRegistrationCoverage117->membersComplete=activeRegistrationCoverage117->auxComplete;
    for(const uint32_t slot:rowVisits)if(state.staged[slot].live && state.staged[slot].included &&
        !(state.fast121 && state.staged[slot].closed121 &&
          (state.pending[slot]<0 || state.staged[slot].transformOnly121)) &&
        [&] {for(uint32_t ordinal=0;ordinal<selectionOwners[slot].surfaces;++ordinal)
          if(!selectionOwners[slot].Omitted(ordinal) && !selectionOwners[slot].Effective(ordinal)->ConstantRegisters())return true;return false;}())++profile_.dynamicOwners;
    // Keep the existing logical limit and reservation. Only use the new
    // layout when its arrays, including its parent index, fit that allowance.
    static_assert(sizeof(NativeRetainedValueLeaf) < sizeof(ResolvedNativeEntity));
    if (!compactLeaves || valueParents > compactLeaves *
        (sizeof(ResolvedNativeEntity)-sizeof(NativeRetainedValueLeaf))/sizeof(NativeRetainedValueDraft)) {
      compactWarmValues = false;
      compactLeaves = 0;
    }
    profile_.compactValueLeaves = compactLeaves;
    uint64_t valueScratch=0;
    if(valueParents) {
      valueScratch=NativeMaterialValueCapture::RequiredScratchBytes(valueParents,valueLeaves);
      if(!valueScratch || !Add(valueScratch,valueParents,sizeof(ResolvedNativeEntity)) ||
         !Add(valueScratch,valueLeaves,sizeof(ResolvedNativeEntity)+sizeof(std::vector<float>)+sizeof(NativeSurfaceValueOwners)) ||
         !Add(valueScratch,registerWords,sizeof(float)))
        return fail(AdmissionCode::ByteOverflow,"Current material session scratch extent overflows");
    }
    uint64_t skyScratch=0;
    if(admission.allowNativeSky) {
      skyScratch=8*OwnerBytes;
      if(!Add(skyScratch,admission.sky.sources,sizeof(const idImage*)+6*sizeof(std::shared_ptr<const NativeSkyImage>)+sizeof(NativeSkyGpuBinding)+sizeof(NativeSkyImage)) ||
         !Add(skyScratch,admission.sky.versions,3*128) || !Add(skyScratch,profile_.skySurfaces,sizeof(NativeSkyStage)+OwnerBytes))
        return fail(AdmissionCode::ByteOverflow,"Current sky scratch extent overflows");
      if(!Add(valueScratch,skyScratch))return fail(AdmissionCode::ByteOverflow,"Current value/sky scratch extent overflows");
    }
    profile_.skyScratchBytes=skyScratch;
    profile_.valueScratchBytes=valueScratch;
    if(!Add(profile_.poseBytes,profile_.poseMatrixCount,sizeof(gpu::Affine)))
      return fail(AdmissionCode::ByteOverflow,"Current pose result byte extent overflows");
    profile_.poseScratchBytes=profile_.poseBytes;
    if(!Add(profile_.poseScratchBytes,profile_.includedPoseOwners,
        sizeof(native_frontend::SkinPose)+sizeof(std::shared_ptr<const native_frontend::SkinPose>)+OwnerBytes) ||
       !Add(valueScratch,profile_.poseScratchBytes))
      return fail(AdmissionCode::ByteOverflow,"Current pose scratch extent overflows");
    uint64_t pendingRecipes122=0;
    for(const uint32_t slot:rowVisits)if(state.staged[slot].pending122) {
      ++pendingRecipes122;
      if(!Add(valueScratch,sizeof(Impl::Source)+sizeof(NativeWorldSource)+4*OwnerBytes) ||
          !Add(valueScratch,state.staged[slot].surfaces121,sizeof(NativeWorldSource::SurfaceImage)+7*sizeof(const idImage*)))
        return fail(AdmissionCode::ByteOverflow,"Local recipe draft scratch extent overflows");
    }
    if(valueScratch>config.assets.captureScratchBytes)
      return fail(AdmissionCode::CapacityExceeded,"Current material draft exceeds explicit capture scratch capacity",valueScratch,config.assets.captureScratchBytes);
    if(state.cpuVersion==UINT64_MAX)return fail(AdmissionCode::CapacityExhausted,"Retained CPU version namespace is exhausted");
    // Every attempt reserves bounded scratch before its allocating work. The
    // cold reference maximum is charged while the legacy admission owns it.
    uint64_t scratch=portal?portal->scratchBytes:0;
    if(!Add(scratch,valueScratch))return fail(AdmissionCode::ByteOverflow,"Retained value scratch reservation overflows");
    // Reserve every owner/index/register/output scratch extent before any
    // current game-owner snapshot, lookup or evaluator can allocate. The
    // reference cold capture is additionally covered by its full reservation.
    // A rejected over-capacity native light set never allocates beyond the
    // admitted maximum below; shared preflight rejects it before evaluation.
    const auto boundedLights=std::min(observedLights,admission.maxNativeLights);
    uint64_t registerStride=0;
    if(!Add(registerStride,admission.maxRegisters,sizeof(float)) ||
       !Add(scratch,sizeof(NativeGameLightSet)+sizeof(NativeWorldMembership::LightCapture)+5*OwnerBytes) ||
       !Add(scratch,ownerCapacity,sizeof(NativeGameLightOwner)) ||
       !Add(scratch,state.slots,sizeof(bool)+sizeof(const NativeGameLightOwner*)) ||
       !Add(scratch,boundedLights,registerStride) ||
       !Add(scratch,boundedLights,sizeof(NativeSphereLight)))
      return fail(AdmissionCode::ByteOverflow,"Retained current-light scratch extent overflows");
    const bool stagedReference = reseed && state.current && config.corePreview && capacity.rootView &&
        idLib::IsMainThread() && admission.maxSurfaceBindings && !NativeCohortShadow::HasActiveScope() &&
        !NativeWarmReferenceReservation::Active() && !activeNativeAllocationAudit &&
        !image_lease_audit::Active() && !image_lease_audit::OwnedTrackingActive() &&
        !image_lease_audit::ProviderTrackingActive() &&
        NativeMaterialCaptureSelections::AuditScratchBytes(admission.maxSurfaceBindings) != image_lease_audit::UnknownBytes &&
        NativeMaterialValueCapture::AuditScratchBytes(admission.maxEntities,admission.maxSurfaceBindings) != image_lease_audit::UnknownBytes;
    if(reseed && (!Add(scratch,config.assets.captureScratchBytes) ||
                  (!stagedReference && !Add(scratch,admission.ownedPayloadLimitBytes))))
      return fail(AdmissionCode::ByteOverflow,"Retained cold-stage reservation overflows");
    if(!Add(scratch,OwnerBytes))return fail(AdmissionCode::ByteOverflow,"Retained scratch owner extent overflows");
    retainedPhase.Next(&NativeCaptureProfile::retainedCurrentUs);
    Charge::Admit(state.budget,scratch,false,NativeRetainedReservationSite::CurrentScratch);
    Charge scratchCharge(state.budget,scratch,false);
    EscapedPoseAttempt escapedPose{world,membership,stamp,state.budget,
        config.assets.captureScratchBytes-valueScratch,
        config.corePreview && state.enabled121 && idLib::IsMainThread() ? NativeFrontendSerialIdentity() : 0,{}};
    std::unique_ptr<Impl::Factory> nextFactory;
    Impl::Factory *factory=state.factory.get();
    NativeWarmReferenceReservation referenceReservation(stamp,state.budget.get(),
        [](void *raw, uint64_t bytes, NativeRetainedReservationSite site) {
          auto *budget = static_cast<Budget *>(raw);
          NativeRetainedReservationFailure failure;
          failure.site = site;
          if (!budget->Take(bytes,false,failure)) throw WarmReferenceRefused{failure};
        },
        [](void *raw, uint64_t bytes) noexcept { static_cast<Budget *>(raw)->Release(bytes,false); });
    std::shared_ptr<const OwnedNativeRoot> reference;
    std::shared_ptr<const NativeGameLightSet> currentOwners;
    NativeWorldMembership::LightCapture lightCapture;
    image_lease_audit::NativeReservation valueWorkingAudit;
    std::unique_ptr<NativeMaterialValueCapture> materialCapture;
    std::unique_ptr<ResolvedNativeEntity[]> valueRows,valueSurfaces;
    std::unique_ptr<NativeRetainedValueLeaf[]> compactSurfaces;
    std::unique_ptr<NativeRetainedValueDraft[]> compactRows;
    std::unique_ptr<std::vector<float>[]> valueRegisters;
    std::unique_ptr<NativeSurfaceValueOwners[]> valueOwners;
    std::vector<const idImage*> skyInputs;
    std::vector<std::shared_ptr<const NativeSkyImage>> poolCubes,privateCubes;
    struct LocalDraftCleanup122 {
      Impl &state;RetainedRowVisits visits;
      ~LocalDraftCleanup122() {
        // Only attempted work rows can own a new local draft. On failure drop
        // draft owners; after success drop retired private facts in the other
        // row buffer. Reader Products keep their independent payload charges.
        for(const uint32_t slot:visits) {
          if(state.staged[slot].local122!=state.rows[slot].local122)state.staged[slot].local122.reset();
        }
      }
    } localDraftCleanup122{state,state.fast121?RetainedRowVisits{state.workSlots121.get(),state.workCount121}:rowVisits};
    uint64_t localEntitySequence122=0,localSurfaceSequence122=0;
    if(admission.allowNativeSky) {
      skyInputs.reserve(admission.sky.sources);
      for(const uint32_t slot:rowVisits) {
        const auto &row=state.staged[slot];const auto &owner=selectionOwners[slot];if(!row.live || !row.included || !row.sky)continue;
        for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)if(!owner.Omitted(ordinal)) {
          const auto *m=owner.Effective(ordinal);const int sky=NativeSkyStageIndex(m);if(sky<0)continue;
          const auto *image=m->GetStage(sky)->texture.image;
          if(auto status=membership.Assets()->ValidateSkyBinding(row.Parms().hModel,image,stamp,row.handle))return status;
          if(std::find(skyInputs.begin(),skyInputs.end(),image)==skyInputs.end()) {
            if(skyInputs.size()>=admission.sky.sources)return fail(AdmissionCode::CapacityExceeded,"Current native sky source capacity exceeded",skyInputs.size()+1,admission.sky.sources);
            skyInputs.push_back(image);
          }
        }
      }
    }
    if(reseed) {
      ++profile_.referenceCaptures;
      AdmissionError status;
      {
        EscapedPoseScope scope(escapedPose);
        NativeWarmReferenceReservation::Scope budgetScope(stagedReference ? &referenceReservation : nullptr);
        status=membership.CaptureGameAssets(root,view,capacity,ownerCapacity,reference,portal);
      }
      if(status)return status;
      if(!reference || reference->filteredStaticDiagnostic!=membership.FilteredStaticDiagnostic() || reference->products.size()!=entities ||
         reference->snapshot.instances.size()!=entities || reference->preparedStatic || reference->preparedGpuInput ||
         reference->preparedLights || reference->preparedEmission || reference->preparedSky)
        return fail(AdmissionCode::IncompleteScene,"Reference capture did not admit the exact current retained selection");
      // CaptureGameAssets has finished its draft and checked output plus caller
      // retention against the ordinary limit. Keep that full reachable output
      // bound, all scratch, and separate factory/image charges. Only this local
      // loan can shrink; all published reader reservations remain immutable.
      if(!stagedReference && state.current && reference->snapshot.stamp==stamp &&
          capacity.retainedOwnedPayloadBytes<=admission.ownedPayloadLimitBytes &&
          reference->ownedPayloadBytes<=admission.ownedPayloadLimitBytes-capacity.retainedOwnedPayloadBytes) {
        const auto unused=capacity.retainedOwnedPayloadBytes;
        scratchCharge.bytes-=unused;
        scratchCharge.budget->Release(unused,false);
      }
      std::vector<const native_frontend::Products*> prototypes(recipeCount,nullptr);
      std::vector<const idRenderEntityLocal*> recipeOwners(recipeCount,nullptr);
      for(const uint32_t slot:rowVisits) {
        const auto &row=state.staged[slot];if(!row.live || !row.included)continue;
        if(!prototypes[row.recipe]) {prototypes[row.recipe]=reference->products[row.dense].get();recipeOwners[row.recipe]=row.definition;}
      }
      struct ImageEntry {
        std::shared_ptr<const native_frontend::Image> input,frozen;
        uint64_t chargeBytes=0;
        unsigned role=0;
      };
      // Keep the existing accounting for audited and unknown allocation routes.
      independentImages=config.corePreview && capacity.rootView && idLib::IsMainThread() &&
          !NativeCohortShadow::HasActiveScope() && !activeNativeAllocationAudit &&
          !image_lease_audit::Active() && !image_lease_audit::OwnedTrackingActive() &&
          !image_lease_audit::ProviderTrackingActive() &&
          image_lease_audit::PlanVectorBytes<FrozenImageEntry>(1)!=image_lease_audit::UnknownBytes;
      const auto *oldImages=independentImages && state.factory && state.factory->charge->budget==state.budget ?
          &state.factory->frozenImages : nullptr;
      size_t newImageOwners=0;
      std::vector<ImageEntry> images;
      if(candidateSurfaces>SIZE_MAX/5)return fail(AdmissionCode::ByteOverflow,"Frozen image table extent overflows");
      uint64_t maxImageEntries=0;
      if(!Add(maxImageEntries,state.imageSlots,5) || maxImageEntries>SIZE_MAX/sizeof(ImageEntry))
        return fail(AdmissionCode::ByteOverflow,"Attached image-role table capacity overflows");
      images.reserve(size_t(std::min(candidateSurfaces*5,maxImageEntries)));
      uint64_t imageOwners=0;
      auto sameImage=[](const ImageEntry &entry,const std::shared_ptr<const native_frontend::Image> &image,unsigned role) {
        // BindSurfaces supplies the provider's exact pixels_ shared owner. A
        // revision alone is not an ownership proof, nor are equal image bytes.
        return entry.role==role && entry.input.get()==image.get() &&
            !entry.input.owner_before(image) && !image.owner_before(entry.input) && entry.input->revision==image->revision;
      };
      uint64_t factoryBytes=sizeof(Impl::Factory)+OwnerBytes;
      accounting.factoryHeaderTableBytes=factoryBytes;
      const auto beforeTables=factoryBytes;
      const bool tablesAdded=Add(factoryBytes,sources,sizeof(Impl::Source)+(state.enabled121?sizeof(uint32_t):0)) && Add(factoryBytes,recipeCount,sizeof(Impl::Source));
      accounting.factoryHeaderTableBytes+=factoryBytes-beforeTables;
      if(!tablesAdded || !Add(factoryBytes,limits.metadataBytes))return fail(AdmissionCode::ByteOverflow,"Retained factory table extents overflow");
      accounting.factoryMetadataBytes=limits.metadataBytes;
      std::vector<const native_frontend::GeometryRevision*> canonical(sources,nullptr);
      auto materialCharge=[&](const native_frontend::Material &m) {
        const auto before=factoryBytes;
        const bool added=Add(factoryBytes,m.registers.size(),sizeof(float)) &&
            Add(factoryBytes,m.declaration.size()+sizeof(std::string)+sizeof(std::vector<float>)+2*OwnerBytes);
        accounting.factoryMaterialBytes+=factoryBytes-before;
        return added;
      };
      auto imageCharge=[&](const std::shared_ptr<const native_frontend::Image> &image,unsigned role) {
        if(!image)return true;
        auto &roleAccounting=accounting.roles[role];++roleAccounting.occurrences;
        for(const auto &entry:images)if(sameImage(entry,image,role))return true;
        bool knownOwner=false;
        for(const auto &entry:images)if(entry.input.get()==image.get() && entry.input->revision==image->revision &&
            !entry.input.owner_before(image) && !image.owner_before(entry.input)) {knownOwner=true;break;}
        // The provider owns one current pixels_ owner per tracked native image,
        // including its registered intrinsic black specular. Roles may share
        // that input, so the occurrence interner has a separate five-role bound.
        if(images.size()>=maxImageEntries || (!knownOwner && imageOwners>=state.imageSlots))return false;
        const auto beforeHeader=factoryBytes;
        const bool headerAdded=image->revision.Valid() && Add(factoryBytes,sizeof(native_frontend::Image)+OwnerBytes);
        accounting.factoryImageHeaderBytes+=factoryBytes-beforeHeader;
        if(!headerAdded)return false;
        const auto beforePayload=factoryBytes;
        const bool payloadAdded=Add(factoryBytes,image->DynamicPayloadBytes());
        accounting.factoryImagePayloadBytes+=factoryBytes-beforePayload;
        if(!payloadAdded)return false;
        if(!knownOwner) {
          ++imageOwners;++accounting.imageInputOwners;
          accounting.imageInputPayloadBytes+=factoryBytes-beforePayload;
        }
        ++accounting.imageRoleOwners;++roleAccounting.roleOwners;
        roleAccounting.packedBytes+=image->packed.size();roleAccounting.rgbaBytes+=image->rgba.size();
        roleAccounting.mipBytes+=uint64_t(image->mips.size())*sizeof(native_frontend::Image::Mip);
        roleAccounting.stringBytes+=image->program.size()+image->binaryName.size()+image->resolvedBinaryPath.size();
        auto frozen=oldImages?FindFrozenImage(*oldImages,image,role):nullptr;
        uint64_t leaseBytes=sizeof(native_frontend::Image)+OwnerBytes;
        if(!Add(leaseBytes,image->DynamicPayloadBytes()))return false;
        if(independentImages) {
          if(frozen) {
            if(!Add(imageLeaseSharedBytes,leaseBytes))return false;
          } else {
            ++newImageOwners;
            if(!Add(leaseBytes,sizeof(Charge)+OwnerBytes) || !Add(imageLeaseNewBytes,leaseBytes))return false;
          }
        }
        images.push_back({image,std::move(frozen),leaseBytes,role});return true;
      };
      for(uint32_t recipe=0;recipe<recipeCount;++recipe) {
        const auto *p=prototypes[recipe];if(!p)return fail(AdmissionCode::IncompleteScene,"Selected recipe has no authoritative cold product");
        uint32_t source=0;while(source<sources && state.models[source]!=recipeOwners[recipe]->ReadCleanParms().hModel)++source;
        if(source==sources || p->sourceRevision || !(p->instance.source==state.keys[source]) ||
           p->completedEmptyStaticArea!=state.empty[source] || (!state.empty[source] && p->surfaceMaterials.empty()))
          return fail(AdmissionCode::UnsupportedEntity,"Cold product is outside its exact selected source recipe");
        const auto beforeRecipe=factoryBytes;
        const bool recipeAdded=Add(factoryBytes,ProductBytes(*p)) && Add(factoryBytes,p->surfaceMaterials.size(),sizeof(Impl::Binding));
        accounting.factoryRecipeBytes+=factoryBytes-beforeRecipe;
        if(!recipeAdded)return fail(AdmissionCode::ByteOverflow,"Retained recipe payload extent overflows");
        if(!state.empty[source]) {
          if(!p->geometryRevision || !p->geometryRevision->HasNativeValidation())
            return fail(AdmissionCode::SourceRevisionUnready,"Selected recipe lacks its actual native geometry receipt");
          const auto &g=p->GeometryData();
          const auto beforeReceipt=factoryBytes;
          const bool receiptAdded=Add(factoryBytes,sizeof(native_frontend::GeometryRevision)+OwnerBytes) &&
              Add(factoryBytes,g.surfaces.size(),sizeof(uint8_t));
          accounting.factoryGeometryReceiptBytes+=factoryBytes-beforeReceipt;
          if(!receiptAdded)return fail(AdmissionCode::ByteOverflow,"Retained recipe receipt extent overflows");
          if(!canonical[source]) {
            if(!RetainedGeometryBytesMatch(state.models[source],g,profile_.geometryVertices,profile_.geometryIndices))
              return fail(AdmissionCode::SourceRevisionUnready,"Cold selected geometry differs from complete current native bytes");
            canonical[source]=p->geometryRevision.get();
            const auto beforeGeometry=factoryBytes;
            const bool geometryAdded=Add(factoryBytes,sizeof(native_frontend::Geometry)+OwnerBytes) &&
                Add(factoryBytes,g.vertices.size(),sizeof(native_frontend::Vertex)) &&
                Add(factoryBytes,g.indices.size(),sizeof(uint32_t)) &&
                Add(factoryBytes,g.surfaces.size(),sizeof(native_frontend::Geometry::SurfaceRange)) &&
                Add(factoryBytes,g.skinInfluences.size(),sizeof(native_frontend::Geometry::SkinInfluence)) &&
                g.completedDrawVertexBytes.empty();
            accounting.factoryCanonicalGeometryBytes+=factoryBytes-beforeGeometry;
            if(!geometryAdded)return fail(AdmissionCode::UnsupportedGeometry,"Retained canonical geometry payload is unsupported");
          } else if(!SameGeometry(canonical[source]->Data(),g))
            return fail(AdmissionCode::SourceRevisionUnready,"Same-key cold recipes disagree on complete geometry bytes");
        }
        if(!materialCharge(p->material))return fail(AdmissionCode::UnsupportedMaterial,"Retained recipe material charge is invalid");
        for(const auto &surface:p->surfaceMaterials) {
          if(surface.diagnosticOmitted) {
            if(surface.image || surface.sky)return fail(AdmissionCode::UnsupportedMaterial,"Omitted ordinal has render payload");
            continue;
          }
          if((surface.material.sky ? (!admission.allowNativeSky || !surface.sky || surface.image) : (surface.sky || !surface.image)) || !materialCharge(surface.material) || !imageCharge(surface.image,0))
            return fail(AdmissionCode::UnsupportedMaterial,"Retained selected material/image is unsupported");
        }
        for(const auto &surface:p->opaqueSurfaces)
          if(!imageCharge(surface.normal,1) || !imageCharge(surface.specular,2) ||
             !imageCharge(surface.coverage,3) || !imageCharge(surface.emission,4))
            return fail(AdmissionCode::UnsupportedMaterial,"Retained selected auxiliary image is unsupported");
      }
      // Keep the existing bounded alias table through construction so its
      // precharge describes the exact owner actually retained by the factory.
      // An original inline revision carries a larger header and its own mask;
      // retained wrappers are excluded above to avoid predecessor graph pins.
      std::vector<std::shared_ptr<const native_frontend::Geometry>> geometry(sources);
      for(uint32_t source=0;source<sources;++source)if(canonical[source]) {
        for(uint32_t recipe=0;recipe<recipeCount && !geometry[source];++recipe) {
          const auto *p=prototypes[recipe];
          if(!p || !p->geometryRevision || recipeOwners[recipe]->ReadCleanParms().hModel!=state.models[source] ||
             !(p->instance.source==state.keys[source]))continue;
          auto alias=NativeOwnedGeometryValidation::Alias(state.models[source],state.keys[source],p->geometryRevision);
          if(!alias)continue;
          const auto before=factoryBytes;const auto &g=*alias;
          const bool ownerAdded=Add(factoryBytes,sizeof(native_frontend::GeometryRevision)-sizeof(native_frontend::Geometry)) &&
              Add(factoryBytes,p->geometryRevision->nativeValidation_.capacity()) &&
              Add(factoryBytes,g.vertices.capacity()-g.vertices.size(),sizeof(native_frontend::Vertex)) &&
              Add(factoryBytes,g.indices.capacity()-g.indices.size(),sizeof(uint32_t)) &&
              Add(factoryBytes,g.surfaces.capacity()-g.surfaces.size(),sizeof(native_frontend::Geometry::SurfaceRange)) &&
              Add(factoryBytes,g.skinInfluences.capacity()-g.skinInfluences.size(),sizeof(native_frontend::Geometry::SkinInfluence)) &&
              Add(factoryBytes,g.completedDrawVertexBytes.capacity()-g.completedDrawVertexBytes.size());
          accounting.factoryCanonicalGeometryBytes+=factoryBytes-before;
          if(!ownerAdded)return fail(AdmissionCode::ByteOverflow,"Retained original canonical owner extent overflows");
          geometry[source]=std::move(alias);
        }
      }
      accounting.factoryChargeBytes=factoryBytes;
      accounting.factoryOutputBytes=factoryBytes-limits.metadataBytes;
      uint64_t structuralBytes=factoryBytes,directoryEntries=0;
      if(independentImages) {
        // Preserve the existing conservative reachable-output total. Only the
        // separate retained Budget tracks the independently owned allocations.
        structuralBytes-=accounting.factoryImageHeaderBytes;
        structuralBytes-=accounting.factoryImagePayloadBytes;
        directoryEntries=newImageOwners;
        if(oldImages)for(const auto &entry:*oldImages)if(!entry.sealed.expired())
          if(!Add(directoryEntries,1))return fail(AdmissionCode::ByteOverflow,"Frozen image directory extent overflows");
        const auto directoryBytes=image_lease_audit::PlanVectorBytes<FrozenImageEntry>(directoryEntries);
        // The weak handles may still keep the tiny provider and alias control
        // blocks alive after their strong payload reservations have ended.
        if(directoryBytes==image_lease_audit::UnknownBytes || !Add(structuralBytes,directoryBytes) ||
           !Add(structuralBytes,directoryEntries,2*OwnerBytes))
          return fail(AdmissionCode::ByteOverflow,"Frozen image directory reservation overflows");
      }
      imageLeaseFactoryBytes=structuralBytes;
      auto factoryCharge=Charge::Reserve(state.budget,structuralBytes,false,NativeRetainedReservationSite::Factory);
      nextFactory=std::make_unique<Impl::Factory>();nextFactory->charge=factoryCharge;
      nextFactory->outputBytes=factoryBytes-limits.metadataBytes;
      if(independentImages) {
        nextFactory->frozenImages.reserve(size_t(directoryEntries));
        if(oldImages)for(const auto &entry:*oldImages)if(!entry.sealed.expired())
          nextFactory->frozenImages.push_back(entry);
      }
      nextFactory->sources.resize(sources);nextFactory->recipes.reserve(recipeCount);
      if(state.enabled121)nextFactory->proofSources121.reserve(sources);
      auto seedDependencies=[&]() {
        auto result=NativeRetainedDependencies::Seed(world,membership,config,*reference,limits.metadataBytes,
            nextFactory->dependencies,selection);
        if(result)return result;
        if(state.enabled121)NativeRetainedDependencies::PrepareClosedUseStorage124(*nextFactory->dependencies,limits.metadataBytes);
        profile_.sourcePolls+=nextFactory->dependencies->SourceCount();
        profile_.materialPolls+=nextFactory->dependencies->MaterialCount();
        profile_.imagePolls+=nextFactory->dependencies->ImageCount();
        profile_.skinPolls=nextFactory->dependencies->SkinCount();
        return AdmissionError{};
      };
      if(!ownedRigid127)if(auto e=seedDependencies())return e;
      for(uint32_t source=0;source<sources;++source) {
        auto &native=nextFactory->sources[source];native.model=state.models[source];native.key=state.keys[source];
        if(canonical[source]) {
          // A selected original owner was precharged and pinned before the
          // factory reservation. All other sources retain the original copy.
          if(!geometry[source]) {
            auto body=image_lease_audit::ReserveOwnedBody(image_lease_audit::OwnedTrackingActive()?owned_output::Geometry(canonical[source]->Data()):0);
            geometry[source]=FreezeReserved(native_frontend::Geometry(canonical[source]->Data()),factoryCharge,std::move(body));++profile_.geometryPayloads;
          }
          // Same factory, exact unique model/key and newly sealed canonical
          // owner. Snapshot certification is optional and adds no reservation,
          // owner or payload; every warm use rechecks CURRENT raw bind bytes.
          if(!ownedRigid127 && NativeMd5Model(native.model) && canonical[source]->Source()==native.key)
            NativeRetainedDependencies::CertifyMd5GeometryWitness(*nextFactory->dependencies,native.model,native.key,*geometry[source]);
        }
      }
      for(const uint32_t slot:rowVisits) {
        const auto &row=state.staged[slot];
        if(row.live && row.source<sources && nextFactory->sources[row.source].ownerSlot==UINT32_MAX)
          nextFactory->sources[row.source].ownerSlot=slot;
      }
      {
        struct ImageSealTiming {
          uint64_t &ns;bool enabled;std::chrono::steady_clock::time_point start;
          explicit ImageSealTiming(uint64_t &target):ns(target),enabled(activeNativeCaptureProfile && activeNativeCaptureProfile->enabled),
              start(enabled?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{}) {}
          ~ImageSealTiming() {if(enabled)ns+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());}
        } imageTiming(profile_.imageSealNs);
        for(auto &entry:images) {
          if(entry.frozen)continue;
          if(independentImages) {
            auto charge=Charge::Reserve(state.budget,entry.chargeBytes,false,NativeRetainedReservationSite::FrozenImage);
            entry.frozen=SealImage(entry.input,charge);
            nextFactory->frozenImages.push_back({entry.input.get(),entry.role,entry.input,entry.frozen});
          } else entry.frozen=SealImage(entry.input,factoryCharge);
          ++profile_.frozenImagePayloads;
          ++accounting.roles[entry.role].sealedOwners;
          const auto payloadBytes=entry.input->DynamicPayloadBytes();
          profile_.frozenImageBytes+=payloadBytes;profile_.imageSharedPayloadBytes+=payloadBytes;
        }
      }
      if(independentImages)std::sort(nextFactory->frozenImages.begin(),nextFactory->frozenImages.end(),
          [](const auto &a,const auto &b){return FrozenImageAddressLess(a.address,b.address);});
      auto sealImage=[&](std::shared_ptr<const native_frontend::Image> &image,unsigned role) {
        if(!image)return;
        for(const auto &entry:images)if(sameImage(entry,image,role)) {image=entry.frozen;return;}
        throw std::bad_alloc(); // The precharged complete occurrence table is authoritative.
      };
      for(uint32_t recipe=0;recipe<recipeCount;++recipe) {
        const auto *source=prototypes[recipe];const auto &entity=recipeOwners[recipe]->ReadCleanParms();
        uint32_t native=0;while(native<sources && state.models[native]!=entity.hModel)++native;
        auto productBody=image_lease_audit::ReserveOwnedBody(image_lease_audit::OwnedTrackingActive()?owned_output::Product(*source):0);
        native_frontend::Products product=*source;product.skinPose.reset();
        product.geometry={};product.image={};product.sourceRevision.reset();product.geometryRevision.reset();
        if(!state.empty[native]) {
          // Preserve this recipe's exact admitted mask; sharing bytes does not
          // upgrade an omitted ordinal's validation certificate.
          std::shared_ptr<const native_frontend::GeometryRevision> receipt;
          if(image_lease_audit::OwnedTrackingActive()) {
            auto body=image_lease_audit::ReserveOwnedBody(owned_output::Sum({sizeof(native_frontend::GeometryRevision),
                image_lease_audit::PlanVectorBytes<uint8_t>(source->geometryRevision->nativeValidation_.size())}));
            auto backing=image_lease_audit::MakeOwnedUnique<const native_frontend::GeometryRevision>(std::move(body),[&] {
              return std::unique_ptr<native_frontend::GeometryRevision>(new native_frontend::GeometryRevision(*source->geometryRevision,geometry[native]));
            });
            const auto *address=backing.get();
            receipt=ChargedAlias(address,[backing=std::move(backing),held=std::shared_ptr<const Charge>(factoryCharge)](const native_frontend::GeometryRevision *) mutable {backing.reset();held.reset();});
          } else {
            receipt=std::shared_ptr<const native_frontend::GeometryRevision>(
                new native_frontend::GeometryRevision(*source->geometryRevision,geometry[native]),
                [held=std::shared_ptr<const Charge>(factoryCharge)](const native_frontend::GeometryRevision *p) mutable {delete p;held.reset();});
          }
          product.geometryRevision=std::move(receipt);
        }
        SealMaterial(product.material,factoryCharge);
        Impl::Source retained;retained.model=state.models[native];retained.key=state.keys[native];
        retained.ownerSlot=uint32_t(recipeOwners[recipe]->index);
        if((ownedRigid127 || (rigidRemaps && (entity.customSkin || entity.customShader))) &&
            retained.key.Valid() &&
            membership.Sources()->FileBinaryBindingSource(retained.model)==retained.key) {
          retained.remapSkin=entity.customSkin;
          retained.remapShader=entity.customShader;
          retained.remapDeclEpoch=NativeDeclEpoch121::Ready();
        }
        retained.bindings.reserve(product.surfaceMaterials.size());
        for(uint32_t ordinal=0;ordinal<product.surfaceMaterials.size();++ordinal) {
          auto &surface=product.surfaceMaterials[ordinal];Impl::Binding binding;
          binding.material=NativeEffectiveMaterial(entity,NativeSurface(retained.model,int(ordinal)).Shader());
          if(binding.material){binding.materialIdentity=binding.material->CleanLifetimeIdentity();binding.materialVersion=binding.material->CleanMutationVersion();}
          if(!surface.diagnosticOmitted) {
            binding.selection=CapturePrototypeMaterialSelection(binding.material);
            const bool ordinary=surface.image && surface.image->encoding==native_frontend::Image::Encoding::YCoCg;
            binding.images=NativeSelectedMaterialImages(entity,binding.material,binding.selection,ordinary,admission.allowOrdinaryEmission,admission.allowNativeSky);
            binding.dynamic=binding.material->ConstantRegisters()==nullptr;retained.dynamic|=binding.dynamic;
            binding.sky=surface.material.sky;retained.sky|=binding.sky;
            binding.registerCount=uint32_t(binding.material->GetNumRegisters());
            if(!binding.dynamic)SealMaterial(surface.material,factoryCharge);
            else {surface.material.registers={};SealDeclaration(surface.material,factoryCharge);}
            sealImage(surface.image,0);surface.sky.reset(); // Never retain current cube/stage in structural recipes.
            for(uint32_t o=0;o<product.opaqueSurfaces.size();++o)if(product.opaqueSurfaces[o].ordinal==ordinal)binding.ordinary=o;
          }
          retained.bindings.push_back(binding);
        }
        for(auto &surface:product.opaqueSurfaces) {
          sealImage(surface.normal,1);sealImage(surface.specular,2);sealImage(surface.coverage,3);sealImage(surface.emission,4);
        }
        if(retained.dynamic || retained.sky || product.skinPose || product.completedEmptyStaticArea)
          retained.remapDeclEpoch=0;
        retained.product=FreezeReserved(std::move(product),factoryCharge,std::move(productBody));
        // Mint only on the new private sealed object, before either factory
        // collection publishes it. Its complete constant graph was frozen above.
        if(!retained.dynamic && !retained.sky && retained.product->nativeStaticArea &&
           !retained.product->completedEmptyStaticArea && !retained.product->skinPose &&
           retained.product->geometryRevision &&
           membership.Sources()->ModelReady(retained.model) && membership.Sources()->ModelKey(retained.model)==retained.key &&
           retained.model->IsCleanOwnedProcArea() &&
           NativeOwnedGeometryValidation::IsBound(retained.model,retained.key,retained.product->GeometryData(),
               retained.product->geometryRevision->retainedGeometry_))
          retained.product->MarkPrivateOwnedAreaOrigin(retained.product);
        if(!nextFactory->sources[native].product) {
          auto &nativeSource=nextFactory->sources[native];nativeSource.product=retained.product;
          nativeSource.geometryOwnedUsedThisAttempt=membership.Sources()->ModelReady(nativeSource.model) &&
              membership.Sources()->ModelKey(nativeSource.model)==nativeSource.key && nativeSource.model->IsCleanOwnedBinaryGeometry() &&
              retained.product->geometryRevision && NativeOwnedGeometryValidation::IsBound(nativeSource.model,nativeSource.key,
                  retained.product->GeometryData(),retained.product->geometryRevision->retainedGeometry_);
        }
        if(ownedRigid127 && retained.remapDeclEpoch &&
            retained.product->surfaceMaterials.size()==retained.bindings.size() &&
            Impl::CheckBindingClosure121(retained,root,false).result==eligibility::Bindings::Ready &&
            std::none_of(retained.product->opaqueSurfaces.begin(),retained.product->opaqueSurfaces.end(),
                [](const auto &surface){return surface.emission || surface.coverage;}))
          retained.rigidSelectionScratch=NativeRetainedDependencies::RigidSelectionBytes(*membership.Sources(),
              *retained.model,entity,selectionOwners[recipeOwners[recipe]->index]);
        nextFactory->recipes.push_back(std::move(retained));
      }
      // Image writer subscriptions can install native lifecycle identity even
      // for a base or omitted image. Snapshot those facts AFTER subscriptions.
      if(ownedRigid127)if(auto e=seedDependencies())return e;
      for(uint32_t source=0;source<sources;++source)if(NativeMd5Model(state.models[source]) && nextFactory->sources[source].product) {
        if(ownedRigid127 && canonical[source] && canonical[source]->Source()==state.keys[source])
          NativeRetainedDependencies::CertifyMd5GeometryWitness(*nextFactory->dependencies,
              state.models[source],state.keys[source],*geometry[source]);
        bool known=false;
        if(state.factory)for(const auto &old:state.factory->sources)
          if(old.model==state.models[source] && old.key==state.keys[source] && old.product)known=true;
        if(!known)++profile_.sourceMaterializations;
      }
      factory=nextFactory.get();
      accounting.factoryComplete=true;accounting.factoryDetailComplete=true;
    } else {
      NativeCapturePhase ownersPhase(&NativeCaptureProfile::gameOwnersUs);
      auto status=membership.CaptureGameLightOwners(root,ownerCapacity,currentOwners);
      ownersPhase.Stop();
      if(status)return status;
    if(!reseed && pendingRecipes122)for(const uint32_t slot:rowVisits) {
      auto &row=state.staged[slot];if(!row.pending122)continue;
      row.local122=std::shared_ptr<Impl::Source>(new Impl::Source,[](Impl::Source *p) noexcept {
        // Keep both allowances until AFTER object/header/fact destruction.
        const auto output=p->outputLease122,metadata=p->metadataLease122;delete p;
      });auto &local=*row.local122;
      local.model=state.models[row.source];local.key=state.keys[row.source];local.ownerSlot=slot;
      local.metadataLease122=factory->charge;
      local.draft122=std::make_unique<NativeWorldSource>();
      // Local recipe binding is after the remaining census and light-owner
      // capture. Keep its checked reader; a direct mask grants no authority here.
      if(auto status=membership.Assets()->BindEntity122(stamp,*row.definition,selectionMemo,*local.draft122,ownerMemo,localEntitySequence122,localSurfaceSequence122))return status;
      if(local.draft122->surfaceImages.size()!=selectionOwners[slot].surfaces || local.draft122->completedEmptyStaticArea ||
          local.draft122->readySourceRevision || !(local.draft122->source==local.key))
        return fail(AdmissionCode::SourceRevisionUnready,"Local binding is not the exact per-surface static recipe");
    }
      if(admission.allowNativeSky) {
        status=membership.Assets()->SnapshotCurrentSky(stamp,skyInputs,admission.sky,poolCubes);
        if(status)return status;
      }
      // Match ordinary capture's attempt consumption before owner indexing
      // and light declaration validation. Owner capture itself needs the old
      // lastAttempt value, and runs exactly once on this warm path.
      membership.lastAttempt_=root;
      NativeCapturePhase lightPhase(&NativeCaptureProfile::nativePreflightUs);
      status=membership.IndexLightOwners(stamp,currentOwners.get(),config.assets.captureScratchBytes,lightCapture);
      if(status)return status;
      status=membership.PreflightLights(stamp,view,admission,capacity.rootView,portal!=nullptr,lightCapture);
      if(status)return status;
      accounting.factoryChargeBytes=factory->outputBytes+limits.metadataBytes;
      accounting.factoryOutputBytes=factory->outputBytes;
      accounting.factoryMetadataBytes=limits.metadataBytes;
      accounting.factoryComplete=true; // Aggregate only: no cold interner/sealing occurred.
    }
    if(reseed && admission.allowNativeSky) {
      admission.sky=reference->sky;poolCubes.resize(skyInputs.size());
      for(const uint32_t slot:rowVisits) {
        const auto &row=state.staged[slot];const auto &owner=selectionOwners[slot];if(!row.live || !row.included || !row.sky)continue;
        for(uint32_t ordinal=0;ordinal<owner.surfaces;++ordinal)if(!owner.Omitted(ordinal) && NativeSkyStageIndex(owner.Effective(ordinal))>=0) {
          const auto &stage=reference->products[row.dense]->surfaceMaterials[ordinal].sky;
          if(!stage || !stage->image)return fail(AdmissionCode::SourceRevisionUnready,"Cold current sky stage has no actual snapshot receipt");
          const auto *image=owner.Effective(ordinal)->GetStage(NativeSkyStageIndex(owner.Effective(ordinal)))->texture.image;
          const auto index=size_t(std::find(skyInputs.begin(),skyInputs.end(),image)-skyInputs.begin());
          if(index>=poolCubes.size() || (poolCubes[index] && poolCubes[index]!=stage->image))
            return fail(AdmissionCode::InvalidIdentity,"Cold current sky receipt differs between authorized owners");
          poolCubes[index]=stage->image;
        }
      }
    }
    privateCubes.reserve(poolCubes.size());
    for(const auto &cube:poolCubes) {
      if(!cube || !cube->gpu)return fail(AdmissionCode::SourceRevisionUnready,"Current native sky cube has no owned GPU snapshot");
      const auto bytes=SkyCubeBytes();auto charge=Charge::Reserve(state.budget,bytes,false,NativeRetainedReservationSite::SkyCube);
      privateCubes.push_back(SealSkyCube(cube,charge));profile_.skyCubePayloadBytes+=bytes;
    }
    for(const auto &source:factory->sources)if(!source.dependencyRetired && !source.product)++profile_.dormantSources;
    // The complete factory and exact census determine every output row. No
    // arbitrary public partial root is ever promoted to complete membership.
    const auto lightCount=reseed?uint64_t(reference->lights.size()):lightCapture.count;
    const auto denseBytes=RootBytes(entities,portal?nativeAreas:0,lightCount);
    accounting.denseBytes=denseBytes;
    auto rootCharge=Charge::Reserve(state.budget,denseBytes,true,NativeRetainedReservationSite::DenseRoot);
    auto next=MakeOwnedNativeRoot(entities,entities,lightCount);
    next->retainedLease=NativeRetainedRootLease(rootCharge);
    next->filteredStaticDiagnostic=membership.FilteredStaticDiagnostic();
    if(admission.allowOrdinaryEmission)next->emission=admission.emission;
    if(admission.allowNativeSky)next->sky=admission.sky;
    next->snapshot.stamp=stamp;
    next->snapshot.requiredLightVersion=admission.maxNativeLights?stamp.root:0;
    next->snapshot.instances.reserve(size_t(entities));next->products.reserve(size_t(entities));
    if(portal) {
      ++profile_.portalCaptureCalls;
      NativeCapturePhase portalPhase(&NativeCaptureProfile::portalUs);
      auto status=CaptureNativePortalDomain(world,view,*portal,next->portalDomain);
      portalPhase.Stop();
      if(status)return status;
      profile_.portalAreaRows=next->portalDomain->nativeAreaCount;
      profile_.portalSeedRows=next->portalDomain->seeds.size();
      profile_.portalDepthRows=next->portalDomain->depthByArea.size();
      profile_.portalAdjacencyRows=next->portalDomain->nativeAdjacencyCount;
      // A detached portal owner carries its charge independently of the root.
      const auto value=next->portalDomain;
      const auto *address=value.get();
      next->portalDomain=std::shared_ptr<const NativePortalDomain>(address,[value,rootCharge](const NativePortalDomain*){});
    }
    if(!reseed && valueParents) {
      // Independent direct work arrays are reserved before construction; the
      // session's own cache receipt covers Impl/maps, and escaping values retain
      // their separate receipts. Legacy valueScratch and failure order stay put.
      if(image_lease_audit::OwnedTrackingActive()) {
        const auto registers=owned_output::Sum({image_lease_audit::PlanVectorBytes<float>(registerWords),
          owned_output::Multiply(valueLeaves,64)}); // each vector's padding/alignment allowance
        valueWorkingAudit=image_lease_audit::ReserveOwnedBody(owned_output::Sum({
          container_audit::NativeRequest(sizeof(NativeMaterialValueCapture)),
          container_audit::Array<ResolvedNativeEntity>(valueParents),container_audit::Array<ResolvedNativeEntity>(valueLeaves),
          container_audit::Array<std::vector<float>>(valueLeaves),container_audit::Array<NativeSurfaceValueOwners>(valueLeaves),registers}));
      }
      materialCapture=std::make_unique<NativeMaterialValueCapture>(valueParents,valueLeaves);
      valueRows=std::make_unique<ResolvedNativeEntity[]>(size_t(valueParents));
      const auto denseLeaves = valueLeaves - compactLeaves;
      if (denseLeaves) valueSurfaces=std::make_unique<ResolvedNativeEntity[]>(size_t(denseLeaves));
      if (compactLeaves) {
        compactSurfaces=std::make_unique<NativeRetainedValueLeaf[]>(size_t(compactLeaves));
        compactRows=std::make_unique<NativeRetainedValueDraft[]>(size_t(valueParents));
      }
      valueRegisters=std::make_unique<std::vector<float>[]>(size_t(valueLeaves));
      valueOwners=std::make_unique<NativeSurfaceValueOwners[]>(size_t(valueLeaves));
      NativeCapturePhase valuesPhase(&NativeCaptureProfile::nativeResolveUs);
      uint32_t parent=0;uint64_t offset=0,compactOffset=0;
      for(const uint32_t slot:rowVisits) {
        auto &row=state.staged[slot];if(!row.live || !row.included ||
            (!row.pending122 && !Impl::Recipe122(row,factory).dynamic && !row.pose && !row.sky))continue;
        const auto &source=Impl::Recipe122(row,factory);
        if(row.pending122) {
          auto &resolved=valueRows[parent];row.value=parent++;
          resolved.entity=&row.Parms();resolved.instance.handle=row.handle;resolved.instance.source=source.key;
          Transform(row.Parms(),resolved.instance);resolved.surface=NativeSurface(source.model,0);
          resolved.effectiveMaterial=selectionOwners[slot].Effective(0);
          resolved.readyGeometryRevision=source.draft122->readyGeometryRevision;
          resolved.surfaceBindings=valueSurfaces.get()+offset;resolved.surfaceBindingCount=source.draft122->surfaceImages.size();
          for(uint32_t ordinal=0;ordinal<resolved.surfaceBindingCount;++ordinal) {
            auto &leaf=valueSurfaces[offset+ordinal];leaf=resolved;leaf.surfaceBindings=nullptr;leaf.surfaceBindingCount=0;
            leaf.surface=NativeSurface(source.model,int(ordinal));leaf.effectiveMaterial=selectionOwners[slot].Effective(ordinal);
            const auto &binding=source.draft122->surfaceImages[ordinal];
            if(binding.diagnosticOmitted!=selectionOwners[slot].Omitted(ordinal))
              return fail(AdmissionCode::SourceRevisionUnready,"Local selected surface mask changed during binding");
            leaf.diagnosticSurfaceOmitted=binding.diagnosticOmitted;leaf.evaluationRoot=stamp;
            leaf.evaluationTimeMilliseconds=view.time[row.Parms().timeGroup];leaf.imageRoot=stamp;
            if(!leaf.diagnosticSurfaceOmitted) {
              leaf.imageIdentity=binding.identity;leaf.readyImage=binding.image;leaf.requiredImageRevision=binding.revision;
              leaf.normalIdentity=binding.normalIdentity;leaf.readyNormal=binding.normal;leaf.requiredNormalRevision=binding.normalRevision;
              leaf.specularIdentity=binding.specularIdentity;leaf.readySpecular=binding.specular;leaf.requiredSpecularRevision=binding.specularRevision;
              leaf.coverageIdentity=binding.coverageIdentity;leaf.readyCoverage=binding.coverage;leaf.requiredCoverageRevision=binding.coverageRevision;
              leaf.emissionIdentity=binding.emissionIdentity;leaf.readyEmission=binding.emission;leaf.requiredEmissionRevision=binding.emissionRevision;
              NativeMaterialValueCapture::Evaluate(stamp,view,slot,ordinal,admission,leaf,valueRegisters[offset+ordinal]);
            }
          }
          offset+=resolved.surfaceBindingCount;continue;
        }
        const auto &templ=*source.product;
        auto &resolved=valueRows[parent];row.value=parent++;
        resolved.entity=&row.Parms();resolved.instance.handle=row.handle;resolved.instance.source=source.key;
        Transform(row.Parms(),resolved.instance);resolved.readyGeometryRevision=templ.geometryRevision;
        resolved.surface=NativeSurface(source.model,0);resolved.effectiveMaterial=source.bindings[0].material;
        if(row.pose) {
          const auto matrices=uint64_t(row.poseMatrices);
          const auto bytes=PoseBytes(matrices);auto poseCharge=Charge::Reserve(state.budget,bytes,false,NativeRetainedReservationSite::CurrentPose);
          ++profile_.warmPoseCaptureCalls;
          std::shared_ptr<const native_frontend::SkinPose> captured;
          AdmissionError status;
          {
            EscapedPoseScope scope(escapedPose);
            status=CaptureNativeSkinPose(*row.definition,view,stamp,row.handle,source.key,
                admission.maxSkinJoints,membership.requireGameOwners_,captured,capacity.rootView);
          }
          if(status)return status;
          resolved.skinPose=SealPose(std::move(captured),poseCharge);
          profile_.posePayloadBytes+=bytes;
        }
        if (useCompact(row) && !source.bindings.empty()) {
          const auto first = denseLeaves + compactOffset;
          auto *leaves = compactSurfaces.get() + compactOffset;
          compactRows[row.value] = {&templ, leaves, first};
          resolved.surfaceBindingCount = source.bindings.size();
          for (uint32_t ordinal=0; ordinal<source.bindings.size(); ++ordinal) {
            auto &leaf = leaves[ordinal];
            const auto &binding = source.bindings[ordinal];
            leaf.surface = NativeSurface(source.model,int(ordinal));
            leaf.material = binding.material;
            if (templ.surfaceMaterials[ordinal].diagnosticOmitted) {
              leaf.evaluationTimeMilliseconds = view.time[row.Parms().timeGroup?1:0];
              continue;
            }
            leaf.images = &binding.images;
            leaf.ordinary = binding.ordinary;
            NativeMaterialValueCapture::Evaluate(stamp,view,slot,ordinal,admission,row.Parms(),leaf,valueRegisters[first+ordinal]);
          }
          compactOffset += source.bindings.size();
          continue;
        }
        resolved.surfaceBindings=valueSurfaces.get()+offset;resolved.surfaceBindingCount=source.bindings.size();
        for(uint32_t ordinal=0;ordinal<source.bindings.size();++ordinal) {
          auto &leaf=valueSurfaces[offset+ordinal];leaf=resolved;leaf.surfaceBindings=nullptr;leaf.surfaceBindingCount=0;
          const auto &binding=source.bindings[ordinal];const auto &surface=templ.surfaceMaterials[ordinal];
          leaf.surface=NativeSurface(source.model,int(ordinal));leaf.effectiveMaterial=binding.material;
          if(surface.diagnosticOmitted) {
            leaf.diagnosticSurfaceOmitted=true;leaf.evaluationRoot=stamp;
            leaf.evaluationTimeMilliseconds=view.time[row.Parms().timeGroup?1:0];
            continue;
          }
          if(binding.sky) {
            leaf.skyIdentity=binding.images[5];
            const auto index=size_t(std::find(skyInputs.begin(),skyInputs.end(),leaf.skyIdentity)-skyInputs.begin());
            if(index>=privateCubes.size())return fail(AdmissionCode::InvalidIdentity,"Required sky binding is absent from current snapshot set");
            leaf.readySky=privateCubes[index];
          }
          leaf.imageIdentity=binding.images[0];leaf.normalIdentity=binding.images[1];leaf.specularIdentity=binding.images[2];
          leaf.coverageIdentity=binding.images[3];leaf.emissionIdentity=binding.images[4];leaf.imageRoot=stamp;
          leaf.readyImage=surface.image;leaf.requiredImageRevision=surface.imageRevision;
          if(binding.ordinary!=UINT32_MAX) {
            const auto &ordinary=templ.opaqueSurfaces[binding.ordinary];
            leaf.readyNormal=ordinary.normal;leaf.requiredNormalRevision=ordinary.normalRevision;
            leaf.readySpecular=ordinary.specular;leaf.requiredSpecularRevision=ordinary.specularRevision;
            leaf.readyCoverage=ordinary.coverage;leaf.requiredCoverageRevision=ordinary.coverageRevision;
            leaf.readyEmission=ordinary.emission;leaf.requiredEmissionRevision=ordinary.emissionRevision;
          }
          NativeMaterialValueCapture::Evaluate(stamp,view,slot,ordinal,admission,leaf,valueRegisters[offset+ordinal]);
        }
        offset+=source.bindings.size();
      }
      assert(offset == denseLeaves && compactOffset == compactLeaves);
    }
    const auto compactDraft = [&](uint32_t row) -> const NativeRetainedValueDraft * {
      return compactRows && compactRows[row].recipe ? &compactRows[row] : nullptr;
    };
    if(reseed) {
      // Cold native capture already evaluated every light in its original
      // order. Reuse those exact owned rows; never evaluate a second time.
      next->lights=reference->lights;
    } else {
      if(!(membership.CurrentStamp(root)==stamp))
        return fail(AdmissionCode::StaleCurrentRoot,"Current native world changed before retained light evaluation");
      NativeCapturePhase lightPhase(&NativeCaptureProfile::nativeLightsUs);
      auto status=membership.EvaluateLights(stamp,view,admission,lightCapture,next->portalDomain,next->lights);
      if(status)return status;
    }
    uint64_t checkedLightBytes=0;
    if(auto status=ValidateNativeLightRows(stamp,next->lights.data(),next->lights.size(),
        next->portalDomain.get(),admission,checkedLightBytes))return status;
    next->snapshot.requiredLightCount=uint32_t(std::count_if(next->lights.begin(),next->lights.end(),SphereActive));
    next->currentEligibleLightCount=uint32_t(std::count_if(next->lights.begin(),next->lights.end(),SphereCurrentEligible));
    next->copies.lightBytes=checkedLightBytes;
    next->copies.lightPayloadAllocations=lightCount?1:0;
    retainedPhase.Next(&NativeCaptureProfile::retainedValidateUs);
    NativeCapturePhase valueValidationPhase(&NativeCaptureProfile::admissionValidateUs);
    ResolvedNativeRoot valuesRoot;
    valuesRoot.stamp=stamp;valuesRoot.viewTimeMilliseconds=view.time[0];
    valuesRoot.completeDiagnosticSelection=membership.FilteredStaticDiagnostic();
    valuesRoot.omitEntityGuiLayers=membership.FilteredStaticDiagnostic() && config.corePreview;
    valuesRoot.entities=valueRows.get();valuesRoot.entityCount=valueParents;
    valuesRoot.alternateViewTimeMilliseconds=view.time[1];valuesRoot.alternateViewTimeValid=true;
    valuesRoot.rootView=capacity.rootView;valuesRoot.viewId=view.viewID;valuesRoot.portalDomain=next->portalDomain;
    uint64_t validatedValueBytes=0;
    // All required surface and light producers have completed. Preserve the
    // original ordered admission failure point rather than rejecting a numeric
    // value while later native evaluators still remain to be called.
    for(const uint32_t slot:rowVisits) {
      const auto &row=state.staged[slot];if(!row.live || !row.included)continue;
      if(!reseed && row.value!=UINT32_MAX) {
        auto status=materialCapture->Validate(valuesRoot,valueRows[row.value],admission,validatedValueBytes,compactDraft(row.value));
        if(status)return status;
      }
      if(!Finite(row.Parms()))return fail(AdmissionCode::InvalidEvaluation,"Current native entity contains nonfinite values or invalid axes");
    }
    if(!reseed)for(const uint32_t slot:rowVisits) {
      auto &row=state.staged[slot];if(!row.live || !row.included || row.value==UINT32_MAX)continue;
      if(row.pending122){row.valueChanged=true;continue;}
      const auto &source=Impl::Recipe122(row,factory);const auto &resolved=valueRows[row.value];
      const auto *draft = compactDraft(row.value);
      // First inclusion of a shared source may have no prior dense owner even
      // when another included owner already materialized its source template.
      const bool sameRecipe=state.rows[slot].live && state.rows[slot].handle==row.handle &&
          state.rows[slot].included && state.rows[slot].recipe==row.recipe && state.rows[slot].local122==row.local122;
      const auto &old=sameRecipe?*state.current->products[state.rows[slot].dense]:*source.product;
      bool changed=!sameRecipe;++profile_.valueComparisons;
      for(uint32_t ordinal=0;ordinal<source.bindings.size();++ordinal) {
        if(source.product->surfaceMaterials[ordinal].diagnosticOmitted)continue;
        const auto count = draft ? draft->leaves[ordinal].registerCount : resolved.surfaceBindings[ordinal].registerCount;
        const auto *values = draft ? draft->leaves[ordinal].evaluatedRegisters : resolved.surfaceBindings[ordinal].evaluatedRegisters;
        const auto &before=old.surfaceMaterials[ordinal].material;
        const auto &base=source.product->surfaceMaterials[ordinal].material;
        const auto &registers=static_cast<const native_frontend::MaterialRegisters&>(before.registers);
        changed|=registers.size()!=count || (registers.size()==count &&
            std::memcmp(registers.data(),values,size_t(count)*sizeof(float))!=0);
        changed|=before.stages!=base.stages || before.selectedStages!=base.selectedStages || before.diffuseStage!=base.diffuseStage ||
            before.conditionRegister!=base.conditionRegister || before.colorRegisters!=base.colorRegisters ||
            before.declaration.Value()!=base.declaration.Value() || before.staticWorldAnchor!=base.staticWorldAnchor || before.sky!=base.sky;
        const auto &binding=source.bindings[ordinal];
        if(binding.ordinary!=UINT32_MAX) {
          const auto &previous=old.opaqueSurfaces[binding.ordinary];std::array<float,6> normal,primary;bool hasNormal=false,hasPrimary=false;
          if(!NativeStaticNormalUv(row.Parms(),binding.material,values,count,normal,hasNormal,&binding.selection) ||
             !NativeStaticPrimaryUv(row.Parms(),binding.material,values,count,primary,hasPrimary,&binding.selection))
            return fail(AdmissionCode::SourceRevisionUnready,"Current material UV values changed after ordered admission");
          changed|=previous.hasNormalUv!=hasNormal || previous.hasPrimaryUv!=hasPrimary ||
              std::memcmp(previous.normalUvMatrix.data(),normal.data(),sizeof(float)*6)!=0 ||
              std::memcmp(previous.primaryUvMatrix.data(),primary.data(),sizeof(float)*6)!=0;
        }
      }
      row.valueChanged=changed;
      if(changed)++profile_.valueChangedOwners;else ++profile_.valueReusedOwners;
    }
    const uint64_t factoryMetadata122=factory->dependencies->LogicalBytes();
    uint64_t localMetadata122=factoryMetadata122;
    for(const uint32_t slot:rowVisits) {
      const auto &old=state.rows[slot],&row=state.staged[slot];
      if(!reseed && old.local122 && old.local122->facts122 && !Add(localMetadata122,old.local122->facts122->LogicalBytes()))
        return fail(AdmissionCode::ByteOverflow,"Local dependency metadata extent overflows");
      if(row.local122 && row.local122!=old.local122 && row.local122->facts122 &&
          !Add(localMetadata122,row.local122->facts122->LogicalBytes()))
        return fail(AdmissionCode::ByteOverflow,"Local dependency metadata extent overflows");
    }
    if(localMetadata122>limits.metadataBytes)return fail(AdmissionCode::CapacityExceeded,"Local dependency metadata exceeds existing factory allowance",localMetadata122,limits.metadataBytes);
    if(reseed)profile_.valueChangedOwners=valueParents;
    valueValidationPhase.Stop();
    retainedPhase.Next(&NativeCaptureProfile::retainedCopyUs);
    NativeCapturePhase valueCopyPhase(&NativeCaptureProfile::admissionCopyUs);
    uint64_t owned=denseBytes;
    const auto beforeSkyCubes=owned;
    const bool cubesAdded=Add(owned,profile_.skyCubePayloadBytes);
    accounting.skyCubeBytes=owned-beforeSkyCubes;
    const auto beforeSkyStages=owned;
    const bool skyAdded=cubesAdded && Add(owned,profile_.skySurfaces,SkyStageBytes());
    accounting.skyStageBytes=owned-beforeSkyStages;
    if(!skyAdded || !Add(owned,factory->outputBytes))return fail(AdmissionCode::ByteOverflow,"Retained graph payload extent overflows");
    for(const uint32_t slot:rowVisits) {
      ++profile_.producer121.assemblyRecords;
      if(state.staged[slot].live) {
        auto &p121=profile_.producer121;const auto &r121=state.staged[slot];++p121.liveMembers;
        if(!r121.pose && r121.included && r121.surfaces121)++p121.staticMembers;
        if(r121.closed121)++p121.closedMembers;
        const auto &e121=r121.Parms();
        if(e121.xrayIndex==0)++p121.xray0;else if(e121.xrayIndex==1)++p121.xray1;else ++p121.xrayOther;
        if(e121.customSkin)++p121.skin;if(e121.customShader)++p121.shader;
        if(e121.customSkin && e121.customShader)++p121.skinAndShader;
      }
      auto &row=state.staged[slot];if(!row.live || !row.included)continue;
      if(row.pending122) {
#include "NativeLocalRecipe122.inl"
      }
      const auto &source=Impl::Recipe122(row,factory);const auto &templ=source.product;
      const bool sameIncarnationRecipe=state.rows[slot].live && state.rows[slot].handle==row.handle &&
          state.rows[slot].included && state.rows[slot].recipe==row.recipe && state.rows[slot].local122==row.local122;
      if(!templ || !(row.handle==membership.Identity(slot)))
        return fail(AdmissionCode::InvalidIdentity,"Current retained incarnation changed while staging");
      std::shared_ptr<const native_frontend::Products> product;
      const auto bytes=ProductBytes(*templ);
      if(!Add(owned,bytes))return fail(AdmissionCode::ByteOverflow,"Retained frame ownership overflows");
      accounting.productBytes+=bytes;
      if(row.pose) {
        const auto beforePose=owned;
        if(!Add(owned,PoseBytes(row.poseMatrices)))return fail(AdmissionCode::ByteOverflow,"Current pose graph payload overflows");
        accounting.poseBytes+=owned-beforePose;
      }
      for(uint32_t ordinal=0;ordinal<source.bindings.size();++ordinal)if(source.bindings[ordinal].dynamic) {
        const auto beforeValue=owned;
        if(!Add(owned,ValueBytes(source.bindings[ordinal].registerCount)))
          return fail(AdmissionCode::ByteOverflow,"Current value graph payload overflows");
        accounting.valueBytes+=owned-beforeValue;
      }
      if(!reseed && sameIncarnationRecipe && !row.pose && !row.sky && !row.transformChanged && !row.valueChanged)
        product=state.current->products[state.rows[slot].dense];
      else {
        auto instanceCharge=Charge::Reserve(state.budget,bytes,false,NativeRetainedReservationSite::InstanceProduct);
        const auto &bodySource=reseed?*reference->products[row.dense]:*templ;
        auto instanceBody=image_lease_audit::ReserveOwnedBody(image_lease_audit::OwnedTrackingActive()?owned_output::Product(bodySource):0);
        native_frontend::Products instance;
        auto freezeValues=[&](const float *values,uint64_t count) {
          auto valueCharge=Charge::Reserve(state.budget,ValueBytes(count),false,NativeRetainedReservationSite::CurrentValue);
          auto valueBody=image_lease_audit::ReserveOwnedBody(image_lease_audit::OwnedTrackingActive()?image_lease_audit::PlanVectorBytes<float>(count):0);
          auto value=std::vector<float>(values,values+count);
          auto result=native_frontend::MaterialRegisters::FromOwned(
              FreezeReserved(std::move(value),valueCharge,std::move(valueBody)));
          profile_.valueBytes+=count*sizeof(float);++profile_.valueAllocations;
          next->copies.materialBytes+=count*sizeof(float);++next->copies.materialPayloadAllocations;
          return result;
        };
        if(reseed && (source.dynamic || row.pose || row.sky)) {
          // Every cold owner retains its own one-time native result. Source
          // representatives supply structural owners only, never another
          // entity's parameters, time group or current UV/color values.
          instance=*reference->products[row.dense];instance.geometry={};instance.image={};
          instance.sourceRevision.reset();instance.geometryRevision=templ->geometryRevision;
          if(instance.surfaceMaterials.size()!=source.bindings.size() || instance.opaqueSurfaces.size()!=templ->opaqueSurfaces.size())
            return fail(AdmissionCode::InvalidIdentity,"Cold current owner differs from its complete structural source");
          for(uint32_t ordinal=0;ordinal<source.bindings.size();++ordinal) {
            if(templ->surfaceMaterials[ordinal].diagnosticOmitted)continue;
            const auto &captured=static_cast<const native_frontend::Products&>(instance).surfaceMaterials[ordinal];
            const auto &base=templ->surfaceMaterials[ordinal];
            if(captured.ordinal!=base.ordinal || !(captured.imageRevision==base.imageRevision))
              return fail(AdmissionCode::SourceRevisionUnready,"Cold current image binding changed within the source factory");
            auto registers=source.bindings[ordinal].dynamic?
                freezeValues(captured.material.registers.data(),captured.material.registers.size()):base.material.registers;
            instance.surfaceMaterials[ordinal].material.registers=std::move(registers);
            instance.surfaceMaterials[ordinal].material.declaration=base.material.declaration;
            instance.surfaceMaterials[ordinal].image=base.image;
          }
          for(uint32_t o=0;o<instance.opaqueSurfaces.size();++o) {
            auto &ordinary=instance.opaqueSurfaces[o];const auto &base=templ->opaqueSurfaces[o];
            if(ordinary.ordinal!=base.ordinal || !(ordinary.normalRevision==base.normalRevision) ||
               !(ordinary.specularRevision==base.specularRevision) || !(ordinary.coverageRevision==base.coverageRevision) ||
               !(ordinary.emissionRevision==base.emissionRevision))
              return fail(AdmissionCode::SourceRevisionUnready,"Cold current ordinary image roles changed within the source factory");
            ordinary.normal=base.normal;ordinary.specular=base.specular;ordinary.coverage=base.coverage;ordinary.emission=base.emission;
          }
        } else if(!reseed && !row.pending122 && (row.valueChanged || row.pose || row.sky)) {
          const auto &resolved=valueRows[row.value];
          const auto *draft = compactDraft(row.value);
          const auto offset = draft ? draft->valueOffset : uint64_t(resolved.surfaceBindings-valueSurfaces.get());
          const auto &before=sameIncarnationRecipe?*state.current->products[state.rows[slot].dense]:*templ;
          for(uint32_t ordinal=0;ordinal<source.bindings.size();++ordinal) {
            if(templ->surfaceMaterials[ordinal].diagnosticOmitted)continue;
            auto &owners=valueOwners[offset+ordinal];
            const auto count = draft ? draft->leaves[ordinal].registerCount : resolved.surfaceBindings[ordinal].registerCount;
            const auto *values = draft ? draft->leaves[ordinal].evaluatedRegisters : resolved.surfaceBindings[ordinal].evaluatedRegisters;
            const auto &old=before.surfaceMaterials[ordinal].material;
            owners.declaration=templ->surfaceMaterials[ordinal].material.declaration;
            if(!source.bindings[ordinal].dynamic)owners.registers=templ->surfaceMaterials[ordinal].material.registers;
            else if(old.registers.size()==count &&
                !std::memcmp(old.registers.data(),values,size_t(count)*sizeof(float)))owners.registers=old.registers;
            else owners.registers=freezeValues(values,count);
          }
          auto status=materialCapture->Copy(resolved,admission,instance,next->copies,templ.get(),valueOwners.get()+offset,source.bindings.size(),draft);
          if(status)return status;
        } else instance=(!reseed && source.dynamic && sameIncarnationRecipe)?*state.current->products[state.rows[slot].dense]:*templ;
        if(reseed && row.pose) {
          const auto &captured=reference->products[row.dense]->skinPose;
          if(!captured || !(captured->stamp==stamp) || !(captured->handle==row.handle))
            return fail(AdmissionCode::InvalidIdentity,"Cold current pose has no exact native owner receipt");
          const auto poseBytes=PoseBytes(captured->joints.size());auto poseCharge=Charge::Reserve(state.budget,poseBytes,false,NativeRetainedReservationSite::ColdPose);
          instance.skinPose=SealPose(captured,poseCharge);
          profile_.posePayloadBytes+=poseBytes;
        }
        for(auto &surface:instance.surfaceMaterials)if(surface.sky) {
          const auto *native=source.bindings[surface.ordinal].images[5];
          const auto index=size_t(std::find(skyInputs.begin(),skyInputs.end(),native)-skyInputs.begin());
          if(index>=privateCubes.size())return fail(AdmissionCode::InvalidIdentity,"Current sky stage lost its authorized cube binding");
          auto current=*surface.sky;current.image=privateCubes[index];const auto bytes=SkyStageBytes();
          auto charge=Charge::Reserve(state.budget,bytes,false,NativeRetainedReservationSite::ColdSkyStage);surface.sky=Freeze(std::move(current),charge);profile_.skyStagePayloadBytes+=bytes;
        }
        instance.instance.handle=row.handle;instance.instance.source=state.keys[row.source];
        Transform(row.Parms(),instance.instance);
        product=FreezeReserved(std::move(instance),instanceCharge,std::move(instanceBody));++profile_.instanceProducts;
        // A fresh instance derived from this exact sealed constant recipe keeps
        // only current value fields. Warm pointer reuse is never re-marked.
        if(!source.dynamic && !row.pose && !row.sky && templ->HasPrivateOwnedAreaOrigin(templ) &&
           product->nativeStaticArea && !product->completedEmptyStaticArea && !product->skinPose &&
           product->geometryRevision &&
           membership.Sources()->ModelReady(source.model) && membership.Sources()->ModelKey(source.model)==source.key &&
           NativeOwnedGeometryValidation::IsBound(source.model,source.key,product->GeometryData(),
               product->geometryRevision->retainedGeometry_))
          product->MarkPrivateOwnedAreaOrigin(product);
      }
      for(const auto &surface:product->opaqueSurfaces)if(surface.emission)++next->emissionMaterialCount;
      if(row.local122) {
        if(!Add(owned,row.local122->outputBytes122) ||
            !Add(accounting.factoryOutputBytes,row.local122->outputBytes122) ||
            !Add(accounting.factoryChargeBytes,row.local122->outputLease122->bytes))
          return fail(AdmissionCode::ByteOverflow,"Local recipe descendant payload overflows");
        // Metadata remains inside the one original factory allowance. Local
        // detail is not the original cold all-recipe interner detail.
        accounting.factoryDetailComplete=false;
      }
      row.pending122=false;
      next->snapshot.instances.push_back(product->instance);next->products.push_back(std::move(product));
      ++profile_.denseRecords;
    }
    next->ownedPayloadBytes=owned;
    accounting.candidateOwnedBytes=owned;accounting.graphComplete=true;
    accounting.stagedLogicalBytes=state.budget->LogicalBytes();
    accounting.stagedLiveVersions=state.budget->versions.load(std::memory_order_relaxed);
    if(owned>admission.ownedPayloadLimitBytes ||
       capacity.retainedOwnedPayloadBytes>admission.ownedPayloadLimitBytes-owned)
      return fail(AdmissionCode::CapacityExceeded,"Complete retained output graph exceeds the ordinary owned-root capacity",owned,admission.ownedPayloadLimitBytes);
    if(fault && fault->beforeCpuCommit) {
      fault->hit=true;return fail(AdmissionCode::AllocationExhausted,"Injected retained stage failure before atomic CPU commit");
    }
    // All required root allocations and validations have succeeded. Optional
    // snapshots use only this new factory's already charged metadata slack.
    // A refusal changes no admission result; final journal checks still follow.
    if(nextFactory) {
      struct ColdTiming {
        NativeStaticWitnessColdStats *stats=activeNativeGeometryWitnessDiagnostic?&activeNativeGeometryWitnessDiagnostic->cold:nullptr;
        std::chrono::steady_clock::time_point start=stats?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
        ~ColdTiming(){if(stats)stats->elapsedNs+=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());}
      } coldTiming;
      NativeRetainedDependencies::PrepareStaticGeometryWitnessStorage(*nextFactory->dependencies,limits.metadataBytes);
      for(const auto &source:nextFactory->sources)if(source.model && source.product && source.product->geometryRevision && source.product->geometryRevision->Source()==source.key &&
          source.product->instance.source==source.key)
        NativeRetainedDependencies::CertifyStaticGeometryWitness(*nextFactory->dependencies,source.model,source.key,source.product->GeometryData());
    }
    retainedPhase.Next(&NativeCaptureProfile::retainedFinalizeUs);
    bool usedBinaryOwnership112=false;
    for(const auto &source:factory->sources)usedBinaryOwnership112|=source.geometryOwnedUsedThisAttempt;
    if(usedBinaryOwnership112) {
      // Policy/dependency callbacks and native value producers have finished.
      // Nothing below this fence may invoke an unknown manager/declaration or
      // replay a producer. These scalars are staging checks, never authority.
      if(auto status=NativeRetainedDependencies::ValidateOwnedStagingTokens112(*factory->dependencies,world,membership,config)) {
        status.root=stamp;return status;
      }
    }
    // The serial lease forbids a writer between this final exact record check
    // and the no-throw CPU swap. Failures leave old CPU state and pending bits.
    if(journal->Status()!=NativeJournalStatus::Ready || journal->PendingCount()!=pendingCount ||
       !(membership.CurrentStamp(root)==stamp))
      return fail(AdmissionCode::StaleCurrentRoot,"Current journal/world changed during retained staging");
    for(uint32_t i=0;i<pendingCount;++i) {
      NativeChangeRecord now;
      if(!journal->ReadPending(i,now) || !(now.handle==state.records[i].handle) ||
         !(now.retired==state.records[i].retired) || now.live!=state.records[i].live ||
         now.journalIdentity!=state.records[i].journalIdentity ||
         now.eventSerial!=state.records[i].eventSerial || now.pendingVersions!=state.records[i].pendingVersions)
        return fail(AdmissionCode::StaleCurrentRoot,"Pending journal versions changed during retained staging");
    }
    for(uint32_t area=0;area<std::min(state.areaCount,state.slots);++area) {
      auto &row=state.staged[area];if(!row.live || !row.parameterRevision)continue;
      const auto *native=world.ReadCleanEntityDef(int(area));
      if(native!=row.definition || !(membership.Identity(area)==row.handle))
        return fail(AdmissionCode::StaleCurrentRoot,"Owned area incarnation changed during retained staging");
      if(!world.CleanAreaDirectoryOwned() || !native->CleanOwnedAreaInputs() ||
         native->CleanAreaInputRevision()!=row.parameterRevision) {
        if(activeNativeOwnedInstanceDiagnostic)++activeNativeOwnedInstanceDiagnostic->finalRawRechecks;
        if(!SameNativeParameters(row.Parms(),native->ReadCleanParms()))
          return fail(AdmissionCode::StaleCurrentRoot,"Owned area input changed during retained staging");
        row.parameterRevision=0; // Benign exposure admits, with legacy next frame.
      }
    }
    if(initiallySparse) {
      if(world.CleanEntityDirectoryRevision()!=directoryRevision)
        return fail(AdmissionCode::StaleCurrentRoot,"Native directory changed during sparse retained staging");
      if(!journal->SparseDirectoryAvailable(world)) {
        // A benign legacy directory exposure may still admit, but cannot grant
        // sparse completeness. Prove the entire current directory against the
        // staged snapshots; dereference only the exact same live definition.
        const uint32_t end=std::max(state.slots,uint32_t(world.CleanEntityDefCount()));
        for(uint32_t slot=0;slot<end;++slot) {
          const auto *native=world.ReadCleanEntityDef(int(slot));
          if(slot>=state.slots) {
            if(native)return fail(AdmissionCode::StaleCurrentRoot,"Native directory grew outside sparse retained staging");
            continue;
          }
          const auto &row=state.staged[slot];const auto identity=membership.Identity(slot);
          if(native!=row.definition || row.live!=bool(native) || (native && !(identity==row.handle)) ||
             (!native && identity.generation))
            return fail(AdmissionCode::StaleCurrentRoot,"Legacy native directory changed during retained staging");
          if(native && !SameNativeParameters(row.Parms(),native->ReadCleanParms()))
            return fail(AdmissionCode::StaleCurrentRoot,"Legacy native input changed during retained staging");
        }
      }
    }
    if(usedBinaryOwnership112) {
      const auto manager=ModelManagerMembershipSnapshot(renderModelManager);
      if(!manager.valid || manager.pending || manager.poisoned || manager.manager!=ownershipManager112.manager ||
          manager.revision!=ownershipManager112.revision)
        return fail(AdmissionCode::StaleCurrentRoot,"Native model membership changed during owned binary staging");
      for(const auto &source:factory->sources)if(source.geometryOwnedUsedThisAttempt) {
        // Lifecycle lookup precedes native dereference: callbacks may have
        // removed/destroyed/reloaded this very source since its earlier proof.
        if(!membership.Sources()->ModelReady(source.model) || !(membership.Sources()->ModelKey(source.model)==source.key) ||
            !source.product || !source.product->geometryRevision)
          return fail(AdmissionCode::StaleCurrentRoot,"Owned binary source lifetime or revision changed during staging");
        const auto &geometry=source.product->GeometryData();
        const auto &owner=source.product->geometryRevision->retainedGeometry_;
        // Reconciliation after a late escape would itself write external
        // diagnostic sinks after earlier sources were checked. Decline this
        // staging attempt instead; the next attempt takes its normal complete
        // reconciliation route, without replaying any current producer.
        if(!NativeOwnedGeometryValidation::IsBound(source.model,source.key,geometry,owner))
          return fail(AdmissionCode::StaleCurrentRoot,"Owned binary source authority changed during staging");
      }
    }
    std::shared_ptr<const Charge> witnessRefreshCharge123;
    NativeRetainedDependencies::WitnessRefresh123 witnessRefresh123;
    if(state.enabled121 && !nextFactory && !removalProjection.owner && bindingInputsChanged123) {
      const auto bytes=NativeRetainedDependencies::WitnessRefreshBytes123(*state.factory->dependencies);
      if(bytes) {
        if(selectionScratch>config.assets.captureScratchBytes || bytes>config.assets.captureScratchBytes-selectionScratch)
          return fail(AdmissionCode::CapacityExceeded,"Dependency witness delta exceeds existing scratch allowance",bytes,config.assets.captureScratchBytes);
        witnessRefreshCharge123=Charge::Reserve(state.budget,bytes,false,NativeRetainedReservationSite::SelectionScratch);
        if(!NativeRetainedDependencies::PrepareWitnessRefresh123(*state.factory->dependencies,selection,
            state.fast121?state.workSlots121.get():(sparse?state.activeSlots.get():nullptr),state.fast121?state.workCount121:(sparse?activeCount:0),witnessRefresh123))
          return fail(AdmissionCode::AllocationExhausted,"Dependency witness delta allocation unavailable");
      }
    }
    if(auditAttempt123) {
      profile_.producer121.audit=true;
      for(const uint32_t slot:rowVisits) {
        const auto &row=state.staged[slot];
        if(!row.closed121 || (state.pending[slot]>=0 && !row.transformOnly121))continue;
        const auto *native=world.ReadCleanEntityDef(int(slot));
        if(native!=row.definition || !(membership.Identity(slot)==row.handle) ||
            !SameNativeParameters(native->ReadCleanParms(),row.Parms()))
          return fail(AdmissionCode::InvalidIdentity,"Event-fed oracle found a missed entity writer");
        const auto &recipe=Impl::Recipe122(row,factory);
        uint64_t oracleVertices121=0,oracleIndices121=0;
        if(!RetainedGeometryBytesMatch(row.Parms().hModel,recipe.product->GeometryData(),oracleVertices121,oracleIndices121))
          return fail(AdmissionCode::SourceRevisionUnready,"Event-fed oracle found missed geometry writer");
        if(NativeSurfaceCount(row.Parms().hModel)!=int(row.surfaces121))
          return fail(AdmissionCode::SourceRevisionUnready,"Event-fed oracle found a missed source writer");
        for(uint32_t ordinal=0;ordinal<row.surfaces121;++ordinal) {
          const auto *effective=NativeEffectiveMaterial(native->ReadCleanParms(),NativeSurface(row.Parms().hModel,ordinal).Shader());
          const bool omitted=!row.included || (membership.FilteredStaticDiagnostic() &&
              StaticDiagnosticSurfaceExclude(*native,ordinal,config.corePreview,nullptr));
          if(effective!=recipe.bindings[ordinal].material || omitted!=bool(recipe.product->surfaceMaterials[ordinal].diagnosticOmitted))
            return fail(AdmissionCode::SourceRevisionUnready,"Event-fed oracle found a missed binding writer");
        }
      }
    }
    if(state.enabled121)for(const uint32_t slot:(state.fast121?RetainedRowVisits{state.workSlots121.get(),state.workCount121}:rowVisits)) {
      const auto &row=state.staged[slot];
      if(row.live && row.local122 && row.local122->facts122) {
        if(auto status=NativeRetainedDependencies::ValidateOwnedStagingTokens112(*row.local122->facts122,world,membership,config))return status;
      }
    }
    const bool cold121=bool(nextFactory);
    const auto writerManager120=membership.WriterPublicationsEnabled120()?ModelManagerMembershipSnapshot(renderModelManager):ModelManagerRevisionSnapshot{};
    const bool publishWriter120=membership.WriterPublicationsEnabled120() &&
        (cold121 || (writerManager120.valid &&
          (writerManager120.manager!=state.writerManager120 || writerManager120.revision!=state.writerManagerRevision120)));
    const bool trackOccurrences127=portalCandidate127 && state.enabled121;
    const bool rebuildOccurrences127=cold121 || !state.fast121;
    const bool recordEligibility127=r_cleanWarmPortalEligibility127.GetBool() || eligibilitySample;
    std::shared_ptr<const Charge> occurrenceScratch127,occurrenceEditCharge127;
    Impl::Certification127 certification127;
    NativeRetainedDependencies::CertifiedOccurrencePlan127 occurrencePlan127;
    if(trackOccurrences127) {
      auto &dependencies=*factory->dependencies;
      const auto visits=rebuildOccurrences127?state.slots:pendingCount;
      const auto slotAt=[&](uint32_t i){return rebuildOccurrences127?i:state.records[i].handle.slot;};
      // Account for the dependency draft that is still pinned through the final
      // writer fence. The logical budget also charges it, under a different cap.
      const uint64_t projectionBytes=removalProjectionCharge?removalProjectionCharge->bytes:0;
      const uint64_t refreshBytes=witnessRefreshCharge123?witnessRefreshCharge123->bytes:0;
      uint64_t scratchLimit=config.assets.captureScratchBytes;
      uint64_t scratchUsed=selectionScratch;
      const auto reserveScratch=[&](uint64_t bytes) {
        return Add(scratchUsed,bytes) && scratchUsed<=scratchLimit;
      };
      if(!reserveScratch(projectionBytes) || !reserveScratch(refreshBytes))
        return fail(AdmissionCode::CapacityExceeded,"Live dependency drafts exceed capture scratch",scratchUsed,scratchLimit);
      uint64_t certificationBytes=0;
      const auto sources=rebuildOccurrences127?factory->sources.size():state.inboxCount121;
      if(!Add(certificationBytes,sources*sizeof(Impl::SourceClosure121)) ||
          (rebuildOccurrences127 && !Add(certificationBytes,factory->recipes.size()*sizeof(eligibility::BindingEvidence))) ||
          (recordEligibility127 && !Add(certificationBytes,uint64_t(visits)*sizeof(Impl::RowClosure121))) ||
          !reserveScratch(certificationBytes))
        return fail(AdmissionCode::CapacityExceeded,"Certified owner draft exceeds capture scratch");
      if(certificationBytes)
        occurrenceScratch127=Charge::Reserve(state.budget,certificationBytes,false,NativeRetainedReservationSite::SelectionScratch);
      certification127.sources.reserve(sources);
      if(rebuildOccurrences127)certification127.bindings.reserve(factory->recipes.size());
      if(recordEligibility127)certification127.rows.reserve(visits);
      if(!state.StageCertification127(membership,*factory,rebuildOccurrences127,pendingCount,stamp.root,
          publishWriter120,recordEligibility127,certification127))
        return fail(AdmissionCode::InvalidIdentity,"Certified occurrence owner or recipe draft refused");

      uint64_t additions=0,removals=0,coldBound=0;
      for(uint32_t i=0;i<visits;++i) {
        const auto slot=slotAt(i);
        const auto &row=state.staged[slot];
        if(row.closed121 && !Add(additions,1+2*uint64_t(row.surfaces121)))
          return fail(AdmissionCode::ByteOverflow,"Certified occurrence insert extent overflows");
        if(cold121 && row.live && row.included && !row.pose && !row.sky && !row.local122 &&
            row.recipe<factory->recipes.size() && !Add(coldBound,1+2*uint64_t(row.surfaces121)))
          return fail(AdmissionCode::ByteOverflow,"Certified occurrence pool extent overflows");
        if(!rebuildOccurrences127) {
          const auto count=NativeRetainedDependencies::CertifiedOwnerOccurrenceCount127(dependencies,slot);
          if(bool(count)!=state.rows[slot].closed121)
            return fail(AdmissionCode::InvalidIdentity,"Certified occurrence owner extent disagrees with committed row");
          if(!Add(removals,count))
            return fail(AdmissionCode::ByteOverflow,"Certified occurrence removal extent overflows");
        }
      }
      const auto occurrenceMetadataLimit=limits.metadataBytes-(localMetadata122-factoryMetadata122);
      if(cold121 && !NativeRetainedDependencies::PrepareCertifiedOccurrences127(
          dependencies,state.slots,coldBound,occurrenceMetadataLimit))
        return fail(AdmissionCode::CapacityExceeded,"Certified occurrence pool exceeds the retained metadata allowance");
      // additions bounds scratch, not the number of new nodes. Check the committed
      // index here and enforce exact capacity as each insertion is staged.
      const auto previous=!cold121 && state.current?state.current->snapshot.stamp:RootStamp{};
      if(!NativeRetainedDependencies::CertifiedOccurrenceCapacity127(dependencies,0,removals,rebuildOccurrences127,previous))
        return fail(AdmissionCode::CapacityExceeded,"Certified occurrence pool cannot reserve this commit");
      uint64_t edits=additions;
      if(!Add(edits,removals))return fail(AdmissionCode::ByteOverflow,"Certified occurrence edit extent overflows");
      const auto bytes=NativeRetainedDependencies::CertifiedOccurrenceScratch127(edits,rebuildOccurrences127);
      if(bytes==UINT64_MAX || !reserveScratch(bytes))
        return fail(AdmissionCode::CapacityExceeded,"Certified occurrence edits exceed capture scratch",scratchUsed,scratchLimit);
      if(bytes)occurrenceEditCharge127=Charge::Reserve(state.budget,bytes,false,NativeRetainedReservationSite::SelectionScratch);
      NativeRetainedDependencies::BeginCertifiedOccurrencePlan127(dependencies,
          !cold121 && removalProjection.owner?&removalProjection:nullptr,rebuildOccurrences127,bytes,occurrencePlan127);
      if(removals)for(uint32_t i=0;i<pendingCount;++i) {
        const auto &old=state.rows[state.records[i].handle.slot];
        if(old.closed121 && !NativeRetainedDependencies::StageCertifiedRemoval127(occurrencePlan127,old.handle))
          return fail(AdmissionCode::InvalidIdentity,"Certified occurrence removal draft refused");
      }
      if(additions)for(uint32_t i=0;i<visits;++i) {
        const auto &row=state.staged[slotAt(i)];
        if(!row.closed121)continue;
        NativeRetainedSelectionOwner owner;
        if(!Impl::UsageOwner124(row,*factory,owner) || owner.surfaces!=row.surfaces121 ||
            !NativeRetainedDependencies::StageCertifiedInsertion127(occurrencePlan127,owner))
          return fail(AdmissionCode::InvalidIdentity,"Certified occurrence insertion draft refused");
      }
    }
    const bool reportRegisteredCensus=nextFactory && r_cleanRegisteredStaticCensus.GetBool();
    Impl::RegisteredCensusStage registeredCensusStage;
    if(reportRegisteredCensus && !NativeFactoryImageSelectorsEnabled())
      registeredCensusStage.Decline("selectors_disabled");
    if(nextFactory && state.enabled121 && config.corePreview && capacity.rootView &&
       !ownedRigid127 && !portalCandidate127 && NativeFactoryImageSelectorsEnabled() &&
       !activeNativeAllocationAudit && !image_lease_audit::Active() &&
       !image_lease_audit::OwnedTrackingActive() && !image_lease_audit::ProviderTrackingActive()) {
      // All required allocations have succeeded. The optional draft lives
      // through the ordinary final writer fence and is swapped with its factory.
      uint64_t used=selectionScratch;
      if(Add(used,valueScratch) && used<=config.assets.captureScratchBytes) {
        const auto available=config.assets.captureScratchBytes-used;
        if(reportRegisteredCensus && !r_cleanUseFactoryBindingRanges.GetBool()) {
          registeredCensusStage.available=fault?std::min(available,fault->registeredCensusScratchLimit):available;
          state.StageRegisteredCensus(*nextFactory,membership,allBindings,registeredCensusStage);
        } else {
          if(reportRegisteredCensus)registeredCensusStage.Decline("binding_ranges_enabled");
          state.StageFactoryImageSelectors(*nextFactory,membership,available);
        }
      } else if(reportRegisteredCensus)registeredCensusStage.Decline("existing_scratch");
      accounting.stagedLogicalBytes=state.budget->LogicalBytes();
    } else if(reportRegisteredCensus)registeredCensusStage.Decline("factory_route");
    profile_.producer121.registeredCensusPeak=registeredCensusStage.peakTotal;
    if(state.enabled121) {
      const auto inbox=membership.WriterInbox121();
      bool guardValid125=false;
      uint64_t guardSequence125=0,guardDecl125=0;
      // Assignments retain the original short-circuit comparisons, order and
      // number of atomic accessor calls. No acceptance/fallback change.
      if(!inbox || !(guardValid125=inbox->Valid()) ||
          (guardSequence125=inbox->Sequence())!=state.attemptSequence121 ||
          !state.attemptDecl121 || (guardDecl125=NativeDeclEpoch121::Ready())!=state.attemptDecl121) {
        auto &d=profile_.writerFence125;d.failed=true;d.inboxPresent=bool(inbox);
        d.guardValid=guardValid125;d.expectedSequence=state.attemptSequence121;d.guardSequence=guardSequence125;
        d.expectedDecl=state.attemptDecl121;d.guardDecl=guardDecl125;
        d.evaluatedMask=inbox?1:0;
        if(inbox && guardValid125)d.evaluatedMask|=2;
        if(inbox && guardValid125 && guardSequence125==state.attemptSequence121 && state.attemptDecl121)d.evaluatedMask|=4;
        d.reason=!inbox?NativeWriterFenceReason125::InboxMissing:
            !guardValid125?NativeWriterFenceReason125::InboxInvalid:
            guardSequence125!=state.attemptSequence121?
              (guardSequence125?NativeWriterFenceReason125::SequenceChanged:NativeWriterFenceReason125::SequenceUnavailable):
            !state.attemptDecl121?NativeWriterFenceReason125::AttemptDeclUnavailable:
              (guardDecl125?NativeWriterFenceReason125::DeclChanged:NativeWriterFenceReason125::DeclUnavailable);
        if (d.reason == NativeWriterFenceReason125::SequenceChanged)
          writerEndpoint.Refuse(guardSequence125);
        // Failure-only raw observations can race after the exact guard sample.
        // They identify neither a writer thread nor a causal entity.
        d.postDeclVersion=NativeDeclEpoch121::version.load(std::memory_order_acquire);
        d.postDeclWriters=NativeDeclEpoch121::writers.load(std::memory_order_acquire);
        if(inbox) {
          d.postValid=inbox->Valid();d.postRawSequence=inbox->sequence_.load(std::memory_order_acquire);
          d.postInboxWriters=inbox->writers_.load(std::memory_order_acquire);
          if(d.postValid && !d.postInboxWriters)
          for(const auto domain:{NativeWriterInboxDomain121::Entity,NativeWriterInboxDomain121::Source}) {
            const auto slot=inbox->Next(domain,0);NativeWriterInbox121::Event event;
            if(slot<inbox->Capacity(domain) && inbox->Peek(domain,slot,event)) {
              d.pendingFound=true;d.pendingDomain=uint32_t(domain);
              d.pendingVersion=event.version;d.pendingAcknowledged=event.acknowledged;break;
            }
          }
        }
        return fail(AdmissionCode::StaleCurrentRoot,"Writer publication changed during retained staging; keep pending work");
      }
      for(uint32_t i=0;i<state.inboxCount121;++i)if(!inbox->Matches(state.inboxEvents121[i]))
        return fail(AdmissionCode::StaleCurrentRoot,"Writer notification changed before CPU commit");
    }
    // All callback-capable staging and the writer/decl fence have completed.
    // Keep the same serial lease up to the existing no-callback commit.
    for(const auto *entry=escapedPose.head.get();entry;entry=entry->next.get()) {
      if(entry->handle.slot>=state.slots)
        return escapedPose.Failure(entry->handle,"Escaped MD5 slot vanished before commit");
      const auto &row=state.staged[entry->handle.slot];
      if(!row.live || !row.included || !row.pose || !(row.handle==entry->handle) ||
         row.definition!=entry->definition || !SameNativeParameters(row.Parms(),entry->header) ||
         row.dense>=next->products.size() || !next->products[row.dense] ||
         !next->products[row.dense]->skinPose ||
         !escapedPose.CurrentPose(*entry,*next->products[row.dense]->skinPose))
        return escapedPose.Failure(entry->handle,"Escaped MD5 parameters, palette or source changed before commit");
    }
    if(!nextFactory && removalProjection.owner) {
      // Applied dependencies are private serial metadata, never root/reader
      // backing. All checks/allocations/producers have completed. Membership
      // reuse only permutes; Stage99 alone may compact no-Product removals.
      // Every snapshot address/capacity and the full charge remain unchanged.
      if(!NativeRetainedDependencies::ProjectionMatches(*state.factory->dependencies,removalProjection))
        return fail(AdmissionCode::StaleCurrentRoot,"Current membership dependency projection changed during retained staging");
      profile_.prunedDependencySources=removalProjection.sources-removalProjection.keptSources;
      profile_.prunedDependencySkins=removalProjection.skins-removalProjection.keptSkins;
      profile_.prunedDependencyMaterials=removalProjection.materials-removalProjection.keptMaterials;
      profile_.prunedDependencyImages=removalProjection.images-removalProjection.keptImages;
      if(removalProjection.generational123)for(uint32_t i=0;i<removalProjection.obligationCount123;++i) {
        const auto slot=removalProjection.obligations123[i];
        if(slot>=state.slots)return fail(AdmissionCode::InvalidIdentity,"Local projection obligation exceeds captured domain");
        const auto &row=state.staged[slot];const auto &owner=selectionOwners[slot];
        const auto *localFacts=row.local122?row.local122->facts122.get():nullptr;
        if(fault && fault->rejectLocalContribution123){fault->hit=true;localFacts=nullptr;}
        if(!row.live || !row.local122 || !localFacts || !row.local122->product ||
            !(row.handle==owner.identity123_) || !(row.handle==membership.Identity(slot)) ||
            !NativeRetainedDependencies::ValidateLocalObligation123(*localFacts,owner,*row.local122->product))
          return fail(AdmissionCode::InvalidIdentity,"Generational dependency addition was not admitted before publication");
      }
      const bool committed=NativeRetainedDependencies::CommitOmittedRemovalProjection(*state.factory->dependencies,removalProjection);
      assert(committed);(void)committed;
      for(auto &source:state.factory->sources)if(!source.product)
        source.dependencyRetired=!NativeRetainedDependencies::HasSourceFact(*state.factory->dependencies,source.model,source.key);
      if(state.enabled121)for(const auto &source:state.factory->sources)
        if(source.geometryClosed121 && !source.dependencyRetired)
          NativeRetainedDependencies::SourceClosed121(*state.factory->dependencies,source.model,true);
      if(projectOmittedRemoval)++profile_.omittedDependencyProjections;
      if(projectMembership) {++profile_.membershipProjections;profile_.membershipReuses=profile_.membershipReuseCandidates;}
    }
    if(witnessRefresh123.owner) {
      if(!NativeRetainedDependencies::CommitWitnessRefresh123(*state.factory->dependencies,witnessRefresh123))
        return fail(AdmissionCode::StaleCurrentRoot,"Dependency witness delta no longer matches publication");
    }
    if(nextFactory) {
      nextFactory->publicationRoot127=stamp.root;
      state.factory.swap(nextFactory);
    }
    state.current=next;state.rows.swap(state.staged);state.journalIdentity=journal->Identity();++state.cpuVersion;
    // Only this successful retained CPU apply can acknowledge. GPU submission,
    // GPU skipping and public adapters never have write access to the journal.
    for(uint32_t i=0;i<pendingCount;++i)journal->AcknowledgeCpuApplied(state.records[i]);
    // Optional, allocation-free source publication only after every failure
    // boundary and successful CPU apply. The weak descriptor adds no ownership
    // beyond the existing charged geometry receipt. A rare manager generation
    // also re-enrolls only after the existing full reconciliation succeeds.
    if(publishWriter120) {
      for(const auto &source:state.factory->sources)
        if(source.product && source.product->geometryRevision)
          membership.Sources()->PublishWriterGeometry120(source.model,source.product->geometryRevision);
      state.writerManager120=writerManager120.manager;state.writerManagerRevision120=writerManager120.revision;
    }
    if(state.enabled121) {
      state.CommitLinks121(cold121 || !state.fast121,pendingCount);
      if(trackOccurrences127)
        state.ApplyCertification127(rebuildOccurrences127,pendingCount,recordEligibility127,certification127,eligibilitySample);
      else
        state.Certify121(membership,rebuildOccurrences127,pendingCount,portalCandidate127,ownedRigid127,
            recordEligibility127,eligibilitySample);
      // No allocation or native read here. The ledger is serial metadata, not
      // root ownership. Failed attempts never reach this successful apply.
      const bool rebuildUse124=cold121 || !state.fast121;
      auto &dependencies124=*state.factory->dependencies;
      bool validUse124=rebuildUse124?NativeRetainedDependencies::ResetClosedUse124(dependencies124):
          NativeRetainedDependencies::CurrentUseBytes124(dependencies124)!=0;
      if(rebuildUse124) {
        for(uint32_t slot=0;slot<state.slots && validUse124;++slot)if(state.rows[slot].closed121) {
          NativeRetainedSelectionOwner owner;++profile_.closedUseVisits124;
          validUse124=Impl::UsageOwner124(state.rows[slot],*state.factory,owner) &&
              NativeRetainedDependencies::AdjustClosedUse124(dependencies124,owner,false);
        }
      } else for(uint32_t i=0;i<state.workCount121 && validUse124;++i) {
        ++profile_.useCommitWorkVisits124;const auto slot=state.workSlots121[i];
        for(const bool old124:{true,false}) {
          const auto &row=old124?state.staged[slot]:state.rows[slot];if(!row.closed121)continue;
          NativeRetainedSelectionOwner owner;++profile_.closedUseVisits124;
          validUse124=Impl::UsageOwner124(row,*state.factory,owner) &&
              NativeRetainedDependencies::AdjustClosedUse124(dependencies124,owner,old124);
          if(!validUse124)break;
        }
      }
      NativeRetainedDependencies::FinishClosedUse124(dependencies124,validUse124);
      if(trackOccurrences127) {
        NativeRetainedDependencies::CommitCertifiedOccurrences127(dependencies124,occurrencePlan127,stamp);
      }
      profile_.closedUseReady124=NativeRetainedDependencies::ClosedUseRevision124(dependencies124)!=0;
      profile_.producer121.closedMembers=state.closedMembers121;
      for(uint32_t i=0;i<state.inboxCount121;++i) {
        if(state.inboxEvents121[i].domain==NativeWriterInboxDomain121::Entity)++profile_.producer121.entityEvents;
        else ++profile_.producer121.sourceEvents;
      }
      state.declEpoch121=NativeDeclEpoch121::Ready();state.managerEpoch121=writerManager120.revision;
      const auto inbox=membership.WriterInbox121();
      for(uint32_t i=0;i<state.inboxCount121;++i)inbox->Acknowledge(state.inboxEvents121[i]);
      // Queue acknowledgment belongs to this immutable CPU publication only;
      // GPU failure/receipt history still uses the existing transactional path.
    }
    // A removed row can still be live in the other buffer from the preceding
    // successful frame. Clear that tombstone only AFTER successful CPU apply;
    // failed attempts never change applied rows. Ack must not hide stale rows.
    for(uint32_t i=0;i<pendingCount;++i)if(!state.records[i].live) {
      const auto slot=state.records[i].handle.slot;
      state.staged[slot].StageAbsent(state.rows[slot].handle);
    }
    if(state.enabled121 && state.fast121 && activeRegistrationCoverage117) {
      // Legacy diagnostic observes only actual native walks, which deliberately
      // omit cached members now. Never present it as a complete member join.
      auto &coverage = *activeRegistrationCoverage117;
      if ((portalCandidate127 || ownedRigid127) && coverage.censusComplete && coverage.membersComplete &&
          coverage.joinComplete && coverage.auxComplete && !coverage.joinRefusals &&
          profile_.producer121.cachedRecipes < UINT32_MAX) {
        coverage.portalSelectiveCachedRows = uint32_t(profile_.producer121.cachedRecipes);
      }
      coverage.censusComplete = false;
      coverage.membersComplete = false;
      coverage.joinComplete = false;
    }
    profile_.reseeded=reseed;profile_.fullReseeds=reseed?1:0;out=std::move(next);
    escapedPose.ReportPublished();
    accounting.cpuApplied=true;
    if(reportRegisteredCensus)
      registeredCensusStage.Report(stamp.root,NativeFactoryImageSelectorsEnabled());
    if(traceImageLeases && matchedShotInputs)
      common->Printf("  retained_shot_inputs root=%llu game_ms=%d owners=%u first_slot=%u first_generation=%llu reseeded=%d\n",
          (unsigned long long)stamp.root,view.time[0],matchedShotInputs,firstShotInputOwner.slot,
          (unsigned long long)firstShotInputOwner.generation,int(reseed));
    if(traceImageLeases && reseed && independentImages)
      common->Printf("  frozen_image_leases root=%llu game_ms=%d shared_bytes=%llu new_bytes=%llu factory_bytes=%llu staged_bytes=%llu capture_us=%llu\n",
          (unsigned long long)stamp.root,view.time[0],(unsigned long long)imageLeaseSharedBytes,(unsigned long long)imageLeaseNewBytes,
          (unsigned long long)imageLeaseFactoryBytes,(unsigned long long)accounting.stagedLogicalBytes,
          (unsigned long long)std::chrono::duration_cast<std::chrono::microseconds>(
              std::chrono::steady_clock::now()-imageLeaseStart).count());
    if(airlockHeader.generation) {
      state.reportedAirlockHeader=true;
      common->Printf("Clean airlock header applied: root=%llu slot=%u generation=%llu reseeded=%d game_ms=%d clock_ms=%d\n",
          (unsigned long long)stamp.root,airlockHeader.slot,(unsigned long long)airlockHeader.generation,reseed,
          gameLocal.time,Sys_Milliseconds());
    }
    eligibleAttempt.Applied(portalCandidate127,state.fast121,profile_.producer121.closedMembers,
                            state.factory->publicationRoot127);
    return {};
  } catch(const WarmReferenceRefused &refused) {
    profile_.reservationFailure=refused.failure;
    return fail(AdmissionCode::AllocationExhausted,"Retained logical byte/version reservation is unavailable",LogicalBytes(),limits.logicalBytes);
  } catch(const ReservationRefused &refused) {
    profile_.reservationFailure=refused.failure;
    return fail(AdmissionCode::AllocationExhausted,"Retained logical byte/version reservation is unavailable",LogicalBytes(),limits.logicalBytes);
  } catch(const std::bad_alloc &) {
    profile_.allocationFailure=true;
    return fail(AdmissionCode::AllocationExhausted,"Retained allocation is unavailable; no logical reservation refusal reported",LogicalBytes(),limits.logicalBytes);
  }
}
}
