// SPDX-License-Identifier: GPL-3.0-or-later
// Included by OrdinaryGlassGpu at the post-reconstruction HDR boundary.
class TransientCardGpu {
  struct Push {
    std::array<uint32_t,4> words;
    std::array<float,4> light;
    std::array<float,4> stage; // Native near plane, model clip-Z offset, alpha test, stage alpha.
    std::array<float,4> bumpS, bumpT;
    std::array<uint32_t,4> interaction; // Image, address, unused, unused.
    std::array<uint32_t,4> lightIndices;
  };
  static_assert(sizeof(Push)==112);

  struct Draw {
    const TransientCardDraw *source;
    nvrhi::Rect rect;
    std::array<float,4> illumination{1.f,1.f,1.f,0.f};
    std::array<uint32_t,4> lights{UINT32_MAX,UINT32_MAX,UINT32_MAX,UINT32_MAX};
  };
  nvrhi::TextureHandle layer_, transmission_, emptyDepth_;
  nvrhi::BufferHandle vertices_, view_, lights_;
  nvrhi::SamplerHandle clamp_, blackBorder_;
  nvrhi::FramebufferHandle framebuffer_, extendedFramebuffer_;
  nvrhi::BindingLayoutHandle rasterLayout_, resolveLayout_, extendedResolveLayout_;
  nvrhi::GraphicsPipelineHandle clear_, raster_, extendedClear_;
  enum Blend { Add, AlphaOver, AlphaAdd, InverseRgb, WriteAlpha, ReadAlpha, ReadWriteAlpha, BlendCount };
  std::array<nvrhi::GraphicsPipelineHandle,BlendCount> extendedRaster_;
  std::array<nvrhi::ComputePipelineHandle,2> resolve_, extendedResolve_;

  static Blend ExtendedBlend(uint32_t flags) {
    using Card = TransientCardFrame;
    if (flags & Card::WriteMaskAlpha) return WriteAlpha;
    if (flags & Card::DstAlphaAdd) return flags & Card::PreserveAlpha ? ReadAlpha : ReadWriteAlpha;
    if (flags & Card::InverseRgb) return InverseRgb;
    if (flags & Card::Alpha) return AlphaOver;
    return flags & Card::AlphaAdd ? AlphaAdd : Add;
  }

  static nvrhi::GraphicsPipelineDesc RasterDesc() {
    using namespace nvrhi;
    GraphicsPipelineDesc desc;
    desc.renderState.rasterState.cullMode=RasterCullMode::None;
    desc.renderState.rasterState.frontCounterClockwise=false;
    desc.renderState.rasterState.scissorEnable=true;
    desc.renderState.depthStencilState.setDepthTestEnable(false).setDepthWriteEnable(false);
    return desc;
  }

  static nvrhi::ShaderHandle Load(nvrhi::IDevice *device,const std::string &dir,
      const char *name,nvrhi::ShaderType type,const char *entry) {
    std::ifstream file(dir+"/transient-"+name+".spv",std::ios::binary|std::ios::ate);
    if (!file || file.tellg()<=0) return {};
    std::vector<char> data(size_t(file.tellg()));
    if (!file.seekg(0) || !file.read(data.data(),data.size())) return {};
    nvrhi::ShaderDesc desc(type);
    desc.entryName=entry;
    return device->createShader(desc,data.data(),data.size());
  }

