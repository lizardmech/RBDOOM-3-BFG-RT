// SPDX-License-Identifier: GPL-3.0-or-later
// Included by ConnectedStaticGpu.cpp, where the accepted scene bindings live.

static idCVar r_PTglass("r_PTglass", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,
    "Resolve ordinary path-traced glass after reconstruction");

static idCVar r_PTglassdistortion("r_PTglassdistortion", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,
    "Displace transmitted glass beauty after reconstruction");

static idCVar r_PTglassreflectionlighting("r_PTglassreflectionlighting", "0",
    CVAR_RENDERER | CVAR_ARCHIVE | CVAR_INTEGER, "Direct lighting at reflected glass hits: 0 flat, 1 unshadowed, 2 one shadow",
    0, 2);

#include "TransientCardGpu.inl"

class OrdinaryGlassGpu {
  TransientCardGpu cards_;
  static constexpr uint32_t VertexCapacity = 262144, DrawCapacity = 1024;
  static constexpr uint32_t PosedVertexCapacity = 4096;
  static constexpr size_t LightsPerPane = 8;
  struct Draw {
    gpu::Affine affine;
    std::array<uint32_t, 4> mesh;
    std::array<uint32_t, 4> coverageControl;
    std::array<float, 6> maskUv, normalUv, filterUv;
    std::array<uint32_t, LightsPerPane> lightIds;
    uint32_t artwork;
    std::array<float, 6> artworkUv;
    uint32_t receiverMaterial;
  };
  struct View {
    std::array<float, 4> origin, forward, left, up;
    std::array<uint32_t, 4> source;
    std::array<float, 4> jitter, extent;
    std::array<uint32_t, 4> snapshot;
    std::array<uint32_t, 4> screens;
  };
  static_assert(sizeof(GlassVertex) == 48 && sizeof(Draw) == 216 && sizeof(View) == 144);
  struct Upload {
    std::shared_ptr<const std::vector<GlassPane>> owner;
    uint32_t first;
    const GlassPane *pane;
  };
  using MeshMap = std::map<const GlassPane *, Upload>;

  MeshMap resident_, pending_;
  uint32_t highwater_ = 0, pendingEnd_ = 0;
  nvrhi::BufferHandle vertices_, draws_, view_;
  nvrhi::TextureHandle coverage_, depth_, snapshot_;
  nvrhi::FramebufferHandle framebuffer_;
  nvrhi::BindingLayoutHandle rasterLayout_;
  nvrhi::BindingSetHandle rasterSet_;
  nvrhi::IResource *rasterRepeatSampler_ = nullptr;
  std::array<nvrhi::BindingLayoutHandle, 2> resolveLayout_;
  nvrhi::GraphicsPipelineHandle raster_;
  std::array<nvrhi::ComputePipelineHandle, 4> resolve_;
  nvrhi::SamplerHandle clamp_;
  std::array<bool, 2> reported_{};

  static nvrhi::ShaderHandle Shader(nvrhi::IDevice *device, const std::string &dir,
      const char *name, nvrhi::ShaderType type, const char *entry) {
    std::ifstream file(dir + '/' + name + ".spv", std::ios::binary | std::ios::ate);
    if (!file) return {};
    const auto bytes = file.tellg();
    if (bytes <= 0) return {};
    std::vector<char> data(static_cast<size_t>(bytes));
    if (!file.seekg(0) || !file.read(data.data(), bytes)) return {};
    nvrhi::ShaderDesc desc(type);
    desc.entryName = entry;
    return device->createShader(desc, data.data(), data.size());
  }

