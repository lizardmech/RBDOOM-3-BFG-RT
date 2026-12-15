// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Prepared native products only. Reuses the tested NVRHI consumer without the
// finite test runner, source loader, synthetic geometry or legacy packer.
#include "CompiledDecalRows.h"
#include "StaticWorldPrepare.h"
#include "UnifiedRigidScene.h"
#include "UnifiedSkinnedScene.h"
#include "../RenderLog.h"
#include "runtime/OfflineRun.h"
struct StaticGpuSpan {
  std::shared_ptr<const native_frontend::Products> certificate;
  std::shared_ptr<const SceneInput> source;
  uint32_t vertexBase = 0, indexBase = 0, triangleBase = 0, materialBase = 0,
           preparedIndexCount = 0;
  bool rigid = false;
};
struct StaticGpuPlan {
  std::vector<StaticGpuSpan> spans;
  std::shared_ptr<SceneInput> arena;
  renderer_clean::CompiledDecalRowPlan decalLayout;
  std::vector<cg::Uint4> decalRows;
  std::shared_ptr<const renderer_clean::PreparedStaticWorld> prepared;
  uint32_t memberCapacity;
  uint32_t instanceCapacity = 0, rigidCapacity = 0, geometryCapacity = 0;
  uint32_t rigidGeometryCapacity = 0, rigidFactCapacity = 0;
  bool unifiedRigidArena = false;
  bool unifiedSkinnedArena = false;
  renderer_clean::UnifiedSkinnedArenaLimits unifiedSkinnedLimits{};
  renderer_clean::RigidArenaLimits sourceCapacity;
  uint32_t rgbaMaterialVersions=0;
  uint64_t rgbaMaterialMetadataLimit=0; // Explicit logical CPU commit-container scope.
  renderer_clean::StaticPrepareLimits::SkinCapacity skinCapacity;
  uint64_t world;
  uint64_t ownedPayloadBytes = 0;
  StaticGpuPlan(const renderer_clean::OwnedNativeRoot &root,
                std::shared_ptr<const renderer_clean::PreparedStaticWorld> data,
                uint32_t width, uint32_t height,
                const renderer_clean::StaticPrepareLimits *limits = nullptr)
      : prepared(std::move(data)),
        memberCapacity(uint32_t(root.products.size())),
        world(root.snapshot.stamp.world) {
    Check(prepared && !prepared->baseStorage && !prepared->catalogue &&
              !prepared->externalMaterials && renderer_clean::StaticPreparationMatches(root, *prepared),
          "Current prepared static product required");
    if (limits) {
      skinCapacity=limits->skin;
      sourceCapacity=limits->rigidArena;
      rgbaMaterialVersions=limits->rgbaMaterialVersions;
      rgbaMaterialMetadataLimit=limits->payloadBytes;
      Check(!rgbaMaterialVersions || rgbaMaterialVersions>=3,"RGBA material version capacity must be zero or at least three");
      if(sourceCapacity.Enabled()) {
        Check(prepared->objectLocalRigid,"Rigid source arena requires object-local geometry");
        const auto e=renderer_clean::CheckRigidArena(root.snapshot.stamp,sourceCapacity,
                        prepared->compact.extent,prepared->indices.size());
        if(e)throw e;
      }
      Check(limits->members && limits->surfaces &&
                limits->members < 0x800000u &&
                limits->surfaces < 0x800000u - limits->members,
            "Explicit instance/rigid capacities exceed retained address space");
      memberCapacity = uint32_t(limits->members);
      instanceCapacity = uint32_t(limits->members + limits->surfaces);
      rigidCapacity = uint32_t(limits->surfaces);
      Check(prepared->geometries.size() <= UINT32_MAX - rigidCapacity,
            "Explicit geometry capacity overflow");
      geometryCapacity = uint32_t(prepared->geometries.size()) + rigidCapacity;
    }
    Check(width && height && uint64_t(width) * height <= UINT32_MAX,
          "Current render extent overflow");
    arena = std::make_shared<SceneInput>(SceneInput::NativeTag{});
    arena->engineSource = true;
    arena->width = width;
    arena->height = height;
    arena->pixels = width * height;
    arena->phaseCount = 1;
    arena->lightCount = 0;
    arena->materialCount = prepared->geometryCounts.responseCount;
    arena->counts = prepared->geometryCounts;
    arena->raw = prepared->raw;
    arena->indices = prepared->indices;
    arena->facts = prepared->facts;
    arena->policies = prepared->policies;
    arena->pools[0] = prepared->compact;
    if (prepared->objectLocalRigid)
      arena->pools[2] = prepared->compact;
    if(sourceCapacity.Enabled())
      arena->pools[2]=renderer_clean::RigidArenaPool(sourceCapacity,prepared->compact.extent);
    arena->responses[0] = prepared->responses;
    arena->coverage[0] = prepared->coverage;
    arena->skyMaterialFlags = prepared->skyMaterialFlags;
    arena->positions.resize(prepared->compact.extent);
    for (size_t i = 0; i < arena->positions.size(); ++i)
      std::memcpy(&arena->positions[i],
                  reinterpret_cast<const uint8_t *>(arena->raw.data()) +
                      prepared->compact.streams[0].offset + i * 12,
                  12);
    for (const auto &fact : prepared->facts) {
      arena->materials.push_back(fact.materialIndex);
      arena->classes.push_back(fact.triangleClassAndFlags);
    }
    arena->explicitNativeSampler = prepared->hasSampler;
    arena->nativeSampler = prepared->sampler;
    for (const auto &texture : prepared->textures) {
      SceneInput::NativeTexture t;
      t.width = texture.source->width;
      t.height = texture.source->height;
      t.rgba = texture.rgba32f;
      if (!texture.source->packed.empty())
        t.packedSource = texture.source;
      arena->nativeTextures.push_back(std::move(t));
    }
    arena->candidate = {1,
                        uint32_t(prepared->instances.size()),
                        arena->materialCount,
                        uint32_t(prepared->stamp.root),
                        {uint32_t(prepared->facts.size()), 0, 0, 0}};
    if (prepared->objectLocalRigid) {
      const size_t uniqueEnd = prepared->draws.size() - prepared->compiledSharedDraws.size() -
          prepared->CompiledSkinDrawCount();
      for (size_t i = 0; i < uniqueEnd; ++i) {
        const auto& draw = prepared->draws[i];
        if (draw.indexCount) {
          StaticGpuSpan span;
          span.certificate = prepared->members.at(draw.parent).certificate;
          span.indexBase = draw.firstIndex;
          span.triangleBase = draw.firstTriangle;
          span.preparedIndexCount = draw.indexCount;
          span.rigid = draw.rigid;
          spans.push_back(std::move(span));
        }
      }
    } else
      for (const auto &member : prepared->members)
        if (member.triangleCount) {
          StaticGpuSpan span{member.certificate,   {},
                             member.firstVertex,   member.firstIndex,
                             member.firstTriangle, 0};
          span.preparedIndexCount = member.indexCount;
          spans.push_back(std::move(span));
        }
    auto count = [&](const auto &v) {
      const uint64_t bytes =
          uint64_t(v.capacity()) *
          sizeof(typename std::decay_t<decltype(v)>::value_type);
      Check(bytes <= UINT64_MAX - ownedPayloadBytes,
            "CPU GPU-plan extent overflow");
      ownedPayloadBytes += bytes;
    };
    count(spans);
    count(arena->positions);
    count(arena->raw);
    count(arena->indices);
    count(arena->facts);
    count(arena->policies);
    count(arena->materials);
    count(arena->classes);
    count(arena->skyMaterialFlags);
    count(arena->nativeTextures);
    for (unsigned i = 0; i < 2; ++i) {
      count(arena->responses[i]);
      count(arena->coverage[i]);
    }
    for (const auto &texture : arena->nativeTextures)
      count(texture.rgba);
  }
};
struct StaticGpuLayout {
  std::vector<cg::SceneInstance> instances;
  std::vector<cg::SceneGeometry> geometries;
  std::vector<cg::CandidateRoute> routes;
  std::vector<cg::AlphaRoute> alpha;
  std::vector<size_t> source;
  StaticGpuLayout(const renderer_clean::OwnedNativeRoot &root,
                  const StaticGpuPlan &plan)
      :StaticGpuLayout(root,plan,root.preparedStatic?root.preparedStatic:plan.prepared) {}
  StaticGpuLayout(const renderer_clean::OwnedNativeRoot &root,
                  const StaticGpuPlan &plan,
                  const std::shared_ptr<const renderer_clean::PreparedStaticWorld> &p) {
    Check(bool(p),"Current source metadata is missing");
    const auto &catalogue=p->catalogue?p->catalogue:p;
    Check(p && (catalogue == plan.prepared || catalogue->baseStorage == plan.prepared) &&
              renderer_clean::StaticPreparationMatches(root, *p),
          "Current prepared static geometry required");
    instances = p->instances;
    geometries = p->geometries;
    routes = p->routes;
    alpha = p->alpha;
    size_t next = 0;
    std::vector<size_t> sourcePrefix;
    if(p->objectLocalRigid && p->catalogue){
      sourcePrefix.resize(catalogue->draws.size());size_t count=0;
      for(size_t i=0;i<sourcePrefix.size();++i){sourcePrefix[i]=count;count+=catalogue->draws[i].indexCount!=0;}
    }
    if (p->objectLocalRigid)
      for (size_t i = 0; i < p->draws.size(); ++i) {
        const auto &draw = p->draws[i];
        if (!draw.indexCount || (p->unifiedSkinDrawBase != cg::Absent && i >= p->unifiedSkinDrawBase)) {
          source.push_back(SIZE_MAX);
          continue;
        }
        if (!p->catalogue) {
          const auto uniqueEnd = p->draws.size() - p->compiledSharedDraws.size() -
              p->CompiledSkinDrawCount();
          if (i >= uniqueEnd) source.push_back(source.at(p->compiledSharedDraws[i - uniqueEnd]));
          else source.push_back(next++);
          continue;
        }
        const auto ordinal = p->sourceDraws.at(i);
        Check(ordinal < catalogue->draws.size(),
              "Source draw outside catalogue");
        source.push_back(sourcePrefix[ordinal]);
      }
    else
      for (const auto &member : plan.prepared->members)
        source.push_back(member.triangleCount ? next++ : SIZE_MAX);
  }
};
static nvrhi::BufferHandle StaticSceneBuffer(OfflineContext &context,
                                             const char *name, uint64_t bytes,
                                             bool constant = false,
                                             bool asInput = false) {
  nvrhi::BufferDesc d;
  d.byteSize = std::max(uint64_t(16), bytes);
  d.debugName = name;
  d.isConstantBuffer = constant;
  d.canHaveRawViews = !constant;
  d.canHaveUAVs = !constant;
  d.isAccelStructBuildInput = asInput;
  d.initialState = constant ? nvrhi::ResourceStates::ConstantBuffer
                            : nvrhi::ResourceStates::ShaderResource;
  d.keepInitialState = true;
  auto b = context.device->createBuffer(d);
  Check(b != nullptr, "Static scene buffer allocation failed");
  return b;
}
// Fixed, append-only rigid payload. Existing prefixes are never rewritten.
// Static pool/indices keep their original storage and addressing.
inline void CreateRigidArena(OfflineResources &r,const StaticGpuPlan &plan,
                              nvrhi::ICommandList *cmd) {
  if(!plan.sourceCapacity.Enabled())return;
  const auto &pool=r.input.pools[2];
  const uint64_t indices=uint64_t(plan.sourceCapacity.indices)*4;
  Check(pool.bytes<=r.context.properties.limits.maxStorageBufferRange &&
            indices<=r.context.properties.limits.maxStorageBufferRange &&
            uint64_t(plan.sourceCapacity.vertices)*48<=r.context.properties.limits.maxStorageBufferRange,
        "Rigid arena exceeds device storage-buffer range");
  auto raw=StaticSceneBuffer(r.context,"append-only rigid compact arena",pool.bytes,false,true);
  auto index=StaticSceneBuffer(r.context,"append-only rigid index arena",indices,false,true);
  r.buffers.emplace("rigidRaw",raw);r.buffers.emplace("rigidIndices",index);
  const uint64_t required=r.context.device->getBufferMemoryRequirements(raw).size+
      r.context.device->getBufferMemoryRequirements(index).size+
      r.context.device->getBufferMemoryRequirements(r.B("hot2")).size;
  if(required>plan.sourceCapacity.bytes)
    throw renderer_clean::AdmissionError{renderer_clean::AdmissionCode::GpuBudgetExceeded,plan.prepared->stamp,{},
        required,plan.sourceCapacity.bytes,"Rigid arena requirements exceed its explicit byte scope after allocation",
        "Supply an explicit arena reservation; no scene is published"};
  if(!plan.unifiedRigidArena) {
    for(uint32_t a=0;a<cg::AttributeCount;++a) {
      const auto &from=plan.prepared->compact.streams[a];
      if(from.offset==cg::Absent)continue;
      // Static-area normal UV stays in raw1/pool0. The immutable rigid source
      // arena keeps base UVs; current per-surface UV matrices use versioned planes.
      if(a==cg::NormalUv && pool.streams[a].offset==cg::Absent)continue;
      Check(pool.streams[a].offset!=cg::Absent,"Rigid arena stream layout mismatch");
      cmd->copyBuffer(raw,pool.streams[a].offset,r.B("raw1"),from.offset,uint64_t(from.count)*from.stride);
    }
    cmd->copyBuffer(index,0,r.B("indices1"),0,plan.prepared->indices.size()*4);
  }
}
struct StaticGpuBlas {
  std::shared_ptr<OfflineResources> arena;
  nvrhi::rt::AccelStructHandle as;
  std::vector<nvrhi::rt::GeometryDesc> geometries;
  StaticGpuBlas(std::shared_ptr<OfflineResources> r, const StaticGpuSpan &span,
                nvrhi::ICommandList *cmd,
                 bool batched = false, bool deferBuild = false,
                 uint32_t vertexCount = 0)
      : arena(std::move(r)) {
    if (!batched && !deferBuild) {
      cmd->setBufferState(arena->B("raw1"),
                          nvrhi::ResourceStates::AccelStructBuildInput);
      cmd->setBufferState(arena->B("indices1"),
                          nvrhi::ResourceStates::AccelStructBuildInput);
      cmd->commitBarriers();
      VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
      VkCommandBuffer native =
          cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer);
      vkCmdPipelineBarrier(
          native, VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &b, 0,
          nullptr, 0, nullptr);
    }
    nvrhi::rt::GeometryTriangles t;
    const bool dedicated=span.rigid && arena->buffers.count("rigidRaw");
    t.vertexBuffer = arena->B(dedicated?"rigidRaw":"raw1");
    t.vertexOffset = arena->input.pools[dedicated?2:0].streams[0].offset;
    t.vertexStride = 12;
    t.vertexCount = vertexCount?vertexCount:uint32_t(arena->input.positions.size());
    t.vertexFormat = nvrhi::Format::RGB32_FLOAT;
    t.indexBuffer = arena->B(dedicated?"rigidIndices":"indices1");
    t.indexOffset = uint64_t(span.indexBase) * 4;
    t.indexCount = span.preparedIndexCount
                       ? span.preparedIndexCount
                       : uint32_t(span.source->indices.size());
    t.indexFormat = nvrhi::Format::R32_UINT;
    nvrhi::rt::AccelStructDesc d;
    const uint32_t triangles = t.indexCount / 3;
    const uint32_t chunkSize = span.rigid ? triangles : 256;
    for (uint32_t first = 0; first < triangles; first += chunkSize) {
      auto chunk = t;
      chunk.indexOffset = t.indexOffset + uint64_t(first) * 12;
      chunk.indexCount = std::min(chunkSize, triangles - first) * 3;
      nvrhi::rt::GeometryDesc g;
      g.setTriangles(chunk);
      geometries.push_back(g);
      d.addBottomLevelGeometry(g);
    }
    d.setBuildFlags(nvrhi::rt::AccelStructBuildFlags::PreferFastTrace);
    as = arena->context.device->createAccelStruct(d);
    Check(as != nullptr, "Native member BLAS exhausted");
    if(!deferBuild)Build(cmd);
    if (!batched && !deferBuild) {
      cmd->setBufferState(arena->B("raw1"),
                          nvrhi::ResourceStates::ShaderResource);
      cmd->setBufferState(arena->B("indices1"),
                          nvrhi::ResourceStates::ShaderResource);
      cmd->commitBarriers();
    }
  }
  void Build(nvrhi::ICommandList *cmd) {
    cmd->buildBottomLevelAccelStruct(as,geometries.data(),uint32_t(geometries.size()));
  }
  ~StaticGpuBlas() {
    as.Reset();
  }
};
struct StaticGpuScene {
  std::shared_ptr<const renderer_clean::OwnedNativeRoot> nativeRoot;
  StaticGpuLayout layout;
  std::vector<std::shared_ptr<StaticGpuBlas>> meshes;
  // Current TLAS owns its deformed BLAS children independently of lighting.
  std::vector<std::shared_ptr<void>> deformationOwners;
  bool skinEnabled=false;
  cg::CompactPool skinPool;
  std::shared_ptr<const renderer_clean::PreparedStaticWorld::MaterialUvs> materialUvs;
  std::array<cg::CompactPool,4> materialPools{};
  uint32_t materialHotExtent=0;
  bool materialHot0=true,materialHot2=true;
  uint32_t skinRigidCount=0,skinCount=0,skinTriangles=0,skinIndices=0;
  struct Tlas {
    nvrhi::rt::AccelStructHandle as;
  };
  std::shared_ptr<Tlas> tlas = std::make_shared<Tlas>();
  cg::SceneCounts counts{};
  std::map<std::string, nvrhi::BufferHandle> buffers;
  std::map<std::string, std::array<nvrhi::BindingSetVector, 2>> bindings;
  std::vector<nvrhi::BindingSetHandle> ownedBindings;
  uint64_t bindingRevision = 0; // Changes before any base descriptor replacement.
  uint32_t version;
  bool lightCohort = false, steadyLighting = false;
  std::vector<VkAccelerationStructureInstanceKHR> hardwareRecords;
  bool deferredTlas = false;
  uint32_t tlasBuilds = 0;
  uint32_t rigidCapacity = 0, instanceCapacity = 0, geometryCapacity = 0;
  uint32_t skinDissolveBase = cg::Absent;
  uint32_t lastRigidCount = 0;
  bool rigidInitialized = false;
  std::shared_ptr<const renderer_clean::PreparedStaticWorld> membership;
  std::shared_ptr<const std::vector<std::shared_ptr<StaticGpuBlas>>> sourceCohort;
  bool compiledMoverTlasReady = false;
  VkDeviceAddress compiledInactiveBlas=0;
  std::vector<uint8_t> activeSkinSlotMask;
  bool hadActiveSkin = false;
  std::array<cg::CompactPool,4> compiledPools{};
  decltype(SceneInput::candidate) compiledCandidate{};
  renderer_clean::RigidArenaLimits unifiedRigidArenaLimits{};
  bool unifiedRigidArena = false;
  uint32_t uploadedRigidGeometries = 0;
  std::vector<uint32_t> compiledMoverPending;
  std::vector<uint8_t> compiledMoverMarked;