  bool Prepare(nvrhi::IDevice *device,const std::string &dir,const OfflineStage &path,
      uint32_t width,uint32_t height,bool half) {
    using namespace nvrhi;
    if (!layer_ || layer_->getDesc().width!=width || layer_->getDesc().height!=height) {
      TextureDesc desc;
      desc.width=width; desc.height=height;
      desc.format=Format::RGBA16_FLOAT;
      desc.initialState=ResourceStates::ShaderResource;
      desc.keepInitialState=true;
      desc.isRenderTarget=true;
      desc.debugName="PT transient card accumulation";
      auto layer=device->createTexture(desc);
      if (!layer) return false;
      auto fb=device->createFramebuffer(FramebufferDesc().addColorAttachment(layer));
      if (!fb) return false;
      layer_=std::move(layer);
      framebuffer_=std::move(fb);
      extendedFramebuffer_=nullptr;
      transmission_=nullptr;
    }
    if (!emptyDepth_) {
      TextureDesc desc;
      desc.format=Format::R32_FLOAT;
      desc.initialState=ResourceStates::ShaderResource;
      desc.keepInitialState=true;
      desc.debugName="PT transient card unused pane depth";
      emptyDepth_=device->createTexture(desc);
    }
    if (!vertices_) {
      BufferDesc desc;
      desc.byteSize=TransientCardFrame::VertexLimit*sizeof(TransientCardVertex);
      desc.canHaveRawViews=true;
      desc.initialState=ResourceStates::ShaderResource;
      desc.keepInitialState=true;
      desc.debugName="PT transient card vertices";
      vertices_=device->createBuffer(desc);
    }
    if (!view_) {
      BufferDesc desc;
      desc.byteSize=144;
      desc.isConstantBuffer=true;
      desc.initialState=ResourceStates::ConstantBuffer;
      desc.keepInitialState=true;
      desc.debugName="PT transient card view";
      view_=device->createBuffer(desc);
    }
    if (!lights_) {
      BufferDesc desc;
      desc.byteSize = SpectrumFrame::MaxLights * sizeof(SpectrumLightBinding);
      desc.structStride = sizeof(SpectrumLightBinding);
      desc.initialState = ResourceStates::ShaderResource;
      desc.keepInitialState = true;
      desc.debugName = "PT translucent interaction lights";
      lights_ = device->createBuffer(desc);
    }
    if (!emptyDepth_ || !vertices_ || !view_ || !lights_) return false;
    if (!rasterLayout_) {
      BindingLayoutDesc desc;
      desc.visibility=ShaderType::All;
      desc.bindingOffsets={0,0,0,0};
      desc.bindings={BindingLayoutItem::RawBuffer_SRV(0),BindingLayoutItem::ConstantBuffer(1),
        BindingLayoutItem::Texture_SRV(2),BindingLayoutItem::Texture_SRV(3),BindingLayoutItem::Sampler(4),
        BindingLayoutItem::Sampler(5),BindingLayoutItem::Sampler(9),BindingLayoutItem::StructuredBuffer_SRV(11),
        BindingLayoutItem::PushConstants(8,sizeof(Push))};
      rasterLayout_=device->createBindingLayout(desc);
      if (!rasterLayout_) return false;
    }
    if (!raster_ || !clear_) {
      auto desc=RasterDesc();
      desc.VS=Load(device,dir,"clearVs",ShaderType::Vertex,"clearVs");
      desc.PS=Load(device,dir,"clearPs",ShaderType::Pixel,"clearPs");
      if (!desc.VS || !desc.PS) return false;
      clear_=device->createGraphicsPipeline(desc,framebuffer_);
      desc.VS=Load(device,dir,"cardVs",ShaderType::Vertex,"cardVs");
      desc.PS=Load(device,dir,"cardPs",ShaderType::Pixel,"cardPs");
      if (!desc.VS || !desc.PS) return false;
      desc.addBindingLayout(rasterLayout_).addBindingLayout(path.layouts[1]);
      desc.renderState.blendState.setRenderTarget(0,BlendState::RenderTarget().enableBlend()
          .setSrcBlend(BlendFactor::One).setDestBlend(BlendFactor::InvSrcAlpha)
          .setSrcBlendAlpha(BlendFactor::One).setDestBlendAlpha(BlendFactor::InvSrcAlpha));
      raster_=device->createGraphicsPipeline(desc,framebuffer_);
      if (!clear_ || !raster_) return false;
    }
    if (!resolveLayout_) {
      BindingLayoutDesc desc;
      desc.visibility=ShaderType::Compute;
      desc.bindingOffsets={0,0,0,0};
      desc.bindings={BindingLayoutItem::Texture_SRV(6),BindingLayoutItem::Texture_UAV(7),
          BindingLayoutItem::PushConstants(8,sizeof(Push))};
      resolveLayout_=device->createBindingLayout(desc);
      if (!resolveLayout_) return false;
    }
    if (!resolve_[half]) {
      ComputePipelineDesc desc;
      desc.CS=Load(device,dir,half?"resolveCards16":"resolveCards",ShaderType::Compute,"resolveCards");
      if (!desc.CS) return false;
      desc.addBindingLayout(resolveLayout_);
      resolve_[half]=device->createComputePipeline(desc);
    }
    return bool(resolve_[half]);
  }