  bool Prepare(nvrhi::IDevice *device, const OfflineStage &path, const std::string &dir,
      uint32_t w, uint32_t h, uint32_t format, bool distortion) {
    using namespace nvrhi;
    if (!framebuffer_ || coverage_->getDesc().width != w || coverage_->getDesc().height != h) {
      TextureDesc desc;
      desc.width = w;
      desc.height = h;
      desc.format = Format::R32_UINT;
      desc.isRenderTarget = true;
      desc.initialState = ResourceStates::ShaderResource;
      desc.keepInitialState = true;
      desc.debugName = "PT glass primitive coverage";
      auto coverage = device->createTexture(desc);
      desc.format = Format::D32;
      desc.initialState = ResourceStates::DepthWrite;
      desc.debugName = "PT nearest glass depth";
      auto depth = device->createTexture(desc);
      if (!coverage || !depth) return false;
      auto fb = device->createFramebuffer(FramebufferDesc().addColorAttachment(coverage).setDepthAttachment(depth));
      if (!fb) return false;
      coverage_ = std::move(coverage);
      depth_ = std::move(depth);
      framebuffer_ = std::move(fb);
    }

    if (!raster_) {
      BufferDesc desc;
      desc.canHaveRawViews = true;
      desc.keepInitialState = true;
      desc.initialState = ResourceStates::ShaderResource;
      desc.byteSize = (VertexCapacity + PosedVertexCapacity) * sizeof(GlassVertex);
      desc.debugName = "PT glass resident triangle vertices";
      vertices_ = device->createBuffer(desc);
      desc.byteSize = DrawCapacity * sizeof(Draw);
      desc.debugName = "PT glass visible owner draws";
      draws_ = device->createBuffer(desc);
      desc.canHaveRawViews = false;
      desc.isConstantBuffer = true;
      desc.byteSize = sizeof(View);
      desc.initialState = ResourceStates::ConstantBuffer;
      desc.debugName = "PT glass coverage view";
      view_ = device->createBuffer(desc);
      if (!vertices_ || !draws_ || !view_) return false;
      clamp_ = device->createSampler(SamplerDesc().setAllAddressModes(SamplerAddressMode::Clamp));
      if (!clamp_) return false;

      BindingLayoutDesc rasterLayout;
      rasterLayout.visibility = ShaderType::All;
      rasterLayout.bindingOffsets = {0, 0, 0, 0};
      rasterLayout.bindings = {BindingLayoutItem::RawBuffer_SRV(0), BindingLayoutItem::RawBuffer_SRV(1),
          BindingLayoutItem::ConstantBuffer(2), BindingLayoutItem::Sampler(3),
          BindingLayoutItem::Sampler(4), BindingLayoutItem::PushConstants(5, 4)};
      rasterLayout_ = device->createBindingLayout(rasterLayout);
      if (!rasterLayout_) return false;
      GraphicsPipelineDesc pd;
      pd.VS = Shader(device, dir, "glass-coverage-vs", ShaderType::Vertex, "vsMain");
      pd.PS = Shader(device, dir, "glass-coverage-ps", ShaderType::Pixel, "psMain");
      if (!pd.VS || !pd.PS) return false;
      pd.renderState.rasterState.cullMode = RasterCullMode::None;
      // This projection preserves Doom's clockwise authored fronts. Paired
      // two-sided geometry masks a reversed setting; single-sided art does not.
      pd.renderState.rasterState.frontCounterClockwise = false;
      pd.renderState.rasterState.scissorEnable = true;
      pd.renderState.depthStencilState.setDepthTestEnable(true).setDepthWriteEnable(true).setDepthFunc(ComparisonFunc::Less);
      pd.bindingLayouts.push_back(rasterLayout_);
      pd.bindingLayouts.push_back(path.layouts[1]);
      raster_ = device->createGraphicsPipeline(pd, framebuffer_);
      if (!raster_) return false;
    }

    if (!resolveLayout_[distortion]) {
      auto layout = *path.layouts[0]->getDesc();
      layout.bindings = {};
      for (auto b : path.layouts[0]->getDesc()->bindings)
        if (SceneSetZero(b.slot)) layout.bindings.push_back(b);
      layout.bindings.push_back(BindingLayoutItem::PushConstants(224, 224));
      layout.bindings.push_back(BindingLayoutItem::Texture_UAV(596));
      layout.bindings.push_back(BindingLayoutItem::Texture_SRV(597));
      layout.bindings.push_back(BindingLayoutItem::RawBuffer_SRV(598));
      layout.bindings.push_back(BindingLayoutItem::RawBuffer_SRV(599));
      layout.bindings.push_back(BindingLayoutItem::ConstantBuffer(600));
      layout.bindings.push_back(BindingLayoutItem::Texture_SRV(601));
      layout.bindings.push_back(BindingLayoutItem::Sampler(602));
      layout.bindings.push_back(BindingLayoutItem::Texture_SRV(603));
      if (distortion) {
        layout.bindings.push_back(BindingLayoutItem::Texture_SRV(604));
        layout.bindings.push_back(BindingLayoutItem::Texture_SRV(605));
      }
      resolveLayout_[distortion] = device->createBindingLayout(layout);
      if (!resolveLayout_[distortion]) return false;
    }
    const uint32_t variant = format + 2u * uint32_t(distortion);
    if (!resolve_[variant]) {
      ComputePipelineDesc pd;
      const std::string name = std::string(format ? "glass-resolve-16" : "glass-resolve-32") +
          (distortion ? "-distort" : "");
      pd.CS = Shader(device, dir, name.c_str(), ShaderType::Compute, "main");
      if (!pd.CS) return false;
      pd.bindingLayouts.push_back(resolveLayout_[distortion]);
      for (uint32_t set = 1; set < 5; ++set) pd.bindingLayouts.push_back(path.layouts[set]);
      resolve_[variant] = device->createComputePipeline(pd);
    }
    return bool(resolve_[variant]);
  }

