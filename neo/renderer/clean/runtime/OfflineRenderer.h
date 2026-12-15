// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NvrhiContext.h"
#include "SceneInput.h"
#include "SceneState.h"
#include "GeneratedInterfaces.h"
#include <chrono>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>

// All pixel-sized resources are replaced as one allocation. Scene tables,
// textures and acceleration structures belong to OfflineResources instead.
struct OfflinePixelTargets {
    uint32_t width, height;
    std::map<std::string,nvrhi::BufferHandle> buffers;
    std::array<nvrhi::TextureHandle,2> common,motion,identity;
    nvrhi::TextureHandle emission,output,best,second;
    uint64_t bufferBytes = 0, textureBytes = 0;

    OfflinePixelTargets(nvrhi::IDevice* device, uint32_t w, uint32_t h) : width(w), height(h) {
        auto buffer = [&](const char* name, uint32_t wordsPerPixel) {
            nvrhi::BufferDesc desc;
            desc.debugName = name;
            desc.byteSize = uint64_t(w) * h * wordsPerPixel * sizeof(uint32_t);
            desc.canHaveRawViews = desc.canHaveUAVs = true;
            desc.initialState = nvrhi::ResourceStates::ShaderResource;
            desc.keepInitialState = true;
            auto handle = device->createBuffer(desc);
            Check(handle != nullptr, "Pixel buffer creation failed");
            bufferBytes += device->getBufferMemoryRequirements(handle).size;
            buffers.emplace(name, std::move(handle));
        };
        buffer("reservoir0",20);
        buffer("reservoir1",20);
        buffer("canonical",4);
        buffer("duplication",1);
        buffer("forward",1);
        buffer("directed",6);

        auto texture = [&](const char* name,nvrhi::Format format,uint32_t columns,uint32_t rows,
                           uint32_t layers = 1,bool array = false) {
            nvrhi::TextureDesc desc;
            desc.debugName = name;
            desc.width = columns;
            desc.height = rows;
            desc.arraySize = layers;
            desc.dimension = array ? nvrhi::TextureDimension::Texture2DArray : nvrhi::TextureDimension::Texture2D;
            desc.format = format;
            desc.isUAV = true;
            desc.initialState = nvrhi::ResourceStates::ShaderResource;
            desc.keepInitialState = true;
            auto handle = device->createTexture(desc);
            Check(handle != nullptr, "Pixel texture creation failed");
            textureBytes += device->getTextureMemoryRequirements(handle).size;
            return handle;
        };
        for (unsigned bank = 0; bank < 2; ++bank) {
            common[bank] = texture("receiver-common",nvrhi::Format::RGBA32_UINT,w,h,6,true);
            motion[bank] = texture("receiver-motion",nvrhi::Format::RGBA32_UINT,w,h);
            identity[bank] = texture("receiver-identity",nvrhi::Format::RGBA32_UINT,w,h,1,true);
        }
        emission = texture("receiver-emission",nvrhi::Format::RGBA32_UINT,w,h);
        output = texture("HDR-output",nvrhi::Format::RGBA32_FLOAT,w,h);
        best = texture("best",nvrhi::Format::RGBA32_UINT,(w+2)/3,(h+2)/3);
        second = texture("second",nvrhi::Format::RG32_UINT,(w+2)/3,(h+2)/3);
    }

    uint64_t Bytes() const { return bufferBytes + textureBytes; }
    void ClearBuffers(nvrhi::ICommandList* command) const {
        for (const auto& entry : buffers)
            command->clearBufferUInt(entry.second,0);
    }
    void ClearTextures(nvrhi::ICommandList* command) const {
        for (unsigned bank = 0; bank < 2; ++bank)
            for (auto* texture : {common[bank].Get(),motion[bank].Get(),identity[bank].Get()})
                command->clearTextureUInt(texture,nvrhi::AllSubresources,0);
        for (auto* texture : {emission.Get(),best.Get(),second.Get()})
            command->clearTextureUInt(texture,nvrhi::AllSubresources,0);
        command->clearTextureFloat(output,nvrhi::AllSubresources,nvrhi::Color(0));
    }
    void Clear(nvrhi::ICommandList* command) const {
        ClearBuffers(command);
        ClearTextures(command);
    }
};