  bool PrepareExtended(nvrhi::IDevice *device,const std::string &dir,const OfflineStage &path,
      bool half,const std::array<bool,BlendCount> &needed) {
    using namespace nvrhi;
    if (!extendedFramebuffer_) {
      TextureDesc desc=layer_->getDesc();
      desc.debugName="PT transient card RGB transmission";
      auto transmission=device->createTexture(desc);
      if (!transmission) return false;
      auto fb=device->createFramebuffer(FramebufferDesc().addColorAttachment(layer_).addColorAttachment(transmission));
      if (!fb) return false;
      transmission_=std::move(transmission);
      extendedFramebuffer_=std::move(fb);
    }
    if (!extendedClear_) {
      auto desc=RasterDesc();
      desc.VS=Load(device,dir,"clearVs",ShaderType::Vertex,"clearVs");
      desc.PS=Load(device,dir,"clearPsExtended",ShaderType::Pixel,"clearPs");
      if (!desc.VS || !desc.PS) return false;
      extendedClear_=device->createGraphicsPipeline(desc,extendedFramebuffer_);
      if (!extendedClear_) return false;
    }

    auto desc=RasterDesc();
    desc.addBindingLayout(rasterLayout_).addBindingLayout(path.layouts[1]);
    for (unsigned op=0;op<BlendCount;++op) {
      if (!needed[op] || extendedRaster_[op]) continue;
      if (!desc.VS) {
        desc.VS=Load(device,dir,"cardVs",ShaderType::Vertex,"cardVs");
        desc.PS=Load(device,dir,"cardPsExtended",ShaderType::Pixel,"cardPs");
        if (!desc.VS || !desc.PS) return false;
      }
      using Factor=BlendFactor;
      auto state=BlendState::RenderTarget().enableBlend().setDestBlend(Factor::One);
      switch (op) {
        case Add: break;
        case AlphaOver: state.setSrcBlend(Factor::SrcAlpha).setDestBlend(Factor::OneMinusSrcAlpha); break;
        case AlphaAdd: state.setSrcBlend(Factor::SrcAlpha); break;
        case InverseRgb: state.setSrcBlend(Factor::Zero).setDestBlend(Factor::OneMinusSrcColor); break;
        case WriteAlpha: state.disableBlend().setColorWriteMask(ColorMask::Alpha); break;
        case ReadAlpha: state.setColorWriteMask(ColorMask::All & ~ColorMask::Alpha); [[fallthrough]];
        case ReadWriteAlpha: state.setSrcBlend(Factor::DstAlpha); break;
      }
      // Identical attachment blend state also works without independentBlend.
      desc.renderState.blendState.setRenderTarget(0,state).setRenderTarget(1,state);
      extendedRaster_[op]=device->createGraphicsPipeline(desc,extendedFramebuffer_);
      if (!extendedRaster_[op]) return false;
    }
    if (!extendedResolveLayout_) {
      BindingLayoutDesc layout=*resolveLayout_->getDesc();
      layout.bindings.push_back(BindingLayoutItem::Texture_SRV(10));
      extendedResolveLayout_=device->createBindingLayout(layout);
      if (!extendedResolveLayout_) return false;
    }
    if (!extendedResolve_[half]) {
      ComputePipelineDesc compute;
      compute.CS=Load(device,dir,half?"resolveCards16Extended":"resolveCardsExtended",ShaderType::Compute,"resolveCards");
      if (!compute.CS) return false;
      compute.addBindingLayout(extendedResolveLayout_);
      extendedResolve_[half]=device->createComputePipeline(compute);
    }
    return bool(extendedResolve_[half]);
  }

public:
  uint64_t Bytes() const {
    return (layer_ ? uint64_t(layer_->getDesc().width)*layer_->getDesc().height*8 : 0) +
        (transmission_ ? uint64_t(transmission_->getDesc().width)*transmission_->getDesc().height*8 : 0) +
        (vertices_ ? vertices_->getDesc().byteSize : 0) + (view_ ? 144 : 0) + (emptyDepth_ ? 4 : 0) +
        (lights_ ? lights_->getDesc().byteSize : 0);
  }
  template<class View>
  static nvrhi::Rect Bounds(const TransientCardFrame &frame,const TransientCardDraw &draw,const View &view) {
    using namespace nvrhi;
    const int w=int(view.extent[0]),h=int(view.extent[1]);
    Rect rect(w,0,h,0);
    const float nearPlane=(draw.flags&TransientCardFrame::Weapon) ? std::max(.1f,view.extent[2]) : .1f;
    bool crossesNear=false;
    for (uint32_t i=0;i<draw.vertexCount;++i) {
      const auto &v=frame.vertices[draw.firstVertex+i].position;
      const auto project=[&](const auto &axis) {
        float d=0.f;
        for (int j=0;j<3;++j) d+=(v[j]-view.origin[j])*axis[j];
        return d;
      };
      const float z=project(view.forward);
      if (z<=nearPlane) { crossesNear=true; continue; }
      const float x=std::clamp((.5f-.5f*project(view.left)/(view.forward[3]*z))*w+view.jitter[2],0.f,float(w));
      const float y=std::clamp((.5f-.5f*project(view.up)/(view.left[3]*z))*h+view.jitter[3],0.f,float(h));
      rect.minX=std::min(rect.minX,int(std::floor(x))); rect.maxX=std::max(rect.maxX,int(std::ceil(x)));
      rect.minY=std::min(rect.minY,int(std::floor(y))); rect.maxY=std::max(rect.maxY,int(std::ceil(y)));
    }
    return crossesNear && rect.minX<w && rect.minY<h ? Rect(0,w,0,h) : rect;
  }