  uint64_t SnapshotBytes() const {
    if (!snapshot_) return 0;
    const auto &desc = snapshot_->getDesc();
    return uint64_t(desc.width) * desc.height * (desc.format == nvrhi::Format::RGBA16_FLOAT ? 8 : 16);
  }

  bool PrepareSnapshot(nvrhi::IDevice *device, const nvrhi::TextureDesc &output,
      const nvrhi::Rect &rect, uint64_t budget) {
    const uint32_t width = rect.maxX - rect.minX, height = rect.maxY - rect.minY;
    if (snapshot_) {
      const auto &old = snapshot_->getDesc();
      if (old.format == output.format && old.width >= width && old.height >= height)
        return SnapshotBytes() <= budget;
    }
    nvrhi::TextureDesc desc;
    desc.width = std::min(output.width, (width + 127) & ~127u);
    desc.height = std::min(output.height, (height + 127) & ~127u);
    desc.format = output.format;
    const uint64_t bytes = uint64_t(desc.width) * desc.height *
        (desc.format == nvrhi::Format::RGBA16_FLOAT ? 8 : 16);
    if (bytes > budget) return false;
    desc.initialState = nvrhi::ResourceStates::ShaderResource;
    desc.keepInitialState = true;
    desc.debugName = "PT glass transmission snapshot";
    auto texture = device->createTexture(desc);
    if (!texture) return false;
    snapshot_ = std::move(texture);
    common->Printf("PT glass distortion snapshot: %ux%u, %llu bytes\n",
        desc.width, desc.height, (unsigned long long)bytes);
    return true;
  }

  static bool SceneSetZero(uint32_t slot) {
    // The glass resolve uses the existing path resources, limited to its
    // reflected set zero. In particular, path's beauty UAV is excluded.
    return slot == 0 || slot == 2 || slot == 3 || slot == 5 || slot == 63 ||
        (slot >= 7 && slot <= 21) || (slot >= 160 && slot <= 176);
  }

  static bool Bounds(const GlassPane &pane, const gpu::Affine &affine, const View &view,
      nvrhi::Rect &rect) {
    const int w = int(view.extent[0]), h = int(view.extent[1]);
    float loX = float(w), loY = float(h), hiX = 0.f, hiY = 0.f;
    uint32_t inFront = 0;
    for (unsigned corner = 0; corner < 8; ++corner) {
      std::array<float, 4> local{};
      for (unsigned i = 0; i < 3; ++i) local[i] = (corner & (1u << i)) ? pane.max[i] : pane.min[i];
      local[3] = 1.f;
      const auto dot = [](const float *row, const auto &point, unsigned count) {
        float out = 0.f;
        for (unsigned i = 0; i < count; ++i) out += row[i] * point[i];
        return out;
      };
      const std::array<float, 3> p{dot(affine.row0, local, 4) - view.origin[0],
          dot(affine.row1, local, 4) - view.origin[1], dot(affine.row2, local, 4) - view.origin[2]};
      const float d = dot(view.forward.data(), p, 3);
      if (d < .1f) continue;
      ++inFront;
      const float x = (.5f - .5f * dot(view.left.data(),p,3) / (d * view.forward[3])) * w + view.jitter[2];
      const float y = (.5f - .5f * dot(view.up.data(),p,3) / (d * view.left[3])) * h + view.jitter[3];
      loX = std::min(loX, x); loY = std::min(loY, y);
      hiX = std::max(hiX, x); hiY = std::max(hiY, y);
    }
    if (!inFront) return false;
    const auto floorClamp = [](float x, int lim) { return int(std::clamp(std::floor(x),0.f,float(lim))); };
    const auto ceilClamp = [](float x, int lim) { return int(std::clamp(std::ceil(x),0.f,float(lim))); };
    rect = inFront == 8 ? nvrhi::Rect(floorClamp(loX-1,w),ceilClamp(hiX+1,w),
        floorClamp(loY-1,h),ceilClamp(hiY+1,h)) : nvrhi::Rect(w,h);
    return rect.minX < rect.maxX && rect.minY < rect.maxY;
  }

