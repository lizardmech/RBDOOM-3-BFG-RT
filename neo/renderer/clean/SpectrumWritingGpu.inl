// SPDX-License-Identifier: GPL-3.0-or-later
class SpectrumWritingGpu {
  struct View {
    std::array<float,4> origin{}, forward{}, left{}, up{}, extent{}, jitter{};
  };
  struct Draw {
    gpu::Affine transform;
    SpectrumLobe diffuse, specular;
    std::array<uint32_t,4> mesh;
  };
  static_assert(sizeof(Draw) == 192 && sizeof(SpectrumLightBinding) == 128);
  struct Range {
    std::shared_ptr<const SpectrumMesh> mesh;
    uint32_t vertex, index;
  };
  using MeshRanges = std::map<const SpectrumMesh *, Range>;
  MeshRanges resident_, recorded_;
  uint32_t nextVertex_ = 0, nextIndex_ = 0, recordedVertex_ = 0, recordedIndex_ = 0;
  bool reportedCoverage_ = false;
  nvrhi::TextureHandle layer_;
  nvrhi::FramebufferHandle framebuffer_;
  nvrhi::BufferHandle vertices_, indices_, draws_, lights_, view_;
  nvrhi::SamplerHandle clamp_, black_;
  nvrhi::BindingLayoutHandle rasterLayout_, resolveLayout_;
  nvrhi::GraphicsPipelineHandle clear_;
  std::array<nvrhi::GraphicsPipelineHandle,3> raster_;
  nvrhi::ComputePipelineHandle resolve_;

  static nvrhi::ShaderHandle Load(nvrhi::IDevice *device,const std::string &dir,
      const char *name,nvrhi::ShaderType type,const char *entry) {
    std::ifstream file(dir+"/"+name+".spv",std::ios::binary|std::ios::ate);
    if (!file || file.tellg()<=0) return {};
    std::vector<char> data(size_t(file.tellg()));
    if (!file.seekg(0) || !file.read(data.data(),data.size())) return {};
    nvrhi::ShaderDesc desc(type);
    desc.entryName=entry;
    return device->createShader(desc,data.data(),data.size());
  }