  static std::array<float,4> SmokeLight(const std::array<float,3> &pos,
      const std::vector<SphereLightRecord> &lights) {
    // One bounded local estimate per lighting cell, without directionality
    // from the camera-facing billboard or a visibility ray.
    std::array<float,4> color{.35f,.35f,.35f,0.f};
    std::array<float,2> best{};
    std::array<std::array<float,3>,2> rgb{};
    for (const auto &light : lights) {
      if (light.type!=2 || light.uvOrDoomParams[2]<0.f) continue;
      const float range=light.uvOrDoomParams[0];
      const float radius=light.positionAndRadius[3];
      if (!(range>0.f && radius>0.f)) continue;
      float d2=0.f;
      for (int i=0;i<3;++i) {
        const float d=pos[i]-light.positionAndRadius[i];
        d2+=d*d;
      }
      const float fade=std::max(0.f,1.f-d2/(range*range));
      const float gain=.25f*fade*fade*std::min(1.f,radius*radius/std::max(d2,.01f));
      const float score=gain*light.radianceAndLuminance[3];
      if (!(score>best[1])) continue;
      const size_t slot=score>best[0] ? 0 : 1;
      if (!slot) { best[1]=best[0]; rgb[1]=rgb[0]; }
      best[slot]=score;
      for (int i=0;i<3;++i) rgb[slot][i]=gain*light.radianceAndLuminance[i];
    }
    for (int i=0;i<3;++i) color[i]=std::clamp(color[i]+rgb[0][i]+rgb[1][i],.35f,2.f);
    return color;
  }