  static nvrhi::Rect FreeScreenBounds(const gpu::Uint4 *rows, const View &view, bool weapon=false) {
    nvrhi::Rect united(int(view.extent[0]),0,int(view.extent[1]),0);
    const uint32_t mask=rows ? (weapon ? rows[0].w : rows[0].y) : 0u;
    if (!mask) return united;
    const auto unpack = [](const gpu::Uint4 &row) {
      std::array<float,4> result;
      std::memcpy(result.data(), &row, sizeof(row));
      return result;
    };
    const gpu::Affine identity{{1,0,0,0},{0,1,0,0},{0,0,1,0}};
    for (uint32_t tile=0; tile<gpu::WorldScreenTiles; ++tile) {
      if (!(mask & (1u << tile))) continue;
      const auto *sheet = rows + 1 + tile * gpu::WorldScreenRowsPerTile;
      const auto u = unpack(sheet[1]), v = unpack(sheet[2]), n = unpack(sheet[3]);
      const idVec3 uAxis(u[0],u[1],u[2]), vAxis(v[0],v[1],v[2]), normal(n[0],n[1],n[2]);
      const float determinant = uAxis * vAxis.Cross(normal);
      if (std::abs(determinant) < 1e-12f ||
          idVec3(view.origin[0],view.origin[1],view.origin[2]) * normal + n[3] <= 0.f) continue;
      const idVec3 s = vAxis.Cross(normal) * (1.f / determinant);
      const idVec3 t = normal.Cross(uAxis) * (1.f / determinant);
      const idVec3 origin = s * -u[3] + t * -v[3] - uAxis.Cross(vAxis) * (n[3] / determinant);
      const auto uv = unpack(sheet[4]);
      GlassPane bounds;
      bounds.min.fill(std::numeric_limits<float>::max());
      bounds.max.fill(std::numeric_limits<float>::lowest());
      for (unsigned corner=0; corner<4; ++corner) {
        const idVec3 p = origin + s * uv[corner & 1u ? 2 : 0] + t * uv[corner & 2u ? 3 : 1];
        for (unsigned axis=0; axis<3; ++axis) {
          bounds.min[axis] = std::min(bounds.min[axis],p[axis]);
          bounds.max[axis] = std::max(bounds.max[axis],p[axis]);
        }
      }
      nvrhi::Rect projected;
      if (!Bounds(bounds,identity,view,projected)) continue;
      united.minX = std::min(united.minX,projected.minX);
      united.maxX = std::max(united.maxX,projected.maxX);
      united.minY = std::min(united.minY,projected.minY);
      united.maxY = std::max(united.maxY,projected.maxY);
    }
    return united;
  }

  static void SelectLights(Draw &draw, const GlassPane &pane,
      const std::vector<SphereLightRecord> &lights, uint32_t lightPrefix) {
    draw.lightIds.fill(gpu::Absent);
    if ((pane.flags & (32u | 128u)) == 0u) return;

    std::array<float, 3> center{}, halfSize{};
    for (size_t k = 0; k < 3; ++k) {
      center[k] = (pane.min[k] + pane.max[k]) * .5f;
      halfSize[k] = (pane.max[k] - pane.min[k]) * .5f;
    }
    const std::array<const float *, 3> rows{draw.affine.row0, draw.affine.row1, draw.affine.row2};
    std::array<float, 3> world{}, extent{};
    for (size_t k = 0; k < 3; ++k) {
      world[k] = rows[k][3];
      for (size_t j = 0; j < 3; ++j) {
        world[k] += rows[k][j] * center[j];
        extent[k] += std::abs(rows[k][j]) * halfSize[j];
      }
    }

    // Rank this pane's current local lights once, independently of its pixel count.
    std::array<float, LightsPerPane> scores{};
    for (uint32_t i = 0; i < lights.size(); ++i) {
      const auto &light = lights[i];
      if (light.type != 2 || light.uvOrDoomParams[2] < 0.f) continue;
      const float radius = light.positionAndRadius[3];
      const float influence = light.uvOrDoomParams[0];
      float distanceSq = 0.f;
      for (size_t k = 0; k < 3; ++k) {
        const float d = std::max(0.f, std::abs(world[k] - light.positionAndRadius[k]) - extent[k]);
        distanceSq += d * d;
      }
      if (distanceSq >= influence * influence) continue;
      const float score = light.radianceAndLuminance[3] * radius * radius /
          std::max(radius * radius, distanceSq);
      if (!(score > scores.back())) continue;
      size_t slot = scores.size() - 1;
      while (slot && score > scores[slot - 1]) {
        scores[slot] = scores[slot - 1];
        draw.lightIds[slot] = draw.lightIds[slot - 1];
        --slot;
      }
      scores[slot] = score;
      draw.lightIds[slot] = lightPrefix + i;
    }
  }

public:
  void Begin() {
    pending_.clear();
    pendingEnd_ = highwater_;
  }

