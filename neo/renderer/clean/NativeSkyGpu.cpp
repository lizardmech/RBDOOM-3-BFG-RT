// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "NativeSkyGpu.h"
#include "NativeAdmission.h"
#include "../Image.h"
#include "NativeGameFrontend.h"
#include <nvrhi/vulkan.h>
#include <chrono>
#include <limits>
#include <map>
namespace renderer_clean {
bool NativeSkyUploadTrackingEnabled() {
  return NativeSkyEnabled() || CompiledVisibleSkyEnabled();
}
bool NativeSkyLogicalFaceBytes(nvrhi::Format format,uint32_t width,uint32_t height,uint64_t &out) noexcept {
  uint64_t x=width,y=height,unit=0;
  switch(format) {
  case nvrhi::Format::RGBA8_UNORM: case nvrhi::Format::BGRA8_UNORM: unit=4;break;
  case nvrhi::Format::B5G6R5_UNORM: unit=2;break;
  case nvrhi::Format::BC1_UNORM: x=(x+3)/4;y=(y+3)/4;unit=8;break;
  case nvrhi::Format::BC3_UNORM: x=(x+3)/4;y=(y+3)/4;unit=16;break;
  default:return false;
  }
  const auto max=std::numeric_limits<uint64_t>::max();
  if(!x || !y || x>max/y || x*y>max/unit)return false;
  out=x*y*unit;return true;
}
namespace {
// This is native command metadata, not a GPU budget or image cache. Existing
// command owners submit whole batches; an abandoned batch cannot grow forever.
constexpr size_t MaxPendingNativeSkyCommands=32;
std::map<nvrhi::ICommandList *,std::shared_ptr<NativeSkyWriteReceipt>> pendingWrites;
uint64_t NativeQueueOwner(nvrhi::IDevice *device) {
  // Exact NVRHI Vulkan device/graphics-queue owner, not merely VkDevice.
  // Two wrappers around different queues of one VkDevice cannot exchange
  // serials or establish upload/copy ordering by matching VkDevice alone.
  return device?reinterpret_cast<uint64_t>(device->getNativeObject(nvrhi::ObjectTypes::Nvrhi_VK_Device).pointer):0;
}
}
std::shared_ptr<const NativeSkyWriteReceipt> NativeSkyRecorded(nvrhi::ICommandList *cmd) {
  if(!NativeSkyUploadTrackingEnabled() || cvarSystem->GetCVarInteger("com_smp")!=0 || !cmd || cmd->getDesc().queueType!=nvrhi::CommandQueue::Graphics)return {};
  const auto owner=NativeQueueOwner(cmd->getDevice());if(!owner)return {};
  try {
    auto found=pendingWrites.find(cmd);if(found!=pendingWrites.end())return found->second;
    if(pendingWrites.size()>=MaxPendingNativeSkyCommands)return {};
    auto receipt=std::make_shared<NativeSkyWriteReceipt>();receipt->recording=cmd;
    receipt->nativeDevice=owner;
    pendingWrites.emplace(cmd,receipt);return receipt;
  }catch(const std::bad_alloc &){return {};}
}
void NativeSkySubmitted(nvrhi::ICommandList *cmd,uint64_t serial) {
  auto found=pendingWrites.find(cmd);if(found==pendingWrites.end())return;
  if(serial && cmd && NativeQueueOwner(cmd->getDevice())==found->second->nativeDevice)found->second->serial=serial;
  found->second->recording=nullptr;pendingWrites.erase(found);
}
uint64_t NativeSkyExecute(nvrhi::IDevice *device,nvrhi::ICommandList *cmd) {
  const auto serial=device->executeCommandList(cmd);
  if(!NativeSkyUploadTrackingEnabled())return serial; // Default/DX12 paths do not query Vulkan metadata.
  NativeSkySubmitted(cmd,NativeQueueOwner(device)==NativeQueueOwner(cmd->getDevice())?serial:0);return serial;
}
uint64_t NativeSkyExecuteBatch(nvrhi::IDevice *device,nvrhi::ICommandList *const *commands,uint32_t count) {
  const auto serial=device->executeCommandLists(commands,size_t(count),nvrhi::CommandQueue::Graphics);
  if(!NativeSkyUploadTrackingEnabled())return serial; // Preserve the ordinary no-metadata path.
  const auto owner=NativeQueueOwner(device);
  for(uint32_t i=0;i<count;++i) {
    auto *cmd=commands[i];
    NativeSkySubmitted(cmd,cmd && owner==NativeQueueOwner(cmd->getDevice())?serial:0);
  }
  return serial;
}
void NativeSkyDiscardUploads() {
  for(auto &p:pendingWrites)p.second->recording=nullptr;
  pendingWrites.clear();
}
struct NativeSkyPool::State {
  nvrhi::DeviceHandle device;
  nvrhi::vulkan::IDevice *backend=nullptr;
  uint64_t nativeDevice=0,bytes=0;
  uint32_t sourceLimit=0,versionLimit=0;
  uint64_t byteLimit=0;
  struct Allocation {nvrhi::TextureHandle texture;uint64_t bytes;};
  struct Read {nvrhi::TextureHandle texture;uint64_t bytes,lastReader;};
  std::vector<Allocation> allocations;
  std::vector<Read> sourceReads;
  std::vector<std::weak_ptr<const NativeSkyImage>> cache;
  NativeSkySnapshotProfile profile;
};
NativeSkyPool::NativeSkyPool():state_(std::make_unique<State>()){}
NativeSkyPool::~NativeSkyPool() {
  // Explicit owner teardown only, including preparation that never reached a
  // scene submission. Routine Snapshot/Poll never waits.
  if(state_->device){state_->device->waitForIdle();state_->device->runGarbageCollection();}
}
uint64_t NativeSkyPool::LiveBytes()const{return state_->bytes;}
uint32_t NativeSkyPool::LiveVersions()const{return uint32_t(state_->allocations.size());}
NativeSkySnapshotProfile NativeSkyPool::SnapshotProfile()const noexcept{return state_->profile;}
void NativeSkyPool::ResetSnapshotProfile() noexcept {state_->profile={};}
void NativeSkyPool::Poll() {
  auto &s=*state_;if(!s.backend)return;
  const auto completed=s.backend->queueGetCompletedInstance(nvrhi::CommandQueue::Graphics);
  s.sourceReads.erase(std::remove_if(s.sourceReads.begin(),s.sourceReads.end(),[&](const auto &r){
    if(r.lastReader>completed)return false;s.bytes-=r.bytes;return true;
  }),s.sourceReads.end());
  s.allocations.erase(std::remove_if(s.allocations.begin(),s.allocations.end(),[&](const auto &a){
    const auto refs=a.texture->AddRef();a.texture->Release();
    if(refs!=2)return false;s.bytes-=a.bytes;return true;
  }),s.allocations.end());
  s.cache.erase(std::remove_if(s.cache.begin(),s.cache.end(),[](const auto &p){return p.expired();}),s.cache.end());
}
AdmissionError NativeSkyPool::Snapshot(nvrhi::IDevice *device,const std::vector<const idImage *> &inputs,
    const SkySettings &limits,RootStamp root,std::vector<std::shared_ptr<const NativeSkyImage>> &out) {
  struct ProfileScope {
    NativeSkySnapshotProfile *p;
    std::chrono::steady_clock::time_point start;
    bool finished=false,success=false,executePending=false;
    explicit ProfileScope(NativeSkySnapshotProfile *value) noexcept:p(value) {
      if(p){++p->attempts;start=std::chrono::steady_clock::now();}
    }
    ~ProfileScope() noexcept {
      if(!p)return;
      if(!finished)++p->unknownOutcomes;else if(success)++p->succeeded;else ++p->failed;
      if(executePending)++p->executeUncertain;
      p->elapsedUs+=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count());
    }
    void AddBytes(uint64_t &total,bool valid,uint64_t bytes) noexcept {
      if(!valid || bytes>std::numeric_limits<uint64_t>::max()-total){++p->logicalBytesUnknown;return;}
      total+=bytes;
    }
  } sample(cvarSystem->GetCVarBool("r_cleanCaptureProfile")?&state_->profile:nullptr);
  out.clear();auto fail=[&](AdmissionCode c,const char *why,uint64_t n=0,uint64_t cap=0){sample.finished=true;return AdmissionError{c,root,{},n,cap,why,
      "Supply completed same-queue native LDR cubes and explicit sky source/version/byte capacity; no stale or disk fallback"};};
  if(!NativeFrontendHasSerialOwner() || !NativeSkyUploadTrackingEnabled())return fail(AdmissionCode::InvalidRoot,"Sky snapshot requires the joined native capture owner");
  if(!limits.Valid())return fail(AdmissionCode::CapacityUnconfigured,"Sky snapshot capacities/controls are invalid");
  if(!device || device->getGraphicsAPI()!=nvrhi::GraphicsAPI::VULKAN)return fail(AdmissionCode::UnsupportedImage,"Sky snapshot requires the existing Vulkan graphics queue");
  if(inputs.size()>limits.sources)return fail(AdmissionCode::CapacityExceeded,"Current native sky source capacity exceeded",inputs.size(),limits.sources);
  auto &s=*state_;const uint64_t native=NativeQueueOwner(device);
  if(s.device && (s.nativeDevice!=native || s.sourceLimit!=limits.sources || s.versionLimit!=limits.versions || s.byteLimit!=limits.gpuBytes))
    return fail(AdmissionCode::SourceRevisionUnready,"Sky pool device/capacity changed; explicit reset required");
  try {
    if(!s.device) {
      s.device=device;s.nativeDevice=native;s.sourceLimit=limits.sources;s.versionLimit=limits.versions;s.byteLimit=limits.gpuBytes;
      s.backend=static_cast<nvrhi::vulkan::IDevice*>(device->getNativeObject(nvrhi::ObjectTypes::Nvrhi_VK_Device).pointer);
      if(!s.backend)return fail(AdmissionCode::UnsupportedImage,"Native Vulkan queue receipt unavailable");
      s.allocations.reserve(limits.versions);s.sourceReads.reserve(limits.versions);s.cache.reserve(limits.versions);
    }
    Poll();
    std::vector<std::shared_ptr<const NativeSkyImage>> next(inputs.size());
    std::vector<NativeSkyGpuBinding> bindings;bindings.reserve(inputs.size());
    uint32_t needed=0;
    for(size_t i=0;i<inputs.size();++i) {
      const auto *image=inputs[i];if(!image || !image->IsLoaded() || image->IsDefaulted())return fail(AdmissionCode::SourceRevisionUnready,"Required native sky cube is not loaded");
      if(std::find(inputs.begin(),inputs.begin()+i,image)!=inputs.begin()+i)return fail(AdmissionCode::InvalidIdentity,"Duplicate native sky source membership");
      const auto binding=image->GetCleanSkyGpuBinding();
      if(!binding.ownedAllocation || !binding.identity || !binding.revision || !binding.texture || !binding.write || !binding.write->serial || binding.write->nativeDevice!=native)
        return fail(AdmissionCode::SourceRevisionUnready,"Native sky upload is unsubmitted, untracked or externally allocated");
      const auto &d=binding.texture->getDesc();
      const auto format=d.format;
      if(d.dimension!=nvrhi::TextureDimension::TextureCube || d.arraySize!=6 || !d.width || d.width!=d.height || d.sampleCount!=1 ||
         (format!=nvrhi::Format::RGBA8_UNORM && format!=nvrhi::Format::BGRA8_UNORM && format!=nvrhi::Format::B5G6R5_UNORM && format!=nvrhi::Format::BC1_UNORM && format!=nvrhi::Format::BC3_UNORM))
        return fail(AdmissionCode::UnsupportedImage,"Native sky requires an unmodified supported six-face LDR cube");
      for(const auto &weak:s.cache)if(auto ready=weak.lock())if(ready->identity==binding.identity && ready->revision==binding.revision) {
        next[i]=std::move(ready);break;
      }
      if(!next[i]){++needed;if(sample.p)++sample.p->cacheMisses;}
      else if(sample.p)++sample.p->cacheHits;
      bindings.push_back(binding);
    }
    if(needed>limits.versions-s.allocations.size())return fail(AdmissionCode::CapacityExhausted,"Live/retired sky snapshot slots are full",s.allocations.size()+needed,limits.versions);
    if(!needed){out=std::move(next);sample.finished=sample.success=true;return {};}
    std::vector<std::shared_ptr<NativeSkyImage>> created(inputs.size());
    uint64_t added=0;
    for(size_t i=0;i<inputs.size();++i)if(!next[i]) {
      auto d=bindings[i].texture->getDesc();d.debugName="immutable native sky mip-zero six-face snapshot";d.mipLevels=1;
      d.initialState=nvrhi::ResourceStates::ShaderResource;d.keepInitialState=true;d.isRenderTarget=d.isUAV=false;
      auto gpu=std::make_shared<NativeSkyGpuImage>();gpu->texture=device->createTexture(d);
      if(!gpu->texture)return fail(AdmissionCode::AllocationExhausted,"Native sky snapshot allocation failed");
      const auto bytes=device->getTextureMemoryRequirements(gpu->texture).size;
      const auto existing=std::find_if(s.sourceReads.begin(),s.sourceReads.end(),[&](const auto &r){return r.texture==bindings[i].texture;});
      const uint64_t sourceBytes=existing==s.sourceReads.end()?device->getTextureMemoryRequirements(bindings[i].texture).size:0;
      if(bytes>limits.gpuBytes || sourceBytes>limits.gpuBytes-bytes || added>limits.gpuBytes-bytes-sourceBytes ||
         s.bytes>limits.gpuBytes-added-bytes-sourceBytes)
        return fail(AdmissionCode::GpuBudgetExceeded,"Sky snapshots plus pending native copy-source requirements exceed scope",s.bytes+added+bytes+sourceBytes,limits.gpuBytes);
      added+=bytes+sourceBytes;
      auto image=std::make_shared<NativeSkyImage>();image->identity=bindings[i].identity;image->revision=bindings[i].revision;
      image->nativeDevice=native;image->bytes=bytes;image->size=d.width;image->format=uint32_t(d.format);image->gpu=std::move(gpu);
      created[i]=std::move(image);next[i]=created[i];
    }
    // All native/capacity/allocation checks precede recording. One batch owns
    // every face copy and restores the known native sampling state.
    auto cmd=device->createCommandList();if(!cmd)return fail(AdmissionCode::AllocationExhausted,"Sky copy command allocation failed");
    if(sample.p)++sample.p->batches;
    cmd->open();
    for(size_t i=0;i<created.size();++i)if(created[i]) {
      cmd->beginTrackingTextureState(bindings[i].texture,nvrhi::AllSubresources,nvrhi::ResourceStates::ShaderResource);
      uint64_t faceBytes=0;bool known=true;
      if(sample.p){const auto &desc=bindings[i].texture->getDesc();known=NativeSkyLogicalFaceBytes(desc.format,desc.width,desc.height,faceBytes);}
      for(uint32_t face=0;face<6;++face){
        nvrhi::TextureSlice slice;slice.arraySlice=face;
        if(sample.p){++sample.p->faceAttempts;sample.AddBytes(sample.p->logicalBytesAttempted,known,faceBytes);}
        cmd->copyTexture(created[i]->gpu->texture,slice,bindings[i].texture,slice);
        if(sample.p){++sample.p->faceReturned;sample.AddBytes(sample.p->logicalBytesReturned,known,faceBytes);}
      }
      cmd->setTextureState(bindings[i].texture,nvrhi::AllSubresources,nvrhi::ResourceStates::ShaderResource);
    }
    cmd->close();
    if(sample.p){++sample.p->executeAttempts;sample.executePending=true;}
    const auto serial=device->executeCommandList(cmd);
    if(sample.p){sample.executePending=false;if(serial){++sample.p->executeReceipts;sample.p->lastSerial=serial;}else ++sample.p->executeNoReceipt;}
    if(!serial)return fail(AdmissionCode::InvalidRoot,"Sky copy has no actual submission receipt");
    for(size_t i=0;i<created.size();++i)if(created[i]) {
      created[i]->copySerial=serial;s.allocations.push_back({created[i]->gpu->texture,created[i]->bytes});s.cache.push_back(created[i]);
      auto existing=std::find_if(s.sourceReads.begin(),s.sourceReads.end(),[&](const auto &r){return r.texture==bindings[i].texture;});
      if(existing==s.sourceReads.end())s.sourceReads.push_back({bindings[i].texture,device->getTextureMemoryRequirements(bindings[i].texture).size,serial});
      else existing->lastReader=serial;
    }
    s.bytes+=added;out=std::move(next);sample.finished=sample.success=true;return {};
  }catch(const std::bad_alloc &){return fail(AdmissionCode::AllocationExhausted,"Native sky snapshot CPU metadata allocation failed");}
}
}
