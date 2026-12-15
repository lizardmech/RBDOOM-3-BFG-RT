// SPDX-License-Identifier: GPL-3.0-or-later
// Included only by ConnectedStaticGpu.cpp: no private graph/command getter.
struct PrivateGpuTransaction::State {
  nvrhi::DeviceHandle device;
  nvrhi::CommandListHandle command;
  std::shared_ptr<const PrivatePreparedFrame> prepared;
  std::shared_ptr<PrivateGpuMetadataOwner> metadata;
  DisplayResult display;
  uint64_t serial=0;
  bool attempted=false,unknown=false,rejected=false,reset=false,complete=false,snapshotTaken=false,recordMetadataReady=false;
  // Nonallocating quarantine transfer owns the whole renderer dependency
  // graph, including older readers; global static destructors cannot drop it.
  std::shared_ptr<Pipeline> quarantinedCurrent,quarantinedPending;
  decltype(retired) quarantinedRetired;
  decltype(heldRoots) quarantinedRoots;
  GpuFrameHandle quarantinedRoot;
  std::shared_ptr<LightingFrame> quarantinedLighting;
  std::shared_ptr<SourceAppend> quarantinedSource;
};
PrivateGpuTransaction::State *PrivateGpuTransaction::quarantine_=nullptr;
namespace {
struct PrivateGpuCall {
  PrivateGpuCall() noexcept {privateTransactionCall=true;}
  ~PrivateGpuCall() {privateTransactionCall=false;}
};
void ClearPrivatePending() noexcept {
  if(pending)pending->timeline->Discard();
  pendingCommand=nullptr;pendingSource.reset();pendingRoot.reset();pendingLighting.reset();pending.reset();
  pendingComplete=false;pendingRecorded=false;
}
void ReleaseDrainedPrivateRenderer() noexcept {
  auto metadata=current?current->privateMetadata:pending?pending->privateMetadata:nullptr;
  ClearPrivatePending();decltype(heldRoots)().swap(heldRoots);decltype(retired)().swap(retired);
  current.reset();lastInfo={};pendingInfo={};
}
uint64_t PreflightPrivateRecordMetadata(const OwnedNativeRoot &root,const GpuFrameView &frame,uint32_t flights,
    uint64_t byteLimit,uint32_t entryLimit,uint64_t envelope,bool allocate=true) {
  Check(frame.preparedGpuInput && frame.preparedStatic,
        "Private recording requires its complete prepared upload plan");
  // Fixed diagnostic records include their current scalar/profile fields;
  // their separately allocated vector backing is charged by extent below.
  uint64_t bytes=envelope+sizeof(GpuFrameHandle)+sizeof(pendingInfo)+sizeof(lastInfo);
  auto charge=[&](uint64_t count,uint64_t width) {
    Check(count<=entryLimit,"Private record metadata per-container entry capacity exhausted");
    Check(bytes<=byteLimit && (!width || count<=(byteLimit-bytes)/width),
          "Private record metadata byte capacity exhausted before allocation");
    bytes+=count*width;
  };
  auto extent=[&](const auto &v,size_t add=0) {
    Check(add<=v.max_size()-v.size(),"Private record metadata size overflow");
    const uint64_t next=v.size()+add,old=v.capacity();
    Check(next<=old || old<=UINT64_MAX-next,"Private record metadata growth overflow");
    charge(next>old?old+next:old,sizeof(typename std::decay_t<decltype(v)>::value_type));
  };
  auto reservedExtent=[&](const auto &v,size_t next) {
    const uint64_t old=v.capacity();
    Check(next<=old || old<=UINT64_MAX-next,"Private global metadata growth overflow");
    charge(next>old?old+next:old,sizeof(typename std::decay_t<decltype(v)>::value_type));
  };
  const bool cold=!current || current->plan->world!=root.snapshot.stamp.world;
  const size_t textures=frame.preparedStatic->textures.size();
  Check(textures<=2048,"Private texture metadata exceeds fixed descriptor capacity");
  reservedExtent(heldRoots,flights);reservedExtent(retired,flights);
  reservedExtent(pendingInfo.greenAlphaTextureSlots,textures);
  extent(lastInfo.greenAlphaTextureSlots);
  auto existing=[&](const Pipeline &p,bool growing) {
    charge(3,sizeof(GpuFrameHandle));charge(1,sizeof(SceneTimeline));charge(p.timeline->FlightCapacity(),SceneTimeline::FlightEntryBytes());
    extent(p.uploadedBatches,growing?frame.preparedStatic->rigidBatches.size():0);
    extent(p.sourceUploads,growing?1:0);extent(p.shadingVersions,growing?1:0);
    extent(p.shadingAllocations,growing?3:0);extent(p.imageAllocations,growing?textures:0);
  };
  if(current)existing(*current,!cold);
  for(const auto &old:retired)if(old.second!=current)existing(*old.second,false);
  if(cold) {
    charge(3,sizeof(GpuFrameHandle));charge(1,sizeof(SceneTimeline));charge(flights,SceneTimeline::FlightEntryBytes());
    const uint64_t sources=frame.preparedGpuInput->sourceCapacity.sources;
    charge(sources,sizeof(decltype(Pipeline::uploadedBatches)::value_type));
    charge(flights,sizeof(decltype(Pipeline::sourceUploads)::value_type));
    charge(flights,sizeof(decltype(Pipeline::shadingVersions)::value_type));
    Check(sources<=UINT64_MAX/3,"Private source metadata overflow");
    charge(sources*3,sizeof(decltype(Pipeline::shadingAllocations)::value_type));
    charge(2048,sizeof(decltype(Pipeline::imageAllocations)::value_type));
  }
  // Each growth includes both old and replacement backing before allocation.
  // Summing all replacements conservatively covers the transient peak too.
  if(!allocate)return bytes;
  heldRoots.reserve(flights);retired.reserve(flights);
  pendingInfo.greenAlphaTextureSlots.reserve(textures);
  if(current && !cold) {
    auto &p=*current;
    p.uploadedBatches.reserve(p.uploadedBatches.size()+frame.preparedStatic->rigidBatches.size());
    p.sourceUploads.reserve(p.sourceUploads.size()+1);p.shadingVersions.reserve(p.shadingVersions.size()+1);
    p.shadingAllocations.reserve(p.shadingAllocations.size()+3);p.imageAllocations.reserve(p.imageAllocations.size()+textures);
  }
  return bytes;
}
// Logical commit-bookkeeping extent, separate from prepared ownership and
// GPU resources. Every growing container is checked before reserve. Existing
// current/retired container capacities count too; there is no per-frame leak.
void ReservePrivateSubmit(uint64_t byteLimit,uint32_t entryLimit,uint64_t envelope) {
  Check(pending && pendingRoot && pendingLighting && pendingRecorded,
        "Private submission has no complete pending ownership");
  Check(!pending->skin || pendingLighting->slot<pending->skin->slots.size(),
        "Private MD5 commit slot is invalid");
  uint64_t bytes=envelope+sizeof(GpuFrameHandle)+sizeof(pendingInfo)+sizeof(lastInfo);
  auto charge=[&](uint64_t n,uint64_t width) {
    Check(n<=entryLimit,"Private submit metadata per-container entry capacity exhausted");
    Check(width==0 || n<=(byteLimit-std::min(bytes,byteLimit))/width,
          "Private submit metadata byte capacity exhausted");
    bytes+=n*width;
  };
  auto extent=[&](const auto &v,size_t add=0) {
    Check(add<=v.max_size()-v.size(),"Private submit metadata size overflow");
    const uint64_t next=v.size()+add,old=v.capacity();
    Check(next<=old || old<=UINT64_MAX-next,"Private submit metadata growth overflow");
    charge(next>old?old+next:old,sizeof(typename std::decay_t<decltype(v)>::value_type));
  };
  extent(heldRoots,1);extent(retired);extent(pendingInfo.greenAlphaTextureSlots);extent(lastInfo.greenAlphaTextureSlots);
  auto pipeline=[&](const Pipeline &p,bool appending) {
    charge(3,sizeof(GpuFrameHandle));charge(1,sizeof(SceneTimeline));charge(p.timeline->FlightCapacity(),SceneTimeline::FlightEntryBytes());
    const auto *a=appending?pendingSource.get():nullptr;
    extent(p.uploadedBatches,a?a->batches.size():0);
    extent(p.sourceUploads,a?1:0);
    extent(p.shadingVersions,a&&a->newShading?1:0);
    extent(p.shadingAllocations,a&&a->newShading?a->newBuffers.size():0);
    extent(p.imageAllocations,a&&a->newShading?a->newImages.size():0);
  };
  pipeline(*pending,true);
  for(const auto &old:retired)if(old.second!=pending)pipeline(*old.second,false);
  Check(bytes<=byteLimit,"Private submit metadata envelope exceeds capacity");
  heldRoots.reserve(heldRoots.size()+1);
  if(pendingSource) {
    auto &p=*pending;const auto &a=*pendingSource;
    Check(a.addedGpuBytes<=UINT64_MAX-p.knownGpuBytes,"Private GPU allocation charge overflow");
    p.uploadedBatches.reserve(p.uploadedBatches.size()+a.batches.size());
    p.sourceUploads.reserve(p.sourceUploads.size()+1);
    if(a.newShading) {
      p.shadingVersions.reserve(p.shadingVersions.size()+1);
      p.shadingAllocations.reserve(p.shadingAllocations.size()+a.newBuffers.size());
      p.imageAllocations.reserve(p.imageAllocations.size()+a.newImages.size());
    }
  }
}
} // namespace
PrivateGpuTransaction::PrivateGpuTransaction(uint64_t bytes,uint32_t entries) noexcept
    :metadataBytes_(bytes),metadataEntries_(entries) {}