struct OfflineResources {
    enum class PixelBufferInit { UploadZeros, GpuClear };
    enum class BufferUploadLifetime { Retain, ConsumeOnRecord };
    OfflineContext& context;
    const SceneInput& input;
    std::map<std::string,nvrhi::BufferHandle> buffers;
    std::vector<std::pair<nvrhi::BufferHandle,Words>> uploads;
    std::vector<nvrhi::TextureHandle> textures;
    OfflinePixelTargets pixels;
    nvrhi::TextureHandle white,cube,sourceTexture,sourceRmao;
    std::vector<nvrhi::TextureHandle> nativeTextures;
    nvrhi::SamplerHandle sampler;
    nvrhi::BindingLayoutHandle bindlessLayout;
    nvrhi::DescriptorTableHandle bindless;
    nvrhi::rt::AccelStructHandle blas,tlas;
    uint64_t geometryUploadBytes=0;
    bool clearPixelBuffers = false;
    uint32_t rigidVertexCapacity=0;
    uint32_t rigidFactCapacity=0;
    OfflineResources(OfflineContext& c, const SceneInput& i, bool omitMaterial=false,
                     uint32_t rigidCapacity=0, PixelBufferInit pixelInit=PixelBufferInit::UploadZeros,
                     uint32_t rigidFacts=0, uint32_t renderWidth=0, uint32_t renderHeight=0)
        : context(c), input(i),
          pixels(c.device, renderWidth ? renderWidth : i.width, renderHeight ? renderHeight : i.height),
          rigidVertexCapacity(rigidCapacity), rigidFactCapacity(rigidFacts) {
        clearPixelBuffers = pixelInit == PixelBufferInit::GpuClear;
        if (!clearPixelBuffers)
            for (const auto& entry : pixels.buffers)
                uploads.emplace_back(entry.second,Words(entry.second->getDesc().byteSize / sizeof(uint32_t)));
        Add("empty",Words(64));Add("counts",Wire(input.counts),true);Add("instances",Wire(input.instance));Add("geometries",Wire(input.geometry));Add("pools",Wire(input.pools));
        // Constant fixture materials certify the retained constant-anchor predicate.
        // Native anchors require an actual captured constant-register world
        // certificate. Texture use itself does not disqualify that certificate.
        Check(input.skyMaterialFlags.empty()||input.skyMaterialFlags.size()==input.materialCount,"Complete native anchor certificates required");
        Words sky(input.materialCount*32);for(uint32_t m=0;m<input.materialCount;++m){sky[m*32]=input.skyMaterialFlags.empty()?(input.nativeSource?1u:9u):input.skyMaterialFlags[m];F4(sky,m*128+16,1,1,1,1);for(uint32_t row=0;row<3;++row){sky[m*32+8+row*4+row]=Word(1);sky[m*32+20+row*4+row]=Word(1);}}Add("skyRecords",std::move(sky));
        Add("raw1",input.raw,false,true);Add("indices1",WireVector(input.indices),false,true);Add("facts1",WireVector(input.facts));Add("classes1",input.classes);Add("materialIndices1",input.materials);Add("policies1",WireVector(input.policies));Add("route",Wire(input.route));Add("candidate",Wire(input.candidate),true);
        std::array<uint32_t,8> alpha{0,static_cast<uint32_t>(input.indices.size()),0,static_cast<uint32_t>(input.positions.size()),static_cast<uint32_t>(input.materials.size()),1,0,0};Add("alpha",Wire(alpha));
        for(unsigned p=0;p<2;++p){std::string suffix=std::to_string(p);Add("responses"+suffix,omitMaterial?Words{}:input.responses[p]);Add("coverage"+suffix,omitMaterial?Words{}:input.coverage[p]);Add("lights"+suffix,input.lights[p]);Add("replay"+suffix,input.replay[p]);Add("emitterGeometry"+suffix,input.emitterGeometry[p]);Add("cdf"+suffix,input.cdf[p]);Add("lookup"+suffix,input.lookup[p]);Add("remap"+suffix,!input.remaps[p].empty()?input.remaps[p]:(input.lightCount?Words{0,1}:Words{}));
        }
        for(unsigned p=0;p<4;++p)Add("hot"+std::to_string(p),Words(size_t(std::max(1u,input.pools[p].extent))*12));
        Add("emitterWeights",Words(std::max(2u,input.lightCount)*8));Add("neeCandidates",Words(32768*16*2));Add("neeTasks",Words(32768*32*2));Add("primaryControls",Words(1984/4),true);Add("settings",Words(48/4),true);Add("nativeControls",Words(48),true);
        Words pairs(254*254);for(uint32_t y=0;y<254;++y)for(uint32_t x=0;x<254;++x)pairs[y*254+x]=(x&1u)?0xffffu:1u;Add("pairs",std::move(pairs));
        geometryUploadBytes=(input.raw.size()+input.indices.size()+input.facts.size()*4)*4;
        white=Texture("fallback-white",nvrhi::Format::RGBA32_FLOAT,1,1);cube=Texture("constant-sky",nvrhi::Format::RGBA32_FLOAT,1,1,6,nvrhi::TextureDimension::TextureCube);
        if(!input.nativeTextures.empty() && !omitMaterial){for(const auto &t:input.nativeTextures)nativeTextures.push_back(Texture("native-surface-image",t.packedSource?(t.packedSource->packedFormat==native_frontend::Image::PackedFormat::BC1?nvrhi::Format::BC1_UNORM:nvrhi::Format::BC3_UNORM):nvrhi::Format::RGBA32_FLOAT,t.width,t.height,1,nvrhi::TextureDimension::Texture2D,t.packedSource?uint32_t(t.packedSource->mips.size()):1,t.packedSource && t.packedSource->encoding==native_frontend::Image::Encoding::GreenAlpha));}
        else if(input.nativeSource && input.textureWidth && input.textureHeight && !omitMaterial){sourceTexture=Texture("native-base-color-LOD0",nvrhi::Format::RGBA32_FLOAT,input.textureWidth,input.textureHeight);if(input.rmao)sourceRmao=Texture("evaluated-rough-dielectric",nvrhi::Format::RGBA32_FLOAT,1,1);}
        auto samplerDesc=nvrhi::SamplerDesc();if(input.nativeSource)samplerDesc.setAllAddressModes(nvrhi::SamplerAddressMode::Wrap);if(input.explicitNativeSampler)samplerDesc.setMinFilter(input.nativeSampler.minLinear).setMagFilter(input.nativeSampler.magLinear).setMipFilter(input.nativeSampler.mipLinear).setMaxAnisotropy(input.nativeSampler.anisotropy);sampler=context.device->createSampler(samplerDesc);Check(sampler!=nullptr,"Sampler creation failed");
        Check(context.properties.limits.maxPerStageDescriptorSampledImages>=2048 && context.properties.limits.maxDescriptorSetSampledImages>=2048,"Fixed bindless table unsupported");
        nvrhi::BindlessLayoutDesc bd;bd.visibility=nvrhi::ShaderType::All;bd.maxCapacity=2048;bd.registerSpaces={nvrhi::BindingLayoutItem::Texture_SRV(0)};bindlessLayout=context.device->createBindlessLayout(bd);Check(bindlessLayout!=nullptr,"Bindless layout failed");bindless=context.device->createDescriptorTable(bindlessLayout);context.device->resizeDescriptorTable(bindless,2048,false);for(uint32_t d=0;d<2048;++d)Check(context.device->writeDescriptorTable(bindless,nvrhi::BindingSetItem::Texture_SRV(d,(d<nativeTextures.size())?nativeTextures[d]:(sourceTexture&&d==0)?sourceTexture:(input.rmao&&d==1)?sourceRmao:white)),"Bindless initialization failed");
    }
    nvrhi::BufferHandle CreateBuffer(const std::string& name, uint64_t byteSize,
                                     bool constant, bool asInput) {
        nvrhi::BufferDesc desc;
        desc.byteSize = byteSize;
        desc.debugName = name;
        desc.isConstantBuffer = constant;
        desc.canHaveRawViews = !constant;
        desc.canHaveUAVs = !constant;
        desc.isAccelStructBuildInput = asInput;
        desc.initialState = constant ? nvrhi::ResourceStates::ConstantBuffer
                                     : nvrhi::ResourceStates::ShaderResource;
        desc.keepInitialState = true;
        auto buffer = context.device->createBuffer(desc);
        Check(buffer != nullptr, "Buffer creation failed");
        buffers.emplace(name, buffer);
        return buffer;
    }
    nvrhi::BufferHandle Add(const std::string& name, Words data, bool constant=false, bool asInput=false) {
        if (data.empty()) data.resize(4);
        uint64_t byteSize = data.size() * sizeof(uint32_t);
        if (name == "hot2" && rigidVertexCapacity)
            byteSize = uint64_t(rigidVertexCapacity) * 48;
        else if ((name == "facts1" || name == "policies1") && rigidFactCapacity)
            byteSize = std::max(byteSize, (uint64_t(input.facts.size()) + rigidFactCapacity) * 16);
        auto buffer = CreateBuffer(name, byteSize, constant, asInput);
        uploads.emplace_back(buffer, std::move(data));
        return buffer;
    }
    nvrhi::TextureHandle Texture(const char* name,nvrhi::Format format,uint32_t width=0,uint32_t height=0,uint32_t layers=1,nvrhi::TextureDimension dimension=nvrhi::TextureDimension::Texture2D,uint32_t mips=1,bool greenAlpha=false) {
        if(!width)width=input.width;if(!height)height=input.height;
        nvrhi::TextureDesc d;d.width=width;d.height=height;d.mipLevels=mips;d.arraySize=layers;d.dimension=dimension;d.format=format;d.debugName=name;d.isUAV=format!=nvrhi::Format::BC1_UNORM && format!=nvrhi::Format::BC3_UNORM;d.initialState=nvrhi::ResourceStates::ShaderResource;d.keepInitialState=true;if(greenAlpha){d.componentMapping.r=d.componentMapping.g=d.componentMapping.b=nvrhi::ComponentSwizzle::One;d.componentMapping.a=nvrhi::ComponentSwizzle::Green;}auto t=context.device->createTexture(d);Check(t!=nullptr,"Texture creation failed");textures.push_back(t);return t;
    }
    nvrhi::IBuffer* B(const std::string& name) const {
        auto found = buffers.find(name);
        return found != buffers.end() ? found->second.Get() : pixels.buffers.at(name).Get();
    }
    void RecordBufferUploads(nvrhi::ICommandList* command, bool uploadControls,
                             BufferUploadLifetime lifetime) {
        Check(!uploads.empty(), "Buffer initialization payload is no longer available");
        const bool consume = lifetime == BufferUploadLifetime::ConsumeOnRecord;
        decltype(uploads) oneUse;
        if (consume)
            oneUse.swap(uploads); // An abandoned recording cannot replay a partial queue.
        auto &recording = consume ? oneUse : uploads;

        for (auto &upload : recording) {
            const bool skip = !uploadControls && (upload.first == B("primaryControls") ||
                upload.first == B("settings") || upload.first == B("nativeControls"));
            if (!skip)
                command->writeBuffer(upload.first, upload.second.data(),
                                     upload.second.size() * sizeof(uint32_t));
            // Vulkan owns the recorded bytes on return, including the staging copy.
            if (consume)
                Words{}.swap(upload.second);
        }
    }

