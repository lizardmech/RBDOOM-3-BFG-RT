// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "GpuContract.h"
#include <array>
#include <memory>
#include <vector>

namespace renderer_clean {

struct InstanceHandle {
    uint64_t world = 0;
    uint32_t slot = UINT32_MAX;
    uint64_t generation = 0;
    bool operator==(const InstanceHandle& b) const { return world == b.world && slot == b.slot && generation == b.generation; }
};
bool NextGeneration(uint64_t current, uint64_t& next);

// Frontend single-writer slot incarnations. No native engine pointers or GPU IDs.
class InstanceRegistry {
    struct Slot { uint64_t generation = 0; bool live = false; };
    uint64_t world_ = 0;
    std::vector<Slot> slots_;
public:
    explicit InstanceRegistry(uint32_t capacity) : slots_(capacity) {}
    bool BeginWorld(uint64_t world);
    InstanceHandle Add(uint32_t nativeSlot);
    bool Remove(InstanceHandle);
    bool Contains(InstanceHandle) const;
};

struct SourceKey {
    uint64_t asset = 0, reload = 0, topology = 0;
    bool operator==(const SourceKey& b) const { return asset == b.asset && reload == b.reload && topology == b.topology; }
    bool Valid() const { return asset && reload && topology; }
};
struct RootStamp {
    uint64_t world = 0, config = 0, history = 0, root = 0, membership = 0;
    bool operator==(const RootStamp& b) const {
        return world == b.world && config == b.config && history == b.history && root == b.root && membership == b.membership;
    }
    bool Valid() const { return world && config && history && root && membership; }
};
struct InstanceSnapshot {
    InstanceHandle handle;
    SourceKey source;
    gpu::Affine transform{};
    bool discontinuity = false;
    // Logical membership survives without a drawable mesh/TLAS entry.
    bool completedEmptyStaticArea = false;
};
struct RootSnapshot {
    RootStamp stamp;
    std::vector<InstanceSnapshot> instances;
    // Optional producer-owned native light contract. Zero version preserves
    // earlier callers; enabled capture includes the complete empty set too.
    uint64_t requiredLightVersion = 0;
    uint32_t requiredLightCount = 0;
};
struct PreparedMesh { SourceKey source; std::shared_ptr<const void> owner; };

// A receipt proves only the host transaction's matching root/version/count and
// ownership. GPU byte contents, descriptor layouts and AS barriers are later gates.
enum ResourcePart : size_t { GeometryTable, Materials, Lights, Tlas, ResourcePartCount };
class CpuWritableVersion;
struct ResourceReceipt {
    RootStamp stamp;
    uint64_t version = 0;
    uint32_t logicalCount = 0;
    std::shared_ptr<const void> owner; // Aggregate owner must retain child BLAS/images/inputs too.
    std::shared_ptr<CpuWritableVersion> storage; // Optional for CPU-writable physical versions.
};
using SceneResources = std::array<ResourceReceipt, ResourcePartCount>;

// CPU-write protection is separate from GPU ordered history reuse.
class CpuWritableVersion {
    friend class SceneTimeline;
    uint64_t lastUse_ = 0;
    uint32_t recordedUsers_ = 0;
    uint32_t committedUsers_ = 0;
    bool valid_ = false;
    RootStamp content_{};
    uint64_t contentVersion_ = 0;
public:
    const uint64_t allocationGeneration;
    explicit CpuWritableVersion(uint64_t generation) : allocationGeneration(generation) {}
    CpuWritableVersion(const CpuWritableVersion&) = delete;
    CpuWritableVersion& operator=(const CpuWritableVersion&) = delete;
    bool CanWrite(uint64_t completed) const { return allocationGeneration && !recordedUsers_ && !committedUsers_ && lastUse_ <= completed; }
    bool BeginWrite(uint64_t completed) {
        if (!CanWrite(completed)) return false;
        valid_ = false; content_ = {}; contentVersion_ = 0; return true;
    }
    bool ValidFor(RootStamp stamp) const { return valid_ && content_ == stamp; }
    bool Matches(uint64_t version) const { return valid_ && version && contentVersion_ == version; }
};

enum class SceneResult { Ok, InvalidSnapshot, StaleRoot, MissingProduct, IncoherentResources, Busy, Capacity, InvalidSubmission, SubmittedWithoutCommit };
struct PublishedInstance {
    InstanceSnapshot current;
    gpu::Affine previous{};
    bool continuous = false;
};

namespace connected { class FramePreparation; }
class ScenePublication;
class SceneInstancePreparation;
// Source-job lookup over copied source keys and immutable owner references.
// This public builder grants no authority to bypass current publication gates.
class SceneMeshPreparation final {
    friend class SceneInstancePreparation;
    const RootSnapshot* snapshot_ = nullptr;
    RootStamp stamp_;
    std::vector<PreparedMesh> candidates_;
    std::vector<uint32_t> order_;
    uint64_t workspaceBytes_ = 0;
    SceneMeshPreparation() = default;
public:
    SceneMeshPreparation(const SceneMeshPreparation&) = delete;
    SceneMeshPreparation& operator=(const SceneMeshPreparation&) = delete;
    static uint64_t RequiredBytes(uint64_t rows) noexcept;
    static std::unique_ptr<SceneMeshPreparation> Build(const RootSnapshot&,
        std::vector<PreparedMesh>, uint64_t maxRows, uint64_t maxBytes) noexcept;
    uint64_t WorkspaceBytes() const noexcept { return workspaceBytes_; }
};
// Exclusive final publication storage. Only the joined normal preparation path
// can bind its private queued snapshot and exact completed prepared owner.
// Public builds/copies/transplants never inherit that binding.
class SceneInstancePreparation final {
    friend class SceneTimeline;
    friend class connected::FramePreparation;
    const RootSnapshot* snapshot_ = nullptr;
    RootStamp stamp_;
    std::weak_ptr<const void> root_, prepared_;
    std::shared_ptr<ScenePublication> publication_;
    std::vector<uint32_t> rowSource_, sources_, sourceMesh_;
    std::vector<uint8_t> selected_;
    std::vector<PreparedMesh> candidates_;
    uint64_t workspaceBytes_ = 0, meshWorkspaceBytes_ = 0;
    uint32_t drawables_ = 0;
    bool bound_ = false;
    SceneInstancePreparation() = default;
    bool Bind(const std::shared_ptr<const void>& root, const RootSnapshot&,
        const std::shared_ptr<const void>& prepared, std::unique_ptr<SceneMeshPreparation>) noexcept;
public:
    SceneInstancePreparation(const SceneInstancePreparation&) = delete;
    SceneInstancePreparation& operator=(const SceneInstancePreparation&) = delete;
    static uint64_t RequiredBytes(uint64_t rows) noexcept;
    static std::unique_ptr<SceneInstancePreparation> Build(const RootSnapshot&,
        uint64_t maxRows, uint64_t maxBytes) noexcept;
    bool Matches(const std::shared_ptr<const void>& root, const RootSnapshot&,
        const std::shared_ptr<const void>& prepared) const noexcept;
    uint64_t Rows() const noexcept;
    uint64_t WorkspaceBytes() const noexcept { return workspaceBytes_; }
    uint64_t MeshWorkspaceBytes() const noexcept { return meshWorkspaceBytes_; }
    uint32_t DrawableCount() const noexcept { return drawables_; }
    uint64_t MeshCandidates() const noexcept { return candidates_.size(); }
    uint64_t SourceGroups() const noexcept { return sources_.size(); }
};

// Immutable per-view handle. A native change copies only this bounded mover
// state. The recency order lets skipped views and rejected roots catch up
// without a journal scan or inspecting unchanged native entities.
struct CompiledMoverState {
    static constexpr uint32_t LegacyCapacity = 64;
    struct Row {
        InstanceSnapshot instance;
        uint64_t revision = 0;
    };
    explicit CompiledMoverState(uint32_t size)
        : count(size), rows(size), newest(size) {}
    const uint32_t count;
    std::vector<Row> rows;
    std::vector<uint32_t> newest;
    uint64_t revision = 0;
    uint32_t active = 0, changed = 0;
    void Set(uint32_t row, const InstanceSnapshot&);
    std::vector<uint32_t> ChangesSince(uint64_t) const;
};

struct FixedMapSceneRows {
    std::vector<PublishedInstance> first, continuous;
    std::vector<PreparedMesh> meshes;
    uint32_t drawables = 0;
    std::vector<SourceKey> moverSources;
    std::vector<uint32_t> moverDraws;
    uint32_t doorCheckRow = UINT32_MAX;
    uint32_t firstCasingPoolEvidence=UINT32_MAX, endCasingPoolEvidence=UINT32_MAX;
    std::array<uint32_t,3> propProbeRows{UINT32_MAX,UINT32_MAX,UINT32_MAX};
};

class ScenePublication {
    friend class SceneTimeline;
    friend class SceneInstancePreparation;
    RootStamp stamp_;
    uint64_t predecessorSerial_ = 0;
    uint32_t workBank_ = 0;
    std::vector<PublishedInstance> instances_;
    std::shared_ptr<const FixedMapSceneRows> fixedMap_;
    bool fixedContinuous_ = false;
    std::shared_ptr<const CompiledMoverState> fixedMovers_, previousMovers_;
    std::vector<uint32_t> changedMovers_, settlingMovers_;
    // Private index transferred from final worker storage; no predecessor pin.
    std::vector<uint32_t> slotOrder_;
    std::weak_ptr<const ScenePublication> slotIndexOrigin_;
    std::vector<PreparedMesh> meshes_;
    SceneResources resources_;
    // Only the immediately required resources, never a predecessor publication.
    std::shared_ptr<const SceneResources> previousResources_;
public:
    RootStamp Stamp() const { return stamp_; }
    uint64_t PredecessorSerial() const { return predecessorSerial_; }
    uint32_t WorkBank() const { return workBank_; }
    uint32_t HistoryBank() const { return workBank_ ^ 1u; }
    PublishedInstance FixedMover(uint32_t row) const;
    const std::vector<uint32_t>& ChangedMovers() const noexcept { return changedMovers_; }
    uint32_t ActiveMovers() const noexcept { return fixedMovers_ ? fixedMovers_->active : 0; }
    const std::vector<PublishedInstance>& Instances() const {
        return fixedMap_ ? (fixedContinuous_ ? fixedMap_->continuous : fixedMap_->first) : instances_;
    }
    uint64_t IndexedRows() const noexcept;
};

// Render-thread single writer, one recording candidate, one graphics queue.
// Submit is called only after actual submission success; submitted auxiliary work
// uses completeScene=false. Discard is a promise commands can never execute.
class SceneTimeline {
    struct Flight {
        uint64_t serial;
        std::shared_ptr<const ScenePublication> publication;
        bool completeScene;
    };
    size_t capacity_;
    RootStamp current_{};
    uint64_t submitted_ = 0, committedSerial_ = 0, completed_ = 0;
    std::shared_ptr<const ScenePublication> committed_, recording_;
    std::vector<std::shared_ptr<CpuWritableVersion>> writes_;
    std::vector<std::shared_ptr<CpuWritableVersion>> uses_;
    std::vector<Flight> flights_;
    bool rejected_ = false, submittedReadOnly_ = false;
    bool warmCheckpointActive_ = false;
    bool warmRetirementAllowed_ = false;
    SceneResult ProtectRecording(std::shared_ptr<const ScenePublication>,
        const std::vector<std::shared_ptr<CpuWritableVersion>>&, bool submittedReadOnly);
    // Pins only current resources, not a chain of predecessor publications.
    void SetCommitted(std::shared_ptr<const ScenePublication>, uint64_t serial);
    SceneResult PrepareImpl(const RootSnapshot&, uint32_t requiredLightCount, uint64_t requiredLightVersion,
        const std::vector<PreparedMesh>&, const SceneResources&,
        std::shared_ptr<const ScenePublication>& result) const;
public:
    explicit SceneTimeline(size_t inFlightCapacity) : capacity_(inFlightCapacity) { flights_.reserve(capacity_); }
    ~SceneTimeline(); // Caller must first discard commands and drain/tear down GPU work.
    SceneTimeline(const SceneTimeline&) = delete;
    SceneTimeline& operator=(const SceneTimeline&) = delete;
    // A single never-executed warm recording may restore only its prospective
    // stamp/writable validity. Flights and accepted readers are never copied or
    // released. The caller must destroy the sole command segment before abort.
    class WarmCheckpoint {
        friend class SceneTimeline;
        SceneTimeline *owner_ = nullptr;
        std::shared_ptr<CpuWritableVersion> storage_;
        RootStamp current_{}, content_{};
        uint64_t completed_ = 0, submitted_ = 0, committedSerial_ = 0, contentVersion_ = 0;
        bool valid_ = false, rejected_ = false, submittedReadOnly_ = false;
    public:
        WarmCheckpoint() = default;
        WarmCheckpoint(const WarmCheckpoint&) = delete;
        WarmCheckpoint& operator=(const WarmCheckpoint&) = delete;
    };
    bool BeginWarmRecording(const std::shared_ptr<CpuWritableVersion>&, uint64_t completed,
                            WarmCheckpoint&) noexcept;
    bool AbortWarmRecording(WarmCheckpoint&) noexcept;
    bool AcceptWarmRecording(WarmCheckpoint&) noexcept;
    // Only at the original post-capture Record gate. Completed flights may now
    // retire even if this optional recording is subsequently abandoned.
    bool AllowWarmRetirement(WarmCheckpoint&) noexcept;
    // Root IDs increase across worlds/configs. Reusing a stamp cannot change bytes.
    SceneResult Capture(RootStamp);
    SceneResult Prepare(const RootSnapshot&, const std::vector<PreparedMesh>&, const SceneResources&,
        std::shared_ptr<const ScenePublication>& result) const;
    // Synchronously borrows capture rows while validating an explicit packed
    // light publication. Version must be nonzero, including an empty light set.
    // The returned publication owns its rows; no snapshot reference is retained.
    SceneResult PrepareBorrowedWithPackedLights(const RootSnapshot&, uint32_t packedLightCount,
        uint64_t packedLightVersion, const std::vector<PreparedMesh>&, const SceneResources&,
        std::shared_ptr<const ScenePublication>& result) const;
    // False is an optional authority miss: caller runs the original Prepare
    // gate. True consumes exclusive storage, including on a validation failure.
    // Resource, numeric and actual accepted-predecessor checks remain here.
    bool TryPrepareCurrentInstances(const std::shared_ptr<const void>& rootOwner,
        const RootSnapshot&, const std::shared_ptr<const void>& preparedOwner,
        uint32_t packedLightCount, uint64_t packedLightVersion, const SceneResources&,
        std::unique_ptr<SceneInstancePreparation>&,
        std::shared_ptr<const ScenePublication>& result, SceneResult& status) const;
    SceneResult PrepareFixedMap(RootStamp, uint32_t lightCount, uint64_t lightVersion,
        const std::shared_ptr<const FixedMapSceneRows>&, const SceneResources&,
        std::shared_ptr<const ScenePublication>&, std::shared_ptr<const CompiledMoverState> movers = {},
        uint32_t activeSkinDraws = 0) const;
    SceneResult Record(std::shared_ptr<const ScenePublication>, const std::vector<std::shared_ptr<CpuWritableVersion>>& writes = {});
    // An explicit physical read of an actually submitted complete publication.
    // Keeps its original root/receipts and shares the same bounded fence ledger.
    // Cannot commit a scene, even if Submit is mistakenly passed completeScene=true.
    // Source must still be committed or have a pending complete-scene receipt;
    // unsubmitted/discarded sources and cross-world/config/history reads reject.
    SceneResult RecordSubmittedRead(std::shared_ptr<const ScenePublication>);
    void Reject() { rejected_ = true; }
    void Discard();
    SceneResult Submit(uint64_t serial, bool completeScene);
    // A polled same-queue completion watermark; never waits or allocates versions.
    size_t Retire(uint64_t completedSerial, size_t releaseBudget);
    std::shared_ptr<const ScenePublication> Committed() const { return committed_; }
    size_t InFlight() const { return flights_.size(); }
    // Logical submission-ledger extents; no publication or writable owner escapes.
    static constexpr size_t FlightEntryBytes() noexcept { return sizeof(Flight); }
    size_t FlightCapacity() const noexcept { return flights_.capacity(); }
    uint64_t CommittedSerial() const { return committedSerial_; }
};

} // namespace renderer_clean