  void Accept() {
    resident_.merge(pending_);
    highwater_ = pendingEnd_;
  }

  uint64_t Bytes() const {
    return cards_.Bytes() + SnapshotBytes() + (coverage_ ? uint64_t(coverage_->getDesc().width) * coverage_->getDesc().height * 8 : 0)
        + (vertices_ ? (VertexCapacity + PosedVertexCapacity) * sizeof(GlassVertex) + DrawCapacity * sizeof(Draw) + sizeof(View) : 0);
  }

  void Record(OfflineContext &context, nvrhi::ICommandList *cmd, const std::string &dir,
      const OfflineStage &path, const nvrhi::BindingSetVector &pathSets, nvrhi::ITexture *hdr,
      nvrhi::ITexture *receiver, nvrhi::ITexture *identity, const NativeCameraSnapshot &camera,
      float jitterX, float jitterY, float weaponNear, bool reconstructed,
      const GlassOwners &areas, const GlassOwners *rigid, const UnifiedSkinnedFrameUpdate *skin, const gpu::Uint4 *screenRows,
      const TransientCardFrame *cards, const std::vector<SphereLightRecord> &lights, uint32_t lightPrefix,
      const uint32_t *controls, float emissiveViewScale, uint64_t budget) {
    using namespace nvrhi;
    if (!camera.valid || (areas.empty() && (!rigid || rigid->empty()) &&
        (!skin || skin->activeSlots.empty()) && (!screenRows || !screenRows[0].y) && !cards)) return;
    const bool opticalEnabled = r_PTglass.GetBool();
    const bool distortionRequested = opticalEnabled && r_PTglassdistortion.GetBool();
    if (!distortionRequested) snapshot_ = nullptr;
    const auto &output = hdr->getDesc();
    const bool half = output.format == Format::RGBA16_FLOAT;
    if (!half && output.format != Format::RGBA32_FLOAT) return;
    const uint64_t baseBytes = uint64_t(output.width) * output.height * 8 +
        (VertexCapacity + PosedVertexCapacity) * sizeof(GlassVertex) + DrawCapacity * sizeof(Draw) + sizeof(View);
    if (baseBytes > budget && !cards) return;
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(context.physical,
        half ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_R32G32B32A32_SFLOAT, &properties);
    if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) return;
    const auto &internal = receiver->getDesc();
    View view{};
    constexpr float radians = 3.14159265358979323846f / 360.f;
    for (uint32_t i=0;i<3;++i) {
      view.origin[i] = camera.origin[i];
      view.forward[i] = camera.axes[0][i];
      view.left[i] = camera.axes[1][i];
      view.up[i] = camera.axes[2][i];
    }
    view.forward[3] = std::tan(camera.fovX * radians);
    view.left[3] = std::tan(camera.fovY * radians);
    if (!(view.forward[3]>0.f && view.left[3]>0.f)) return;
    view.source = {internal.width, internal.height, 0, 0};
    view.jitter = {jitterX, jitterY, reconstructed ? 0.f : jitterX, reconstructed ? 0.f : jitterY};
    view.extent = {float(output.width), float(output.height), weaponNear, r_PTglassreflectionlighting.GetFloat()};