PrivateGpuTransaction::~PrivateGpuTransaction() {
  if(!state_)return;
  if(Reset()) {
    // Only one private operation is admitted, so this slot cannot grow. An
    // unsuccessful drain deliberately outlives the caller and blocks rendering.
    state_->quarantinedCurrent=current;state_->quarantinedPending=pending;
    state_->quarantinedRetired=std::move(retired);state_->quarantinedRoots=std::move(heldRoots);
    state_->quarantinedRoot=pendingRoot;state_->quarantinedLighting=pendingLighting;state_->quarantinedSource=pendingSource;
    quarantine_=state_.release();privateTransactionActive=true;
  }
}
AdmissionError PrivateGpuTransaction::Record(std::shared_ptr<const PrivatePreparedFrame> frame,
    nvrhi::IDevice *device,uint32_t width,uint32_t height,const std::string &shaders,
    uint64_t gpuBytes,uint32_t flights,uint32_t lights,uint32_t versions,Fault fault) {
  const auto *root=frame?frame->nativeRoot_.get():nullptr;
  if(privateBackendTerminal || quarantine_ || privateTransactionActive || state_ || !frame || !root || !device)
    return Error(root,"Private GPU transaction is unavailable or already occupied");
  if(current && !current->privateMetadata)
    return Error(root,"Private GPU experiment requires an explicitly reset public renderer");
  if(fault==Fault::BeforeRecord)return Error(root,"Injected private failure before recording");
  if(!frame->preparedStatic_ || !frame->plan_ || !frame->lights_ || !frame->camera_.valid ||
      root->preparedStatic || root->preparedGpuInput || root->preparedLights ||
      root->emission.Enabled() || root->sky.Enabled() || frame->plan_->skinCapacity.Enabled())
    return Error(root,"Private GPU frame requires the complete strict immutable preparation overlay");
  const auto owner=GpuFrameHandle::Private(frame);const auto view=owner.Read();
  if(metadataBytes_<sizeof(State)+sizeof(PrivateGpuMetadataOwner) || !metadataEntries_)
    return Error(root,"Private GPU envelope requires explicit metadata capacity before allocation");
  // Under the existing serial GPU owner, the pure prospective calculation
  // cannot race a capacity change. Reject insufficient scope before allocating
  // even the envelope/reservation; repeat with allocation only after charging.
  try {PreflightPrivateRecordMetadata(*root,view,flights,metadataBytes_,metadataEntries_,
      sizeof(State)+sizeof(PrivateGpuMetadataOwner),false);}
  catch(...) {return Error(root,"Private GPU metadata preflight rejected before command creation");}
  try {
    std::shared_ptr<PrivateGpuMetadataOwner> metadata=current?current->privateMetadata:nullptr;
    if(metadata) {
      Check(metadata->ledger==frame->ledger_ && metadata->bytes==metadataBytes_ && metadata->entries==metadataEntries_,
          "Private GPU metadata ledger/capacity changed without an explicit reset");
    } else {
      PrivateOwnerLedger::Reservation reservation;
      Check(frame->ledger_ && frame->ledger_->Reserve(metadataBytes_,0,reservation),
          "Private GPU metadata reservation exceeds the live ownership budget");
      metadata=std::make_shared<PrivateGpuMetadataOwner>();
      metadata->ledger=frame->ledger_;metadata->reservation=std::move(reservation);
      metadata->bytes=metadataBytes_;metadata->entries=metadataEntries_;
    }
    state_=std::make_unique<State>();state_->device=device;state_->prepared=frame;
    state_->metadata=std::move(metadata);
    privateTransactionActive=true;
    PreflightPrivateRecordMetadata(*root,view,flights,metadataBytes_,metadataEntries_,
        sizeof(State)+sizeof(PrivateGpuMetadataOwner));
    state_->recordMetadataReady=true;
    // The alias owns the opaque wrapper, not merely its public-shaped payload.
    // Timeline, held roots and history therefore retain the wrapper/ledger.
    state_->command=device->createCommandList();
    Check(bool(state_->command),"Private GPU command-list allocation failed");
    state_->command->open();
    {
      PrivateGpuCall call;
      state_->display=RecordGpuFrame(owner,device,state_->command,width,height,
          shaders,gpuBytes,flights,lights,true,versions);
    }
    if(current)current->privateMetadata=state_->metadata;
    if(state_->display.error)throw state_->display.error;
    if(fault==Fault::PartialRecord)throw Error(root,"Injected private failure after recording commands");
    return {};
  } catch(const AdmissionError &e) {
    if(state_) {
      state_->reset=true;
      if(current) {current->requiresReset=true;current->privateMetadata=state_->metadata;}
      if(state_->command && state_->command->abandon()) {
        state_->command=nullptr;state_->display={};ClearPrivatePending();
      }
    }
    return e;
  } catch(...) {
    if(state_) {
      state_->reset=true;
      if(current) {current->requiresReset=true;current->privateMetadata=state_->metadata;}
      try {if(state_->command && state_->command->abandon()) {
        state_->command=nullptr;state_->display={};ClearPrivatePending();
      }} catch(...) {}
    }
    return Error(root,state_ && !state_->recordMetadataReady?
        "Private GPU metadata preflight rejected before command creation":
        "Private GPU recording failed; explicit verified reset required");
  }
}
AdmissionError PrivateGpuTransaction::Execute(Fault fault) {
  if(!state_ || state_->attempted || state_->reset || !state_->command || !pendingComplete)
    return Error(state_&&state_->prepared?state_->prepared->nativeRoot_.get():nullptr,
        "Private GPU transaction is not ready for execution");
  auto &s=*state_;
  try {
    if(fault==Fault::BeforeExecute)throw Error(s.prepared->nativeRoot_.get(),"Injected private failure before execute");
    ReservePrivateSubmit(metadataBytes_,metadataEntries_,sizeof(State)+sizeof(PrivateGpuMetadataOwner));
    s.command->close();
    // No retry/abandon may follow this boundary, even if execute throws before
    // returning a serial. The backend also marks its own attempted boundary.
    s.attempted=true;
    s.serial=s.device->executeCommandList(s.command);
    if(!s.serial) {s.unknown=true;s.reset=true;return Error(s.prepared->nativeRoot_.get(),"Private execute returned no trustworthy serial");}
    if(fault==Fault::AfterExecute) {
      s.rejected=true;s.reset=true;pendingComplete=false;pending->timeline->Reject();
      return Error(s.prepared->nativeRoot_.get(),"Injected post-submit rejection retains actual GPU readers");
    }
    return {};
  } catch(const AdmissionError &e) {
    s.reset=true;
    if(!s.attempted && s.command->abandon()) {s.command=nullptr;s.display={};ClearPrivatePending();}
    if(current)current->requiresReset=true;
    return e;
  } catch(...) {
    s.reset=true;
    if(s.attempted)s.unknown=true;
    else try {if(s.command->abandon()) {s.command=nullptr;s.display={};ClearPrivatePending();}}catch(...){}
    if(current)current->requiresReset=true;
    return Error(s.prepared->nativeRoot_.get(),"Private execution failed; owners retained until verified drain");
  }
}
AdmissionError PrivateGpuTransaction::Complete(bool wait,Fault fault) {
  if(!state_ || !state_->attempted || state_->unknown || !state_->serial)
    return Error(state_&&state_->prepared?state_->prepared->nativeRoot_.get():nullptr,
        "Private completion has no known execution serial");
  auto &s=*state_;
  if(s.complete)return {};
  try {
    if(fault==Fault::FailedDrain || (wait && !s.device->waitForIdle()))
      return Error(s.prepared->nativeRoot_.get(),"Private drain did not prove completion; all owners remain retained");
    auto *backend=static_cast<nvrhi::vulkan::IDevice*>(s.device->getNativeObject(nvrhi::ObjectTypes::Nvrhi_VK_Device).pointer);
    // The ordinary device can be the validation wrapper; Pipeline::context
    // already resolves its Vulkan backend without bypassing command validation.
    if(!backend && pending)backend=pending->context.backend.Get();
    Check(backend!=nullptr,"Private completion requires the actual Vulkan queue");
    if(backend->queueGetCompletedInstance(nvrhi::CommandQueue::Graphics)<s.serial)
      return Error(s.prepared->nativeRoot_.get(),"Private GPU work is not complete; no history promotion");
    AdmissionError result;
    {PrivateGpuCall call;result=SubmitGpu(s.serial);}
    if(result && !s.rejected) {s.reset=true;return result;}
    s.complete=true;s.command=nullptr;s.display={};
    if(s.rejected)return result;
    // Current/history and all descendants keep the aliased private owner.
    state_.reset();privateTransactionActive=false;
    return {};
  } catch(...) {
    s.unknown=true;s.reset=true;
    return Error(s.prepared->nativeRoot_.get(),"Private completion failed; actual readers remain retained");
  }
}
AdmissionError PrivateGpuTransaction::Reset(Fault fault) {
  if(!state_) {
    if(privateTransactionActive || !current || !current->privateMetadata)return {};
    try {
      if(fault==Fault::FailedDrain || !current->context.device->waitForIdle())
        return Error(current->committedRoot.get(),"Private reset requires a verified successful device drain");
      auto device=current->context.device;ReleaseDrainedPrivateRenderer();device->runGarbageCollection();return {};
    } catch(...) {return Error(nullptr,"Private reset failed; completed pipeline remains retained");}
  }
  auto &s=*state_;const auto *root=s.prepared?s.prepared->nativeRoot_.get():nullptr;
  try {
    if(fault==Fault::FailedDrain || !s.device || !s.device->waitForIdle())
      return Error(root,"Private reset requires a verified successful device drain");
    if(s.command) {
      const bool released=s.command->abandonAfterIdle();
      if(!released)return Error(root,"Private terminal command cleanup is not proven");
      s.command=nullptr;
    }
    // A genuinely throwing execute may have left backend queue bookkeeping
    // partial. Successful idle permits releasing resources, not queue reuse.
    if(s.unknown)privateBackendTerminal=true;
    ReleaseDrainedPrivateRenderer();s.device->runGarbageCollection();
    state_.reset();privateTransactionActive=false;
    return {};
  } catch(...) {return Error(root,"Private reset failed; operation remains pinned");}
}
AdmissionError PrivateGpuTransaction::DrainQuarantine() {
  if(!quarantine_)return {};
  PrivateGpuTransaction recovery(UINT64_MAX,UINT32_MAX);
  recovery.state_.reset(quarantine_);quarantine_=nullptr;
  auto error=recovery.Reset();
  if(error)quarantine_=recovery.state_.release();
  return error;
}
uint64_t PrivateGpuTransaction::RequiredMetadataBytes(const std::shared_ptr<const PrivatePreparedFrame> &frame,
    uint32_t flights,uint32_t entries) noexcept {
  if(!frame || !frame->nativeRoot_ || !flights || !entries || privateTransactionActive ||
      (current && !current->privateMetadata))return 0;
  try {const auto owner=GpuFrameHandle::Private(frame);return PreflightPrivateRecordMetadata(*frame->nativeRoot_,owner.Read(),flights,UINT64_MAX,entries,
      sizeof(State)+sizeof(PrivateGpuMetadataOwner),false);}catch(...) {return 0;}
}
nvrhi::BufferHandle PrivateGpuTransaction::SnapshotSceneInstances(uint64_t maxBytes) {
  if(!state_ || state_->attempted || state_->reset || state_->snapshotTaken || !state_->display.sceneInstances)return {};
  const uint64_t bytes=uint64_t(state_->display.sceneInstanceCount)*sizeof(gpu::SceneInstance);
  if(!bytes || bytes>maxBytes)return {};
  state_->snapshotTaken=true; // One bounded caller-owned diagnostic snapshot.
  nvrhi::BufferDesc desc;desc.byteSize=bytes;desc.cpuAccess=nvrhi::CpuAccessMode::Read;
  desc.initialState=nvrhi::ResourceStates::CopyDest;desc.keepInitialState=true;
  auto result=state_->device->createBuffer(desc);
  if(result)state_->command->copyBuffer(result,0,state_->display.sceneInstances,0,bytes);
  return result;
}
uint64_t PrivateGpuTransaction::Serial() const noexcept {return state_?state_->serial:0;}
bool PrivateGpuTransaction::Uncertain() const noexcept {return state_ && state_->attempted && !state_->complete;}
bool PrivateGpuTransaction::NeedsReset() const noexcept {return state_ && state_->reset;}