    void UploadAndBuild(nvrhi::ICommandList* command, bool buildGeometry = true,
                        bool uploadControls = true,
                        BufferUploadLifetime lifetime = BufferUploadLifetime::Retain) {
        RecordBufferUploads(command, uploadControls, lifetime);
        // These buffers need all-zero contents before either history bank is used.
        if (clearPixelBuffers) pixels.ClearBuffers(command);
        pixels.ClearTextures(command);
        for(auto& t:textures){if(t==white || t==cube || t==sourceTexture || t==sourceRmao || std::find(nativeTextures.begin(),nativeTextures.end(),t)!=nativeTextures.end())continue;if(t->getDesc().format==nvrhi::Format::RGBA32_FLOAT)command->clearTextureFloat(t,nvrhi::AllSubresources,nvrhi::Color(0));else command->clearTextureUInt(t,nvrhi::AllSubresources,0);}
        command->clearTextureFloat(white,nvrhi::AllSubresources,nvrhi::Color(1));command->clearTextureFloat(cube,nvrhi::AllSubresources,nvrhi::Color(input.environmentRadiance,input.environmentRadiance,input.environmentRadiance,1));
        if(sourceRmao)command->clearTextureFloat(sourceRmao,nvrhi::AllSubresources,nvrhi::Color(1,0,1,1));
        for(size_t image=0;image<nativeTextures.size();++image){const auto &t=input.nativeTextures[image];if(t.packedSource){for(size_t level=0;level<t.packedSource->mips.size();++level){const auto &m=t.packedSource->mips[level];command->writeTexture(nativeTextures[image],0,uint32_t(level),t.packedSource->packed.data()+m.offset,m.rowPitch);}}else command->writeTexture(nativeTextures[image],0,0,t.rgba.data(),t.width*16);}
        if(sourceTexture)command->writeTexture(sourceTexture,0,0,input.textureRgba.data(),input.textureWidth*16);
        if (!buildGeometry) return; // Independent native BLAS/TLAS owners supply their own builds.
        nvrhi::rt::GeometryTriangles triangles;triangles.vertexBuffer=B("raw1");triangles.vertexOffset=input.pools[1].streams[0].offset;triangles.vertexStride=12;triangles.vertexCount=static_cast<uint32_t>(input.positions.size());triangles.vertexFormat=nvrhi::Format::RGB32_FLOAT;triangles.indexBuffer=B("indices1");triangles.indexFormat=nvrhi::Format::R32_UINT;triangles.indexCount=static_cast<uint32_t>(input.indices.size());
        // The unchanged pin maps BuildInput to AS_READ only. Vertex/index data
        // requires SHADER_READ at AS_BUILD. Supply the precise upload dependency
        // at this finite Vulkan test call site; do not patch or bypass NVRHI.
        command->commitBarriers();VkMemoryBarrier inputBarrier{};inputBarrier.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER;inputBarrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;inputBarrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;VkCommandBuffer nativeCommand=command->getNativeObject(nvrhi::ObjectTypes::VK_CommandBuffer);vkCmdPipelineBarrier(nativeCommand,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,0,1,&inputBarrier,0,nullptr,0,nullptr);
        nvrhi::rt::GeometryDesc geometry;geometry.setTriangles(triangles); // Nonopaque: retained any-hit/candidate code remains responsible.
        nvrhi::rt::AccelStructDesc bottom;bottom.addBottomLevelGeometry(geometry).setBuildFlags(nvrhi::rt::AccelStructBuildFlags::PreferFastTrace).setDebugName("finite-static-BLAS");blas=context.device->createAccelStruct(bottom);Check(blas!=nullptr,"BLAS creation failed");command->buildBottomLevelAccelStruct(blas,&geometry,1);
        nvrhi::rt::AccelStructDesc top;top.setTopLevelMaxInstances(1).setBuildFlags(nvrhi::rt::AccelStructBuildFlags::PreferFastTrace).setDebugName("finite-static-TLAS");tlas=context.device->createAccelStruct(top);Check(tlas!=nullptr,"TLAS creation failed");nvrhi::rt::InstanceDesc instance;instance.setBLAS(blas).setInstanceID(1).setInstanceContributionToHitGroupIndex(0).setInstanceMask(255).setFlags(nvrhi::rt::InstanceFlags::TriangleCullDisable);command->buildTopLevelAccelStruct(tlas,&instance,1);command->setAccelStructState(tlas,nvrhi::ResourceStates::AccelStructRead);command->commitBarriers();
    }
    nvrhi::IBuffer* SelectBuffer(const OfflineBinding& b,const std::string& stage,unsigned phase,unsigned bank)const {
        if(b.set==3){switch(b.slot){case 512:return B("counts");case 513:return B("instances");case 514:return B("geometries");case 517:return B("coverage"+std::to_string(phase));case 518:return B("responses"+std::to_string(phase));case 544:return B("indices1");case 545:return B("facts1");case 567:return B("pools");case 569:return B("raw1");default:return B("empty");}}
        if(b.set==4){switch(b.slot){case 576:return B("candidate");case 577:return B("route");case 579:return B("policies1");case 582:return B("alpha");default:return B("empty");}}
        if(b.slot==160)return B("skyRecords");
        if(stage=="primary" && b.slot==2)return B("primaryControls");
        if(stage=="hot48")return B("hot"+std::to_string(b.slot));
        if(stage=="nee"){if(b.slot==0)return B("neeCandidates");if(b.slot==1)return B("neeTasks");if(b.slot==2)return B("remap"+std::to_string(phase));}
        if(stage=="best" && b.slot==0)return B("reservoir"+std::to_string(bank));
        switch(b.slot){case 2:case 108:return B("lights"+std::to_string(phase));case 3:return B("responses"+std::to_string(phase));case 6:return B("replay"+std::to_string(phase));case 7:return B("hot0");case 8:case 9:case 10:return B("empty");case 11:return B("hot1");case 12:return B("indices1");case 13:return B("classes1");case 14:return B("materialIndices1");case 15:return B("hot2");case 18:return B("hot3");case 16:case 17:case 19:case 20:case 21:case 160:return B("empty");case 22:return B("lookup"+std::to_string(phase));case 25:return B("cdf"+std::to_string(phase));case 29:return B("remap"+std::to_string(phase));case 32:return B("emitterGeometry"+std::to_string(phase));case 63:return B("neeCandidates");case 64:return B("neeTasks");case 90:return B("settings");case 91:return B("nativeControls");case 100:case 102:return B("reservoir"+std::to_string(bank));case 101:return B("reservoir"+std::to_string(stage=="spatial"?bank:bank^1));case 103:return B("canonical");case 104:return B("duplication");case 105:return B("forward");case 106:return B("directed");case 107:return B("pairs");case 121:return B("emitterWeights");default:throw std::runtime_error("Unassigned buffer "+stage+":"+std::to_string(b.slot));}
    }
    nvrhi::ITexture* SelectTexture(const OfflineBinding& b,const std::string& stage,unsigned bank)const {
        if(b.set==2){switch(b.slot){case 256:return pixels.common[bank];case 257:return pixels.common[bank^1];case 258:return pixels.motion[bank];case 259:return pixels.motion[bank^1];case 260:return pixels.emission;case 261:return pixels.identity[bank];case 262:return pixels.identity[bank^1];default:throw std::runtime_error("Unassigned receiver texture");}}
        if(b.type==std::string("textureCube"))return cube;
        if(stage=="best"){if(b.slot==1)return pixels.best;if(b.slot==4)return pixels.second;if(b.slot==3)return pixels.output;}
        if(b.slot==96)return pixels.output;if(b.slot==62)return pixels.best;if(b.slot==115)return pixels.second;if(stage=="primary" && b.slot==14)return white;
        throw std::runtime_error("Unassigned texture "+stage+":"+std::to_string(b.slot));
    }
};

