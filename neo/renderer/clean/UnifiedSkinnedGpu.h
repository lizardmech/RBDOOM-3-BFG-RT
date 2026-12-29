// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ConnectedMd5Gpu.h"
#include "UnifiedSkinnedScene.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace renderer_clean::connected {

// Unified GPU deformation & dynamic BLAS pool for the compiled-world skinned pipeline.
// Replaces the legacy fixed 96-row resident/ordinary/character/weapon bitmask tables
// and the vkCmdFillBuffer ammo-prefix collapse hack.
class UnifiedSkinnedGpu {
public:
  struct SlotBlas {
    std::shared_ptr<Md5Blas> blas;
    uint64_t generation = 0;
    uint32_t outputBase = 0;
    uint32_t vertexCount = 0;
    uint32_t indexBase = 0;
    uint32_t indexCount = 0;
    uint32_t split = 0;

    bool Matches(uint64_t gen, uint32_t outBase, uint32_t vCount,
                 uint32_t iBase, uint32_t iCount, uint32_t sp) const noexcept {
      return blas && blas->as &&
             generation == gen &&
             outputBase == outBase &&
             vertexCount == vCount &&
             indexBase == iBase &&
             indexCount == iCount &&
             split == sp;
    }
  };

  struct FlightSlot {
    nvrhi::BufferHandle raw, hot, layout, hotLayout;
    nvrhi::BufferHandle joints, previousJoints, dispatch, route;
    nvrhi::BufferHandle primaryFacts, triangles, policy;
    nvrhi::BindingSetHandle computeBinding;
    gpu::CompactPool pool{};

    std::vector<SlotBlas> slotBlases;
    std::vector<uint8_t> activeMask;
    std::vector<Md5Dispatch176> dispatches;
    Words routeHeaders;
    SkinnedTriangleResidency metadata;
    std::vector<std::shared_ptr<Md5Blas>> recordedBlases;

    uint32_t extent = 0;
    uint32_t previousExtent = 0;
    uint32_t activeInstances = 0;
    uint64_t metadataUploadBytes = 0;
    uint32_t maxDispatchVertices = 0;
    uint32_t builds = 0;
    uint32_t updates = 0;
    uint32_t released = 0;
    uint32_t continuous = 0;
    uint64_t uploadBytes = 0;
    uint64_t blasBytes = 0;
  };

  OfflineContext &context;
  UnifiedSkinnedArenaLimits limits;
  nvrhi::BufferHandle bindBuffer;
  nvrhi::BufferHandle indexBuffer;
  nvrhi::BindingLayoutHandle computeLayout;
  nvrhi::ComputePipelineHandle pipeline;
  std::vector<std::shared_ptr<FlightSlot>> flights;

  uint64_t bufferBytes = 0;
  uint32_t bindVertexHighwater = 0;
  uint32_t bindIndexHighwater = 0;
  bool initialized = false;

  static nvrhi::rt::AccelStructBuildFlags BlasFlags() noexcept {
    return nvrhi::rt::AccelStructBuildFlags::AllowUpdate |
           nvrhi::rt::AccelStructBuildFlags::PreferFastTrace;
  }

  static gpu::CompactPool MakeLayout(uint32_t physical, uint32_t current, uint32_t previous) {
    gpu::CompactPool p{};
    Check(Md5CompactLayout(physical, current, previous, p),
          "UnifiedSkinnedGpu compact pool addressing exceeds uint32");
    return p;
  }

  uint64_t TotalBlasBytes() const noexcept {
    uint64_t bytes = 0;
    for (const auto &f : flights) bytes += f->blasBytes;
    return bytes;
  }