    struct Pass {
      std::vector<Draw> draws;
      std::vector<uint32_t> counts;
      Rect scissor;
      bool canDistort = false;
    };
    // The opaque receiver's ambient draw must run before the glass in front of it.
    std::array<Pass, 2> passes;
    for (auto &pass : passes)
      pass.scissor = Rect(int(output.width),0,int(output.height),0);
    auto append = [&](const GlassPane &pane, const gpu::Affine &affine,
                      uint32_t base, const Rect &bounds) {
      Draw draw{affine, {base, pane.mask, pane.normal, pane.filter},
          {Word(pane.alphaCutoff), Word(pane.alphaScale), 0, pane.flags},
          pane.maskUv, pane.normalUv, pane.filterUv, {}, pane.artwork, pane.artworkUv,
          pane.receiverMaterial};
      SelectLights(draw, pane, lights, lightPrefix);
      auto &pass = passes[pane.receiverMaterial ? 0 : 1];
      pass.canDistort |= !pane.receiverMaterial && pane.normal != gpu::Absent && (pane.flags & 256u) == 0u;
      pass.draws.push_back(draw);
      pass.counts.push_back(uint32_t(pane.vertices.size()));
      pass.scissor.minX = std::min(pass.scissor.minX, bounds.minX);
      pass.scissor.minY = std::min(pass.scissor.minY, bounds.minY);
      pass.scissor.maxX = std::max(pass.scissor.maxX, bounds.maxX);
      pass.scissor.maxY = std::max(pass.scissor.maxY, bounds.maxY);
    };
    auto add = [&](const GlassOwners &owners) {
      for (const auto &[handle, owner] : owners) for (const auto &pane : *owner.panes) {
        Rect bounds;
        const auto &pass = passes[pane.receiverMaterial ? 0 : 1];
        if ((!opticalEnabled && (!pane.receiverMaterial || (pane.flags & GlassOpaqueMirror))) ||
            pass.draws.size() == DrawCapacity ||
            !Bounds(pane, owner.transform, view, bounds)) continue;
        uint32_t base;
        if (const auto cold = resident_.find(&pane); cold != resident_.end()) {
          base = cold->second.first;
        } else if (const auto fresh = pending_.find(&pane); fresh != pending_.end()) {
          base = fresh->second.first;
        } else {
          if (pane.vertices.size() > VertexCapacity - pendingEnd_) continue;
          base = pendingEnd_;
          pending_.emplace(&pane, Upload{owner.panes, base, &pane});
          pendingEnd_ += uint32_t(pane.vertices.size());
        }
        append(pane, owner.transform, base, bounds);
      }
    };
    add(areas);
    if (rigid) add(*rigid);
    std::vector<GlassVertex> posed;
    if (opticalEnabled && skin) for (const auto &slot : skin->activeSlots) {
      if (slot.isViewmodel || slot.visibilityMask == SkinnedRayMaskViewer || !slot.variant) continue;
      for (const auto &filter : slot.variant->opticalFilters) {
        const auto &source = filter.pane;
        if (passes[1].draws.size() == DrawCapacity || source.vertices.size() > PosedVertexCapacity - posed.size())
          continue;
        GlassPane pane = source;
        pane.min.fill(std::numeric_limits<float>::max());
        pane.max.fill(-std::numeric_limits<float>::max());
        for (size_t i = 0; i < pane.vertices.size(); ++i) {
          const auto &influence = filter.influences[i];
          auto &p = pane.vertices[i].position;
          const auto bindPosition = p;
          p = {};
          for (size_t k = 0; k < 4; ++k) {
            const auto joint = influence.joints[k] < slot.jointCount ? influence.joints[k] : 0u;
            const auto &affine = skin->currentJoints[slot.currentJointOffset + joint];
            const float weight = float(influence.weights[k]) / 255.f;
            const std::array<const float *, 3> rows{affine.row0, affine.row1, affine.row2};
            for (size_t d = 0; d < 3; ++d) {
              const auto *row = rows[d];
              p[d] += weight * (row[0] * bindPosition[0] + row[1] * bindPosition[1] +
                  row[2] * bindPosition[2] + row[3]);
            }
          }
          for (size_t d = 0; d < 3; ++d) {
            pane.min[d] = std::min(pane.min[d], p[d]);
            pane.max[d] = std::max(pane.max[d], p[d]);
          }
        }
        Rect bounds;
        if (!Bounds(pane, slot.currentTransform, view, bounds)) continue;
        const uint32_t base = VertexCapacity + uint32_t(posed.size());
        append(pane, slot.currentTransform, base, bounds);
        posed.insert(posed.end(), pane.vertices.begin(), pane.vertices.end());
      }
    }
    const Rect screenRect = FreeScreenBounds(screenRows, view);
    const bool visibleScreens = screenRect.minX < screenRect.maxX && screenRect.minY < screenRect.maxY;
    const Rect weaponRect = FreeScreenBounds(screenRows, view, true);
    const bool visibleWeapon = weaponNear>0.f && weaponRect.minX<weaponRect.maxX && weaponRect.minY<weaponRect.maxY;
    auto *device = context.device.Get();
    TransientCardGpu::Batch cardBatch;
    const auto recordCards = [&](ITexture *paneDepth, uint32_t phase) {
      if (phase!=2) {
        const uint64_t opticsBytes = Bytes() - cards_.Bytes();
        cards_.PrepareBatch(cardBatch,device,cmd,dir,path,pathSets,hdr,receiver,paneDepth,view,cards,lights,
            emissiveViewScale,budget-std::min(budget,opticsBytes));
      }
      cards_.Record(cardBatch,cmd,pathSets,hdr,cards,phase,passes[1].scissor);
    };
    if (passes[0].draws.empty() && passes[1].draws.empty() && !visibleScreens && !visibleWeapon) {
      recordCards(nullptr,0);
      return;
    }
    if (baseBytes > budget) { Begin(); return; }
    if (!Prepare(device,path,dir,output.width,output.height,half,false)) { Begin(); return; }
    Rect copyBounds;
    bool distortion = false;
    if (distortionRequested && passes[1].canDistort) {
      const auto &r = passes[1].scissor;
      // Match kGlassDistortionLimit and leave one pixel for bilinear taps.
      constexpr int border = 13;
      copyBounds = Rect(std::max(0, r.minX - border), std::min(int(output.width), r.maxX + border),
          std::max(0, r.minY - border), std::min(int(output.height), r.maxY + border));
      distortion = PrepareSnapshot(device,output,copyBounds,budget-baseBytes) &&
          Prepare(device,path,dir,output.width,output.height,half,true);
    }
    BindingSetItem repeatSampler{};
    BindingSetDesc desc;
    for (auto b : pathSets[0]->getDesc()->bindings) {
      if (b.slot == 5 && b.type == ResourceType::Sampler) repeatSampler = b;
      if (SceneSetZero(b.slot)) desc.bindings.push_back(b);
    }
    if (!repeatSampler.resourceHandle) { Begin(); return; }
    if (!rasterSet_ || rasterRepeatSampler_ != repeatSampler.resourceHandle) {
      repeatSampler.slot = 3;
      auto clampDesc = static_cast<ISampler *>(repeatSampler.resourceHandle)->getDesc();
      const auto maskClamp = device->createSampler(clampDesc.setAllAddressModes(SamplerAddressMode::Clamp));
      if (!maskClamp) { Begin(); return; }
      BindingSetDesc rasterBindings;
      rasterBindings.bindings = {BindingSetItem::RawBuffer_SRV(0, vertices_),
          BindingSetItem::RawBuffer_SRV(1, draws_), BindingSetItem::ConstantBuffer(2, view_),
          repeatSampler, BindingSetItem::Sampler(4, maskClamp), BindingSetItem::PushConstants(5, 4)};
      rasterSet_ = device->createBindingSet(rasterBindings, rasterLayout_);
      if (!rasterSet_) { Begin(); return; }
      rasterRepeatSampler_ = repeatSampler.resourceHandle;
    }
    desc.bindings.push_back(BindingSetItem::PushConstants(224,224));
    desc.bindings.push_back(BindingSetItem::Texture_UAV(596,hdr));
    desc.bindings.push_back(BindingSetItem::Texture_SRV(597,coverage_));
    desc.bindings.push_back(BindingSetItem::RawBuffer_SRV(598,vertices_));
    desc.bindings.push_back(BindingSetItem::RawBuffer_SRV(599,draws_));
    desc.bindings.push_back(BindingSetItem::ConstantBuffer(600,view_));
    desc.bindings.push_back(BindingSetItem::Texture_SRV(601,receiver));
    desc.bindings.push_back(BindingSetItem::Sampler(602,clamp_));
    desc.bindings.push_back(BindingSetItem::Texture_SRV(603,identity));
    const auto set = device->createBindingSet(desc,resolveLayout_[false]);
    nvrhi::BindingSetHandle distortedSet;
    if (distortion) {
      desc.bindings.push_back(BindingSetItem::Texture_SRV(604,snapshot_));
      desc.bindings.push_back(BindingSetItem::Texture_SRV(605,depth_));
      distortedSet = device->createBindingSet(desc,resolveLayout_[true]);
      distortion = bool(distortedSet);
    }
    if (!set) { Begin(); return; }
    for (const auto &[pane, upload] : pending_)
      cmd->writeBuffer(vertices_,pane->vertices.data(),pane->vertices.size()*sizeof(GlassVertex),
          uint64_t(upload.first)*sizeof(GlassVertex));
    if (!posed.empty())
      cmd->writeBuffer(vertices_, posed.data(), posed.size() * sizeof(GlassVertex),
          uint64_t(VertexCapacity) * sizeof(GlassVertex));

