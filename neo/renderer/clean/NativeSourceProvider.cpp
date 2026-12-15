// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop
#include "NativeSourceProvider.h"
#include "NativeCohortShadow.h"
#include "NativeImageLeaseAudit.h"
#include "ProviderAllocationAudit.h"
#include "NativeAllocationAudit.h"
#include "NativeGameFrontend.h"
#include "../../framework/FileSystem.h"
#include "../BinaryImage.h"
#include "../Model_gltf.h"
#include <algorithm>
#include <exception>
#include <functional>
#include <mutex>

namespace {
// Only protects subscription and writer endpoints. Never held across native
// I/O, callbacks, GPU work or a thread join.
std::mutex imageSelectorMutex;
uint64_t lastImageSelectorIdentity = 0;
constexpr uint32_t maxImageSelectorDependents = 4096;
}

idImage::CleanSelectorWrite::CleanSelectorWrite(idImage &owner)
    : image(owner),exceptions(std::uncaught_exceptions()) {
  const std::lock_guard lock(imageSelectorMutex);
  outer = image.cleanSelectorWriters++ == 0;
  if (!outer)
    return;
  if (image.cleanSelectorRevision)
    image.cleanSelectorRevision = image.cleanSelectorRevision == UINT64_MAX ? 0 : image.cleanSelectorRevision + 1;
  while (auto *dependency = image.cleanSelectorDependents) {
    if(dependency->withdraw_)dependency->withdraw_(dependency->withdrawContext_);
    dependency->signal_.Notify(false,renderer_clean::WriterCall121::ImageInvalidated);
    dependency->Unlink();
  }
}

idImage::CleanSelectorWrite::~CleanSelectorWrite() {
  const std::lock_guard lock(imageSelectorMutex);
  --image.cleanSelectorWriters;
  if (outer != (image.cleanSelectorWriters == 0)) {
    image.cleanSelectorRevision = 0; // Unexpected overlapping writers.
    return;
  }
  if (!outer)
    return; // Only the outer writer can make the complete facts available.
  if (std::uncaught_exceptions() != exceptions && result != Result::Destroyed) {
    image.cleanSelectorAwaitingLoad = true;
    return;
  }
  switch (result) {
    case Result::Preserve: break;
    case Result::AwaitLoad: image.cleanSelectorAwaitingLoad = true; break;
    case Result::Loaded: image.cleanSelectorAwaitingLoad = !image.IsLoaded() || !image.texture; break;
    case Result::Allocated: image.cleanSelectorAwaitingLoad = !image.texture; break;
    case Result::Destroyed: image.cleanSelectorRevision = 0; break;
  }
}