  void MarkCompiledMovers(const std::vector<uint32_t>& changed) {
    for (uint32_t row : changed) if (row < compiledMoverMarked.size() && !compiledMoverMarked[row]) {
      compiledMoverMarked[row] = 1;
      compiledMoverPending.push_back(row); // Capacity reserved at allocation.
    }
  }
  void MarkUnifiedRigidSlot(uint32_t row) {
    if (row < compiledMoverMarked.size() && !compiledMoverMarked[row]) {
      compiledMoverMarked[row] = 1;
      compiledMoverPending.push_back(row);
    }
  }

  void FinishCompiledMovers() {
    for (uint32_t row : compiledMoverPending) compiledMoverMarked[row] = 0;
    compiledMoverPending.clear();
    compiledMoverTlasReady = true;
  }

  StaticGpuScene(std::shared_ptr<OfflineResources> r, const StaticGpuPlan &plan,
                 std::shared_ptr<const renderer_clean::OwnedNativeRoot> root,
                 uint32_t v,
                 std::vector<std::weak_ptr<StaticGpuBlas>> &available,
                 nvrhi::ICommandList *cmd,
                 bool deferTlas = false,
                 std::shared_ptr<const renderer_clean::PreparedStaticWorld> prepared={},
                 bool compiledMover = false, uint32_t animatedUvRows = 0)
      : nativeRoot(std::move(root)), layout(*nativeRoot, plan,prepared?prepared:(nativeRoot->preparedStatic?nativeRoot->preparedStatic:plan.prepared)),
        version(v) {
    deferredTlas = deferTlas;
    membership = prepared?std::move(prepared):nativeRoot->preparedStatic;
    rigidCapacity = std::max(plan.rigidCapacity, plan.prepared->rigidCount);
    instanceCapacity =
        std::max(plan.instanceCapacity, uint32_t(layout.instances.size()));
    geometryCapacity = std::max(
        plan.geometryCapacity,
        uint32_t(layout.geometries.size()) + plan.rigidGeometryCapacity);
    unifiedRigidArena = plan.unifiedRigidArena;
    unifiedRigidArenaLimits = plan.sourceCapacity;
    if (plan.prepared->unifiedSkinSlots) {
      activeSkinSlotMask.assign(plan.prepared->unifiedSkinSlots, 0);
    }
    if (compiledMover) {
      compiledMoverPending.reserve(plan.prepared->rigidCount);
      compiledMoverMarked.resize(plan.prepared->rigidCount);
    }
    meshes.resize(plan.spans.size());
    auto add = [&](const std::string &name, uint64_t logicalWords,
                   auto makeData, bool constant = false) {
      const uint64_t capacity =
          name == "instances" ? uint64_t(instanceCapacity) * 16
          : name == "geometries"
              ? uint64_t(geometryCapacity) * (sizeof(cg::SceneGeometry) / 4)
          : (name == "route" || name == "alpha")
              ? uint64_t(instanceCapacity) * 8
          : name == "current" || name == "previous"
              ? uint64_t(rigidCapacity) * 12
          : name == "rigid" ? uint64_t(rigidCapacity) * 36
                            : 0;
      const uint64_t wordCount = capacity ? capacity : logicalWords ? logicalWords : 4;
      // Deferred frame tables are initialized exactly once by Update().
      // Back-to-back small vkCmdUpdateBuffer writes in CopyDest need a WAW
      // dependency; unused zero/initial uploads served no consumer.
      if (deferTlas) {
        const auto maxWords = Words{}.max_size();
        if (logicalWords > maxWords || wordCount > maxWords || wordCount > UINT64_MAX / 4)
          throw std::length_error("Native scene table exceeds addressable size");
        buffers.emplace(name, StaticSceneBuffer(r->context, name.c_str(), wordCount * 4, constant));
        return;
      }
      Words data = makeData();
      if (data.empty())
        data.resize(4);
      if (capacity)
        data.resize(size_t(capacity));
      auto b = StaticSceneBuffer(r->context, name.c_str(), data.size() * 4, constant);
      const bool moverRows=compiledMover && (name=="rigid" || name=="current" || name=="previous");
      const size_t prefix=(compiledMover && name=="instances")
          ? (layout.instances.size()-plan.prepared->rigidCount-plan.prepared->CompiledSkinDrawCount())*sizeof(cg::SceneInstance)
          : (name=="geometries") ? layout.geometries.size()*sizeof(cg::SceneGeometry)
          : data.size()*4;
      // Actor or unified-rigid counts/pool controls are initialized by the first update write.
      const bool actorControl=(plan.prepared->unifiedSkinSlots != 0 || plan.unifiedRigidArena) &&
          (name=="counts" || name=="pools" || name=="candidate");
      if(!moverRows && !actorControl && prefix) {
        const auto skinRows=plan.prepared->CompiledSkinDrawCount();
        size_t bytes=prefix;
        if(name=="geometries" && skinRows && plan.prepared->unifiedSkinGeomBase != cg::Absent) {
          bytes = size_t(plan.prepared->unifiedSkinGeomBase) * sizeof(cg::SceneGeometry);
        }
        if(name=="route") bytes-=skinRows*sizeof(cg::CandidateRoute);
        if(name=="alpha") bytes-=skinRows*sizeof(cg::AlphaRoute);
        if(bytes)cmd->writeBuffer(b,data.data(),bytes);
      }
      buffers.emplace(name, std::move(b));
    };
    auto addValue = [&](const char *name, const auto &value, bool constant = false) {
      add(name, (sizeof(value) + 3) / 4, [&] { return Wire(value); }, constant);
    };
    auto addRows = [&](const char *name, const auto &rows) {
      const auto rowBytes = sizeof(rows[0]);
      if (deferTlas && rows.size() > (SIZE_MAX - 3) / rowBytes)
        throw std::length_error("Native scene table row extent overflow");
      add(name, (rows.size() * rowBytes + 3) / 4, [&] { return WireVector(rows); });
    };
    auto addRigid = [&](const char *name, uint64_t wordsPerRow) {
      const uint64_t words = uint64_t(std::max(1u, plan.prepared->rigidCount)) * wordsPerRow;
      add(name, words, [&] { return Words(size_t(words)); });
    };
    counts = plan.arena->counts;
    counts.instanceCount = uint32_t(layout.instances.size());
    counts.geometryCount = uint32_t(layout.geometries.size());
    counts.publicationGeneration = v;
    auto candidate = plan.arena->candidate;
    candidate.routeCount = counts.instanceCount;
    candidate.generation = v;
    if (plan.unifiedRigidArena) counts.dynamicStageCount = rigidCapacity * cg::RigidConditionalBindingsPerSlot;
    addValue("counts", counts, true);
    addRows("instances", layout.instances);
    if (plan.unifiedRigidArena) {
      skinDissolveBase = counts.dynamicStageCount + plan.prepared->geometryCounts.responseCount + animatedUvRows;
      const uint64_t rows = uint64_t(skinDissolveBase) +
          uint64_t(plan.prepared->unifiedSkinSlots) * cg::SkinnedDissolveBindingsPerSlot + cg::FlowLimit;
      buffers.emplace("rigid-conditional", StaticSceneBuffer(r->context, "banked compiled material stages",
          rows * sizeof(cg::RigidConditionalEmission)));
    }
    if (!plan.decalRows.empty()) {
      auto decals=StaticSceneBuffer(r->context,"compiled receiver decals",plan.decalLayout.ByteSize());
      plan.decalLayout.WriteInitialRows(plan.decalRows,
          [&](size_t row, const cg::Uint4* data, size_t count) {
            cmd->writeBuffer(decals,data,count*sizeof(cg::Uint4),row*sizeof(cg::Uint4));
          });
      buffers.emplace("decals",std::move(decals));
    }
    addRows("geometries", layout.geometries);
    addValue("candidate", candidate, true);
    addRows("route", layout.routes);
    addRows("alpha", layout.alpha);
    addValue("pools", plan.arena->pools);
    if(plan.prepared->unifiedSkinSlots != 0 || plan.unifiedRigidArena) {
      compiledPools=plan.arena->pools;
      compiledCandidate=candidate;
    }
    if (plan.prepared->objectLocalRigid) {
      addRigid("current", 12);
      addRigid("previous", 12);
      addRigid("rigid", 36);
    }
    nvrhi::rt::AccelStructDesc d;
    d.setTopLevelMaxInstances(std::max(1u, instanceCapacity))
        .setBuildFlags(nvrhi::rt::AccelStructBuildFlags::PreferFastTrace);
    tlas->as = r->context.device->createAccelStruct(d);
    Check(tlas->as != nullptr, "Native member TLAS exhausted");
    static_assert(sizeof(VkAccelerationStructureInstanceKHR) == 64,
                  "Vulkan native instance record");
    std::vector<VkAccelerationStructureInstanceKHR> instances(
        counts.instanceCount);
    const bool buildMeshes =
        std::any_of(available.begin(), available.end(),
                    [](const auto &m) { return m.expired(); });
    struct BarrierScope {
      nvrhi::ICommandList *cmd;
      ~BarrierScope() { cmd->setEnableAutomaticBarriers(true); }
    } barrierScope{cmd};
    if (buildMeshes) {
      if(r->buffers.count("rigidRaw")) {
        cmd->setBufferState(r->B("rigidRaw"),nvrhi::ResourceStates::AccelStructBuildInput);
        cmd->setBufferState(r->B("rigidIndices"),nvrhi::ResourceStates::AccelStructBuildInput);
      }
      cmd->setBufferState(r->B("raw1"),
                          nvrhi::ResourceStates::AccelStructBuildInput);
      cmd->setBufferState(r->B("indices1"),
                          nvrhi::ResourceStates::AccelStructBuildInput);
      cmd->commitBarriers();
      VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
      VkCommandBuffer cb =
          cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer);
      vkCmdPipelineBarrier(
          cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &b, 0,
          nullptr, 0, nullptr);
      cmd->setEnableAutomaticBarriers(false);
    }
    for (size_t i = 0; i < instances.size(); ++i) {
      const auto index = layout.source[i];
      auto &instance = instances[i];
      instance.transform.matrix[0][0] = instance.transform.matrix[1][1] =
          instance.transform.matrix[2][2] = 1;
      instance.instanceCustomIndex =
          layout.instances[i].legacyCustomInstanceId & 0xffffffu;
      instance.flags =
          VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
      if (index == SIZE_MAX)
        continue;
      if(plan.spans[index].certificate->GeometryData().skinJointCount)
        continue; // GPU-deformed output must be completed before current TLAS publication.
      auto mesh = available[index].lock();
      if (!mesh) {
        mesh = std::make_shared<StaticGpuBlas>(r, plan.spans[index], cmd, true);
        available[index] = mesh;
      }
      meshes[index] = mesh;
      instance.accelerationStructureReference = mesh->as->getDeviceAddress();
      instance.mask = plan.prepared->CompiledSplitRayMasks() ? 0x7fu : 255u;
    }
    cmd->setEnableAutomaticBarriers(true);
    if (buildMeshes) {
      if(r->buffers.count("rigidRaw")) {
        cmd->setBufferState(r->B("rigidRaw"),nvrhi::ResourceStates::ShaderResource);
        cmd->setBufferState(r->B("rigidIndices"),nvrhi::ResourceStates::ShaderResource);
      }
      cmd->setBufferState(r->B("raw1"), nvrhi::ResourceStates::ShaderResource);
      cmd->setBufferState(r->B("indices1"),
                          nvrhi::ResourceStates::ShaderResource);
    }
    // A mask-zero logical empty row still needs a valid referenced BLAS for
    // NVRHI validation. It has no traversal coverage and owns that dependency.
    auto present = std::find_if(meshes.begin(), meshes.end(),
                                [](const auto &m) { return bool(m); });
    if (present != meshes.end())
      for (auto &instance : instances)
        if (!instance.accelerationStructureReference)
          instance.accelerationStructureReference =
              (*present)->as->getDeviceAddress();
    auto hardware =
        StaticSceneBuffer(r->context, "native Vulkan instance records",
                          uint64_t(instanceCapacity) * 64, false, true);
    buffers.emplace("hardware-instances", hardware);
    hardwareRecords = instances;
    if (deferTlas)
      return;
    if(compiledMover) {
      const size_t prefix = instances.size()-plan.prepared->rigidCount-plan.prepared->CompiledSkinDrawCount();
      if(plan.prepared->unifiedSkinSlots != 0 || plan.unifiedRigidArena)
        compiledInactiveBlas=instances.back().accelerationStructureReference;
      Check((plan.prepared->rigidCount || plan.prepared->CompiledSkinDrawCount()) &&
            instances.back().accelerationStructureReference,
            "Compiled instances require reserved BLAS rows");
      if(prefix) cmd->writeBuffer(hardware,instances.data(),prefix*sizeof(instances[0]));
      return; // Indexed mover writes complete the first TLAS input.
    }
    cmd->writeBuffer(hardware, instances.data(), instances.size() * 64);
    cmd->setBufferState(hardware, nvrhi::ResourceStates::AccelStructBuildInput);
    for (const auto &mesh : meshes)
      if (mesh)
        cmd->setAccelStructState(mesh->as,
                                 nvrhi::ResourceStates::AccelStructBuildBlas);
    cmd->commitBarriers();
    VkMemoryBarrier upload{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    upload.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    upload.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkCommandBuffer native =
        cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer);
    vkCmdPipelineBarrier(native, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         0, 1, &upload, 0, nullptr, 0, nullptr);
    cmd->buildTopLevelAccelStructFromBuffer(tlas->as, hardware, 0,
                                            instances.size());
    ++tlasBuilds;
    cmd->setAccelStructState(tlas->as, nvrhi::ResourceStates::AccelStructRead);
    cmd->commitBarriers();
  }
  // Only called for a version whose CPU/GPU readers and committed pins have
  // retired. Source meshes stay preloaded; no BLAS build or source upload here.
  void SetMembership(const renderer_clean::OwnedNativeRoot &root,
                     const StaticGpuPlan &plan,
                     std::shared_ptr<const std::vector<std::shared_ptr<StaticGpuBlas>>> cohort={}) {
    SetMembership(root,plan,root.preparedStatic,std::move(cohort));
  }
  void SetMembership(const renderer_clean::OwnedNativeRoot &root,
                     const StaticGpuPlan &plan,
                     const std::shared_ptr<const renderer_clean::PreparedStaticWorld> &prepared,
                     std::shared_ptr<const std::vector<std::shared_ptr<StaticGpuBlas>>> cohort) {
    if (membership == prepared && (!cohort || sourceCohort==cohort))
      return;
    StaticGpuLayout next(root, plan,prepared);
    Check(next.instances.size() <= instanceCapacity &&
              next.geometries.size() <= geometryCapacity &&
              prepared->rigidCount <= rigidCapacity,
          "Current membership exceeds explicit GPU table/TLAS capacity");
    if(cohort) { meshes=*cohort;sourceCohort=std::move(cohort); }
    std::vector<VkAccelerationStructureInstanceKHR> hardware(
        next.instances.size());
    const auto fallback = std::find_if(meshes.begin(), meshes.end(),
                                       [](const auto &p) { return bool(p); });
    Check(fallback != meshes.end(), "Preloaded BLAS catalogue unavailable");
    for (size_t i = 0; i < hardware.size(); ++i) {
      auto &h = hardware[i];
      h.transform.matrix[0][0] = h.transform.matrix[1][1] =
          h.transform.matrix[2][2] = 1;
      h.instanceCustomIndex =
          next.instances[i].legacyCustomInstanceId & 0xffffffu;
      h.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
      const auto source = next.source[i];
      auto mesh = source == SIZE_MAX || !meshes.at(source) ? *fallback : meshes.at(source);
      Check(bool(mesh), "Required preloaded BLAS unavailable");
      h.accelerationStructureReference = mesh->as->getDeviceAddress();
      h.mask = source == SIZE_MAX ? 0 : 255;
    }
    hardwareRecords = std::move(hardware);
    layout = std::move(next);
    membership = prepared;
  }
  nvrhi::IBuffer *Select(OfflineResources &r, const OfflineBinding &b,
                         const std::string &stage, unsigned bank) {
    if(materialUvs) {
      if(b.set==3 && b.slot==567 && stage=="hot48")return buffers.at("materialHotPools");
      if(materialUvs->staticPool) {
        if(b.set==3 && b.slot==568)return buffers.at("materialRaw0");
        if(b.set==0 && ((stage=="hot48" && b.slot==0) || (stage!="hot48" && b.slot==7)))return buffers.at("materialHot0");
      }
      if(materialUvs->rigidPool) {
        if((b.set==3 && b.slot==553) || (b.set==0 && stage!="hot48" && b.slot==16))return buffers.at("materialIndices2");
        if(b.set==3 && b.slot==570)return buffers.at("materialRaw2");
        if(b.set==0 && ((stage=="hot48" && b.slot==2) || (stage!="hot48" && b.slot==15)))return buffers.at("materialHot2");
      }
    }
    if(skinEnabled) {
      if(b.set==3 && stage=="hot48" && b.slot==567)return buffers.at("md5HotPools");
      if(b.set==3 && b.slot==562)return buffers.at("md5Indices");
      if(b.set==3 && b.slot==563 && buffers.count("md5PrimaryFacts"))return buffers.at("md5PrimaryFacts");
      if(b.set==3 && b.slot==571)return buffers.at("md5Raw");
      if(b.set==4 && b.slot==581)return buffers.at("md5Policy");
      if(b.set==0 && stage=="hot48" && b.slot==3)return buffers.at("md5Hot");
      if(b.set==0 && stage!="hot48") {
        if(b.slot==18)return buffers.at("md5Hot");
        if(b.slot==19)return buffers.at("md5Indices");
        if(b.slot==20)return buffers.at("md5Route");
        if(b.slot==21)return buffers.at("md5Triangles");
      }
    }
    if (lightCohort && b.set == 0 && std::string(b.category) == "ssbos") {
      if (b.slot == 108)
        return steadyLighting ? r.B("lights1") : r.B("empty");
      if (b.slot == 29 || (stage == "nee" && b.slot == 2))
        return r.B(steadyLighting ? "remap1" : "remap0");
      if (b.slot == 2 && stage != "hot48" && stage != "primary")
        return r.B(steadyLighting ? "lights1" : "lights0");
    }
    if (b.set == 3) {
      switch (b.slot) {
      case 512:
        return buffers.at("counts");
      case 513:
        return buffers.at("instances");
      case 514:
        return buffers.at("geometries");
      case cg::MaterialOverrideBinding:
        return r.B("materialOverrides");
      case cg::CompiledDecalBinding:
        return buffers.count("decals") ? buffers.at("decals") : r.B("empty");
      case 521:
        if (buffers.count("rigid-conditional")) return buffers.at("rigid-conditional");
        break;
      case 515:
        if (buffers.count("current"))
          return buffers.at("current");
        break;
      case 516:
        if (buffers.count("previous"))
          return buffers.at("previous");
        break;
      case 553:
        return r.B(r.buffers.count("rigidIndices")?"rigidIndices":"indices1");
      case 554:
        return r.B("facts1");
      case 570:
        return r.B(r.buffers.count("rigidRaw")?"rigidRaw":"raw1");
      case 567:
        if(stage=="hot48" && !skinEnabled)return r.B("pools");
        return buffers.at("pools");
      case 535:
        return r.B("indices1");
      case 536:
        return r.B("facts1");
      case 568:
        return r.B("raw1");
      case 544:
      case 545:
      case 569:
        return r.B("empty");
      }
    }
    if (b.set == 4) {
      switch (b.slot) {
      case 576:
        return buffers.at("candidate");
      case 577:
        return buffers.at("route");
      case 578:
        return r.B("policies1");
      case 579:
        return r.B("empty");
      case 582:
        return buffers.at("alpha");
      }
    }
    if (b.set == 0 && stage != "hot48") {
      switch (b.slot) {
      case 16:
        if (buffers.count("rigid"))
          return r.B(r.buffers.count("rigidIndices")?"rigidIndices":"indices1");
        break;
      case 17:
        if (buffers.count("rigid"))
          return buffers.at("rigid");
        break;
      case 8:
        return r.B("indices1");
      case 9:
        return r.B("classes1");
      case 10:
        return r.B("materialIndices1");
      case 12:
      case 13:
      case 14:
        return r.B("empty");
      }
    }
    return r.SelectBuffer(b, stage, 0, bank);
  }
  void Update(OfflineResources &r,
              const renderer_clean::PreparedStaticWorld &prepared,
              const renderer_clean::ScenePublication &publication,
              nvrhi::ICommandList *cmd) {
    Check(prepared.objectLocalRigid &&
              prepared.draws.size() == layout.instances.size(),
          "Complete rigid scene version mapping required");
    std::vector<cg::Affine> current(prepared.rigidCount),
        previous(prepared.rigidCount);
    // Replay shaders derive range from physical descriptor length. Clear the
    // entire tail so removed or reused table slots cannot expose stale routes.
    Words rigid(size_t(rigidInitialized
                           ? std::max(lastRigidCount, prepared.rigidCount)
                           : rigidCapacity) *
                36);
    for (size_t i = 0; i < prepared.draws.size(); ++i) {
      const auto &draw = prepared.draws[i];
      if (!draw.rigid)
        continue;
      auto &row = layout.instances[i];
      if(row.instanceKind==3)continue;
      const auto &parent = publication.Instances().at(draw.parent);
      const uint32_t index = row.legacyCustomInstanceId - 2;
      current.at(index) = parent.current.transform;
      previous.at(index) = parent.previous;
      row.continuityFlags = parent.continuous ? 3u : 0u;
      auto *header = rigid.data() + size_t(index) * 36;
      header[0] = 0;
      header[1] = draw.firstIndex;
      header[2] = draw.firstTriangle;
      header[3] = draw.stableMaterial;
      header[4] = draw.material;
      header[5] = prepared.compact.extent;
      if(materialUvs && materialUvs->rigidPool) {
        const auto &geometry=layout.geometries.at(row.firstGeometry);
        header[0]=geometry.positionBase;header[1]=geometry.indexBase;header[5]=geometry.vertexCount;
      }
      header[6] = draw.indexCount;
      header[7] = draw.indexCount / 3;
      header[8] = row.continuityFlags;
      header[9] = row.stableInstanceIdLo;
      header[10] = row.stableInstanceIdHi;
      std::memcpy(header + 12, &current[index], 48);
      std::memcpy(header + 24, &previous[index], 48);
      std::memcpy(hardwareRecords[i].transform.matrix, &current[index], 48);
    }
    auto write = [&](const char *name, const void *data, size_t bytes) {
      if (bytes)
        cmd->writeBuffer(buffers.at(name), data, bytes);
    };
    write("instances", layout.instances.data(), layout.instances.size() * 64);
    write("geometries", layout.geometries.data(),
          layout.geometries.size() * sizeof(cg::SceneGeometry));
    write("route", layout.routes.data(), layout.routes.size() * 32);
    write("alpha", layout.alpha.data(), layout.alpha.size() * 32);
    counts.instanceCount = uint32_t(layout.instances.size());
    counts.geometryCount = uint32_t(layout.geometries.size());
    counts.publicationGeneration = uint32_t(publication.Stamp().root);
    counts.currentTransformCount = counts.previousTransformCount =
        skinEnabled?skinRigidCount:prepared.rigidCount;
    counts.pools[2]=prepared.geometryCounts.pools[2];
    counts.responseCount=prepared.geometryCounts.responseCount;
    counts.coverageCount=prepared.geometryCounts.coverageCount;
    auto pools=r.input.pools;
    if(skinEnabled) {
      pools[3]=skinPool;
      counts.pools[3]={skinPool.extent,skinIndices,skinTriangles,skinTriangles};
      counts.skinnedPreviousPositionCount=skinPool.previousExtent;
    }
    if(r.buffers.count("rigidRaw")) {
      pools[2].extent=prepared.geometryCounts.pools[2].x;
      for(auto &stream:pools[2].streams)if(stream.offset!=cg::Absent)stream.count=pools[2].extent;
    }
    if(materialUvs) {
      if(materialUvs->staticPool)pools[0]=materialPools[0];
      if(materialUvs->rigidPool){pools[2]=materialPools[2];counts.pools[2].x=pools[2].extent;counts.pools[2].y=uint32_t(materialUvs->indices.size());}
      auto hot=pools;
      if(!materialUvs->staticPool || !materialHot0)hot[0].extent=0;
      hot[1].extent=0;if(!materialUvs->rigidPool || !materialHot2)hot[2].extent=0;
      write("materialHotPools",hot.data(),sizeof(hot));
    }
    write("pools",&pools,sizeof(pools));
    write("counts", &counts, sizeof(counts));
    auto candidate = r.input.candidate;
    candidate.routeCount = counts.instanceCount;
    candidate.materialCount=counts.responseCount;
    if(skinEnabled)candidate.policyCount[3]=skinTriangles;
    candidate.generation = counts.publicationGeneration;
    write("candidate", &candidate, sizeof(candidate));
    write("current", current.data(), current.size() * 48);
    write("previous", previous.data(), previous.size() * 48);
    write("rigid", rigid.data(), rigid.size() * 4);
    rigidInitialized = true;
    lastRigidCount = prepared.rigidCount;
    write("hardware-instances", hardwareRecords.data(),
          hardwareRecords.size() * 64);
    cmd->setBufferState(buffers.at("hardware-instances"),
                        nvrhi::ResourceStates::AccelStructBuildInput);
    for (const auto &mesh : meshes)
      if (mesh)
        cmd->setAccelStructState(mesh->as,
                                 nvrhi::ResourceStates::AccelStructBuildBlas);
    cmd->commitBarriers();
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkCommandBuffer cb =
        cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer);
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         0, 1, &b, 0, nullptr, 0, nullptr);
    cmd->buildTopLevelAccelStructFromBuffer(
        tlas->as, buffers.at("hardware-instances"), 0, hardwareRecords.size());
    ++tlasBuilds;
    cmd->setAccelStructState(tlas->as, nvrhi::ResourceStates::AccelStructRead);
    cmd->commitBarriers();
  }
  bool UpdateUnifiedDynamicScene(
      const renderer_clean::PreparedStaticWorld &prepared,
      const renderer_clean::FixedMapSceneRows &fixed,
      const std::vector<std::shared_ptr<StaticGpuBlas>> &committedBlases,
      const std::vector<std::shared_ptr<StaticGpuBlas>> &pendingBlases,
      const std::vector<cg::SceneGeometry> &committedGeoms,
      const std::vector<cg::SceneGeometry> &pendingGeoms,
      const std::vector<renderer_clean::RigidSlotDelta> &committedSlots,
      const renderer_clean::UnifiedRigidFrameUpdate *frameUpdate,
      const renderer_clean::UnifiedSkinnedFrameUpdate *skinnedUpdate,
      uint32_t vertexHighwater,
      uint32_t indexHighwater,
      uint32_t factHighwater,
      uint32_t materialCount,
      nvrhi::ICommandList *cmd,
      uint32_t &rigidWrites,
      bool measureGpu) {
    const auto count = fixed.moverDraws.size();
    Check(count == prepared.rigidCount && compiledMoverMarked.size() == count &&
          layout.instances.size() == hardwareRecords.size() &&
          layout.instances.size() == prepared.draws.size() &&
          committedSlots.size() == count,
          "Invalid unified rigid slot layout");
    const bool first = !compiledMoverTlasReady;
    bool rebuild = first;

    // 1. Sync any newly appended immutable rigid SceneGeometry records to this scene slot.
    const size_t totalRigidGeoms = committedGeoms.size() + pendingGeoms.size();
    const uint32_t rigidGeomBase = uint32_t(layout.geometries.size());
    Check(rigidGeomBase + totalRigidGeoms <= geometryCapacity,
          "Unified rigid geometry tail exceeds reserved GPU capacity");
    bool controlsDirty = first;
    if (uploadedRigidGeometries < totalRigidGeoms) {
      if (uploadedRigidGeometries < committedGeoms.size()) {
        const size_t start = uploadedRigidGeometries;
        const size_t n = committedGeoms.size() - start;
        cmd->writeBuffer(buffers.at("geometries"),
                         committedGeoms.data() + start,
                         n * sizeof(cg::SceneGeometry),
                         uint64_t(rigidGeomBase + start) * sizeof(cg::SceneGeometry));
      }
      if (!pendingGeoms.empty()) {
        const size_t start = uploadedRigidGeometries > committedGeoms.size()
            ? uploadedRigidGeometries - committedGeoms.size() : 0;
        const size_t n = pendingGeoms.size() - start;
        if (n) {
          cmd->writeBuffer(buffers.at("geometries"),
                           pendingGeoms.data() + start,
                           n * sizeof(cg::SceneGeometry),
                           uint64_t(rigidGeomBase + committedGeoms.size() + start) * sizeof(cg::SceneGeometry));
        }
      }
      uploadedRigidGeometries = uint32_t(totalRigidGeoms);
      controlsDirty = true;
    }

    const uint32_t desiredGeomCount = uint32_t(rigidGeomBase + totalRigidGeoms);
    if (counts.geometryCount != desiredGeomCount ||
        counts.pools[2].x != vertexHighwater ||
        counts.pools[2].y != indexHighwater ||
        counts.pools[2].z != factHighwater ||
        counts.responseCount != materialCount) {
      counts.geometryCount = desiredGeomCount;
      counts.pools[2] = {vertexHighwater, indexHighwater, factHighwater, 1u};
      counts.responseCount = counts.coverageCount = materialCount;
      compiledPools[2] = renderer_clean::RigidArenaPool(unifiedRigidArenaLimits, vertexHighwater, true);
      compiledCandidate.policyCount[0] = factHighwater;
      compiledCandidate.materialCount = materialCount;
      controlsDirty = true;
    }

    // 2. Gather rigid frame deltas and mark dirty slots on this scene version.
    std::unordered_map<uint32_t, const renderer_clean::RigidSlotDelta *> frameDeltaMap;
    if (frameUpdate && !frameUpdate->slotDeltas.empty()) {
      frameDeltaMap.reserve(frameUpdate->slotDeltas.size() * 2);
      for (const auto &delta : frameUpdate->slotDeltas) {
        Check(delta.slotIndex < count, "Unified rigid slot delta out of bounds");
        MarkUnifiedRigidSlot(delta.slotIndex);
        frameDeltaMap[delta.slotIndex] = &delta;
      }
    }

    const auto lookupBlas = [&](uint32_t modelId) -> VkDeviceAddress {
      if (modelId < committedBlases.size())
        return committedBlases[modelId]->as->getDeviceAddress();
      const size_t pendingIdx = size_t(modelId) - committedBlases.size();
      Check(pendingIdx < pendingBlases.size(), "Unified rigid model BLAS out of bounds");
      return pendingBlases[pendingIdx]->as->getDeviceAddress();
    };

    rigidWrites = first ? uint32_t(count) : uint32_t(compiledMoverPending.size());
    const cg::Affine identity{{1,0,0,0},{0,1,0,0},{0,0,1,0}};

    const auto writeSlot = [&](uint32_t slotIndex) {
      const auto it = frameDeltaMap.find(slotIndex);
      const auto &delta = (it != frameDeltaMap.end()) ? *it->second : committedSlots[slotIndex];
      const auto drawIndex = fixed.moverDraws.at(slotIndex);
      const bool active = delta.active && delta.modelId != cg::Absent;

      auto &row = layout.instances[drawIndex];
      row.instanceKind = 2;
      row.firstGeometry = active ? delta.geometryIndex : 0u;
      row.geometryCount = active ? 1u : 0u;
      row.currentTransformIndex = slotIndex;
      row.previousTransformIndex = slotIndex;
      row.legacyCustomInstanceId = 2u + slotIndex;
      row.continuityFlags = (active && delta.continuous) ? 3u : 0u;
      row.stableInstanceIdLo = active ? (delta.entityHandle + 1u) : 0u;
      row.stableInstanceIdHi = active ? uint32_t(delta.generation) : 0u;
      auto packRgb = [](float value) -> uint32_t {
        uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
      };
      row.reserved0 = active ? packRgb(delta.emitterTint[0]) : 0u;
      row.reserved1 = active ? packRgb(delta.emitterTint[1]) : 0u;
      row.reserved2 = active ? packRgb(delta.emitterTint[2]) : 0u;
      // Unified rigid rows use the unused topology word for the owner binding extent.
      const uint32_t conditionalCount = active && delta.conditionalEmission
          ? uint32_t(delta.conditionalEmission->size()) : 0u;
      row.topologyEpoch = conditionalCount ? cg::RigidConditionalOwnerBit | conditionalCount : 0u;
      if (conditionalCount) {
        Check(conditionalCount <= cg::RigidConditionalBindingsPerSlot, "Rigid conditional emission range overflow");
        const auto stride = sizeof(cg::RigidConditionalEmission);
        cmd->writeBuffer(buffers.at("rigid-conditional"), delta.conditionalEmission->data(),
                         conditionalCount * stride, uint64_t(slotIndex) * cg::RigidConditionalBindingsPerSlot * stride);
      }

      auto &route = layout.routes[drawIndex];
      route.legacyCustomId = 2u + slotIndex;
      route.pool = 2u;
      route.primitiveCount = active ? delta.primitiveCount : 0u;
      route.geometryCount = active ? 1u : 0u;
      route.policyBase = active ? delta.factBase : 0u;
      route.uniformMaterial = active ? delta.uniformMaterial : cg::Absent;
      route.uniformClass = active ? delta.uniformClass : 1u;
      route.uniformFlags = active ? delta.uniformFlags : 0u;

      auto &alpha = layout.alpha[drawIndex];
      alpha.indexBase = active ? delta.indexBase : 0u;
      alpha.indexCount = active ? delta.indexCount : 0u;
      alpha.vertexBase = 0u;
      alpha.vertexCount = active ? delta.vertexHighwater : 0u;
      alpha.primitiveCount = active ? delta.primitiveCount : 0u;
      alpha.pool = 2u;
      alpha.secondSkinPrimitiveBase = 0u;
      alpha.reserved1 = 0u;

      const auto &current = active ? delta.currentTransform : identity;
      const auto &previous = active ? delta.previousTransform : identity;
      uint32_t header[36]{};
      header[0] = 0u;
      header[1] = active ? delta.indexBase : 0u;
      header[2] = active ? delta.factBase : 0u;
      header[3] = active ? delta.uniformStableMaterial : 0u;
      header[4] = active ? delta.uniformMaterial : cg::Absent;
      header[5] = active ? delta.vertexHighwater : 0u;
      header[6] = active ? delta.indexCount : 0u;
      header[7] = header[6] / 3u;
      header[8] = row.continuityFlags;
      header[9] = row.stableInstanceIdLo;
      header[10] = row.stableInstanceIdHi;
      header[11] = active ? (drawIndex + 1u) : 0u;
      std::memcpy(header + 12, &current, sizeof(current));
      std::memcpy(header + 24, &previous, sizeof(previous));

      cmd->writeBuffer(buffers.at("instances"), &row, sizeof(row), uint64_t(drawIndex) * sizeof(row));
      cmd->writeBuffer(buffers.at("route"), &route, sizeof(route), uint64_t(drawIndex) * sizeof(route));
      cmd->writeBuffer(buffers.at("alpha"), &alpha, sizeof(alpha), uint64_t(drawIndex) * sizeof(alpha));
      cmd->writeBuffer(buffers.at("current"), &current, sizeof(current), uint64_t(slotIndex) * sizeof(current));
      cmd->writeBuffer(buffers.at("previous"), &previous, sizeof(previous), uint64_t(slotIndex) * sizeof(previous));
      cmd->writeBuffer(buffers.at("rigid"), header, sizeof(header), uint64_t(slotIndex) * sizeof(header));

      auto &hardware = hardwareRecords[drawIndex];
      const uint32_t mask = active ? uint32_t(delta.visibilityMask) : 0u;
      const VkDeviceAddress blasAddr = active ? lookupBlas(delta.modelId) : compiledInactiveBlas;
      if (!first && hardware.mask == mask &&
          hardware.accelerationStructureReference == blasAddr &&
          (!active || std::memcmp(hardware.transform.matrix, &current, sizeof(current)) == 0))
        return;
      compiledMoverTlasReady = false;
      hardware.mask = mask;
      hardware.accelerationStructureReference = blasAddr;
      std::memcpy(hardware.transform.matrix, &current, sizeof(current));
      cmd->writeBuffer(buffers.at("hardware-instances"), &hardware, sizeof(hardware),
                       uint64_t(drawIndex) * sizeof(hardware));
      rebuild = true;
    };

    if (first) {
      for (uint32_t slot = 0; slot < count; ++slot) writeSlot(slot);
    } else {
      for (uint32_t slot : compiledMoverPending) writeSlot(slot);
    }

    // 3. Synchronize unified MD5 skinned slots and control buffers.
    bool wroteControls = false;
    if (prepared.unifiedSkinSlots && prepared.unifiedSkinDrawBase != cg::Absent) {
      const uint32_t skinBase = prepared.unifiedSkinDrawBase;
      const uint32_t skinSlots = prepared.unifiedSkinSlots;
      Check(compiledInactiveBlas && skinBase + skinSlots == hardwareRecords.size() &&
            activeSkinSlotMask.size() == skinSlots,
            "Missing unified skin suffix");

      std::vector<uint8_t> activeNow(skinSlots, 0);
      const bool hasActiveSkin = skinnedUpdate && !skinnedUpdate->activeSlots.empty();
      if (hasActiveSkin) {
        for (const auto &inst : skinnedUpdate->activeSlots) {
          Check(inst.slotIndex < skinSlots, "Unified skin slot out of bounds");
          activeNow[inst.slotIndex] = 1;
        }
      }

      const auto writeRow = [&](const char *buffer, const auto &value, size_t index) {
        cmd->writeBuffer(buffers.at(buffer), &value, sizeof(value), uint64_t(index) * sizeof(value));
      };

      for (uint32_t slot = 0; slot < skinSlots; ++slot) {
        const uint32_t drawIdx = skinBase + slot;
        auto &hw = hardwareRecords.at(drawIdx);
        if (activeNow[slot]) {
          // Active skinned slot: UnifiedSkinnedGpu::PrepareAndRecord already populated
          // layout.instances/geometries/routes/alpha and hardwareRecords[drawIdx].
          const auto &row = layout.instances.at(drawIdx);
          writeRow("instances", row, drawIdx);
          if (row.geometryCount == 1) {
            writeRow("geometries", layout.geometries.at(row.firstGeometry), row.firstGeometry);
          } else if (row.geometryCount > 1) {
            cmd->writeBuffer(buffers.at("geometries"),
                             layout.geometries.data() + row.firstGeometry,
                             uint64_t(row.geometryCount) * sizeof(cg::SceneGeometry),
                             uint64_t(row.firstGeometry) * sizeof(cg::SceneGeometry));
          }
          writeRow("route", layout.routes.at(drawIdx), drawIdx);
          writeRow("alpha", layout.alpha.at(drawIdx), drawIdx);
          cmd->writeBuffer(buffers.at("hardware-instances"), &hw, sizeof(hw),
                           uint64_t(drawIdx) * sizeof(hw));
          activeSkinSlotMask[slot] = 1;
          rebuild = true;
        } else if (first || activeSkinSlotMask[slot]) {
          hw.mask = 0;
          hw.accelerationStructureReference = compiledInactiveBlas;
          cmd->writeBuffer(buffers.at("hardware-instances"), &hw, sizeof(hw),
                           uint64_t(drawIdx) * sizeof(hw));
          activeSkinSlotMask[slot] = 0;
          rebuild = true;
        }
      }

      if (first || controlsDirty || hasActiveSkin || hadActiveSkin) {
        auto pools = compiledPools;
        pools[3] = hasActiveSkin ? skinPool : cg::CompactPool{};
        counts.pools[3] = hasActiveSkin
            ? cg::Uint4{skinPool.extent, skinIndices, skinTriangles, skinTriangles}
            : cg::Uint4{};
        counts.skinnedPreviousPositionCount = hasActiveSkin ? skinPool.previousExtent : 0u;
        cmd->writeBuffer(buffers.at("counts"), &counts, sizeof(counts));
        cmd->writeBuffer(buffers.at("pools"), &pools, sizeof(pools));
        auto candidate = compiledCandidate;
        candidate.policyCount[3] = hasActiveSkin ? skinTriangles : 0u;
        cmd->writeBuffer(buffers.at("candidate"), &candidate, sizeof(candidate));
        wroteControls = true;
      }
      hadActiveSkin = hasActiveSkin;
    }

    if (controlsDirty && !wroteControls) {
      cmd->writeBuffer(buffers.at("counts"), &counts, sizeof(counts));
      cmd->writeBuffer(buffers.at("pools"), &compiledPools, sizeof(compiledPools));
      cmd->writeBuffer(buffers.at("candidate"), &compiledCandidate, sizeof(compiledCandidate));
    }

    if (!rebuild) return false;
    auto &input = buffers.at("hardware-instances");
    cmd->setBufferState(input, nvrhi::ResourceStates::AccelStructBuildInput);
    cmd->commitBarriers();
    VkBufferMemoryBarrier instancesBarrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    instancesBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    instancesBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    instancesBarrier.srcQueueFamilyIndex = instancesBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    instancesBarrier.buffer = input->getNativeObject(nvrhi::ObjectTypes::VK_Buffer);
    instancesBarrier.size = uint64_t(hardwareRecords.size()) * sizeof(hardwareRecords[0]);
    VkCommandBuffer cb = cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer);
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 0, nullptr, 1, &instancesBarrier, 0, nullptr);
    const bool timed = measureGpu && renderLog.BeginCompiledPass(MRB_COMPILED_TLAS);
    cmd->buildTopLevelAccelStructFromBuffer(tlas->as, input, 0, hardwareRecords.size());
    if (timed) renderLog.EndCompiledPass(MRB_COMPILED_TLAS);
    ++tlasBuilds;
    cmd->setAccelStructState(tlas->as, nvrhi::ResourceStates::AccelStructRead);
    cmd->commitBarriers();
    return true;
  }

  void Bind(OfflineResources &,
            const std::map<std::string, std::unique_ptr<OfflineStage>> &);
  ~StaticGpuScene() {
    bindings.clear();
    ownedBindings.clear();
    tlas->as.Reset();
    meshes.clear();
  }
};
inline void StaticGpuScene::Bind(
    OfflineResources &r,
    const std::map<std::string, std::unique_ptr<OfflineStage>> &stages) {
  Check(bindingRevision != UINT64_MAX,"Scene binding revision exhausted");
  ++bindingRevision;
  bindings.clear();
  ownedBindings.clear();
  for (const auto &schema : OfflineInterfaces) {
    auto it = stages.find(schema.name);
    if (it == stages.end())
      continue;
    auto &stage = *it->second;
    for (unsigned bank = 0; bank < 2; ++bank)
      for (unsigned set = 0; set < 5; ++set) {
        auto &row = bindings[stage.name][bank];
        if (stage.layouts[set] == r.bindlessLayout) {
          row.push_back(r.bindless);
          continue;
        }
        nvrhi::BindingSetDesc desc;
        for (const auto &b : stage.bindings)
          if (b.set == set) {
            std::string kind = b.category;
            nvrhi::BindingSetItem item;
            if (kind == "ssbos" || kind == "ubos") {
              auto *buffer = Select(r, b, stage.name, bank);
              Check(buffer!=nullptr,"Native scene descriptor buffer is absent");
              item = kind == "ubos"
                         ? nvrhi::BindingSetItem::ConstantBuffer(b.slot, buffer)
                     : b.readonly
                         ? nvrhi::BindingSetItem::RawBuffer_SRV(b.slot, buffer)
                         : nvrhi::BindingSetItem::RawBuffer_UAV(b.slot, buffer);
            } else if (kind == "images")
              item = nvrhi::BindingSetItem::Texture_UAV(
                  b.slot, r.SelectTexture(b, stage.name, bank));
            else if (kind == "separate_images")
              item = nvrhi::BindingSetItem::Texture_SRV(
                  b.slot, r.SelectTexture(b, stage.name, bank));
            else if (kind == "separate_samplers")
              item = nvrhi::BindingSetItem::Sampler(b.slot, r.sampler);
            else
              item = nvrhi::BindingSetItem::RayTracingAccelStruct(b.slot,
                                                                  tlas->as);
            desc.bindings.push_back(item);
          }
        if (set == 0 && stage.push)
          desc.bindings.push_back(
              nvrhi::BindingSetItem::PushConstants(224, stage.push));
        auto binding =
            r.context.device->createBindingSet(desc, stage.layouts[set]);
        Check(binding != nullptr, "Membership binding exhausted");
        row.push_back(binding);
        ownedBindings.push_back(std::move(binding));
      }
  }
}