  UnifiedSkinnedGpu(OfflineContext &ctx,
                    const UnifiedSkinnedArenaLimits &arenaLimits,
                    uint32_t flightCount,
                    const std::string &shaderDirectory)
      : context(ctx), limits(arenaLimits) {
    Check(limits.maxBindVertices && limits.maxBindIndices && limits.maxOutputVertices &&
              limits.maxSlots && limits.maxDispatches && limits.maxJoints &&
              limits.maxActiveTriangles && limits.maxMetadataTriangles && limits.maxGpuBytes && flightCount,
          "UnifiedSkinnedGpu requires explicit bounded capacities");

    const gpu::CompactPool basePool = MakeLayout(limits.maxOutputVertices, 0, 0);

    // Reject an undersized profile before allocating any of the large HD buffers.
    // Keep the device-aligned requirement and live BLAS checks below as well.
    const uint64_t sharedBytes = uint64_t(limits.maxBindVertices) * 112 + uint64_t(limits.maxBindIndices) * 4;
    const uint64_t flightBytes = basePool.bytes + uint64_t(limits.maxOutputVertices) * 48 +
        128 + 512 + uint64_t(limits.maxJoints) * 96 + uint64_t(limits.maxDispatches) * 176 +
        uint64_t(limits.maxSlots) * 80 + uint64_t(limits.maxMetadataTriangles) * SkinnedTriangleData::BytesPerTriangle;
    Check(sharedBytes <= limits.maxGpuBytes && flightBytes <= (limits.maxGpuBytes - sharedBytes) / flightCount,
          "UnifiedSkinnedGpu profile cannot hold fixed buffers before BLAS allocation");

    auto makeBuffer = [&](const char *name, uint64_t bytes, uint32_t stride = 0, bool asInput = false) {
      Check(bytes <= context.properties.limits.maxStorageBufferRange,
            "UnifiedSkinnedGpu buffer exceeds device storage-buffer range");
      nvrhi::BufferDesc d;
      d.debugName = name;
      d.byteSize = std::max<uint64_t>(bytes, stride ? stride : 16);
      d.structStride = stride;
      d.canHaveRawViews = true;
      d.canHaveUAVs = true;
      d.isAccelStructBuildInput = asInput;
      d.initialState = nvrhi::ResourceStates::ShaderResource;
      d.keepInitialState = true;
      auto b = context.device->createBuffer(d);
      Check(bool(b), "UnifiedSkinnedGpu buffer allocation exhausted");
      bufferBytes += context.device->getBufferMemoryRequirements(b).size;
      return b;
    };

    bindBuffer = makeBuffer("unified MD5 bind112 arena", uint64_t(limits.maxBindVertices) * 112, 112);
    indexBuffer = makeBuffer("unified MD5 index arena", uint64_t(limits.maxBindIndices) * 4, 4, true);

    std::ifstream file(shaderDirectory + "/md5-skinning.spv", std::ios::binary | std::ios::ate);
    Check(file.good(), "UnifiedSkinnedGpu md5-skinning.spv missing");
    const auto size = file.tellg();
    Check(size > 0, "UnifiedSkinnedGpu md5-skinning.spv empty");
    std::vector<char> binary(static_cast<size_t>(size));
    file.seekg(0);
    file.read(binary.data(), size);
    Check(file.good(), "UnifiedSkinnedGpu md5-skinning.spv read failed");

    nvrhi::ShaderDesc sd(nvrhi::ShaderType::Compute);
    sd.entryName = "main";
    auto shader = context.device->createShader(sd, binary.data(), binary.size());
    Check(bool(shader), "UnifiedSkinnedGpu compute shader unavailable");

    nvrhi::BindingLayoutDesc ld;
    ld.visibility = nvrhi::ShaderType::Compute;
    ld.registerSpaceIsDescriptorSet = false;
    ld.bindingOffsets = nvrhi::VulkanBindingOffsets()
                            .setShaderResourceOffset(0)
                            .setUnorderedAccessViewOffset(384);
    for (uint32_t i = 0; i < 4; ++i)
      ld.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(i));
    ld.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(5))
        .addItem(nvrhi::BindingLayoutItem::RawBuffer_UAV(9));
    computeLayout = context.device->createBindingLayout(ld);

    nvrhi::ComputePipelineDesc pd;
    pd.CS = shader;
    pd.bindingLayouts = {computeLayout};
    pipeline = context.device->createComputePipeline(pd);
    Check(bool(pipeline), "UnifiedSkinnedGpu compute pipeline unavailable");

    flights.reserve(flightCount);
    for (uint32_t i = 0; i < flightCount; ++i) {
      auto s = std::make_shared<FlightSlot>();
      s->pool = basePool;
      s->slotBlases.resize(limits.maxSlots);
      s->activeMask.resize(limits.maxSlots, 0);

      s->raw = makeBuffer("unified MD5 compact output", basePool.bytes, 0, true);
      s->hot = makeBuffer("unified MD5 HOT48", uint64_t(limits.maxOutputVertices) * 48);
      s->layout = makeBuffer("unified MD5 compact layout128", 128, 128);
      s->hotLayout = makeBuffer("unified MD5 HOT48 pool layouts", 512);
      s->joints = makeBuffer("unified MD5 current joint48", uint64_t(limits.maxJoints) * 48, 48);
      s->previousJoints = makeBuffer("unified MD5 previous joint48", uint64_t(limits.maxJoints) * 48, 48);
      s->dispatch = makeBuffer("unified MD5 dispatch176", uint64_t(limits.maxDispatches) * 176, 176);
      s->route = makeBuffer("unified MD5 route80", uint64_t(limits.maxSlots) * 80);
      s->primaryFacts = makeBuffer("unified MD5 primary triangle16", uint64_t(limits.maxMetadataTriangles) * sizeof(gpu::TriangleFact));
      s->triangles = makeBuffer("unified MD5 triangle36", uint64_t(limits.maxMetadataTriangles) * 36);
      s->policy = makeBuffer("unified MD5 candidate policy16", uint64_t(limits.maxMetadataTriangles) * 16);

      nvrhi::BindingSetDesc bs;
      bs.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(0, bindBuffer))
          .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(1, s->dispatch))
          .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(2, s->joints))
          .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(3, s->previousJoints))
          .addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(5, s->layout))
          .addItem(nvrhi::BindingSetItem::RawBuffer_UAV(9, s->raw));
      s->computeBinding = context.device->createBindingSet(bs, computeLayout);
      Check(bool(s->computeBinding), "UnifiedSkinnedGpu compute binding exhausted");
      flights.push_back(std::move(s));
    }

    Check(bufferBytes <= limits.maxGpuBytes,
          "UnifiedSkinnedGpu fixed buffer allocation exceeds maxGpuBytes budget");
  }

  void Attach(StaticGpuScene &scene, uint32_t flightSlot) {
    auto &s = *flights.at(flightSlot);
    scene.skinEnabled = true;
    scene.skinPool = s.pool;
    scene.skinIndices = bindIndexHighwater;
    scene.buffers["md5Indices"] = indexBuffer;
    scene.buffers["md5Raw"] = s.raw;
    scene.buffers["md5Hot"] = s.hot;
    scene.buffers["md5HotPools"] = s.hotLayout;
    scene.buffers["md5Route"] = s.route;
    scene.buffers["md5Triangles"] = s.triangles;
    scene.buffers["md5Policy"] = s.policy;
    scene.buffers["md5PrimaryFacts"] = s.primaryFacts;
  }

  uint32_t ActiveOutputExtent(uint32_t flightSlot) const noexcept {
    return flights.at(flightSlot)->extent;
  }

  // Prepares slot records, uploads lazy bind/index appends (empty in steady state),
  // runs GPU compute skinning, and builds/refits active BLASes for this flight.
  void PrepareAndRecord(uint32_t flightSlot,
                        StaticGpuScene &scene,
                        const UnifiedSkinnedFrameUpdate &update,
                        uint32_t skinDrawBase,
                        uint32_t skinGeomBase,
                        uint32_t rigidCount,
                        uint64_t rootStamp,
                        nvrhi::ICommandList *cmd,
                        uint64_t &outSourceUploadBytes) {
    auto &s = *flights.at(flightSlot);
    outSourceUploadBytes = 0;

    if (!initialized) {
      const gpu::SkinBindVertex112 zeroBind{};
      const uint32_t zeroIdx = 0;
      cmd->writeBuffer(bindBuffer, &zeroBind, sizeof(zeroBind));
      cmd->writeBuffer(indexBuffer, &zeroIdx, sizeof(zeroIdx));
      std::vector<uint32_t> zeroRoute(size_t(limits.maxSlots) * 20u, 0u);
      for (auto &f : flights) {
        cmd->writeBuffer(f->route, zeroRoute.data(), zeroRoute.size() * 4);
      }
      initialized = true;
    }

    // 1. Append any newly discovered bind meshes and index subsets (zero in steady state).
    for (const auto &ba : update.bindAppends) {
      Check(ba.vertexBase <= limits.maxBindVertices &&
                ba.vertexCount <= limits.maxBindVertices - ba.vertexBase &&
                ba.vertices.size() == ba.vertexCount,
            "UnifiedSkinnedGpu bind append out of range");
      const uint64_t bytes = uint64_t(ba.vertexCount) * sizeof(gpu::SkinBindVertex112);
      cmd->writeBuffer(bindBuffer, ba.vertices.data(), bytes,
                       uint64_t(ba.vertexBase) * sizeof(gpu::SkinBindVertex112));
      outSourceUploadBytes += bytes;
    }
    for (const auto &ia : update.indexAppends) {
      Check(ia.indexBase <= limits.maxBindIndices &&
                ia.indexCount <= limits.maxBindIndices - ia.indexBase &&
                ia.indices.size() == ia.indexCount,
            "UnifiedSkinnedGpu index append out of range");
      const uint64_t bytes = uint64_t(ia.indexCount) * sizeof(uint32_t);
      cmd->writeBuffer(indexBuffer, ia.indices.data(), bytes,
                       uint64_t(ia.indexBase) * sizeof(uint32_t));
      outSourceUploadBytes += bytes;
    }

    // 2. Reset per-frame staging on this retired flight slot.
    std::fill(s.activeMask.begin(), s.activeMask.end(), 0);
    s.dispatches.clear();
    s.routeHeaders.clear();
    s.recordedBlases.clear();
    s.extent = update.outputVertexHighwater;
    s.previousExtent = 0;
    s.activeInstances = uint32_t(update.activeSlots.size());
    s.metadataUploadBytes = 0;
    Check(update.triangles.extent <= limits.maxMetadataTriangles &&
              update.triangles.instanceTriangles <= limits.maxActiveTriangles,
          "UnifiedSkinnedGpu triangle packet exceeds capacity");
    s.maxDispatchVertices = 0;
    s.builds = 0;
    s.updates = 0;
    s.released = 0;
    s.continuous = 0;
    s.uploadBytes = 0;

    for (const auto &inst : update.activeSlots) {
      Check(inst.slotIndex < limits.maxSlots, "UnifiedSkinnedGpu active slot out of bounds");
      s.activeMask[inst.slotIndex] = 1;
    }

    // Reclaim BLASes for slots no longer active on this retired flight.
    for (uint32_t slot = 0; slot < limits.maxSlots; ++slot) {
      if (!s.activeMask[slot] && s.slotBlases[slot].blas) {
        s.blasBytes -= s.slotBlases[slot].blas->bytes;
        s.slotBlases[slot] = {};
        ++s.released;
      }
    }

    const uint32_t activeCount = uint32_t(update.activeSlots.size());
    s.routeHeaders.assign(size_t(std::max(1u, activeCount)) * 20u, 0u);
    s.recordedBlases.reserve(activeCount);

    std::vector<std::shared_ptr<void>> owners;
    owners.reserve(activeCount);

    const uint64_t posStreamOffset = MakeLayout(limits.maxOutputVertices, 0, 0).streams[0].offset;

    for (uint32_t denseIdx = 0; denseIdx < activeCount; ++denseIdx) {
      const auto &inst = update.activeSlots[denseIdx];
      const auto &var = *inst.variant;
      const uint32_t physicalDraw = skinDrawBase + inst.slotIndex;
      const uint32_t firstGeom = skinGeomBase + inst.slotIndex * 2u;
      const uint32_t split = var.firstCutoutIndex;
      const uint32_t geomCount = split ? 2u : 1u;
      const uint32_t firstTriangle = inst.metadataBase;
      Check(firstTriangle <= update.triangles.extent &&
                var.primitiveCount <= update.triangles.extent - firstTriangle,
            "UnifiedSkinnedGpu instance references invalid triangle range");
      const uint32_t customId = 2u + rigidCount + denseIdx;

      if (inst.continuous) {
        ++s.continuous;
        s.previousExtent = std::max(s.previousExtent, inst.outputVertexBase + inst.outputVertexCount);
      }

      // Populate SceneInstance (pool 3)
      auto &row = scene.layout.instances.at(physicalDraw);
      row = {};
      row.firstGeometry = firstGeom;
      row.geometryCount = geomCount;
      row.currentTransformIndex = gpu::Absent;
      row.previousTransformIndex = gpu::Absent;
      row.legacyCustomInstanceId = customId;
      row.instanceKind = 3u;
      row.stableInstanceIdLo = inst.entityHandle + 1u;
      row.stableInstanceIdHi = uint32_t(inst.generation);
      row.previousPositionPool = inst.continuous ? 3u : gpu::Absent;
      row.previousPositionBase = inst.continuous ? inst.outputVertexBase : gpu::Absent;
      row.previousPositionCount = inst.continuous ? inst.outputVertexCount : 0u;
      // Bits 0..1 (3u) + bits 2..3 (12u) = 15u enables skinned per-vertex motion in upt_primary_motion.slang.
      row.continuityFlags = inst.continuous ? 15u : 0u;
      auto packRgb = [](float value) -> uint32_t {
        uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
      };
      row.reserved0 = packRgb(inst.emitterTint[0]);
      row.reserved1 = packRgb(inst.emitterTint[1]);
      row.reserved2 = packRgb(inst.emitterTint[2]);
      if (!inst.dissolveRows.empty()) {
        Check(scene.skinDissolveBase != gpu::Absent &&
              inst.dissolveRows.size() <= gpu::SkinnedDissolveBindingsPerSlot,
              "Missing skinned dissolve stage capacity");
        const uint32_t base = scene.skinDissolveBase + inst.slotIndex * gpu::SkinnedDissolveBindingsPerSlot;
        // Low bits bound the material lookup. A living or reused slot points
        // to no rows, even if this retired bank still stores earlier thresholds.
        row.topologyEpoch = (base << 3) | uint32_t(inst.dissolveRows.size());
        const uint64_t bytes = inst.dissolveRows.size() * sizeof(inst.dissolveRows[0]);
        cmd->writeBuffer(scene.buffers.at("rigid-conditional"), inst.dissolveRows.data(), bytes,
                         uint64_t(base) * sizeof(inst.dissolveRows[0]));
      }

      // Populate 1 or 2 SceneGeometry records
      for (uint32_t gIdx = 0; gIdx < geomCount; ++gIdx) {
        auto &geom = scene.layout.geometries.at(firstGeom + gIdx);
        geom = {};
        geom.attributePool = 3u;
        geom.indexBase = var.indexBase + gIdx * split;
        geom.indexCount = (split && gIdx == 0) ? split : (var.indexCount - gIdx * split);
        geom.positionBase = geom.normalBase = geom.tangentBase = geom.bitangentBase =
            geom.uvBase = geom.colorBase = geom.colorAddBase = inst.outputVertexBase;
        geom.vertexCount = inst.outputVertexCount;
        geom.triangleFactBase = firstTriangle + gIdx * (split / 3u);
        geom.uniformMaterialIndex = var.uniformMaterial;
        geom.uniformTriangleClassFlags = 2u;
        geom.legacyPrimitiveBase = gIdx * (split / 3u);
        geom.primitiveCount = geom.indexCount / 3u;
        geom.geometryFlags = 1u; // Always read per-triangle facts from md5PrimaryFacts
      }

      // CandidateRoute & AlphaRoute
      scene.layout.routes.at(physicalDraw) = {
          customId, 3u, var.primitiveCount, geomCount,
          firstTriangle, var.uniformMaterial, 2u, 0u};
      scene.layout.alpha.at(physicalDraw) = {
          var.indexBase, var.indexCount, inst.outputVertexBase, inst.outputVertexCount,
          var.primitiveCount, 3u, split / 3u, 0u};

      // 80-byte secondary decode route header (indexed densely by denseIdx)
      auto *header = s.routeHeaders.data() + size_t(denseIdx) * 20u;
      header[0] = customId;
      header[1] = var.indexBase;
      header[2] = inst.outputVertexBase;
      header[3] = inst.continuous ? inst.outputVertexBase : gpu::Absent;
      header[4] = firstTriangle;
      header[5] = inst.outputVertexCount;
      header[6] = var.indexCount;
      header[7] = var.primitiveCount;
      header[8] = 2u | (inst.continuous ? 1u : 0u);
      header[9] = row.stableInstanceIdLo;
      header[10] = row.stableInstanceIdHi;
      header[11] = physicalDraw + 1u;
      header[15] = uint32_t(rootStamp);
      header[16] = uint32_t(rootStamp >> 32);
      header[17] = activeCount;

      // Compute skinning dispatch record(s)
      for (const auto &span : var.dispatchSpans) {
        Md5Dispatch176 d{};
        d.source = var.bindVertexBase + span.localVertexOffset;
        d.output = inst.outputVertexBase + span.localVertexOffset;
        d.previous = inst.continuous ? d.output : gpu::Absent;
        d.vertices = span.vertexCount;
        d.currentJoints = inst.currentJointOffset;
        d.previousJoints = inst.continuous ? inst.previousJointOffset : gpu::Absent;
        d.surface = denseIdx;
        d.flags = inst.continuous ? 0x11u : 0u;
        d.triangles = var.primitiveCount;
        d.currentTransform = inst.currentTransform;
        d.previousTransform = inst.previousTransform;
        if (span.eye != gpu::Absent) {
          const auto &planes = inst.eyePlanes.at(span.eye);
          std::copy_n(planes.data(), 4, d.uv0);
          std::copy_n(planes.data() + 4, 4, d.uv1);
          d.flags |= 0x40u; // PT_SKINNED_DISPATCH_EYE_PLANES
          if (inst.eyeOnReceiver.at(span.eye)) d.flags |= 0x80u;
        } else if (span.hasPrimaryUv) {
          std::copy_n(span.primaryUvMatrix.data(), 3, d.uv0);
          std::copy_n(span.primaryUvMatrix.data() + 3, 3, d.uv1);
          d.flags |= 0x20u;
        } else {
          d.uv0[0] = 1.0f;
          d.uv1[1] = 1.0f;
        }
        s.dispatches.push_back(d);
        s.maxDispatchVertices = std::max(s.maxDispatchVertices, d.vertices);
      }

      // BLAS lookup / creation for this slot on this flight
      auto &sb = s.slotBlases[inst.slotIndex];
      if (!sb.Matches(inst.generation, inst.outputVertexBase, inst.outputVertexCount,
                      var.indexBase, var.indexCount, split)) {
        if (sb.blas) {
          s.blasBytes -= sb.blas->bytes;
          ++s.released;
        }
        nvrhi::rt::GeometryTriangles t;
        t.vertexBuffer = s.raw;
        t.vertexOffset = posStreamOffset + uint64_t(inst.outputVertexBase) * 12;
        t.vertexStride = 12;
        t.vertexCount = inst.outputVertexCount;
        t.vertexFormat = nvrhi::Format::RGB32_FLOAT;
        t.indexBuffer = indexBuffer;
        t.indexOffset = uint64_t(var.indexBase) * 4;
        t.indexCount = var.indexCount;
        t.indexFormat = nvrhi::Format::R32_UINT;

        auto mesh = std::make_shared<Md5Blas>();
        mesh->SetGeometry(t, split);
        auto desc = mesh->BuildDesc(BlasFlags());
        mesh->as = context.device->createAccelStruct(desc);
        Check(bool(mesh->as), "UnifiedSkinnedGpu BLAS allocation exhausted");
        mesh->bytes = context.device->getAccelStructMemoryRequirements(mesh->as).size;
        mesh->built = false;

        s.blasBytes += mesh->bytes;
        Check(bufferBytes + TotalBlasBytes() <= limits.maxGpuBytes,
              "UnifiedSkinnedGpu dynamic BLAS pool exceeds maxGpuBytes budget");

        sb.blas = std::move(mesh);
        sb.generation = inst.generation;
        sb.outputBase = inst.outputVertexBase;
        sb.vertexCount = inst.outputVertexCount;
        sb.indexBase = var.indexBase;
        sb.indexCount = var.indexCount;
        sb.split = split;
      }

      s.recordedBlases.push_back(sb.blas);
      owners.push_back(sb.blas);

      // Hardware TLAS instance record (identity transform; vertices are skinned in world space)
      auto &hw = scene.hardwareRecords.at(physicalDraw);
      hw.instanceCustomIndex = customId & 0xffffffu;
      hw.mask = inst.visibilityMask;
      hw.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
      std::memset(&hw.transform, 0, sizeof(hw.transform));
      hw.transform.matrix[0][0] = hw.transform.matrix[1][1] = hw.transform.matrix[2][2] = 1.0f;
      hw.accelerationStructureReference = sb.blas->as->getDeviceAddress();
    }

    for (uint32_t i = 0; i < activeCount; ++i) {
      s.routeHeaders[size_t(i) * 20u + 18u] = update.triangles.extent;
      s.routeHeaders[size_t(i) * 20u + 19u] = s.previousExtent;
    }

    s.pool = MakeLayout(limits.maxOutputVertices, s.extent, s.previousExtent);
    s.pool.generationLo = uint32_t(rootStamp);
    s.pool.generationHi = uint32_t(rootStamp >> 32);

    scene.deformationOwners = std::move(owners);
    scene.skinPool = s.pool;
    scene.skinCount = activeCount;
    scene.skinTriangles = update.triangles.extent;
    scene.skinRigidCount = rigidCount;
    scene.skinIndices = update.bindIndexHighwater;

    // 3. Upload per-frame dynamic pose/dispatch/table buffers.
    auto upload = [&](nvrhi::IBuffer *buf, const void *data, size_t bytes) {
      if (bytes) {
        cmd->writeBuffer(buf, data, bytes);
        s.uploadBytes += bytes;
      }
    };
    upload(s.layout, &s.pool, 128);
    std::array<gpu::CompactPool, 4> hotPools{};
    hotPools[3] = s.pool;
    upload(s.hotLayout, hotPools.data(), 512);
    upload(s.joints, update.currentJoints.data(), update.currentJoints.size() * sizeof(gpu::Affine));
    upload(s.previousJoints, update.previousJoints.data(), update.previousJoints.size() * sizeof(gpu::Affine));
    upload(s.dispatch, s.dispatches.data(), s.dispatches.size() * sizeof(Md5Dispatch176));
    upload(s.route, s.routeHeaders.data(), size_t(std::max(1u, activeCount)) * 80u);
    // The same immutable variant may appear on many independently posed slots.
    // Upload directly into the retired flight's dense tables, once per changed range.
    s.metadata.Record(update.triangles, [&](const SkinnedTriangleLayout::Range &range) {
      const bool valid = range.Upload(update.triangles.extent, s.primaryFacts, s.triangles, s.policy,
          [&](const nvrhi::BufferHandle &dst, const void *src, size_t bytes, size_t offset) {
            cmd->writeBuffer(dst, src, bytes, offset);
            s.metadataUploadBytes += bytes;
          });
      Check(valid, "UnifiedSkinnedGpu inconsistent variant triangle data");
    });
    s.uploadBytes += s.metadataUploadBytes;

    if (s.dispatches.empty() || s.recordedBlases.empty()) return;

    // 4. GPU compute skinning dispatch.
    Check(s.maxDispatchVertices > 0 &&
              1u + (s.maxDispatchVertices - 1u) / 64u <= context.properties.limits.maxComputeWorkGroupCount[0] &&
              s.dispatches.size() <= context.properties.limits.maxComputeWorkGroupCount[1],
          "UnifiedSkinnedGpu compute dispatch exceeds device workgroup limits");

    nvrhi::ComputeState state;
    state.pipeline = pipeline;
    state.bindings = {s.computeBinding};
    cmd->setComputeState(state);
    cmd->dispatch(1u + (s.maxDispatchVertices - 1u) / 64u, uint32_t(s.dispatches.size()), 1);

    // 5. Barrier + batched BLAS BUILD (first presentation / topology change) or UPDATE (steady refit).
    cmd->setBufferState(s.raw, nvrhi::ResourceStates::AccelStructBuildInput);
    cmd->setBufferState(indexBuffer, nvrhi::ResourceStates::AccelStructBuildInput);
    for (auto &mesh : s.recordedBlases)
      cmd->setAccelStructState(mesh->as, nvrhi::ResourceStates::AccelStructBuildBlas);
    cmd->commitBarriers();

    VkMemoryBarrier read{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    read.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkCommandBuffer cb = cmd->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer);
    vkCmdPipelineBarrier(cb,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         0, 1, &read, 0, nullptr, 0, nullptr);

    for (auto &mesh : s.recordedBlases)
      cmd->setAccelStructState(mesh->as, nvrhi::ResourceStates::AccelStructBuildBlas |
                                             nvrhi::ResourceStates::AccelStructWrite);
    cmd->commitBarriers();

    struct Restore {
      nvrhi::ICommandList *cmd;
      ~Restore() { cmd->setEnableAutomaticBarriers(true); }
    } restore{cmd};
    cmd->setEnableAutomaticBarriers(false);

    for (auto &mesh : s.recordedBlases) {
      auto flags = BlasFlags();
      if (mesh->built) {
        flags = flags | nvrhi::rt::AccelStructBuildFlags::PerformUpdate;
        ++s.updates;
      } else {
        ++s.builds;
      }
      cmd->buildBottomLevelAccelStruct(mesh->as, mesh->geometry.data(), mesh->sectionCount, flags);
    }

    cmd->setEnableAutomaticBarriers(true);
    for (auto &mesh : s.recordedBlases)
      cmd->setAccelStructState(mesh->as, nvrhi::ResourceStates::AccelStructBuildBlas);
    cmd->setBufferState(s.raw, nvrhi::ResourceStates::ShaderResource);
    cmd->commitBarriers();
  }

  void Submitted(uint32_t flightSlot, uint32_t nextBindVertices, uint32_t nextBindIndices) {
    bindVertexHighwater = std::max(bindVertexHighwater, nextBindVertices);
    bindIndexHighwater = std::max(bindIndexHighwater, nextBindIndices);
    flights.at(flightSlot)->metadata.Submitted();
    for (auto &mesh : flights.at(flightSlot)->recordedBlases) {
      mesh->built = true;
    }
  }
};

} // namespace renderer_clean::connected