    // RR is external to the state tracker and can leave the selected beauty
    // in GENERAL. Synchronize all earlier writes before compute reads it.
    VkMemoryBarrier beauty{};
    beauty.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    beauty.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT;
    beauty.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT;
    VkCommandBuffer vk = cmd->getNativeObject(ObjectTypes::VK_CommandBuffer);
    vkCmdPipelineBarrier(vk,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,
        0,1,&beauty,0,nullptr,0,nullptr);

    const auto resolve = [&](const Rect &rect, bool distort, uint32_t screenPhase, bool hasPaneCoverage) {
      view.source[2] = uint32_t(rect.minX);
      view.source[3] = uint32_t(rect.minY);
      view.screens = {screenPhase, uint32_t(hasPaneCoverage), 0, 0};
      cmd->writeBuffer(view_, &view, sizeof(view));
      cmd->setBufferState(view_, ResourceStates::ConstantBuffer);
      cmd->setTextureState(hdr, AllSubresources, ResourceStates::UnorderedAccess);
      cmd->commitBarriers();
      ComputeState optical;
      optical.setPipeline(resolve_[uint32_t(half) + 2u * uint32_t(distort)]);
      optical.bindings = pathSets;
      optical.bindings[0] = distort ? distortedSet : set;
      cmd->setComputeState(optical);
      cmd->setPushConstants(controls,224);
      cmd->dispatch((rect.maxX-rect.minX+7)/8,(rect.maxY-rect.minY+7)/8,1);
      cmd->setTextureState(hdr, AllSubresources, ResourceStates::ShaderResource);
      cmd->commitBarriers();
    };