  static void SelectInteractionLights(const TransientCardFrame &frame, Draw &draw, uint32_t lobes) {
    std::array<float,3> mins = frame.vertices[draw.source->firstVertex].position;
    auto maxs = mins;
    for (uint32_t v=1;v<draw.source->vertexCount;++v) {
      const auto &p = frame.vertices[draw.source->firstVertex+v].position;
      for (int axis=0;axis<3;++axis) {
        mins[axis] = std::min(mins[axis],p[axis]);
        maxs[axis] = std::max(maxs[axis],p[axis]);
      }
    }
    std::array<float,4> scores{};
    for (uint32_t index=0;index<frame.lights.size();++index) {
      const auto &light = frame.lights[index];
      if (!(light.binding.images[2] & lobes)) continue;
      bool intersects = true;
      float distance = 0.f;
      for (int axis=0;axis<3;++axis) {
        intersects &= mins[axis] <= light.maxs[axis] && maxs[axis] >= light.mins[axis];
        const float delta = std::clamp(light.binding.origin[axis],mins[axis],maxs[axis])-light.binding.origin[axis];
        const float radius = .5f*(light.maxs[axis]-light.mins[axis]);
        distance += delta*delta/std::max(1.f,radius*radius);
      }
      if (!intersects) continue;
      const auto &rgb = light.binding.rgb;
      const float score = (.2126f*rgb[0]+.7152f*rgb[1]+.0722f*rgb[2])/(1.f+distance);
      for (size_t rank=0;rank<scores.size();++rank) {
        if (score <= scores[rank]) continue;
        for (size_t move=scores.size()-1;move>rank;--move) {
          scores[move] = scores[move-1];
          draw.lights[move] = draw.lights[move-1];
        }
        scores[rank] = score;
        draw.lights[rank] = index;
        break;
      }
    }
  }

  // Scoped to one glass Record call. Far and near use the same camera, light
  // list, geometry and pane depth. Only the glass shader reads its changing
  // snapshot and screen offsets. Never carry draw pointers across frames.
  struct Batch {
    std::vector<Draw> visible;
    nvrhi::Rect bounds;
    nvrhi::BindingSetHandle rasterSet, resolveSet;
    bool extended=false;
  };