namespace renderer_clean {
void NativeImageSelectorDependency::Unlink() noexcept {
  if (!image_)
    return;
  *previous_ = next_;
  if (next_)
    next_->previous_ = previous_;
  --image_->cleanSelectorCount;
  image_ = nullptr;
  previous_ = nullptr;
  next_ = nullptr;
}

NativeImageSelectorDependency::~NativeImageSelectorDependency() {
  const std::lock_guard lock(imageSelectorMutex);
  Unlink();
}

namespace {
AdmissionError Unready(const char *reason) {
  return {AdmissionCode::SourceRevisionUnready,
          {},
          {},
          0,
          0,
          reason,
          "Complete and publish the required native source revision; no stale "
          "fallback"};
}
AdmissionError NoCapacity() {
  return {AdmissionCode::CapacityExhausted,
          {},
          {},
          0,
          0,
          "Fixed native source/dependency capacity exhausted",
          "Provide explicit capacity"};
}
// This TU's native global-new path forwards the request to Mem_Alloc16.
// The temporary output loan includes its known 16-byte rounding; it remains
// separate from actual tracked decoder/file buffers and canonical assets.
uint64_t ProviderOutputRequest(uint64_t raw) noexcept {
  if(raw==image_lease_audit::UnknownBytes || raw>UINT64_MAX-15)return image_lease_audit::UnknownBytes;
  return (raw+15)&~uint64_t(15);
}
bool AddProviderOutput(uint64_t &total,uint64_t raw) noexcept {
  const auto padded=ProviderOutputRequest(raw);return padded!=image_lease_audit::UnknownBytes && NativeAuditAdd(total,padded);
}
AdmissionError ReadPackagedImage(const idImage &image, uint64_t maxPixels,
                                 uint64_t maxBytes,
                                 std::shared_ptr<native_frontend::Image> &out,
                                 image_lease_audit::NativeReservation &loadingReservation,
                                 bool allowProjectedZeroBorder) {
  using I = native_frontend::Image;
  out.reset();
  const auto nameBytes = std::strlen(image.GetName());
  if (!nameBytes || nameBytes >= MAX_IMAGE_NAME)
    return Unready("Packaged image program exceeds the admitted name extent");
  const auto repeat=image.GetDeclaredRepeat();
  const bool projectedZeroBorder=allowProjectedZeroBorder && repeat==TR_CLAMP_TO_ZERO;
  if ((image.GetDeclaredFilter() != TF_DEFAULT &&
       image.GetDeclaredFilter() != TF_LINEAR) ||
      (repeat != TR_REPEAT && repeat != TR_CLAMP && !projectedZeroBorder) || image.IsDefaulted() ||
      (image.GetUsage() != TD_DIFFUSE && image.GetUsage() != TD_BUMP &&
       image.GetUsage() != TD_SPECULAR && image.GetUsage() != TD_SPECULAR_PBR_RMAO &&
       image.GetUsage() != TD_SPECULAR_PBR_RMAOD && image.GetUsage() != TD_COVERAGE &&
       image.GetUsage() != TD_DEFAULT))
    return {AdmissionCode::UnsupportedImage,
            {},
            {},
            0,
            0,
            "Required packaged usage/sampler is unsupported",
            "Supply the supported opaque native images"};
  idStr generated = image.GetName();
  idImage::GetGeneratedName(generated, image.GetUsage(), CF_2D);
  idStr path;
  idBinaryImage::GetGeneratedFileName(path, generated);
  auto budgetError = [](const char *reason, uint64_t observed, uint64_t limit) {
    return AdmissionError{
        AdmissionCode::CapacityExceeded,
        {},
        {},
        observed,
        limit,
        reason,
        "Provide the explicit packaged image capacity; no fallback or retry"};
  };
  const int expectedLength = fileSystem->GetFileLength(path);
  if (expectedLength < 0)
    return Unready("Required native packaged image is unavailable; no "
                   "source/default fallback");
  if (uint64_t(expectedLength) > maxBytes)
    return budgetError("Native image file byte capacity exceeded",
                       expectedLength, maxBytes);
  idFileLocal file = fileSystem->OpenFileRead(path);
  if (!file)
    return Unready("Required native packaged image is unavailable; no "
                   "source/default fallback");
  if (file->Length() < int(sizeof(bimageFile_t)))
    return Unready("Incomplete native binary header");
  if (uint64_t(file->Length()) > maxBytes)
    return budgetError("Resolved native image file byte capacity exceeded",
                       file->Length(), maxBytes);
  bimageFile_t h{};
  if (file->Read(&h, sizeof(h)) != sizeof(h))
    return Unready("Incomplete native binary header");
  idSwapClass<bimageFile_t> swap;
  swap.Big(h.sourceFileTime);
  swap.Big(h.headerMagic);
  swap.Big(h.textureType);
  swap.Big(h.format);
  swap.Big(h.colorFormat);
  swap.Big(h.width);
  swap.Big(h.height);
  swap.Big(h.numLevels);
  const bool diffuse = image.GetUsage() == TD_DIFFUSE,
             normal = image.GetUsage() == TD_BUMP,
             coverage = image.GetUsage() == TD_COVERAGE;
  const bool emission=image.GetUsage()==TD_DEFAULT;
  const bool displacement=image.GetUsage()==TD_SPECULAR_PBR_RMAOD;
  const bool validFormatColor =
      diffuse ? ((h.format == FMT_DXT5 && h.colorFormat == CFM_YCOCG_DXT5) ||
                 ((h.format == FMT_DXT1 || h.format == FMT_DXT5) && h.colorFormat == CFM_DEFAULT))
      : normal ? (h.format == FMT_DXT5 && h.colorFormat == CFM_NORMAL_DXT5)
      : coverage ? (h.format == FMT_DXT1 && h.colorFormat == CFM_GREEN_ALPHA)
      : emission ? ((h.format == FMT_DXT1 || h.format == FMT_DXT5) && h.colorFormat == CFM_DEFAULT)
      : (h.format == (displacement ? FMT_DXT5 : FMT_DXT1) && h.colorFormat == CFM_DEFAULT);
  if ((h.headerMagic != BIMAGE_MAGIC && h.headerMagic != BIMAGE_MAGIC_BFG) ||
      h.textureType != DTT_2D || !validFormatColor || h.width <= 0 || h.height <= 0 ||
      h.numLevels <= 0 || !I::ValidMipCount(h.width, h.height, h.numLevels))
    return {AdmissionCode::UnsupportedImage,
            {},
            {},
            0,
            0,
            "Required native binary format/encoding is unsupported",
            "Use matching BC3 YCoCg/WY or BC1 specular data"};
  if (uint64_t(h.width) * h.height > maxPixels)
    return budgetError("Native image pixel capacity exceeded",
                       uint64_t(h.width) * h.height, maxPixels);
  // Preflight every native record and all byte/count limits before the native
  // reader allocates image storage. No writer or source-image fallback is
  // called.
  uint64_t payload = 0;
  const bool auditing=activeNativeAllocationAudit || image_lease_audit::Active();
  std::array<uint64_t,32> nativeMips{};uint64_t nativePayload=0;bool planKnown=true;

  for (int level = 0; level < h.numLevels; ++level) {
    bimageImage_t m{};
    if (file->Read(&m, sizeof(m)) != sizeof(m))
      return Unready("Incomplete native mip header");
    idSwapClass<bimageImage_t> s;
    s.Big(m.level);
    s.Big(m.destZ);
    s.Big(m.width);
    s.Big(m.height);
    s.Big(m.dataSize);
    const uint64_t width = std::max(h.width >> level, 1),
                   height = std::max(h.height >> level, 1),
                   row = ((width + 3) / 4) * (h.format == FMT_DXT1 ? 8 : 16),
                   bytes = row * ((height + 3) / 4);
    if (m.level != level || m.destZ || m.width != int(width) ||
        m.height != int(height) || m.dataSize <= 0 ||
        uint64_t(m.dataSize) != bytes || bytes > maxBytes - payload ||
        bytes > uint64_t(file->Length() - file->Tell()))
      return Unready("Invalid/incomplete native mip extent");
    payload += bytes;
    if(auditing) {
      const uint64_t paddedRows=((((uint64_t(h.height)+3)&~uint64_t(3))>>level)+3)/4;
      const uint64_t allocated=std::max(bytes,row*paddedRows);
      if(size_t(level)>=nativeMips.size() || !NativeAuditAdd(nativePayload,allocated))planKnown=false;
      else nativeMips[size_t(level)]=allocated;
    }
    if (file->Seek(m.dataSize, FS_SEEK_CUR) != 0)
      return Unready("Native mip seek failed");
  }
  if (file->Tell() != file->Length())
    return Unready("Unexpected bytes after native mip chain");
  const auto resolvedBytes = std::strlen(file->GetFullPath());
  if (resolvedBytes >= MAX_OSPATH)
    return Unready("Resolved native image path exceeds the admitted extent");
  const uint64_t ownedBytes = payload + uint64_t(h.numLevels) * sizeof(I::Mip) +
                              nameBytes + path.Length() + resolvedBytes;
  if (ownedBytes > maxBytes)
    return budgetError("Owned native image byte capacity exceeded", ownedBytes,
                       maxBytes);
  file->Seek(0, FS_SEEK_SET);
  idBinaryImage binary(generated);
  uint64_t plannedPacked=payload,packedPeak=payload,plannedKnownBytes=0;
  const bool providerDomain=image_lease_audit::ProviderTrackingActive();
  uint64_t packedRawPeak=providerDomain?ProviderOutputRequest(image_lease_audit::PlanVectorBytes<uint8_t>(payload)):0;
  uint64_t fileBuffer=0;
  if(auditing) {
    if(auto *memory=dynamic_cast<idFile_Memory*>(static_cast<idFile*>(file)))fileBuffer=memory->GetAllocated();
    uint64_t copied=0;
    if(providerDomain && packedRawPeak==image_lease_audit::UnknownBytes)planKnown=false;
    for(int level=0;level<h.numLevels && planKnown;++level) {
      if(!NativeAuditAdd(copied,nativeMips[size_t(level)])){planKnown=false;break;}
      if(copied>plannedPacked) {
        uint64_t growth=plannedPacked;if(!NativeAuditAdd(growth,plannedPacked/2)){planKnown=false;break;}
        const uint64_t next=std::max(copied,growth);uint64_t overlap=plannedPacked;
        if(!NativeAuditAdd(overlap,next)){planKnown=false;break;}
        if(providerDomain) {
          uint64_t rawOverlap=0;
          if(!AddProviderOutput(rawOverlap,image_lease_audit::PlanVectorBytes<uint8_t>(plannedPacked)) ||
             !AddProviderOutput(rawOverlap,image_lease_audit::PlanVectorBytes<uint8_t>(next))){planKnown=false;break;}
          packedRawPeak=std::max(packedRawPeak,rawOverlap);
        }
        packedPeak=std::max(packedPeak,overlap);plannedPacked=next;
      }
    }
    const auto metadata=binary.CleanStorageBytes();
    planKnown=planKnown && NativeAuditAdd(plannedKnownBytes,nativePayload) &&
      NativeAuditAdd(plannedKnownBytes,idBinaryImage::CleanListRequestBytes(uint64_t(h.numLevels))) &&
      NativeAuditAdd(plannedKnownBytes,metadata.name) && NativeAuditAdd(plannedKnownBytes,fileBuffer) &&
      NativeAuditAdd(plannedKnownBytes,packedPeak) && NativeAuditAdd(plannedKnownBytes,uint64_t(h.numLevels),sizeof(I::Mip)) &&
      NativeAuditAdd(plannedKnownBytes,sizeof(I)+256) &&
      NativeAuditAdd(plannedKnownBytes,std::max(uint64_t(15),uint64_t(nameBytes)+16)+1) &&
      NativeAuditAdd(plannedKnownBytes,std::max(uint64_t(15),uint64_t(path.Length())+16)+1) &&
      NativeAuditAdd(plannedKnownBytes,std::max(uint64_t(15),uint64_t(resolvedBytes)+16)+1);
    if(providerDomain) {
      // Native payload/list/name and owned file buffers now retain actual raw
      // receipts. This advisory loan covers only the separately paused output.
      plannedKnownBytes=0;
      planKnown=planKnown && packedRawPeak!=image_lease_audit::UnknownBytes && NativeAuditAdd(plannedKnownBytes,packedRawPeak) &&
        AddProviderOutput(plannedKnownBytes,image_lease_audit::PlanVectorBytes<I::Mip>(uint64_t(h.numLevels))) &&
        AddProviderOutput(plannedKnownBytes,NativeSharedRequestBytes<I>()) &&
        AddProviderOutput(plannedKnownBytes,image_lease_audit::PlanStringBytes(nameBytes)) &&
        AddProviderOutput(plannedKnownBytes,image_lease_audit::PlanStringBytes(uint64_t(path.Length()))) &&
        AddProviderOutput(plannedKnownBytes,image_lease_audit::PlanStringBytes(resolvedBytes));
    }
    if(auto *audit=activeNativeAllocationAudit) {
      if(!planKnown)audit->arithmeticUnknown=true;
      audit->Record(NativeAllocationSite::PackagedPlan,0,payload,nativePayload,
        idBinaryImage::CleanListRequestBytes(uint64_t(h.numLevels)),plannedPacked,packedPeak,plannedKnownBytes,fileBuffer,uint64_t(h.numLevels),planKnown);
    }
    if(planKnown)loadingReservation=image_lease_audit::BorrowWork(plannedKnownBytes,image_lease_audit::WorkKind::LoaderScratch);
  }
  bool readerComplete=false;
  struct ObserveBinary {
    const idBinaryImage &binary;std::shared_ptr<I> &out;uint64_t disk,fileBuffer;bool &complete;
    ~ObserveBinary() {if(auto *audit=activeNativeAllocationAudit) {
      const auto storage=binary.CleanStorageBytes();const auto image=out.get();
      audit->Record(NativeAllocationSite::PackagedObserved,0,disk,storage.payload,storage.list,storage.name,fileBuffer,
        image?image->packed.capacity():0,image?image->mips.capacity()*sizeof(I::Mip):0,image?image->DynamicPayloadBytes():0,complete && storage.complete);
    }}
  } observe{binary,out,payload,fileBuffer,readerComplete};
  if (!binary.LoadFromGeneratedFile(file, FILE_NOT_FOUND_TIMESTAMP) ||
      binary.NumImages() != h.numLevels)
    return Unready("Actual native binary reader did not complete");
  provider_allocation_audit::Pause separatelyAccountedOutput;
  auto owned = std::make_shared<I>();
  owned->width = h.width;
  owned->height = h.height;
  // Only the projected shader can opt into zero-border sampling. Its stage
  // row carries the border policy while the shared bank holds the texels.
  owned->address = repeat != TR_REPEAT
                       ? native_frontend::Address::Clamp
                       : native_frontend::Address::Repeat;
  owned->program = image.GetName();
  owned->binaryName = path.c_str();
  owned->resolvedBinaryPath = file->GetFullPath();
  owned->usage = diffuse  ? I::Usage::Diffuse
                 : normal ? I::Usage::Normal
                 : coverage ? I::Usage::Coverage : emission ? I::Usage::Emission : I::Usage::Specular;
  owned->encoding = (diffuse && h.colorFormat == CFM_YCOCG_DXT5) ? I::Encoding::YCoCg
                    : normal ? I::Encoding::NormalWY
                    : coverage ? I::Encoding::GreenAlpha : I::Encoding::Rgba;
  owned->nativeRmao = displacement || image.GetUsage() == TD_SPECULAR_PBR_RMAO;
  owned->packedFormat =
      h.format == FMT_DXT1 ? I::PackedFormat::BC1 : I::PackedFormat::BC3;
  const auto sampler = image.EffectiveSamplerDesc(
      float(cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering")));
  owned->sampler = {sampler.minFilter, sampler.magFilter, sampler.mipFilter,
                    sampler.addressU == nvrhi::SamplerAddressMode::Wrap &&
                        sampler.addressV == nvrhi::SamplerAddressMode::Wrap &&
                        sampler.addressW == nvrhi::SamplerAddressMode::Wrap,
                    sampler.maxAnisotropy};
  owned->packed.reserve(size_t(payload));
  owned->mips.reserve(h.numLevels);
  for (int level = 0; level < h.numLevels; ++level) {
    const auto &m = binary.GetImageHeader(level);
    const uint32_t row = ((m.width + 3) / 4) * (h.format == FMT_DXT1 ? 8 : 16);
    owned->mips.push_back({uint32_t(m.width), uint32_t(m.height),
                           uint32_t(owned->packed.size()), uint32_t(m.dataSize),
                           row});
    owned->packed.insert(owned->packed.end(), binary.GetImageData(level),
                         binary.GetImageData(level) + m.dataSize);
  }
  out = std::move(owned);readerComplete=true;
  return {};
}
} // namespace

std::shared_ptr<const native_frontend::Image> NativeSourceProvider::ReadMaterialMapSource(
    const idImage &image, uint32_t maxSide, bool allowZeroBorder, uint64_t pixelLimit) {
  std::shared_ptr<native_frontend::Image> result;
  image_lease_audit::NativeReservation reservation;
  const uint64_t maxPixels = std::min(uint64_t(maxSide) * maxSide, pixelLimit);
  if (ReadPackagedImage(image, maxPixels, 2u * maxPixels, result, reservation, allowZeroBorder))
    return {};
  return result;
}

void NativeSourceProvider::SetIndex(std::vector<Index> &index,
                                    const void *native, uint32_t slot) {
  // An earlier vacant slot may be reused by a new object at an old address.
  // Remove both stale associations without dereferencing expired native
  // objects.
  index.erase(std::remove_if(index.begin(), index.end(),
                             [&](const auto &i) {
                               return i.slot == slot || i.native == native;
                             }),
              index.end());
  const auto at = std::lower_bound(
      index.begin(), index.end(), native, [](const auto &i, const void *key) {
        return std::less<const void *>{}(i.native, key);
      });
  index.insert(at,
               {native, slot}); // Capacity reserved once; no growth on Track.
}
uint32_t NativeSourceProvider::FindIndex(const std::vector<Index> &index,
                                         const void *native, size_t *steps) {
  size_t comparisons = 0;
  const auto at = std::lower_bound(
      index.begin(), index.end(), native, [&](const auto &i, const void *key) {
        ++comparisons;
        return std::less<const void *>{}(i.native, key);
      });
  uint32_t slot = UINT32_MAX;
  if (at != index.end()) {
    ++comparisons;
    if (at->native == native)
      slot = at->slot;
  }
  if (steps)
    *steps = comparisons;
  return slot;
}
std::shared_ptr<NativeModelSourceLife>
NativeSourceProvider::LookupModel(const idRenderModel *native,
                                  size_t *steps) const {
  const auto slot = FindIndex(modelIndex_, native, steps);
  if (slot < models_.size())
    if (auto life = models_[slot].life.lock())
      if (life->owner_ == this && life->alive_ &&
          models_[slot].native == native)
        return life;
  return {};
}
std::shared_ptr<NativeImageSourceLife>
NativeSourceProvider::LookupImage(const idImage *native, size_t *steps) const {
  const auto slot = FindIndex(imageIndex_, native, steps);
  if (slot < images_.size())
    if (auto life = images_[slot].life.lock())
      if (life->owner_ == this && life->alive_ &&
          images_[slot].native == native)
        return life;
  return {};
}
NativeSourceProvider::~NativeSourceProvider() {
  for (auto &entry : models_)
    if (auto m = entry.life.lock()) {
      if (m->owner_ == this) {
        m->published_.reset();
        m->ownedAreaCanonicalValidated_.store(false,std::memory_order_relaxed);
        if(!m->geometry_ || !m->geometry_->HasFileBinaryProducer())m->geometry_.reset();
        m->writerGeometry120_.reset();m->RevokeWriter120();
        m->owner_ = nullptr;
        m->Observe(NativeSourceObservationKind::Detach,true);
      }
    }
  for (auto &entry : images_)
    if (auto i = entry.life.lock()) {
      if (i->owner_ == this) {
        idImage::CleanSelectorWrite selectorWrite(*entry.native);
        i->pixels_.reset();
        i->complete_ = false;
        i->consumers_.clear();
        i->owner_ = nullptr;
        i->Observe(NativeSourceObservationKind::Detach,true);
      }
    }
}
SourceKey NativeSourceProvider::FileBinaryBindingSource(const idRenderModel *model) const noexcept {
  const auto life=LookupModel(model);
  if(!life || !life->CaptureUsable() || typeid(*model)!=typeid(idRenderModelStatic))return {};
  const auto key=static_cast<const idRenderModelStatic*>(model)->CleanOwnedFileBindingKey();
  return key==life->Key()?key:SourceKey{};
}

AdmissionError NativeSourceProvider::QuarantineModel(const idRenderModel *model,
                                                      SourceKey expected) noexcept {
  if (!NativeFrontendHasSerialOwner())
    return {AdmissionCode::InvalidRoot,{}, {},0,0,
      "Source quarantine requires the joined native serial lease",
      "Use the current native owner inside its joined capture scope"};
  auto life = LookupModel(model);
  if (!model || !expected.Valid() || !life || !life->Complete() ||
      !(life->Key() == expected))
    return Unready("Exact native source owner or revision changed before quarantine");
  // Quarantine is idempotent for the same exact incarnation. Set the marker
  // first so no subsequent clean binding can observe a trusted stale owner.
  life->quarantinedRevision_ = expected.reload;
  life->ownedAreaCanonicalValidated_.store(false,std::memory_order_relaxed);
  life->geometry_.reset();
  life->writerGeometry120_.reset();life->RevokeWriter120();
  life->published_.reset();
  return {};
}
AdmissionError NativeSourceProvider::Track(idRenderModelStatic &model) {
  if (!dynamic_cast<idRenderModelGLTF *>(&model) && !NativeMd5Model(&model) &&
      (model.IsDynamicModel() != DM_STATIC || model.IsDefaultModel()))
    return Unready(
        "Only completed real static native model owners are supported");
  if (model.cleanSourceLife && model.cleanSourceLife->owner_ == this)
    return {};
  if (model.cleanSourceLife && model.cleanSourceLife->owner_)
    return NoCapacity();
  for (auto &entry : models_)
    if (entry.life.expired()) {
      try {
        if (!model.cleanSourceLife) {
          model.cleanSourceLife = std::make_shared<NativeModelSourceLife>();
          if (model.cleanNativeSourceCompleted) {
            model.cleanSourceLife->BeginLoad();
            model.cleanSourceLife->EndLoad(true);
          }
        }
        if (!model.cleanSourceLife->identity_)
          return NoCapacity();
        SetIndex(modelIndex_, static_cast<const idRenderModel *>(&model),
                 uint32_t(&entry-models_.data()));
        model.cleanSourceLife->ownedAreaCanonicalValidated_.store(false,std::memory_order_relaxed);
        model.cleanSourceLife->owner_ = this;
        entry = {&model, model.cleanSourceLife};
        if(auto inbox=writerInbox121_.lock())model.cleanSourceLife->writerSignal121_.Attach(inbox,NativeWriterInboxDomain121::Source,uint32_t(&entry-models_.data()),model.cleanSourceLife->identity_);
        model.cleanSourceLife->Observe(NativeSourceObservationKind::Track);
        return {};
      } catch (const std::bad_alloc &) {
        return NoCapacity();
      }
    }
  return NoCapacity();
}
AdmissionError NativeSourceProvider::Track(idImage &image) {
  if (image.cleanSourceLife && image.cleanSourceLife->owner_ == this)
    return {};
  if (image.cleanSourceLife && image.cleanSourceLife->owner_)
    return NoCapacity();
  for (auto &entry : images_)
    if (entry.life.expired()) {
      try {
        idImage::CleanSelectorWrite selectorWrite(image);
        if (!image.cleanSourceLife)
          image.cleanSourceLife = std::make_shared<NativeImageSourceLife>();
        if (!image.cleanSourceLife->identity_)
          return NoCapacity();
        image.cleanSourceLife->consumers_.clear();
        image.cleanSourceLife->consumers_.reserve(models_.size());
        SetIndex(imageIndex_, &image, uint32_t(&entry-images_.data()));
        image.cleanSourceLife->owner_ = this;
        entry = {&image, image.cleanSourceLife};
        image.cleanSourceLife->Observe(NativeSourceObservationKind::Track);
        return {};
      } catch (const std::bad_alloc &) {
        return NoCapacity();
      }
    }
  return NoCapacity();
}
AdmissionError NativeSourceProvider::LoadImageCpu(idImage &image,
                                                  uint64_t maxPixels,
                                                  uint64_t maxBytes,
                                                  bool packaged,
                                                  bool allowProjectedZeroBorder) {
  const auto state = image.cleanSourceLife;
  if (!state || state->owner_ != this)
    return Unready("Native image is not registered");
  idImage::CleanSelectorWrite selectorWrite(image);
  // Invalidate all dependent current receipts before decode or allocation.
  state->Invalidate();
  provider_allocation_audit::TransactionScope nativeTransaction;
#ifdef USE_STRING_DATA_ALLOCATOR
  provider_allocation_audit::MarkUnproved(provider_allocation_audit::Unproved::StringPool);
#endif
  if (!maxPixels || !maxBytes || !state->identity_)
    return NoCapacity();
  if (globalImages && &image==globalImages->blackImage) {
    // Image_intrinsic.cpp R_BlackImage is a 16x16 RGBA-zero generator.
    // Material::SetFastPathImages supplies this exact native owner when no
    // authored specular stage exists. Freeze that constant without GPU readback
    // or a guessed disk filename; never synthesize an arbitrary named image.
    if(maxPixels<256 || maxBytes<1024)return NoCapacity();
    try {
      using I=native_frontend::Image;
      image_lease_audit::NativeReservation outputReservation;
      std::shared_ptr<I> owned;
      {
        provider_allocation_audit::Pause separatelyAccountedOutput;
        if(image_lease_audit::Active()) {
          // Fixed recipe: packed128->192, mips4->6. Include each old/new
          // reallocation overlap before constructing the first output owner.
          uint64_t plan=NativeSharedRequestBytes<I>();bool known=plan!=0;
          const bool providerDomain=image_lease_audit::ProviderTrackingActive();
          if(providerDomain){plan=0;known=known && AddProviderOutput(plan,NativeSharedRequestBytes<I>());}
          for(auto term:{image_lease_audit::PlanVectorBytes<uint8_t>(128),image_lease_audit::PlanVectorBytes<uint8_t>(192),
              image_lease_audit::PlanVectorBytes<I::Mip>(4),image_lease_audit::PlanVectorBytes<I::Mip>(6),
              image_lease_audit::PlanStringBytes(std::strlen(image.GetName())),image_lease_audit::PlanStringBytes(std::strlen("native-intrinsic:R_BlackImage"))})
            known=known && term!=image_lease_audit::UnknownBytes &&
              (providerDomain?AddProviderOutput(plan,term):NativeAuditAdd(plan,term));
          if(auto *audit=activeNativeAllocationAudit)audit->Record(NativeAllocationSite::IntrinsicOutputPlan,0,plan,192,6,0,0,0,0,0,known);
          outputReservation=image_lease_audit::BorrowWork(known?plan:image_lease_audit::UnknownBytes,image_lease_audit::WorkKind::LoaderScratch);
        }
        owned=std::make_shared<I>();owned->width=owned->height=16;owned->program=image.GetName();
        owned->revision=state->Key();owned->usage=I::Usage::Specular;owned->nativeBlackSpecular=true;
        owned->packedFormat=I::PackedFormat::BC1;owned->encoding=I::Encoding::Rgba;
        owned->binaryName="native-intrinsic:R_BlackImage";
        const auto sampler=image.EffectiveSamplerDesc(float(cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering")));
        owned->sampler={sampler.minFilter,sampler.magFilter,sampler.mipFilter,
          sampler.addressU==nvrhi::SamplerAddressMode::Wrap && sampler.addressV==nvrhi::SamplerAddressMode::Wrap && sampler.addressW==nvrhi::SamplerAddressMode::Wrap,sampler.maxAnisotropy};
        for(uint32_t side=16;;side=std::max(1u,side/2)) {
          const uint32_t row=((side+3)/4)*8,bytes=row*((side+3)/4),offset=uint32_t(owned->packed.size());
          owned->mips.push_back({side,side,offset,bytes,row});owned->packed.resize(offset+bytes);
          // BC1 transparent index 3, equal zero endpoints => exact RGBA(0,0,0,0).
          for(uint32_t b=offset;b<offset+bytes;b+=8)for(unsigned i=4;i<8;++i)owned->packed[b+i]=255;
          if(side==1)break;
        }
      }
      // Private deep copies are separate real owners through shadow teardown.
      if(auto *shadow=NativeCohortShadow::active_)shadow->RecordDecodedImage(*owned);
      {
        provider_allocation_audit::Pause publication;
        state->pixels_=image_lease_audit::Publish(std::move(owned));state->complete_=true;
        state->Observe(NativeSourceObservationKind::Ready);
      }
      return {};
    } catch(const std::bad_alloc &){return NoCapacity();}
  }
  if (packaged) {
    try {
      image_lease_audit::NativeReservation loadingReservation;
      std::shared_ptr<native_frontend::Image> owned;
      auto error = ReadPackagedImage(image, maxPixels, maxBytes, owned,loadingReservation,allowProjectedZeroBorder);
      if (error)
        return error;
      owned->revision = state->Key();
      if(auto *shadow=NativeCohortShadow::active_)shadow->RecordDecodedImage(*owned);
      {
        provider_allocation_audit::Pause publication;
        state->pixels_ = image_lease_audit::Publish(std::move(owned));
        state->complete_ = true;
        state->Observe(NativeSourceObservationKind::Ready);
      }
      return {};
    } catch (const std::bad_alloc &) {
      return NoCapacity();
    }
  }
  const size_t nameBytes = std::strlen(image.GetName());
  if (!nameBytes || nameBytes >= MAX_IMAGE_NAME)
    return Unready(
        "Native CPU image program is absent or outside admitted name extent");
  byte *data = nullptr;
  int width = 0, height = 0;
  ID_TIME_T timestamp = 0;
  textureUsage_t usage = TD_DIFFUSE;
  if(auto *audit=activeNativeAllocationAudit)audit->Record(NativeAllocationSite::RawProgramUnproved,0,maxPixels,maxBytes);
  R_LoadImageProgram(image.GetName(), &data, &width, &height, &timestamp,
                     &usage);
  auto freePixels = [](byte *p) {
    if (p)
      Mem_Free(p);
  };
  // Declared before pixels: failure/return frees decoded backing before the
  // temporary overlap reservation is refunded. Raw decode itself is unproved.
  image_lease_audit::NativeReservation outputReservation;
  std::unique_ptr<byte, decltype(freePixels)> pixels(data, freePixels);
  if (!data || width <= 0 || height <= 0)
    return Unready("Native CPU image decode did not complete");
  const uint64_t count = uint64_t(width) * uint64_t(height);
  if (count > maxPixels || count > SIZE_MAX / 4 ||
      count > uint64_t(PTRDIFF_MAX) / 4 || count * 4 > maxBytes ||
      nameBytes > maxBytes - count * 4)
    return NoCapacity();
  try {
    std::shared_ptr<native_frontend::Image> owned;
    {
      provider_allocation_audit::Pause separatelyAccountedOutput;
      if(image_lease_audit::Active()) {
        // Size checks above remain authoritative and precede this advisory copy
        // plan. It covers decoded/output overlap, not R_LoadImageProgram's work.
        uint64_t plan=NativeSharedRequestBytes<native_frontend::Image>();bool known=plan!=0;
        const auto vectorPlan=image_lease_audit::PlanVectorBytes<uint8_t>(count*4),stringPlan=image_lease_audit::PlanStringBytes(nameBytes);
        if(image_lease_audit::ProviderTrackingActive()) {
          plan=0;known=known && AddProviderOutput(plan,NativeSharedRequestBytes<native_frontend::Image>()) &&
            AddProviderOutput(plan,vectorPlan) && AddProviderOutput(plan,stringPlan);
        } else for(auto term:{count*4,vectorPlan,stringPlan})known=known && term!=image_lease_audit::UnknownBytes && NativeAuditAdd(plan,term);
        if(auto *audit=activeNativeAllocationAudit)audit->Record(NativeAllocationSite::RawOutputCopyPlan,0,count*4,vectorPlan,stringPlan,NativeSharedRequestBytes<native_frontend::Image>(),plan,0,0,0,known);
        outputReservation=image_lease_audit::BorrowWork(known?plan:image_lease_audit::UnknownBytes,image_lease_audit::WorkKind::LoaderScratch);
      }
      owned = std::make_shared<native_frontend::Image>();
      owned->width = width;
      owned->height = height;
      owned->program = image.GetName();
      owned->revision = state->Key();
      const auto sampler = image.EffectiveSamplerDesc(
          float(cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering")));
      owned->sampler = {sampler.minFilter, sampler.magFilter, sampler.mipFilter,
                        sampler.addressU == nvrhi::SamplerAddressMode::Wrap &&
                            sampler.addressV == nvrhi::SamplerAddressMode::Wrap &&
                            sampler.addressW == nvrhi::SamplerAddressMode::Wrap,
                        sampler.maxAnisotropy};
      owned->rgba.assign(data, data + count * 4);
      if(auto *audit=activeNativeAllocationAudit)audit->Record(NativeAllocationSite::RawOutputCopyObserved,0,count*4,owned->rgba.capacity(),owned->program.capacity(),0,0,0,0,0,true);
    }
    if(auto *shadow=NativeCohortShadow::active_)shadow->RecordDecodedImage(*owned);
    {
      provider_allocation_audit::Pause publication;
      state->pixels_ = image_lease_audit::Publish(std::move(owned));
      state->complete_ = true;
      state->Observe(NativeSourceObservationKind::Ready);
    }
    return {};
  } catch (const std::bad_alloc &) {
    return NoCapacity();
  }
}
std::shared_ptr<const native_frontend::SourceRevision>
NativeSourceProvider::Published(const idRenderModel *model) const {
  if (auto state = LookupModel(model))
    if (state->CaptureUsable()) return state->published_;
  return {};
}
SourceKey NativeSourceProvider::ModelKey(const idRenderModel *model) const {
  if (auto state = LookupModel(model)) return state->Key();
  return {};
}
bool NativeSourceProvider::ModelReady(const idRenderModel *model) const {
  if (auto state = LookupModel(model)) return state->CaptureUsable();
  return false;
}
bool NativeSourceProvider::ImageReady(const idImage *image) const {
  if (auto state = LookupImage(image)) return state->Complete() && bool(state->pixels_);
  return false;
}
std::shared_ptr<const native_frontend::Image> NativeSourceProvider::OwnReadyImage(const idImage *image) const {
  if(auto state=LookupImage(image);state && state->Complete())return state->pixels_;
  return {};
}
native_frontend::ImageRevision NativeSourceProvider::PeekImageRevision(const idImage *image) noexcept {
  if (!image || !image->cleanSourceLife) return {};
  return image->cleanSourceLife->Key();
}

native_frontend::ImageRevision NativeSourceProvider::ImageKey(const idImage *image) const {
  if (auto state = LookupImage(image)) return state->Key();
  return {};
}
AdmissionError NativeSourceProvider::Bind(InstanceHandle handle, RootStamp root,
                                          const idRenderModel *model,
                                          const idImage *image,
                                          NativeWorldSource &out,
                                          bool preparation) {
  out = {};
  auto m = LookupModel(model);
  auto i = LookupImage(image);
  auto fail = [&]() {
    auto e = Unready(
        "Native model/image revision or immutable publication is unavailable");
    e.root = root;
    e.entity = handle;
    return e;
  };
  const auto *native = m ? dynamic_cast<const idRenderModelStatic *>(model) : nullptr;
  if (m && m->CaptureUsable() && native &&
      native->IsCompletedCleanEmptyStaticArea()) {
    out.handle = handle;
    out.source = m->Key();
    out.readyRoot = root;
    out.completedEmptyStaticArea = true;
    return {};
  }
  if (!m || !i || !m->CaptureUsable() || !i->Complete())
    return fail();
  out.handle = handle;
  out.source = m->Key();
  out.readyRoot = root;
  out.imageIdentity = image;
  out.image = i->pixels_;
  if (m->published_ && (!(m->published_->Source() == m->Key()) ||
                        !(m->published_->ImageKey() == i->Key())))
    m->published_.reset();
  if (m->published_) {
    out.requiredImageRevision = i->Key();
    out.readySourceRevision = m->published_;
    return {};
  }
  if (preparation)
    return {}; // Explicit completed-native preparation, never a fallback in
               // ordinary Bind.
  return fail();
}
AdmissionError NativeSourceProvider::Publish(
    const std::shared_ptr<const native_frontend::Products> &p,
    const idImage *image) {
  if (!p || p->sourceRevision)
    return Unready("A completed deep-owned preparation is required");
  auto i = LookupImage(image);
  if (!i || !i->Complete())
    return Unready("Image revision invalidated before publication");
  for (auto &entry : models_)
    if (auto m = entry.life.lock())
      if (m->CaptureUsable() && m->Key() == p->instance.source) {
        if (p->image.width != i->pixels_->width ||
            p->image.height != i->pixels_->height ||
            p->image.program != i->pixels_->program ||
            p->image.rgba != i->pixels_->rgba)
          return Unready(
              "Prepared image does not match completed native revision");
        bool found = false;
        for (const auto &consumer : i->consumers_)
          if (consumer.lock() == m) {
            found = true;
            break;
          }
        if (!found) {
          auto vacant =
              std::find_if(i->consumers_.begin(), i->consumers_.end(),
                           [](const auto &weak) { return weak.expired(); });
          if (vacant != i->consumers_.end())
            *vacant = m;
          else {
            if (i->consumers_.size() >= models_.size())
              return NoCapacity();
            i->consumers_.push_back(m); // Reserved at Track, no allocation.
          }
        }
        auto receipt = native_frontend::SourceRevision::FromOwned(p, i->Key());
        if (!receipt)
          return NoCapacity();
        m->published_ = std::move(receipt);
        return {};
      }
  return Unready("Model revision invalidated before publication");
}
AdmissionError NativeSourceProvider::BindSurfaces(
    InstanceHandle handle, RootStamp root, const idRenderModel *model,
    const std::vector<const idImage *> &images, NativeWorldSource &out,
    const std::vector<const idImage *> *normals,
    const std::vector<const idImage *> *specular,
    bool diagnosticSurfaceSelection,
    const std::vector<const idImage *> *coverage,
    const std::vector<const idImage *> *emission,
    const std::vector<const idImage *> *sky) {
  out = {};
  auto fail = [&] {
    auto e = Unready("A required per-surface native revision is unready");
    e.root = root;
    e.entity = handle;
    return e;
  };
  size_t modelSlots = 0;
  auto m = LookupModel(model, &modelSlots);
  if (auto *p = activeNativeCaptureProfile) {
    ++p->modelLookupCalls;
    p->modelLookupSlots += modelSlots;
  }
  if (!m || !m->CaptureUsable() || images.empty() ||
      (normals && normals->size() != images.size()) ||
      (specular && specular->size() != images.size()) ||
      (coverage && coverage->size() != images.size()) ||
      (emission && emission->size()!=images.size()) || (sky && sky->size()!=images.size()))
    return fail();
  try {
    NativeWorldSource candidate;
    candidate.handle = handle;
    candidate.source = m->Key();
    candidate.readyRoot = root;
    if (m->geometry_ && !(m->geometry_->Source() == m->Key())) {
      m->ownedAreaCanonicalValidated_.store(false,std::memory_order_relaxed);
      m->geometry_.reset();
    }
    candidate.readyGeometryRevision = m->geometry_;
    if(candidate.readyGeometryRevision && candidate.readyGeometryRevision->HasFileBinaryProducer() &&
        (image_lease_audit::OwnedTrackingActive() || !(FileBinaryBindingSource(model)==candidate.source)))
      candidate.readyGeometryRevision.reset();
    candidate.surfaceImages.reserve(images.size());
    for (size_t ordinal = 0; ordinal < images.size(); ++ordinal) {
      const auto *image = images[ordinal];
      if(sky && (*sky)[ordinal]) {
        if(image || (normals && (*normals)[ordinal]) || (specular && (*specular)[ordinal]) ||
           (coverage && (*coverage)[ordinal]) || (emission && (*emission)[ordinal]))return fail();
        candidate.surfaceImages.emplace_back();candidate.surfaceImages.back().skyIdentity=(*sky)[ordinal];continue;
      }
      if (!image && diagnosticSurfaceSelection) {
        if ((normals && (*normals)[ordinal]) ||
            (specular && (*specular)[ordinal]) || (coverage && (*coverage)[ordinal]) ||
            (emission && (*emission)[ordinal]))
          return fail();
        candidate.surfaceImages.emplace_back();
        candidate.surfaceImages.back().diagnosticOmitted = true;
        continue;
      }
      size_t imageSlots = 0;
      auto state = LookupImage(image, &imageSlots);
      if (auto *p = activeNativeCaptureProfile) {
        ++p->diffuseLookupCalls;
        p->diffuseLookupSlots += imageSlots;
      }
      if (!state || !state->Complete() || !state->pixels_ ||
          !(state->pixels_->revision == state->Key()))
        return fail();
      if(!TrackConsumer121(state,m))return NoCapacity();
      candidate.surfaceImages.push_back({image, state->Key(), state->pixels_});
      auto &binding = candidate.surfaceImages.back();
      auto extra = [&](const idImage *native, const idImage *&identity,
                       native_frontend::ImageRevision &revision,
                       std::shared_ptr<const native_frontend::Image> &pixels) {
        if (!native)
          return true;
        size_t steps = 0;
        auto life = LookupImage(native, &steps);
        if (auto *p = activeNativeCaptureProfile) {
          ++p->extraImageLookupCalls;
          p->extraImageLookupSlots += steps;
        }
        if (!life || !life->Complete() || !life->pixels_ ||
            !(life->pixels_->revision == life->Key())) return false;
        if(!TrackConsumer121(life,m))return false;
        identity = native;
        revision = life->Key();
        pixels = life->pixels_;
        return true;
      };
      if ((normals && !extra((*normals)[ordinal], binding.normalIdentity,
                             binding.normalRevision, binding.normal)) ||
          (specular && !extra((*specular)[ordinal], binding.specularIdentity,
                              binding.specularRevision, binding.specular)) ||
          (coverage && !extra((*coverage)[ordinal], binding.coverageIdentity,
                              binding.coverageRevision, binding.coverage)) ||
          (emission && !extra((*emission)[ordinal],binding.emissionIdentity,
                              binding.emissionRevision,binding.emission)))
        return fail();
    }
    out = std::move(candidate);
    return {};
  } catch (const std::bad_alloc &) {
    return NoCapacity();
  }
}
AdmissionError NativeSourceProvider::PublishGeometry(
    const std::shared_ptr<const native_frontend::GeometryRevision> &geometry) {
  if (!geometry || !geometry->HasNativeValidation())
    return Unready("Completed native-admission geometry validation is required");
  for (auto &entry : models_)
    if (auto m = entry.life.lock())
      if (m->CaptureUsable() && m->Key() == geometry->Source()) {
        m->ownedAreaCanonicalValidated_.store(false,std::memory_order_relaxed);
        m->geometry_ = geometry;
        return {};
      }
  return Unready("Geometry revision changed before publication");
}
NativeSourceProvider::WriterGeometryPlan120 NativeSourceProvider::PlanWriterGeometry120(
    const idRenderModel *native,
    const std::shared_ptr<const native_frontend::GeometryRevision> &geometry) const noexcept {
  if(!writerPublications120_ || !NativeFrontendHasSerialOwner() || !geometry)return {};
  const auto life=LookupModel(native);
  if(!life || !life->CaptureUsable() || !(life->Key()==geometry->Source()))return {};
  if(!renderModelManager || !renderModelManager->OwnsModel(native))return {};
  const auto *model=dynamic_cast<const idRenderModelStatic*>(native);
  if(!model)return {};
  bool complete=geometry->HasPrivateNativeOrigin() && geometry->HasNativeValidation() &&
      typeid(*model)==typeid(idRenderModelStatic) &&
      model->LastSuccessfulStaticLoad117()!=StaticLoadOrigin117::Unknown &&
      !model->HasCleanWritableMeshAlias120() && geometry->Data().skinJointCount==0 &&
      geometry->Data().surfaces.size()==size_t(model->NumSurfaces());
  for(uint32_t ordinal=0;complete && ordinal<uint32_t(model->NumSurfaces());++ordinal)
    complete=geometry->NativeSurfaceValidated(ordinal);
  const auto old=life->writerGeometry120_.lock();
  const bool sameEpoch=complete && life->writerGeometryPublished120_.load(std::memory_order_acquire) &&
      old && old->Source()==geometry->Source();
  return {life,complete,sameEpoch};
}

NativeWriterRoute120 NativeSourceProvider::PreviewWriterGeometry120(const idRenderModel *native,
    const std::shared_ptr<const native_frontend::GeometryRevision> &geometry,SourceKey key) const noexcept {
  const auto plan=PlanWriterGeometry120(native,geometry);
  if(!plan.life) {
    const auto token=MeshPublication120(native);
    if(token.route==NativeWriterRoute120::Published && (!token.Current() || !(token.source==key)))
      return NativeWriterRoute120::Unavailable;
    return token.route;
  }
  if(static_cast<const idRenderModelStatic *>(native)->HasCleanWritableMeshAlias120())
    return NativeWriterRoute120::CheckedAlias;
  const auto epoch=plan.life->writerEpoch120_.load(std::memory_order_acquire);
  return plan.complete && epoch && (plan.sameEpoch || epoch!=UINT64_MAX) && geometry->Source()==key?
      NativeWriterRoute120::Published:NativeWriterRoute120::Unsupported;
}

void NativeSourceProvider::PublishWriterGeometry120(const idRenderModel *native,
    const std::shared_ptr<const native_frontend::GeometryRevision> &geometry) noexcept {
  const auto plan=PlanWriterGeometry120(native,geometry);
  if(!plan.life)return;
  if(!plan.sameEpoch)plan.life->RevokeWriter120(false);
  plan.life->writerGeometry120_=geometry;
  if(!plan.sameEpoch)
    plan.life->writerGeometryPublished120_.store(plan.complete &&
        plan.life->writerEpoch120_.load(std::memory_order_acquire),std::memory_order_release);
}
AdmissionError NativeSourceProvider::ObserveImageConsumer121(const idRenderModel *model,const idImage *image) {
  if(writerInbox121_.expired() || !image)return Unready("No current image writer inbox");
  const auto life=LookupModel(model);if(!life)return Unready("No current image consumer source");
  auto input=LookupImage(image);
  if(!input) {
    idImage *owned=nullptr;for(auto *candidate:globalImages->ReadCleanImages())if(candidate==image){owned=candidate;break;}
    if(!owned)return Unready("Candidate image is outside the private native directory");
    if(auto e=Track(*owned))return e;input=LookupImage(image);
  }
  return input && TrackConsumer121(input,life)?AdmissionError{}:NoCapacity();
}

bool NativeSourceProvider::TryObserveImageSelector(const idRenderModel *model,SourceKey source,
    const idImage *image,int anisotropy,NativeImageSelectorDependency &dependency) {
  return TryObserveImageSelector(model,source,image,anisotropy,dependency,nullptr,nullptr);
}

bool NativeSourceProvider::TryObserveImageSelector(const idRenderModel *model,SourceKey source,
    const idImage *image,int anisotropy,NativeImageSelectorDependency &dependency,
    void *context,void (*withdraw)(void *) noexcept) {
  if (!NativeFrontendHasSerialOwner() || NativeFrontendHasBorrowedViewOwner96() ||
      !globalImages || !globalImages->CleanImageDirectoryOwned121() || !image || anisotropy < 0)
    return false;
  const auto inbox = writerInbox121_.lock();
  const auto modelLife = LookupModel(model);
  if (!inbox || !inbox->Sequence() || !modelLife || !modelLife->CaptureUsable() || !(modelLife->Key() == source))
    return false;
  const auto &directory = globalImages->ReadCleanImages();
  const int slot = directory.FindIndex(const_cast<idImage *>(image));
  if (slot < 0)
    return false; // Never dereference a candidate outside the current directory.
  auto &native = *directory[slot];
  const std::lock_guard lock(imageSelectorMutex);
  if (dependency.image_ || native.cleanSelectorWriters || native.cleanSelectorAwaitingLoad ||
      !native.cleanSelectorRevision || native.cleanSelectorCount >= maxImageSelectorDependents)
    return false;
  switch (native.filter) {
    case TF_DEFAULT: case TF_LINEAR: case TF_NEAREST: case TF_NEAREST_MIPMAP: break;
    default: return false;
  }
  switch (native.repeat) {
    case TR_REPEAT: case TR_CLAMP: case TR_CLAMP_TO_ZERO: case TR_CLAMP_TO_ZERO_ALPHA: break;
    default: return false;
  }
  if (!native.cleanSelectorIdentity) {
    if (lastImageSelectorIdentity == UINT64_MAX)
      return false;
    native.cleanSelectorIdentity = ++lastImageSelectorIdentity;
  }
  auto &facts = dependency.facts_;
  facts.metadata = {native.cleanSelectorIdentity,native.cleanSelectorRevision};
  facts.pixels = ImageKey(image);
  facts.pixelsReady = ImageReady(image);
  facts.options = native.GetOpts();
  facts.sampler = native.EffectiveSamplerDesc(float(anisotropy));
  facts.usage = native.GetUsage();
  facts.filter = native.GetDeclaredFilter();
  facts.repeat = native.GetDeclaredRepeat();
  facts.defaulted = native.IsDefaulted();
  facts.nativeLoaded = native.IsLoaded();
  idStr::Copynz(facts.name,native.GetName(),sizeof(facts.name));
  dependency.manager_ = globalImages;
  dependency.slot_ = slot;
  dependency.inbox_ = inbox;
  dependency.model_ = model;
  dependency.source_ = source;
  dependency.anisotropy_ = anisotropy;
  dependency.signal_ = modelLife->writerSignal121_;
  dependency.withdrawContext_ = context;
  dependency.withdraw_ = withdraw;
  dependency.image_ = &native;
  dependency.previous_ = &native.cleanSelectorDependents;
  dependency.next_ = native.cleanSelectorDependents;
  if (dependency.next_)
    dependency.next_->previous_ = &dependency.next_;
  native.cleanSelectorDependents = &dependency;
  ++native.cleanSelectorCount;
  return true;
}

bool NativeSourceProvider::ReadImageSelector(const NativeImageSelectorDependency &dependency,
    int anisotropy,NativeImageSelectorFacts &out) const {
  if (!NativeFrontendHasSerialOwner() || NativeFrontendHasBorrowedViewOwner96() ||
      !globalImages || !globalImages->CleanImageDirectoryOwned121())
    return false;
  const auto inbox = writerInbox121_.lock();
  const std::lock_guard lock(imageSelectorMutex);
  if (!dependency.image_ || dependency.manager_ != globalImages ||
      !inbox || !inbox->Sequence() || dependency.inbox_.lock() != inbox ||
      anisotropy != dependency.anisotropy_)
    return false;
  const auto &directory = globalImages->ReadCleanImages();
  if (dependency.slot_ < 0 || dependency.slot_ >= directory.Num() ||
      directory[dependency.slot_] != dependency.image_)
    return false;
  const auto model = LookupModel(dependency.model_);
  if (!model || !model->CaptureUsable() || !(model->Key() == dependency.source_))
    return false;
  out = dependency.facts_;
  return true;
}

bool NativeSourceProvider::TryObserveMaterialBinding(const idRenderModel *model,SourceKey source,
    const idMaterial *material,NativeDeclBindingLink &link) {
  return TryObserveMaterialBinding(model,source,material,link,nullptr,nullptr);
}
bool NativeSourceProvider::TryObserveMaterialBinding(const idRenderModel *model,SourceKey source,
    const idMaterial *material,NativeDeclBindingLink &link,void *context,void (*withdraw)(void *) noexcept) {
  if(!NativeFrontendHasSerialOwner() || NativeFrontendHasBorrowedViewOwner96() ||
     !NativeDeclEpoch121::Ready() || DeclManagerMaterialIndex(material)<0)return false;
  auto inbox=writerInbox121_.lock();
  auto life=LookupModel(model);
  if(!inbox || !inbox->Sequence() || !life || !life->CaptureUsable() || !(life->Key()==source) ||
     !material->ReadCleanOpaqueMaterial())return false;
  return material->cleanBindingLinks.Observe(life->writerSignal121_,link,context,withdraw);
}

bool NativeSourceProvider::TryObserveSkinBinding(const idRenderModel *model,SourceKey source,
    const idDeclSkin *skin,NativeDeclBindingLink &link) {
  return TryObserveSkinBinding(model,source,skin,link,nullptr,nullptr);
}
bool NativeSourceProvider::TryObserveSkinBinding(const idRenderModel *model,SourceKey source,
    const idDeclSkin *skin,NativeDeclBindingLink &link,void *context,void (*withdraw)(void *) noexcept) {
  if(!NativeFrontendHasSerialOwner() || NativeFrontendHasBorrowedViewOwner96() ||
     !NativeDeclEpoch121::Ready() || !DeclManagerOwnsRetainedSkin(skin,true))return false;
  auto inbox=writerInbox121_.lock();
  auto life=LookupModel(model);
  if(!inbox || !inbox->Sequence() || !life || !life->CaptureUsable() || !(life->Key()==source) ||
     !skin->CleanRemapReady())return false;
  return skin->cleanBindingLinks.Observe(life->writerSignal121_,link,context,withdraw);
}

void NativeSourceProvider::AttachWriterInbox121(const std::shared_ptr<NativeWriterInbox121> &inbox) {
  writerInbox121_=inbox;
  for(uint32_t slot=0;slot<models_.size();++slot)if(auto life=models_[slot].life.lock())
    if(life->owner_==this && life->alive_)life->writerSignal121_.Attach(inbox,NativeWriterInboxDomain121::Source,slot,life->identity_);
}
bool NativeSourceProvider::TrackConsumer121(const std::shared_ptr<NativeImageSourceLife> &image,const std::shared_ptr<NativeModelSourceLife> &model) {
  if(writerInbox121_.expired())return true;
  for(auto &weak:image->consumers_)if(weak.lock()==model)return true;
  for(auto &weak:image->consumers_)if(weak.expired()){weak=model;return true;}
  if(image->consumers_.size()>=models_.size())return false;
  image->consumers_.push_back(model);return true; // Reserved at Track(image).
}
void NativeSourceProvider::EnableWriterPublications120() {
  writerPublications120_=true;
  // Only actual retained post-commit receipts enroll this weak descriptor.
}
bool NativeMeshPublication120::Current() const noexcept {
  if(!NativeFrontendHasSerialOwner() || route!=NativeWriterRoute120::Published || !geometry)return false;
  const auto life=writer_.lock();
  return life && writerEpoch_ && writerEpoch_==life->writerEpoch120_.load(std::memory_order_acquire) &&
      life->writerGeometryPublished120_.load(std::memory_order_acquire) && life->CaptureUsable() &&
      life->Key()==issuedSource_ && source==issuedSource_ && geometry->Source()==issuedSource_ &&
      issuedGeometry_.lock()==geometry && !life->writerGeometry120_.expired();
}
NativeMeshPublication120 NativeSourceProvider::MeshPublication120(const idRenderModel *native) const {
  NativeMeshPublication120 out;
  if(!writerPublications120_ || !NativeFrontendHasSerialOwner())return out;
  const auto life=LookupModel(native);
  if(!life || !life->CaptureUsable())return out;
  out.source=life->Key();out.geometry=life->writerGeometry120_.lock();
  out.issuedSource_=out.source;out.issuedGeometry_=out.geometry;
  out.writer_=life;out.writerEpoch_=life->writerEpoch120_.load(std::memory_order_acquire);
  if(!out.geometry || !(out.geometry->Source()==out.source))return out;
  const auto *model=dynamic_cast<const idRenderModelStatic*>(native);
  out.route=model && model->HasCleanWritableMeshAlias120()?NativeWriterRoute120::CheckedAlias:
      life->writerGeometryPublished120_.load(std::memory_order_acquire)?NativeWriterRoute120::Published:NativeWriterRoute120::Unsupported;
  return out;
}
} // namespace renderer_clean