struct OfflineStage {
    std::string name;
    std::array<nvrhi::BindingLayoutHandle,5> layouts;
    std::array<std::array<std::array<nvrhi::BindingSetHandle,5>,2>,2> sets;
    nvrhi::ComputePipelineHandle compute;
    nvrhi::ShaderLibraryHandle library;
    nvrhi::rt::PipelineHandle rayPipeline;
    nvrhi::rt::ShaderTableHandle table;
    uint32_t push=0;
    const std::vector<OfflineBinding> bindings;
    OfflineStage(OfflineResources& resources,const OfflineInterface& schema,const std::string& directory,bool prepareSets=true,uint64_t* pipelineUs=nullptr,const char* binaryName=nullptr)
        :name(schema.name),bindings(schema.bindings) {
        auto createPipeline = [&](auto create) {
            if (!pipelineUs)
                return create();
            const auto start = std::chrono::steady_clock::now();
            auto pipeline = create();
            *pipelineUs = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - start).count());
            return pipeline;
        };
        auto* device=resources.context.device.Get();bool ray=name=="primary"||name=="direct"||name=="path"||name=="temporal";push=name=="primary"||name=="hot48"?0u:name=="best"||name=="nee"?16u:224u;
        unsigned storage=0,sampled=0,uniforms=0,images=0;for(const auto& b:schema.bindings){std::string kind=b.category;if(kind=="ssbos")++storage;else if(kind=="ubos")++uniforms;else if(kind=="separate_images")sampled+=b.bindless?2048u:1u;else if(kind=="images")++images;}
        const auto& limits=resources.context.properties.limits;Check(limits.maxDescriptorSetStorageBuffers>=storage && limits.maxPerStageDescriptorStorageBuffers>=storage && limits.maxDescriptorSetSampledImages>=sampled && limits.maxPerStageDescriptorSampledImages>=sampled && limits.maxDescriptorSetUniformBuffers>=uniforms && limits.maxPerStageDescriptorUniformBuffers>=uniforms && limits.maxPerStageDescriptorStorageImages>=images && limits.maxDescriptorSetStorageImages>=images && limits.maxPerStageResources>=storage+sampled+uniforms+images,"Retained offline pipeline descriptor limits unsupported");
        for(unsigned set=0;set<5;++set){nvrhi::BindingLayoutDesc ld;ld.visibility=nvrhi::ShaderType::All;ld.bindingOffsets={0,0,0,0};bool bindless=false;
            for(const auto& b:schema.bindings)if(b.set==set){if(b.bindless){bindless=true;continue;}nvrhi::BindingLayoutItem item{};item.slot=b.slot;std::string kind=b.category;
                if(kind=="ssbos")item.type=b.readonly?nvrhi::ResourceType::RawBuffer_SRV:nvrhi::ResourceType::RawBuffer_UAV;
                else if(kind=="ubos")item.type=nvrhi::ResourceType::ConstantBuffer;
                else if(kind=="images")item.type=nvrhi::ResourceType::Texture_UAV;
                else if(kind=="separate_images")item.type=nvrhi::ResourceType::Texture_SRV;
                else if(kind=="separate_samplers")item.type=nvrhi::ResourceType::Sampler;
                else if(kind=="acceleration_structures")item.type=nvrhi::ResourceType::RayTracingAccelStruct;
                else throw std::runtime_error("Unknown reflected descriptor kind");ld.bindings.push_back(item);}
            if(set==0 && push)ld.bindings.push_back(nvrhi::BindingLayoutItem::PushConstants(224,push));layouts[set]=bindless?resources.bindlessLayout:device->createBindingLayout(ld);Check(layouts[set]!=nullptr,"Stage binding layout failed");
            if(bindless || !prepareSets)continue;
            for(unsigned phase=0;phase<2;++phase)for(unsigned bank=0;bank<2;++bank){nvrhi::BindingSetDesc desc;
                for(const auto& b:schema.bindings)if(b.set==set){std::string kind=b.category;nvrhi::BindingSetItem item;
                    if(kind=="ssbos"){auto* buffer=resources.SelectBuffer(b,name,phase,bank);item=b.readonly?nvrhi::BindingSetItem::RawBuffer_SRV(b.slot,buffer):nvrhi::BindingSetItem::RawBuffer_UAV(b.slot,buffer);}
                    else if(kind=="ubos")item=nvrhi::BindingSetItem::ConstantBuffer(b.slot,resources.SelectBuffer(b,name,phase,bank));
                    else if(kind=="images")item=nvrhi::BindingSetItem::Texture_UAV(b.slot,resources.SelectTexture(b,name,bank));
                    else if(kind=="separate_images")item=nvrhi::BindingSetItem::Texture_SRV(b.slot,resources.SelectTexture(b,name,bank));
                    else if(kind=="separate_samplers")item=nvrhi::BindingSetItem::Sampler(b.slot,resources.sampler);
                    else item=nvrhi::BindingSetItem::RayTracingAccelStruct(b.slot,resources.tlas);desc.bindings.push_back(item);}
                if(set==0 && push)desc.bindings.push_back(nvrhi::BindingSetItem::PushConstants(224,push));sets[phase][bank][set]=device->createBindingSet(desc,layouts[set]);Check(sets[phase][bank][set]!=nullptr,"Stage binding set failed");}
        }
        std::ifstream f(directory+'/'+(binaryName ? binaryName : name.c_str())+".spv",std::ios::binary|std::ios::ate);Check(f.good(),"Shader binary missing");auto size=f.tellg();std::vector<char> binary(static_cast<size_t>(size));f.seekg(0);f.read(binary.data(),size);Check(f.good(),"Shader binary read failed");
        if(ray){library=device->createShaderLibrary(binary.data(),binary.size());Check(library!=nullptr,"Shader library failed");nvrhi::rt::PipelineDesc pd;pd.maxPayloadSize=name=="primary"?76:0;pd.maxRecursionDepth=1;for(auto& l:layouts)pd.globalBindingLayouts.push_back(l);
            const char* entry=name=="primary"?"UptPrimaryRayGen":name=="temporal"?"RcpTemporalRayGen":"RcpInitialRayGen";pd.shaders.push_back({entry,library->getShader(entry,nvrhi::ShaderType::RayGeneration),nullptr});
            if(name=="primary"){pd.shaders.push_back({"UptPrimaryMiss",library->getShader("UptPrimaryMiss",nvrhi::ShaderType::Miss),nullptr});pd.addHitGroup(nvrhi::rt::PipelineHitGroupDesc().setExportName("PrimaryHit").setClosestHitShader(library->getShader("UptPrimaryClosestHit",nvrhi::ShaderType::ClosestHit)).setAnyHitShader(library->getShader("UptPrimaryAnyHit",nvrhi::ShaderType::AnyHit)));}
            rayPipeline=createPipeline([&] { return device->createRayTracingPipeline(pd); });Check(rayPipeline!=nullptr,"Ray tracing pipeline failed");table=rayPipeline->createShaderTable();table->setRayGenerationShader(entry);if(name=="primary"){table->addMissShader("UptPrimaryMiss");for(unsigned i=0;i<4;++i)table->addHitGroup("PrimaryHit");}
        }else{nvrhi::ShaderDesc sd(nvrhi::ShaderType::Compute);sd.entryName=name=="emitter"?"PrepareEmitterWeights":name=="best"?"RcpPublishBestLights":name=="spatial"?"RcpSpatialCompute":"main";auto shader=device->createShader(sd,binary.data(),binary.size());Check(shader!=nullptr,"Compute shader failed");nvrhi::ComputePipelineDesc pd;pd.CS=shader;for(auto& l:layouts)pd.bindingLayouts.push_back(l);compute=createPipeline([&] { return device->createComputePipeline(pd); });Check(compute!=nullptr,"Compute pipeline failed");}
    }
    void Dispatch(nvrhi::ICommandList* command,OfflineResources& resources,unsigned phase,unsigned bank,const uint32_t* controls,const nvrhi::BindingSetVector* overrideBindings=nullptr) {
        nvrhi::BindingSetVector bindings;if(overrideBindings)bindings=*overrideBindings;else for(unsigned set=0;set<5;++set){if(layouts[set]==resources.bindlessLayout)bindings.push_back(resources.bindless);else bindings.push_back(sets[phase][bank][set]);}
        if(table){nvrhi::rt::State state;state.shaderTable=table;state.bindings=bindings;command->setRayTracingState(state);if(push)command->setPushConstants(controls,push);command->dispatchRays(nvrhi::rt::DispatchRaysArguments().setDimensions(resources.pixels.width,resources.pixels.height));}
        else{nvrhi::ComputeState state;state.pipeline=compute;state.bindings=bindings;command->setComputeState(state);if(push)command->setPushConstants(controls,push);uint32_t extent=0;for(const auto& pool:resources.input.pools)extent=std::max(extent,pool.extent);uint32_t x=name=="nee"?8192u:name=="hot48"?(extent?1u+(extent-1u)/64u:1u):name=="emitter"?(resources.input.lightCount?1u+(resources.input.lightCount-1u)/64u:1u):name=="best"?(resources.pixels.width+23)/24:(resources.pixels.width+7)/8;uint32_t y=name=="spatial"?(resources.pixels.height+7)/8:name=="best"?(resources.pixels.height+23)/24:1u;command->dispatch(x,y,1);}
    }
};