  template<class View>
  void PrepareBatch(Batch &batch,nvrhi::IDevice *device,nvrhi::ICommandList *cmd,const std::string &dir,
      const OfflineStage &path,const nvrhi::BindingSetVector &pathSets,nvrhi::ITexture *hdr,
      nvrhi::ITexture *receiver,nvrhi::ITexture *depth,const View &view,const TransientCardFrame *frame,
      const std::vector<SphereLightRecord> &lights,float emissiveViewScale,uint64_t budget) {
    using namespace nvrhi;
    if (!frame || frame->draws.empty()) return;
    static_assert(sizeof(View)==144);
    const auto &output=hdr->getDesc();
    const bool half=output.format==Format::RGBA16_FLOAT;
    if (!half && output.format!=Format::RGBA32_FLOAT) return;
    const uint64_t required=uint64_t(output.width)*output.height*8+
        TransientCardFrame::VertexLimit*sizeof(TransientCardVertex)+148+
        SpectrumFrame::MaxLights*sizeof(SpectrumLightBinding);
    if (required>budget) return;
    Rect scissor(int(output.width),0,int(output.height),0);
    auto &visible=batch.visible;
    visible.reserve(frame->draws.size());
    bool extended=false;
    std::array<bool,BlendCount> needed{};
    std::map<std::array<float,3>,std::array<float,4>> smokeCells;
    // The native textured emission bias matches UptPrimarySampleEmissive.
    const float emissionGain = 1.75f * emissiveViewScale;
    for (const auto &draw : frame->draws) {
      if ((draw.flags&TransientCardFrame::Weapon) && view.extent[2]<=0.f) continue;
      const Rect rect=Bounds(*frame,draw,view);
      if (rect.minX>=rect.maxX || rect.minY>=rect.maxY) continue;
      using Card = TransientCardFrame;
      auto &selected=visible.emplace_back(Draw{&draw,rect});
      if (draw.flags & Card::CalibratedEmission)
        selected.illumination = {emissionGain,emissionGain,emissionGain,0.f};
      if (draw.flags & (Card::LitDiffuse | Card::LitSpecular)) {
        if (!frame->lights.empty())
          SelectInteractionLights(*frame,selected,(draw.flags & Card::LitDiffuse) ? 1u : 2u);
        if (selected.lights[0] == UINT32_MAX) { visible.pop_back(); continue; }
      }
      extended |= (draw.flags & TransientCardFrame::Extended)!=0;
      needed[ExtendedBlend(draw.flags)]=true;
      if ((draw.flags&TransientCardFrame::Alpha)!=0) {
        // Use the center of the submitted triangles to select a lighting cell.
        std::array<float,3> cell{};
        for (uint32_t v=0;v<draw.vertexCount;++v)
          for (int axis=0;axis<3;++axis) cell[axis]+=frame->vertices[draw.firstVertex+v].position[axis]/draw.vertexCount;
        for (auto &axis : cell) axis=std::floor(axis/16.f)*16.f+8.f;
        auto value=smokeCells.find(cell);
        if (value==smokeCells.end() && smokeCells.size()<32)
          value=smokeCells.emplace(cell,SmokeLight(cell,lights)).first;
        selected.illumination=value==smokeCells.end() ? std::array<float,4>{.35f,.35f,.35f,0.f} : value->second;
      }
      scissor.minX=std::min(scissor.minX,rect.minX); scissor.maxX=std::max(scissor.maxX,rect.maxX);
      scissor.minY=std::min(scissor.minY,rect.minY); scissor.maxY=std::max(scissor.maxY,rect.maxY);
    }
    if (visible.empty() || !Prepare(device,dir,path,output.width,output.height,half)) return;
    if (extended && (required+uint64_t(output.width)*output.height*8>budget ||
                     !PrepareExtended(device,dir,path,half,needed))) {
      extended=false;
      visible.erase(std::remove_if(visible.begin(),visible.end(),[](const Draw &d) {
        return (d.source->flags & TransientCardFrame::Extended)!=0;
      }),visible.end());
      if (visible.empty()) return;
    }

    const BindingSetItem *repeatBinding=nullptr;
    for (const auto &item : pathSets[0]->getDesc()->bindings)
      if (item.slot==5 && item.type==ResourceType::Sampler) { repeatBinding=&item; break; }
    if (!repeatBinding || !repeatBinding->resourceHandle) return;
    auto *sampler=static_cast<ISampler*>(repeatBinding->resourceHandle);
    if (!clamp_) clamp_=device->createSampler(SamplerDesc(sampler->getDesc()).setAllAddressModes(SamplerAddressMode::Clamp));
    if (!blackBorder_) blackBorder_=device->createSampler(SamplerDesc(sampler->getDesc())
        .setAllAddressModes(SamplerAddressMode::ClampToBorder).setBorderColor(Color(0.f,0.f,0.f,1.f)));
    if (!clamp_ || !blackBorder_) return;
    BindingSetDesc rasterDesc;
    rasterDesc.bindings={BindingSetItem::RawBuffer_SRV(0,vertices_),BindingSetItem::ConstantBuffer(1,view_),
        BindingSetItem::Texture_SRV(2,receiver),BindingSetItem::Texture_SRV(3,depth?depth:emptyDepth_.Get()),
        BindingSetItem::Sampler(4,sampler),BindingSetItem::Sampler(5,clamp_),BindingSetItem::Sampler(9,blackBorder_),
        BindingSetItem::StructuredBuffer_SRV(11,lights_),BindingSetItem::PushConstants(8,sizeof(Push))};
    const auto rasterSet=device->createBindingSet(rasterDesc,rasterLayout_);
    BindingSetDesc resolveDesc;
    resolveDesc.bindings={BindingSetItem::Texture_SRV(6,layer_),BindingSetItem::Texture_UAV(7,hdr),
        BindingSetItem::PushConstants(8,sizeof(Push))};
    if (extended) resolveDesc.bindings.push_back(BindingSetItem::Texture_SRV(10,transmission_));
    const auto resolveSet=device->createBindingSet(resolveDesc,extended ? extendedResolveLayout_ : resolveLayout_);
    if (!rasterSet || !resolveSet) return;
    cmd->writeBuffer(vertices_,frame->vertices.data(),frame->vertices.size()*sizeof(TransientCardVertex));
    cmd->writeBuffer(view_,&view,sizeof(view));
    if (!frame->lights.empty()) {
      std::array<SpectrumLightBinding,SpectrumFrame::MaxLights> bindings{};
      for (size_t i=0;i<frame->lights.size();++i) bindings[i] = frame->lights[i].binding;
      cmd->writeBuffer(lights_,bindings.data(),frame->lights.size()*sizeof(bindings[0]));
    }
    batch.bounds=scissor;
    batch.rasterSet=rasterSet;
    batch.resolveSet=resolveSet;
    batch.extended=extended;
  }

