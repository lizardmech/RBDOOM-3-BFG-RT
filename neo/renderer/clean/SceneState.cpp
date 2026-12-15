// SPDX-License-Identifier: GPL-3.0-or-later
#include "SceneState.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <numeric>
#include <map>
#include <set>
#include <tuple>

namespace renderer_clean {

namespace {
struct SourceLess {
    bool operator()(const SourceKey& a, const SourceKey& b) const {
        return std::tie(a.asset, a.reload, a.topology) < std::tie(b.asset, b.reload, b.topology);
    }
};
}

namespace {
// Publication work has historically lived outside the legacy native root
// payload policy. This explicit optional workspace ceiling covers both jobs,
// their simultaneous vector capacities and the final publication backing.
// The owner allowance is logical metadata, not a process/allocator RAM bound.
constexpr uint64_t PublicationOwnerAllowance = 256;
bool PublicationBytes(uint64_t& bytes, uint64_t count, uint64_t width = 1) noexcept {
    if (width && count > (UINT64_MAX - bytes) / width) return false;
    bytes += count * width;
    return true;
}
template<class T> bool PublicationVector(uint64_t& bytes, const std::vector<T>& v) noexcept {
    return PublicationBytes(bytes, v.capacity(), sizeof(T));
}
}

uint64_t SceneMeshPreparation::RequiredBytes(uint64_t rows) noexcept {
    uint64_t bytes = sizeof(SceneMeshPreparation);
    if (rows > UINT32_MAX || !PublicationBytes(bytes, rows, sizeof(PreparedMesh) + sizeof(uint32_t))) return 0;
    return bytes;
}
std::unique_ptr<SceneMeshPreparation> SceneMeshPreparation::Build(const RootSnapshot& snapshot,
    std::vector<PreparedMesh> candidates, uint64_t maxRows, uint64_t maxBytes) noexcept {
    const auto required = RequiredBytes(candidates.size());
    if (!required || !maxRows || candidates.size() > maxRows || !maxBytes || required > maxBytes) return {};
    try {
        auto out = std::unique_ptr<SceneMeshPreparation>(new SceneMeshPreparation);
        out->snapshot_ = &snapshot;
        out->stamp_ = snapshot.stamp;
        out->candidates_ = std::move(candidates);
        out->order_.reserve(out->candidates_.size());
        for (uint32_t i = 0; i < out->candidates_.size(); ++i)
            if (out->candidates_[i].owner) out->order_.push_back(i);
        const SourceLess less;
        std::sort(out->order_.begin(), out->order_.end(), [&](uint32_t a, uint32_t b) {
            const auto& x = out->candidates_[a].source;
            const auto& y = out->candidates_[b].source;
            return less(x, y) || (!less(y, x) && a < b);
        });
        uint64_t bytes = sizeof(*out);
        if (!PublicationVector(bytes, out->candidates_) || !PublicationVector(bytes, out->order_) || bytes > maxBytes) return {};
        out->workspaceBytes_ = bytes;
        return out;
    } catch (...) { return {}; } // Optional work never changes the original error gate.
}
uint64_t SceneInstancePreparation::RequiredBytes(uint64_t rows) noexcept {
    uint64_t bytes = sizeof(SceneInstancePreparation) + sizeof(ScenePublication) + PublicationOwnerAllowance;
    // Final rows/mesh receipts/slot index plus source-order scratch, source
    // groups, row-to-group, group-to-mesh and selected-source bits.
    if (rows > UINT32_MAX || !PublicationBytes(bytes, rows,
        sizeof(PublishedInstance) + sizeof(PreparedMesh) + 5 * sizeof(uint32_t) + sizeof(uint8_t))) return 0;
    return bytes;
}
std::unique_ptr<SceneInstancePreparation> SceneInstancePreparation::Build(const RootSnapshot& snapshot,
    uint64_t maxRows, uint64_t maxBytes) noexcept {
    const auto count = snapshot.instances.size();
    const auto required = RequiredBytes(count);
    if (!required || !maxRows || count > maxRows || !maxBytes || required > maxBytes || !snapshot.stamp.Valid()) return {};
    try {
        auto out = std::unique_ptr<SceneInstancePreparation>(new SceneInstancePreparation);
        out->snapshot_ = &snapshot;
        out->stamp_ = snapshot.stamp;
        out->publication_ = std::make_shared<ScenePublication>();
        auto& next = *out->publication_;
        next.instances_.reserve(count);
        next.meshes_.reserve(count);
        next.slotOrder_.resize(count);
        out->rowSource_.resize(count);
        out->sources_.reserve(count);
        out->sourceMesh_.resize(count, UINT32_MAX);
        out->selected_.resize(count, 0);
        std::vector<uint32_t> sourceOrder(count);
        for (uint32_t i = 0; i < count; ++i) {
            const auto& instance = snapshot.instances[i];
            if (instance.handle.world != snapshot.stamp.world || !instance.handle.generation ||
                instance.handle.slot == UINT32_MAX || !instance.source.Valid()) return {};
            // Copies are byte operations only. Required finite-matrix operations
            // are performed by the owner at their original per-row point.
            PublishedInstance row{};
            std::memcpy(&row.current, &instance, sizeof(instance));
            std::memcpy(&row.previous, &instance.transform, sizeof(instance.transform));
            next.instances_.push_back(row);
            next.slotOrder_[i] = sourceOrder[i] = i;
            if (!instance.completedEmptyStaticArea) ++out->drawables_;
        }
        std::sort(next.slotOrder_.begin(), next.slotOrder_.end(), [&](uint32_t a, uint32_t b) {
            return next.instances_[a].current.handle.slot < next.instances_[b].current.handle.slot;
        });
        for (size_t i = 1; i < count; ++i)
            if (next.instances_[next.slotOrder_[i-1]].current.handle.slot == next.instances_[next.slotOrder_[i]].current.handle.slot) return {};
        const SourceLess less;
        std::sort(sourceOrder.begin(), sourceOrder.end(), [&](uint32_t a, uint32_t b) {
            const auto& x = next.instances_[a].current.source;
            const auto& y = next.instances_[b].current.source;
            return less(x, y) || (!less(y, x) && a < b);
        });
        for (auto row : sourceOrder) {
            if (out->sources_.empty() || !(next.instances_[out->sources_.back()].current.source == next.instances_[row].current.source))
                out->sources_.push_back(row);
            out->rowSource_[row] = uint32_t(out->sources_.size() - 1);
        }
        uint64_t bytes = sizeof(*out) + sizeof(ScenePublication) + PublicationOwnerAllowance;
        if (!PublicationVector(bytes, next.instances_) || !PublicationVector(bytes, next.meshes_) ||
            !PublicationVector(bytes, next.slotOrder_) || !PublicationVector(bytes, sourceOrder) ||
            !PublicationVector(bytes, out->rowSource_) || !PublicationVector(bytes, out->sources_) ||
            !PublicationVector(bytes, out->sourceMesh_) || !PublicationVector(bytes, out->selected_) || bytes > maxBytes) return {};
        out->workspaceBytes_ = bytes;
        return out;
    } catch (...) { return {}; }
}
bool SceneInstancePreparation::Bind(const std::shared_ptr<const void>& root, const RootSnapshot& snapshot,
    const std::shared_ptr<const void>& prepared, std::unique_ptr<SceneMeshPreparation> meshes) noexcept {
    if (bound_ || !root || !prepared || !publication_ || snapshot_ != &snapshot || !(stamp_ == snapshot.stamp) ||
        !meshes || meshes->snapshot_ != snapshot_ || !(meshes->stamp_ == stamp_)) return false;
    const SourceLess less;
    size_t cursor = 0;
    for (size_t group = 0; group < sources_.size(); ++group) {
        const auto& source = publication_->instances_[sources_[group]].current.source;
        while (cursor < meshes->order_.size() && less(meshes->candidates_[meshes->order_[cursor]].source, source)) ++cursor;
        if (cursor < meshes->order_.size() && meshes->candidates_[meshes->order_[cursor]].source == source)
            sourceMesh_[group] = meshes->order_[cursor];
        // Missing source stays a per-row owner error, after that row's finite
        // checks. Joining does not reject or move its original failure prefix.
    }
    candidates_ = std::move(meshes->candidates_);
    meshWorkspaceBytes_ = meshes->workspaceBytes_;
    root_ = root;
    prepared_ = prepared;
    bound_ = true;
    return true;
}
bool SceneInstancePreparation::Matches(const std::shared_ptr<const void>& root, const RootSnapshot& snapshot,
    const std::shared_ptr<const void>& prepared) const noexcept {
    if (!bound_ || !publication_ || snapshot_ != &snapshot || !(stamp_ == snapshot.stamp)) return false;
    const auto r = root_.lock(), p = prepared_.lock();
    return r && p && r.get() == root.get() && p.get() == prepared.get() &&
        !r.owner_before(root) && !root.owner_before(r) && !p.owner_before(prepared) && !prepared.owner_before(p);
}
uint64_t SceneInstancePreparation::Rows() const noexcept {
    return publication_ ? publication_->instances_.size() : 0;
}

bool NextGeneration(uint64_t current, uint64_t& next) {
    next = 0;
    if (current == UINT64_MAX) return false; // Exhaust this namespace; never alias.
    next = current + 1;
    return true;
}

bool InstanceRegistry::BeginWorld(uint64_t world) {
    if (!world || world <= world_) return false;
    world_ = world;
    for (auto& slot : slots_) slot = {};
    return true;
}

InstanceHandle InstanceRegistry::Add(uint32_t slot) {
    if (!world_ || slot >= slots_.size() || slots_[slot].live) return {};
    auto& s = slots_[slot];
    uint64_t generation;
    if (!NextGeneration(s.generation, generation)) return {};
    s.generation = generation;
    s.live = true;
    return { world_, slot, generation };
}

bool InstanceRegistry::Contains(InstanceHandle h) const {
    return h.world == world_ && h.generation && h.slot < slots_.size() && slots_[h.slot].live && slots_[h.slot].generation == h.generation;
}

bool InstanceRegistry::Remove(InstanceHandle h) {
    if (!Contains(h)) return false;
    slots_[h.slot].live = false;
    return true;
}

SceneTimeline::~SceneTimeline() {
    Discard();
    SetCommitted({}, 0);
}

void SceneTimeline::SetCommitted(std::shared_ptr<const ScenePublication> next, uint64_t serial) {
    // Establish new pins before dropping old ones, including shared read-only
    // versions. No allocation follows actual submission. Per-part increments
    // are balanced even when several receipts name the same storage version.
    if (next)
        for (const auto& resource : next->resources_)
            if (resource.storage) ++resource.storage->committedUsers_;
    if (committed_)
        for (const auto& resource : committed_->resources_)
            if (resource.storage) --resource.storage->committedUsers_;
    committed_ = std::move(next);
    committedSerial_ = serial;
}

bool SceneTimeline::BeginWarmRecording(const std::shared_ptr<CpuWritableVersion>& storage,
                                      uint64_t completed, WarmCheckpoint& checkpoint) noexcept {
    if (warmCheckpointActive_ || checkpoint.owner_ || recording_ || !writes_.empty() || !uses_.empty() ||
        !storage || !storage->CanWrite(completed) || flights_.size() >= capacity_ ||
        completed < completed_) return false;
    checkpoint.owner_ = this;
    checkpoint.storage_ = storage;
    checkpoint.current_ = current_;
    checkpoint.completed_ = completed_;
    checkpoint.submitted_ = submitted_;
    checkpoint.committedSerial_ = committedSerial_;
    checkpoint.content_ = storage->content_;
    checkpoint.contentVersion_ = storage->contentVersion_;
    checkpoint.valid_ = storage->valid_;
    checkpoint.rejected_ = rejected_;
    checkpoint.submittedReadOnly_ = submittedReadOnly_;
    // Observe completion without dropping a flight or any of its graph owners.
    completed_ = std::max(completed_, std::min(completed, submitted_));
    warmCheckpointActive_ = true;
    warmRetirementAllowed_ = false;
    return true;
}
bool SceneTimeline::AbortWarmRecording(WarmCheckpoint& checkpoint) noexcept {
    if (checkpoint.owner_ != this || submitted_ != checkpoint.submitted_ ||
        committedSerial_ != checkpoint.committedSerial_) return false;
    Discard();
    current_ = checkpoint.current_;
    completed_ = warmRetirementAllowed_ ? std::max(completed_, checkpoint.completed_) : checkpoint.completed_;
    rejected_ = checkpoint.rejected_;
    submittedReadOnly_ = checkpoint.submittedReadOnly_;
    checkpoint.storage_->content_ = checkpoint.content_;
    checkpoint.storage_->contentVersion_ = checkpoint.contentVersion_;
    checkpoint.storage_->valid_ = checkpoint.valid_;
    checkpoint.storage_.reset();
    checkpoint.owner_ = nullptr;
    warmCheckpointActive_ = false;
    warmRetirementAllowed_ = false;
    return true;
}
bool SceneTimeline::AcceptWarmRecording(WarmCheckpoint& checkpoint) noexcept {
    if (checkpoint.owner_ != this || submitted_ != checkpoint.submitted_ ||
        committedSerial_ != checkpoint.committedSerial_) return false;
    checkpoint.storage_.reset();
    checkpoint.owner_ = nullptr;
    warmCheckpointActive_ = false;
    warmRetirementAllowed_ = false;
    return true;
}
bool SceneTimeline::AllowWarmRetirement(WarmCheckpoint& checkpoint) noexcept {
    if (!warmCheckpointActive_ || checkpoint.owner_ != this ||
        submitted_ != checkpoint.submitted_ || committedSerial_ != checkpoint.committedSerial_ ||
        !recording_ || !checkpoint.storage_ || !checkpoint.storage_->recordedUsers_) return false;
    warmRetirementAllowed_ = true;
    return true;
}

SceneResult SceneTimeline::Capture(RootStamp stamp) {
    if (!stamp.Valid()) return SceneResult::InvalidSnapshot;
    if (warmCheckpointActive_ && (stamp.world != current_.world ||
        stamp.config != current_.config || stamp.history != current_.history))
        return SceneResult::IncoherentResources;
    if (stamp.root <= current_.root || stamp.world < current_.world || stamp.config < current_.config || stamp.history < current_.history)
        return SceneResult::StaleRoot;
    current_ = stamp;
    // A world/config/history boundary invalidates continuity immediately, while
    // flights and recorded references continue to own their physical resources.
    if (committed_ && (committed_->stamp_.world != stamp.world || committed_->stamp_.config != stamp.config || committed_->stamp_.history != stamp.history)) {
        SetCommitted({}, 0);
    }
    return SceneResult::Ok;
}

SceneResult SceneTimeline::Prepare(const RootSnapshot& root, const std::vector<PreparedMesh>& products,
    const SceneResources& resources, std::shared_ptr<const ScenePublication>& result) const {
    return PrepareImpl(root, root.requiredLightCount, root.requiredLightVersion, products, resources, result);
}

SceneResult SceneTimeline::PrepareBorrowedWithPackedLights(const RootSnapshot& root, uint32_t packedLightCount,
    uint64_t packedLightVersion, const std::vector<PreparedMesh>& products,
    const SceneResources& resources, std::shared_ptr<const ScenePublication>& result) const {
    if (!packedLightVersion) { result.reset(); return SceneResult::IncoherentResources; }
    return PrepareImpl(root, packedLightCount, packedLightVersion, products, resources, result);
}

SceneResult SceneTimeline::PrepareImpl(const RootSnapshot& root, uint32_t requiredLightCount,
    uint64_t requiredLightVersion, const std::vector<PreparedMesh>& products,
    const SceneResources& resources, std::shared_ptr<const ScenePublication>& result) const {
    result.reset();
    if (!(root.stamp == current_) || !root.stamp.Valid()) return SceneResult::StaleRoot;
    if (root.instances.size() > UINT32_MAX) return SceneResult::InvalidSnapshot;
    for (const auto& receipt : resources)
        if (!(receipt.stamp == root.stamp) || !receipt.version || !receipt.owner) return SceneResult::IncoherentResources;
    const auto drawables = std::count_if(root.instances.begin(), root.instances.end(),
        [](const InstanceSnapshot& i) { return !i.completedEmptyStaticArea; });
    if (resources[GeometryTable].logicalCount != drawables || resources[Tlas].logicalCount != drawables)
        return SceneResult::IncoherentResources;
    if (requiredLightVersion && (resources[Lights].version != requiredLightVersion || resources[Lights].logicalCount != requiredLightCount))
        return SceneResult::IncoherentResources;
    // Index exact source keys and native slots once; sealing must not repeatedly
    // scan every product, selected mesh and predecessor for every current row.
    struct ProductEntry { const PreparedMesh* product; bool selected = false; };
    std::map<SourceKey, ProductEntry, SourceLess> productIndex;
    for (const auto& product : products)
        if (product.owner) productIndex.try_emplace(product.source, ProductEntry{ &product });
    std::map<uint32_t, const PublishedInstance*> previousBySlot;
    if (committed_)
        for (const auto& previous : committed_->Instances()) previousBySlot.emplace(previous.current.handle.slot, &previous);
    std::set<uint32_t> liveSlots;
    auto next = std::make_shared<ScenePublication>();
    next->stamp_ = root.stamp;
    next->predecessorSerial_ = committedSerial_;
    next->workBank_ = committed_ ? committed_->workBank_ ^ 1u : 0;
    next->resources_ = resources;
    next->instances_.reserve(root.instances.size());
    next->meshes_.reserve(std::min(root.instances.size(), products.size()));
    if (committed_) next->previousResources_ = std::make_shared<const SceneResources>(committed_->resources_);
    for (const auto& instance : root.instances) {
        if (instance.handle.world != root.stamp.world || !instance.handle.generation || instance.handle.slot == UINT32_MAX || !instance.source.Valid())
            return SceneResult::InvalidSnapshot;
        if (!liveSlots.insert(instance.handle.slot).second) return SceneResult::InvalidSnapshot;
        // Finite input matrices are part of capture admission, not worker repair.
        for (const auto* row : { instance.transform.row0, instance.transform.row1, instance.transform.row2 })
            for (size_t i = 0; i < 4; ++i) if (!std::isfinite(row[i])) return SceneResult::InvalidSnapshot;
        auto product = productIndex.find(instance.source);
        if (!instance.completedEmptyStaticArea && product == productIndex.end()) return SceneResult::MissingProduct;
        // Copy the receipt, retaining only owned immutable product bytes.
        if (!instance.completedEmptyStaticArea && !product->second.selected) {
            next->meshes_.push_back(*product->second.product);
            product->second.selected = true;
        }
        PublishedInstance row{ instance, instance.transform, false };
        if (committed_ && !instance.discontinuity && !instance.completedEmptyStaticArea) {
            auto previous = previousBySlot.find(instance.handle.slot);
            if (previous != previousBySlot.end() && !previous->second->current.completedEmptyStaticArea && previous->second->current.handle == instance.handle && previous->second->current.source == instance.source) {
                row.previous = previous->second->current.transform;
                row.continuous = true;
            }
        }
        next->instances_.push_back(row);
    }
    result = std::move(next);
    return SceneResult::Ok;
}

void CompiledMoverState::Set(uint32_t row, const InstanceSnapshot& value) {
    auto& rowState = rows.at(row);
    auto& current = rowState.instance;
    if (current.handle == value.handle && current.source == value.source &&
        std::memcmp(&current.transform, &value.transform, sizeof(value.transform)) == 0)
        return;
    const auto oldRevision = rowState.revision;
    if (oldRevision) {
        uint32_t pos = 0;
        while (newest[pos] != row) ++pos;
        for (; pos > 0; --pos) newest[pos] = newest[pos - 1];
    } else {
        for (uint32_t pos = changed++; pos > 0; --pos) newest[pos] = newest[pos - 1];
    }
    newest[0] = row;
    active -= current.handle.generation != 0;
    active += value.handle.generation != 0;
    current = value;
    rowState.revision = ++revision;
}

std::vector<uint32_t> CompiledMoverState::ChangesSince(uint64_t since) const {
    std::vector<uint32_t> result;
    for (uint32_t i = 0; i < changed && rows[newest[i]].revision > since; ++i)
        result.push_back(newest[i]);
    std::sort(result.begin(), result.end());
    return result;
}

PublishedInstance ScenePublication::FixedMover(uint32_t row) const {
    const auto& current = fixedMovers_->rows.at(row).instance;
    PublishedInstance result{current,current.transform,false};
    if (current.handle.generation && previousMovers_) {
        const auto& old = previousMovers_->rows.at(row).instance;
        if (old.handle == current.handle && old.source == current.source) {
            result.previous = old.transform;
            result.continuous = true;
        }
    }
    return result;
}

SceneResult SceneTimeline::PrepareFixedMap(RootStamp stamp,uint32_t lightCount,uint64_t lightVersion,
    const std::shared_ptr<const FixedMapSceneRows>& rows,const SceneResources& resources,
    std::shared_ptr<const ScenePublication>& result,std::shared_ptr<const CompiledMoverState> movers,uint32_t activeSkinDraws) const {
    result.reset();
    if(!stamp.Valid() || !(current_==stamp))return SceneResult::StaleRoot;
    if(!rows || !rows->drawables || rows->first.empty() || rows->first.size()!=rows->continuous.size() ||
       (committed_ && committed_->fixedMap_!=rows))return SceneResult::InvalidSnapshot;
    for(const auto &receipt:resources)
        if(!(receipt.stamp==stamp) || !receipt.version || !receipt.owner)return SceneResult::IncoherentResources;
    const auto previous = committed_ ? committed_->fixedMovers_ : nullptr;
    if ((movers ? movers->count : 0) != rows->moverSources.size() ||
        (movers && previous && movers->revision < previous->revision))
        return SceneResult::InvalidSnapshot;
    auto changed = movers ? movers->ChangesSince(previous ? previous->revision : 0)
                          : std::vector<uint32_t>{};
    for (uint32_t i : changed) {
        const auto& row = movers->rows[i].instance;
        if (row.handle.generation && (row.handle.world != stamp.world ||
            row.handle.slot == UINT32_MAX || !(row.source == rows->moverSources[i])))
            return SceneResult::InvalidSnapshot;
    }
    const uint32_t drawables = rows->drawables + (movers ? movers->active : 0) + activeSkinDraws;
    if(resources[GeometryTable].logicalCount!=drawables ||
       resources[Tlas].logicalCount!=drawables || !lightVersion ||
       resources[Lights].version!=lightVersion || resources[Lights].logicalCount!=lightCount)
        return SceneResult::IncoherentResources;
    auto next=std::make_shared<ScenePublication>();
    next->stamp_=stamp;
    next->predecessorSerial_=committedSerial_;
    next->workBank_=committed_?committed_->workBank_^1u:0;
    next->resources_=resources;
    next->fixedMap_=rows;
    next->fixedContinuous_=bool(committed_);
    next->fixedMovers_ = std::move(movers);
    next->previousMovers_ = previous;
    if (committed_ && !committed_->settlingMovers_.empty()) {
        const auto& settling = committed_->settlingMovers_;
        std::set_union(changed.begin(), changed.end(), settling.begin(), settling.end(),
                       std::back_inserter(next->changedMovers_));
    } else next->changedMovers_ = changed;
    next->settlingMovers_ = std::move(changed);
    result=std::move(next);
    return SceneResult::Ok;
}

uint64_t ScenePublication::IndexedRows() const noexcept {
    const auto origin = slotIndexOrigin_.lock();
    if (!origin || origin.get() != this || slotOrder_.size() != instances_.size()) return 0;
    // Public copies cannot inherit private origin. Even mutation through a
    // cast of the original public const view cannot make a stale index current.
    // N in-range, strictly increasing indexed slots also prove a permutation.
    uint32_t previous = 0;
    for (size_t i = 0; i < slotOrder_.size(); ++i) {
        const auto row = slotOrder_[i];
        if (row >= instances_.size()) return 0;
        const auto slot = instances_[row].current.handle.slot;
        if (i && slot <= previous) return 0;
        previous = slot;
    }
    return slotOrder_.size();
}

bool SceneTimeline::TryPrepareCurrentInstances(const std::shared_ptr<const void>& rootOwner,
    const RootSnapshot& root, const std::shared_ptr<const void>& preparedOwner,
    uint32_t packedLightCount, uint64_t packedLightVersion, const SceneResources& resources,
    std::unique_ptr<SceneInstancePreparation>& optional,
    std::shared_ptr<const ScenePublication>& result, SceneResult& status) const {
    if (!optional || !optional->Matches(rootOwner, root, preparedOwner)) return false;
    auto draft = std::move(optional); // Exclusive/single-use even on a gate failure.
    result.reset();
    auto fail = [&](SceneResult error) { status = error; return true; };
    if (!(root.stamp == current_) || !root.stamp.Valid()) return fail(SceneResult::StaleRoot);
    if (root.instances.size() > UINT32_MAX) return fail(SceneResult::InvalidSnapshot);
    for (const auto& receipt : resources)
        if (!(receipt.stamp == root.stamp) || !receipt.version || !receipt.owner) return fail(SceneResult::IncoherentResources);
    if (resources[GeometryTable].logicalCount != draft->drawables_ || resources[Tlas].logicalCount != draft->drawables_)
        return fail(SceneResult::IncoherentResources);
    if (!packedLightVersion || resources[Lights].version != packedLightVersion || resources[Lights].logicalCount != packedLightCount)
        return fail(SceneResult::IncoherentResources);
    // The actual accepted GPU predecessor is chosen now, never by a worker.
    // Older public/fallback publications retain the original map path.
    const auto indexOrigin = committed_ ? committed_->slotIndexOrigin_.lock() : std::shared_ptr<const ScenePublication>{};
    const bool indexedPrevious = indexOrigin && indexOrigin.get() == committed_.get() &&
        !indexOrigin.owner_before(committed_) && !committed_.owner_before(indexOrigin) &&
        committed_->slotOrder_.size() == committed_->instances_.size() &&
        committed_->IndexedRows() == committed_->instances_.size();
    std::map<uint32_t, const PublishedInstance*> previousBySlot;
    if (committed_ && !indexedPrevious)
        for (const auto& previous : committed_->Instances()) previousBySlot.emplace(previous.current.handle.slot, &previous);
    auto next = std::move(draft->publication_);
    next->stamp_ = root.stamp;
    next->predecessorSerial_ = committedSerial_;
    next->workBank_ = committed_ ? committed_->workBank_ ^ 1u : 0;
    next->resources_ = resources;
    if (committed_) next->previousResources_ = std::make_shared<const SceneResources>(committed_->resources_);
    for (size_t i = 0; i < next->instances_.size(); ++i) {
        auto& row = next->instances_[i];
        const auto& instance = row.current;
        if (instance.handle.world != root.stamp.world || !instance.handle.generation || instance.handle.slot == UINT32_MAX || !instance.source.Valid())
            return fail(SceneResult::InvalidSnapshot);
        // Integer uniqueness was proved over the private copied rows. Every
        // original finite operation remains at this same row/error boundary.
        for (const auto* values : { instance.transform.row0, instance.transform.row1, instance.transform.row2 })
            for (size_t c = 0; c < 4; ++c) if (!std::isfinite(values[c])) return fail(SceneResult::InvalidSnapshot);
        const auto group = draft->rowSource_[i];
        const auto product = draft->sourceMesh_[group];
        if (!instance.completedEmptyStaticArea && product == UINT32_MAX) return fail(SceneResult::MissingProduct);
        if (!instance.completedEmptyStaticArea && !draft->selected_[group]) {
            next->meshes_.push_back(draft->candidates_[product]);
            draft->selected_[group] = 1;
        }
        if (committed_ && !instance.discontinuity && !instance.completedEmptyStaticArea) {
            const PublishedInstance* previous = nullptr;
            if (indexedPrevious) {
                const auto& order = committed_->slotOrder_;
                auto found = std::lower_bound(order.begin(), order.end(), instance.handle.slot, [&](uint32_t ordinal, uint32_t slot) {
                    return committed_->instances_[ordinal].current.handle.slot < slot;
                });
                if (found != order.end() && committed_->instances_[*found].current.handle.slot == instance.handle.slot)
                    previous = &committed_->instances_[*found];
            } else {
                auto found = previousBySlot.find(instance.handle.slot);
                if (found != previousBySlot.end()) previous = found->second;
            }
            if (previous && !previous->current.completedEmptyStaticArea && previous->current.handle == instance.handle && previous->current.source == instance.source) {
                row.previous = previous->current.transform;
                row.continuous = true;
            }
        }
    }
    next->slotIndexOrigin_ = next; // Mint only after the final owner gate succeeds.
    result = std::move(next);
    status = SceneResult::Ok;
    return true;
}

SceneResult SceneTimeline::Record(std::shared_ptr<const ScenePublication> publication,
    const std::vector<std::shared_ptr<CpuWritableVersion>>& writes) {
    if (recording_) return SceneResult::Busy;
    if (flights_.size() >= capacity_) return SceneResult::Capacity;
    if (!publication || !(publication->stamp_ == current_) || publication->predecessorSerial_ != committedSerial_ ||
        (committed_ && publication->stamp_.root <= committed_->stamp_.root)) return SceneResult::StaleRoot;
    return ProtectRecording(std::move(publication), writes, false);
}

SceneResult SceneTimeline::RecordSubmittedRead(std::shared_ptr<const ScenePublication> publication) {
    if (recording_) return SceneResult::Busy;
    if (flights_.size() >= capacity_) return SceneResult::Capacity;
    if (!publication || publication->stamp_.world != current_.world ||
        publication->stamp_.config != current_.config || publication->stamp_.history != current_.history)
        return SceneResult::StaleRoot;
    const bool submitted = publication == committed_ || std::any_of(flights_.begin(), flights_.end(),
        [&](const Flight& f) { return f.completeScene && f.publication == publication; });
    if (!submitted) return SceneResult::StaleRoot;
    return ProtectRecording(std::move(publication), {}, true);
}

SceneResult SceneTimeline::ProtectRecording(std::shared_ptr<const ScenePublication> publication,
    const std::vector<std::shared_ptr<CpuWritableVersion>>& writes, bool submittedReadOnly) {
    std::vector<std::shared_ptr<CpuWritableVersion>> uses;
    auto addUses = [&](const SceneResources& resources) {
        for (const auto& resource : resources)
            if (resource.storage && std::find(uses.begin(), uses.end(), resource.storage) == uses.end()) uses.push_back(resource.storage);
    };
    addUses(publication->resources_);
    if (publication->previousResources_) addUses(*publication->previousResources_);
    for (size_t i = 0; i < writes.size(); ++i) {
        if (!writes[i] || !writes[i]->CanWrite(completed_) || writes[i]->valid_) return SceneResult::Busy;
        if (std::find(uses.begin(), uses.end(), writes[i]) == uses.end()) return SceneResult::IncoherentResources;
        for (size_t j = 0; j < i; ++j) if (writes[i] == writes[j]) return SceneResult::Busy;
    }
    for (const auto& resource : publication->resources_) {
        if (!resource.storage) continue;
        const bool writing = std::find(writes.begin(), writes.end(), resource.storage) != writes.end();
        if (!writing && !resource.storage->Matches(resource.version)) return SceneResult::IncoherentResources;
        for (const auto& other : publication->resources_)
            if (other.storage == resource.storage && other.version != resource.version) return SceneResult::IncoherentResources;
    }
    if (publication->previousResources_)
        for (const auto& resource : *publication->previousResources_)
            if (resource.storage && !resource.storage->Matches(resource.version)) return SceneResult::IncoherentResources;
    // Allocate/copy before changing protection state.
    writes_ = writes;
    uses_ = std::move(uses);
    recording_ = std::move(publication);
    for (const auto& use : uses_) ++use->recordedUsers_;
    rejected_ = false;
    submittedReadOnly_ = submittedReadOnly;
    return SceneResult::Ok;
}

void SceneTimeline::Discard() {
    for (const auto& use : uses_) --use->recordedUsers_;
    uses_.clear();
    writes_.clear();
    recording_.reset();
    rejected_ = false;
    submittedReadOnly_ = false;
}

SceneResult SceneTimeline::Submit(uint64_t serial, bool completeScene) {
    if (warmCheckpointActive_) return SceneResult::InvalidSubmission;
    if (!recording_ || !serial || serial <= submitted_) return SceneResult::InvalidSubmission;
    const bool accept = completeScene && !submittedReadOnly_ && !rejected_ && recording_->stamp_ == current_ && recording_->predecessorSerial_ == committedSerial_;
    // Even rejected submitted commands retain current AND previous readers.
    // Capacity is reserved before recording/submission, so successful submission
    // cannot lose its owners to a bookkeeping allocation failure.
    flights_.push_back({ serial, recording_, accept });
    for (const auto& use : uses_) {
        --use->recordedUsers_;
        use->lastUse_ = serial;
    }
    for (const auto& write : writes_) {
        write->valid_ = accept;
        if (accept) {
            write->content_ = recording_->stamp_;
            for (const auto& resource : recording_->resources_)
                if (resource.storage == write) write->contentVersion_ = resource.version;
        }
    }
    submitted_ = serial;
    if (accept) SetCommitted(recording_, serial);
    writes_.clear();
    uses_.clear();
    recording_.reset();
    rejected_ = false;
    submittedReadOnly_ = false;
    return accept ? SceneResult::Ok : SceneResult::SubmittedWithoutCommit;
}

size_t SceneTimeline::Retire(uint64_t completedSerial, size_t budget) {
    if (warmCheckpointActive_ && !warmRetirementAllowed_) return 0;
    // Only an observed submission can be a completion watermark.
    completed_ = std::max(completed_, std::min(completedSerial, submitted_));
    size_t count = 0;
    while (count < flights_.size() && count < budget && flights_[count].serial <= completed_) ++count;
    flights_.erase(flights_.begin(), flights_.begin() + count);
    return count;
}

} // namespace renderer_clean