  bool Prepare(nvrhi::IDevice *device, const std::string &dir, const OfflineStage &path,
      uint32_t width, uint32_t height) {
    using namespace nvrhi;
    if (!layer_ || layer_->getDesc().width!=width || layer_->getDesc().height!=height) {
      TextureDesc desc;
      desc.width = width; desc.height = height;
      desc.format = Format::RGBA16_FLOAT;
      desc.initialState = ResourceStates::ShaderResource;
      desc.keepInitialState = desc.isRenderTarget = true;
      desc.debugName = "PT spectrum writing interaction";
      auto layer = device->createTexture(desc);
      if (!layer) return false;
      auto fb = device->createFramebuffer(FramebufferDesc().addColorAttachment(layer));
      if (!fb) return false;
      layer_ = std::move(layer);
      framebuffer_ = std::move(fb);
    }
    auto buffer = [&](BufferHandle &handle, uint32_t size, uint32_t stride, const char *name) {
      if (!handle) {
        BufferDesc desc;
        desc.byteSize = size;
        desc.structStride = stride;
        desc.canHaveRawViews = stride == 0;
        desc.initialState = ResourceStates::ShaderResource;
        desc.keepInitialState = true;
        desc.debugName = name;
        handle = device->createBuffer(desc);
      }
      return bool(handle);
    };
    if (!buffer(vertices_,SpectrumFrame::MaxIndices*sizeof(SpectrumVertex),0,"PT spectrum vertices") ||
        !buffer(indices_,SpectrumFrame::MaxIndices*sizeof(uint32_t),0,"PT spectrum indices") ||
        !buffer(draws_,SpectrumFrame::MaxDraws*sizeof(Draw),sizeof(Draw),"PT spectrum draws") ||
        !buffer(lights_,SpectrumFrame::MaxLights*sizeof(SpectrumLightBinding),sizeof(SpectrumLightBinding),"PT spectrum light stages"))
      return false;
    if (!view_) {
      BufferDesc desc;
      desc.byteSize = sizeof(View);
      desc.isConstantBuffer = true;
      desc.initialState = ResourceStates::ConstantBuffer;
      desc.keepInitialState = true;
      desc.debugName = "PT spectrum view";
      view_ = device->createBuffer(desc);
      if (!view_) return false;
    }
    if (!rasterLayout_) {
      BindingLayoutDesc desc;
      desc.visibility = ShaderType::AllGraphics;
      desc.bindingOffsets = {0, 0, 0, 0};
      desc.bindings = {BindingLayoutItem::RawBuffer_SRV(0), BindingLayoutItem::RawBuffer_SRV(1),
          BindingLayoutItem::StructuredBuffer_SRV(2), BindingLayoutItem::StructuredBuffer_SRV(3),
          BindingLayoutItem::ConstantBuffer(4), BindingLayoutItem::Texture_SRV(5),
          BindingLayoutItem::Sampler(6), BindingLayoutItem::Sampler(7), BindingLayoutItem::Sampler(8),
          BindingLayoutItem::PushConstants(11,16)};
      rasterLayout_ = device->createBindingLayout(desc);
    }
    if (!resolveLayout_) {
      BindingLayoutDesc desc;
      desc.visibility = ShaderType::Compute;
      desc.bindingOffsets = {0, 0, 0, 0};
      desc.bindings = {BindingLayoutItem::Texture_SRV(9), BindingLayoutItem::Texture_UAV(10),
          BindingLayoutItem::PushConstants(11,16)};
      resolveLayout_ = device->createBindingLayout(desc);
    }
    if (!rasterLayout_ || !resolveLayout_) return false;
    GraphicsPipelineDesc graphics;
    graphics.renderState.rasterState.scissorEnable = true;
    graphics.renderState.rasterState.cullMode = RasterCullMode::None;
    graphics.renderState.rasterState.frontCounterClockwise = false;
    graphics.renderState.depthStencilState.setDepthTestEnable(false).setDepthWriteEnable(false);
    if (!clear_) {
      graphics.VS = Load(device,dir,"transient-clearVs",ShaderType::Vertex,"clearVs");
      graphics.PS = Load(device,dir,"transient-clearPs",ShaderType::Pixel,"clearPs");
      if (!graphics.VS || !graphics.PS) return false;
      clear_ = device->createGraphicsPipeline(graphics,framebuffer_);
    }
    if (!raster_[0] || !raster_[1] || !raster_[2]) {
      graphics.VS = Load(device,dir,"spectrumVs",ShaderType::Vertex,"spectrumVs");
      graphics.PS = Load(device,dir,"spectrumPs",ShaderType::Pixel,"spectrumPs");
      if (!graphics.VS || !graphics.PS) return false;
      graphics.addBindingLayout(rasterLayout_).addBindingLayout(path.layouts[1]);
      graphics.renderState.blendState.targets[0].enableBlend().setSrcBlend(BlendFactor::One)
          .setDestBlend(BlendFactor::One);
      const RasterCullMode cull[] = {RasterCullMode::Back,RasterCullMode::Front,RasterCullMode::None};
      for (size_t i=0; i<raster_.size(); ++i) {
        graphics.renderState.rasterState.cullMode = cull[i];
        if (!raster_[i]) raster_[i] = device->createGraphicsPipeline(graphics,framebuffer_);
      }
    }
    if (!resolve_) {
      ComputePipelineDesc compute;
      compute.CS = Load(device,dir,"spectrumResolve",ShaderType::Compute,"spectrumResolve");
      if (!compute.CS) return false;
      compute.addBindingLayout(resolveLayout_);
      resolve_ = device->createComputePipeline(compute);
    }
    return clear_ && raster_[0] && raster_[1] && raster_[2] && resolve_;
  }