  void Record(const Batch &batch,nvrhi::ICommandList *cmd,const nvrhi::BindingSetVector &pathSets,
      nvrhi::ITexture *hdr,const TransientCardFrame *frame,uint32_t phase,const nvrhi::Rect &panes) {
    using namespace nvrhi;
    if (!batch.resolveSet) return;
    const auto &output=hdr->getDesc();
    const bool half=output.format==Format::RGBA16_FLOAT;
    const bool extended=batch.extended;
    // Pane depth is cleared to 1 outside the optical scissor. There the
    // shader's stored<1 test cannot admit any far fragment. Leave the near
    // phase uncut, including cards that span a pane boundary.
    const auto clip=[&](const Rect &r) {
      if (phase!=1) return r;
      return Rect(std::max(r.minX,panes.minX),std::min(r.maxX,panes.maxX),
                  std::max(r.minY,panes.minY),std::min(r.maxY,panes.maxY));
    };
    const Rect scissor=clip(batch.bounds);
    if (scissor.width()<=0 || scissor.height()<=0) return;
    // RR is an external producer. Make the selected HDR writes visible to
    // compute even when no optical pass was recorded this frame.
    VkMemoryBarrier ready{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    ready.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT;
    ready.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
    VkCommandBuffer native=cmd->getNativeObject(ObjectTypes::VK_CommandBuffer);
    vkCmdPipelineBarrier(native,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0,1,&ready,0,nullptr,0,nullptr);
    cmd->setTextureState(hdr,AllSubresources,ResourceStates::UnorderedAccess);
    cmd->commitBarriers();

    GraphicsState gs;
    gs.setFramebuffer(extended ? extendedFramebuffer_ : framebuffer_).setPipeline(extended ? extendedClear_ : clear_);
    const auto viewport=Viewport(float(output.width),float(output.height));
    gs.viewport.addViewport(viewport).addScissorRect(scissor);
    cmd->setGraphicsState(gs);
    cmd->draw(DrawArguments().setVertexCount(3));

    gs.setPipeline(raster_).addBindingSet(batch.rasterSet).addBindingSet(pathSets[1]);
    for (const auto &draw : batch.visible) {
      const Rect rect=clip(draw.rect);
      if (rect.width()<=0 || rect.height()<=0) continue;
      if (extended) gs.setPipeline(extendedRaster_[ExtendedBlend(draw.source->flags)]);
      gs.viewport=ViewportState().addViewport(viewport).addScissorRect(rect);
      cmd->setGraphicsState(gs);
      const Push data{{draw.source->firstVertex,draw.source->image,draw.source->flags,phase},
          draw.illumination,{frame->nativeNear,draw.source->depthHack,
                             draw.source->alphaTest,draw.source->stageAlpha},
          draw.source->bumpS,draw.source->bumpT,{draw.source->bumpImage,draw.source->bumpAddress,0,0},draw.lights};
      cmd->setPushConstants(&data,sizeof(data));
      cmd->draw(DrawArguments().setVertexCount(draw.source->vertexCount));
    }
    ComputeState cs;
    cs.setPipeline(extended ? extendedResolve_[half] : resolve_[half]).addBindingSet(batch.resolveSet);
    cmd->setComputeState(cs);
    const Push rect{{uint32_t(scissor.minX),uint32_t(scissor.minY),uint32_t(scissor.maxX),uint32_t(scissor.maxY)},{},{}};
    cmd->setPushConstants(&rect,sizeof(rect));
    cmd->dispatch((scissor.maxX-scissor.minX+7)/8,(scissor.maxY-scissor.minY+7)/8,1);
    cmd->setTextureState(hdr,AllSubresources,ResourceStates::ShaderResource);
    cmd->commitBarriers();
  }
};