    for (const auto &pass : passes) {
      if (pass.draws.empty()) continue;
      const auto &scissor = pass.scissor;
      const bool opticalPass = &pass == &passes[1];
      const bool distort = distortion && opticalPass;
      cmd->writeBuffer(draws_, pass.draws.data(), pass.draws.size() * sizeof(Draw));
      cmd->writeBuffer(view_, &view, sizeof(view));
      cmd->clearTextureUInt(coverage_, AllSubresources, 0);
      cmd->clearDepthStencilTexture(depth_, AllSubresources, true, 1.f, false, 0);
      GraphicsState raster;
      raster.setFramebuffer(framebuffer_).setPipeline(raster_)
          .addBindingSet(rasterSet_).addBindingSet(pathSets[1]);
      raster.viewport.addViewport(Viewport(float(output.width),float(output.height))).addScissorRect(scissor);
      cmd->setGraphicsState(raster);
      for (uint32_t i=0;i<pass.counts.size();++i) {
        cmd->setPushConstants(&i,sizeof(i));
        cmd->draw(DrawArguments().setVertexCount(pass.counts[i]));
      }
      // Compose the far layers before the glass samples its transmission
      // source. Compose the near layers over the resolved pane.
      if (opticalPass && visibleScreens) resolve(screenRect, false, 1u, true);
      if (opticalPass) recordCards(depth_,1);
      if (distort) {
        const uint32_t width = copyBounds.maxX - copyBounds.minX, height = copyBounds.maxY - copyBounds.minY;
        view.snapshot = {uint32_t(copyBounds.minX), uint32_t(copyBounds.minY), width, height};
        const auto dest = TextureSlice().setSize(width, height, 1);
        const auto source = TextureSlice(dest).setOrigin(copyBounds.minX, copyBounds.minY);
        cmd->copyTexture(snapshot_, dest, hdr, source);
      }
      resolve(scissor, distort, 0u, false);
      if (opticalPass && visibleScreens) resolve(screenRect, false, 2u, true);
      if (opticalPass && !reported_[half]) {
        common->Printf("PT ordinary glass resolve: %u panes, %ux%u coverage bounds, %s HDR, %llu GPU bytes\n",
            uint32_t(pass.draws.size()), scissor.maxX-scissor.minX, scissor.maxY-scissor.minY,
            half ? "16-bit" : "32-bit", (unsigned long long)Bytes());
        reported_[half] = true;
      }
    }
    if (visibleScreens && passes[1].draws.empty()) resolve(screenRect, false, 1u, false);
    if (visibleWeapon) resolve(weaponRect, false, 3u, !passes[1].draws.empty());
    if (passes[1].draws.empty()) recordCards(nullptr,0);
    else recordCards(depth_,2);
  }
};