  static nvrhi::Rect Bounds(const SpectrumDraw &draw, const View &view) {
    using nvrhi::Rect;
    const int w = int(view.extent[0]), h = int(view.extent[1]);
    Rect rect(w,0,h,0);
    bool behind = false, inFront = false;
    for (int corner=0; corner<8; ++corner) {
      const auto &mesh = *draw.mesh;
      const std::array<float,3> p{(corner&1) ? mesh.maxs[0] : mesh.mins[0],
          (corner&2) ? mesh.maxs[1] : mesh.mins[1], (corner&4) ? mesh.maxs[2] : mesh.mins[2]};
      const float *rows[]{draw.transform.row0,draw.transform.row1,draw.transform.row2};
      std::array<float,3> relative{};
      for (int i=0; i<3; ++i)
        relative[i] = rows[i][0]*p[0]+rows[i][1]*p[1]+rows[i][2]*p[2]+rows[i][3]-view.origin[i];
      const auto dot = [&](const auto &axis) {
        return relative[0]*axis[0]+relative[1]*axis[1]+relative[2]*axis[2];
      };
      const float z = dot(view.forward);
      if (z <= view.extent[2]) { behind = true; continue; }
      inFront = true;
      const float x = std::clamp((.5f-.5f*dot(view.left)/(view.forward[3]*z))*w+view.jitter[0],0.f,float(w));
      const float y = std::clamp((.5f-.5f*dot(view.up)/(view.left[3]*z))*h+view.jitter[1],0.f,float(h));
      rect.minX=std::min(rect.minX,int(std::floor(x))); rect.maxX=std::max(rect.maxX,int(std::ceil(x)));
      rect.minY=std::min(rect.minY,int(std::floor(y))); rect.maxY=std::max(rect.maxY,int(std::ceil(y)));
    }
    return behind && inFront ? Rect(0,w,0,h) : rect;
  }

public:
  uint64_t Bytes() const {
    uint64_t bytes = layer_ ? uint64_t(layer_->getDesc().width)*layer_->getDesc().height*8 : 0;
    for (const auto *b : {vertices_.Get(),indices_.Get(),draws_.Get(),lights_.Get(),view_.Get()})
      if (b) bytes += b->getDesc().byteSize;
    return bytes;
  }
  void Accept() {
    resident_.merge(recorded_);
    nextVertex_ = recordedVertex_;
    nextIndex_ = recordedIndex_;
  }
  void Record(nvrhi::IDevice *device, nvrhi::ICommandList *cmd, const std::string &dir,
      const OfflineStage &path, const nvrhi::BindingSetVector &sets, nvrhi::ITexture *hdr,
      nvrhi::ITexture *receiver, const NativeCameraSnapshot &camera, float jitterX, float jitterY,
      float weaponNear, const SpectrumFrame *frame, const std::vector<SpectrumLight> &lights, uint64_t budget) {
    using namespace nvrhi;
    recorded_.clear();
    recordedVertex_ = nextVertex_;
    recordedIndex_ = nextIndex_;
    if (!frame || frame->draws.empty() || lights.empty() || !camera.valid) {
      reportedCoverage_ = false;
      return;
    }
    const auto &output = hdr->getDesc();
    const uint64_t required = uint64_t(output.width)*output.height*8 +
        SpectrumFrame::MaxIndices*(sizeof(SpectrumVertex)+sizeof(uint32_t)) +
        SpectrumFrame::MaxDraws*sizeof(Draw)+SpectrumFrame::MaxLights*sizeof(SpectrumLightBinding)+sizeof(View);
    if (required > budget) return;
    View view{};
    for (int i=0; i<3; ++i) {
      view.origin[i]=camera.origin[i]; view.forward[i]=camera.axes[0][i];
      view.left[i]=camera.axes[1][i]; view.up[i]=camera.axes[2][i];
    }
    constexpr float radians = 3.14159265358979323846f/360.f;
    view.forward[3] = std::tan(camera.fovX*radians);
    view.left[3] = std::tan(camera.fovY*radians);
    if (!(view.forward[3]>0.f && view.left[3]>0.f)) return;
    view.extent = {float(output.width),float(output.height),.1f,weaponNear};
    view.jitter = {jitterX,jitterY,0,0};

    struct Visible { const SpectrumDraw *draw; Rect rect; };
    std::vector<Visible> visible;
    Rect scissor(int(output.width),0,int(output.height),0);
    for (const auto &draw : frame->draws) {
      const auto rect = Bounds(draw,view);
      if (rect.minX >= rect.maxX || rect.minY >= rect.maxY) continue;
      visible.push_back({&draw,rect});
      scissor.minX=std::min(scissor.minX,rect.minX); scissor.maxX=std::max(scissor.maxX,rect.maxX);
      scissor.minY=std::min(scissor.minY,rect.minY); scissor.maxY=std::max(scissor.maxY,rect.maxY);
    }
    if (visible.empty() || !Prepare(device,dir,path,output.width,output.height)) return;
    const BindingSetItem *repeat = nullptr;
    for (const auto &item : sets[0]->getDesc()->bindings)
      if (item.slot==5 && item.type==ResourceType::Sampler) { repeat = &item; break; }
    if (!repeat || !repeat->resourceHandle) return;
    auto *sampler = static_cast<ISampler *>(repeat->resourceHandle);
    if (!clamp_) clamp_ = device->createSampler(SamplerDesc(sampler->getDesc()).setAllAddressModes(SamplerAddressMode::Clamp));
    if (!black_) black_ = device->createSampler(SamplerDesc(sampler->getDesc())
        .setAllAddressModes(SamplerAddressMode::ClampToBorder).setBorderColor(Color(0.f,0.f,0.f,1.f)));
    if (!clamp_ || !black_) return;
    BindingSetDesc rasterDesc, resolveDesc;
    rasterDesc.bindings = {BindingSetItem::RawBuffer_SRV(0,vertices_), BindingSetItem::RawBuffer_SRV(1,indices_),
        BindingSetItem::StructuredBuffer_SRV(2,draws_), BindingSetItem::StructuredBuffer_SRV(3,lights_),
        BindingSetItem::ConstantBuffer(4,view_), BindingSetItem::Texture_SRV(5,receiver),
        BindingSetItem::Sampler(6,sampler), BindingSetItem::Sampler(7,clamp_), BindingSetItem::Sampler(8,black_),
        BindingSetItem::PushConstants(11,16)};
    resolveDesc.bindings = {BindingSetItem::Texture_SRV(9,layer_), BindingSetItem::Texture_UAV(10,hdr),
        BindingSetItem::PushConstants(11,16)};
    auto rasterSet = device->createBindingSet(rasterDesc,rasterLayout_);
    auto resolveSet = device->createBindingSet(resolveDesc,resolveLayout_);
    if (!rasterSet || !resolveSet) return;

    std::vector<Draw> rows;
    std::vector<Visible> submitted;
    for (const auto &item : visible) {
      const auto &draw = *item.draw;
      const auto *mesh = draw.mesh.get();
      const Range *range = nullptr;
      if (auto existing = resident_.find(mesh); existing != resident_.end()) range = &existing->second;
      else if (auto pending = recorded_.find(mesh); pending != recorded_.end()) range = &pending->second;
      else {
        if (mesh->vertices.size() > SpectrumFrame::MaxIndices-recordedVertex_ ||
            mesh->indices.size() > SpectrumFrame::MaxIndices-recordedIndex_) continue;
        range = &recorded_.emplace(mesh,Range{draw.mesh,recordedVertex_,recordedIndex_}).first->second;
        std::vector<uint32_t> indices(mesh->indices.begin(),mesh->indices.end());
        cmd->writeBuffer(vertices_,mesh->vertices.data(),mesh->vertices.size()*sizeof(SpectrumVertex),
            recordedVertex_*sizeof(SpectrumVertex));
        cmd->writeBuffer(indices_,indices.data(),indices.size()*sizeof(uint32_t),recordedIndex_*sizeof(uint32_t));
        recordedVertex_ += uint32_t(mesh->vertices.size());
        recordedIndex_ += uint32_t(indices.size());
      }
      rows.push_back({draw.transform,draw.diffuse,draw.specular,{range->vertex,range->index,draw.light,draw.cull}});
      submitted.push_back(item);
    }
    if (rows.empty()) return;
    std::array<SpectrumLightBinding,SpectrumFrame::MaxLights> bindings{};
    for (size_t i=0; i<lights.size(); ++i) bindings[i] = lights[i].binding;
    cmd->writeBuffer(draws_,rows.data(),rows.size()*sizeof(Draw));
    cmd->writeBuffer(lights_,bindings.data(),lights.size()*sizeof(SpectrumLightBinding));
    cmd->writeBuffer(view_,&view,sizeof(view));
    GraphicsState gs;
    const Viewport viewport(float(output.width),float(output.height));
    gs.setPipeline(clear_).setFramebuffer(framebuffer_);
    gs.viewport.addViewport(viewport).addScissorRect(scissor);
    cmd->setGraphicsState(gs);
    cmd->draw(DrawArguments().setVertexCount(3));
    gs.addBindingSet(rasterSet).addBindingSet(sets[1]);
    for (uint32_t i=0; i<submitted.size(); ++i) {
      const auto &item = submitted[i];
      gs.setPipeline(raster_[item.draw->cull]);
      gs.viewport = ViewportState().addViewport(viewport).addScissorRect(item.rect);
      cmd->setGraphicsState(gs);
      const uint32_t push[4]{i,0,0,0};
      cmd->setPushConstants(push,sizeof(push));
      cmd->draw(DrawArguments().setVertexCount(uint32_t(item.draw->mesh->indices.size())));
    }
    ComputeState cs;
    cs.setPipeline(resolve_).addBindingSet(resolveSet);
    cmd->setComputeState(cs);
    const uint32_t rect[]{uint32_t(scissor.minX),uint32_t(scissor.minY),uint32_t(scissor.maxX),uint32_t(scissor.maxY)};
    cmd->setPushConstants(rect,sizeof(rect));
    cmd->dispatch((scissor.maxX-scissor.minX+7)/8,(scissor.maxY-scissor.minY+7)/8,1);
    cmd->setTextureState(hdr,AllSubresources,ResourceStates::ShaderResource);
    cmd->commitBarriers();
    if (!reportedCoverage_ && cvarSystem->GetCVarBool("r_cleanNativeCoverage")) {
      uint32_t triangles = 0;
      for (const auto &item : submitted) triangles += uint32_t(item.draw->mesh->indices.size()/3);
      common->Printf("PT spectrum writing: %u pairs, %u submitted triangles, %dx%d resolve bounds\n",
          unsigned(rows.size()), triangles, scissor.maxX-scissor.minX, scissor.maxY-scissor.minY);
      reportedCoverage_ = true;
    }
  }
};
