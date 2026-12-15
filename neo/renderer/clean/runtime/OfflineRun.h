// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "OfflineRenderer.h"
#include "OfflineAdmissionGate.h"
#include <filesystem>
#include <optional>

static Words PrimaryControls(bool history,const SceneInput& input) {
    Words c(1984/4);F4(c,0,0,0,5,100);F4(c,16,0,0,-1,1);F4(c,32,-1,0,0,.75f);F4(c,48,0,1,0,0);F4(c,64,float(input.TextureCount()),input.nativeSource?2.0f:0.0f,0,input.nativeSource?(input.rmao?4147.0f:4131.0f):4128.0f);F4(c,1152,0,0,1,0);F4(c,1296,0,0,5,history?1.0f:0.0f);F4(c,1312,0,0,-1,1);F4(c,1328,-1,0,0,.75f);F4(c,1344,0,1,0,.75f);F4(c,1360,0,1,0,0);F4(c,1456,0,0,float(SceneInput::Width),float(SceneInput::Height));return c;
}
static Words NativePush(const SceneInput& input,uint32_t frame) {
    Words c(56);c[0]=SceneInput::Width;c[1]=SceneInput::Height;c[2]=SceneInput::Pixels;c[3]=frame;c[4]=3;c[7]=input.lightCount;c[8]=input.lightCount;c[10]=4|8|64|(4<<8)|0x40000000u;c[11]=input.TextureCount();c[13]=Word(5);c[15]=input.materialCount;c[16]=input.lightCount;c[20]=static_cast<uint32_t>(input.positions.size());c[21]=static_cast<uint32_t>(input.indices.size());c[22]=static_cast<uint32_t>(input.materials.size());c[31]=Word(1);c[34]=Word(5);c[35]=(frame?0x80000000u:0u)|input.lightCount;c[38]=Word(-1);c[39]=Word(1);c[40]=Word(-1);c[43]=Word(.75f);c[45]=Word(1);c[47]=input.lightCount?(0x80000000u|input.lightCount):0;c[48]=input.lightCount?0x80000010u:0;c[50]=Word(1);c[54]=Word(1);return c;
}
static Words Settings(uint32_t frame) {
    // Native emission/direct, light Temporal, basic Temporal/Spatial, weighted RGB and primary
    // NEE with feedback/levels are separate bits, including Spatial's runtime gate.
    constexpr uint32_t options=512u|4096u|16384u|0x01000000u|0x02000000u|0x04000000u|0x08000000u|0x10000000u|0x20000000u;
    Words c(12);c[0]=frame?1u:0u;c[1]=2;c[2]=options;c[3]=frame;F4(c,16,1,1,1,1);c[8]=1;c[9]=Word(16);c[11]=6;return c;
}
static Words NativeControls(uint32_t phase,const SceneInput& input) {
    Words c(48);F4(c,0,0,0,5,3);c[4]=32;c[5]=input.lightCount;c[7]=Word(1);F4(c,32,0,0,-1,1);F4(c,48,-1,0,0,.75f);F4(c,64,0,1,0,0);c[22]=phase+1;c[23]=7;return c;
}
static void DumpTexture(nvrhi::IDevice* device,nvrhi::IStagingTexture* staging,uint32_t layers,const std::string& path) {
    std::ofstream file(path,std::ios::binary);Check(file.good(),"Readback file open failed");
    for(uint32_t layer=0;layer<layers;++layer){nvrhi::TextureSlice slice;slice.arraySlice=layer;size_t pitch=0;auto* mapped=static_cast<const char*>(device->mapStagingTexture(staging,slice,nvrhi::CpuAccessMode::Read,&pitch));Check(mapped!=nullptr,"Staging map failed");for(uint32_t row=0;row<SceneInput::Height;++row)file.write(mapped+row*pitch,SceneInput::Width*16);device->unmapStagingTexture(staging);}
    Check(file.good(),"Readback file write failed");
}
[[maybe_unused]] static void RunOfflineScene(OfflineContext& context,const std::string& directory,const std::string& outputDirectory,std::shared_ptr<const SceneInput> source=std::make_shared<const SceneInput>(),std::optional<renderer_clean::InstanceSnapshot> frozen=std::nullopt,OfflineAdmissionGate* admission=nullptr) {
    std::filesystem::create_directories(outputDirectory);
    uint32_t pendingObservations=0,timerCount=0;uint64_t geometryBytes=0,blasAddress=0,tlasAddress=0,lastSerial=0;
    std::vector<float> gpuSeconds;std::vector<double> cpuSeconds;
    const uint32_t phases=source->phaseCount,vertices=static_cast<uint32_t>(source->positions.size()),triangles=static_cast<uint32_t>(source->materials.size());
    const uint32_t materials=source->materialCount,lights=source->lightCount;
    const bool nativeSource=source->nativeSource,engineSource=source->engineSource;
    uint64_t vertexAddress=0,indexAddress=0,sourceAsset=0;
    cg::CompactPool sourcePool=source->pools[1];
    std::weak_ptr<OfflineResources> weakOwner;
    std::weak_ptr<const SceneInput> weakSource;
    {
        weakSource=source;
        auto resources=std::make_shared<OfflineResources>(context,*source);weakOwner=resources;geometryBytes=resources->geometryUploadBytes;
        auto preload=context.device->createCommandList();preload->open();resources->UploadAndBuild(preload);preload->close();context.device->executeCommandList(preload);auto ready=context.device->createEventQuery();context.device->setEventQuery(ready,nvrhi::CommandQueue::Graphics);context.Drain(ready);preload=nullptr;ready=nullptr;
        if(admission){
            uint64_t measured=0;auto add=[&](uint64_t bytes){Check(bytes<=UINT64_MAX-measured,"Scoped allocation measurement overflow");measured+=bytes;};
            add(resources->pixels.Bytes());
            for(const auto& item:resources->buffers)add(context.device->getBufferMemoryRequirements(item.second).size);
            for(const auto& item:resources->textures)add(context.device->getTextureMemoryRequirements(item).size);
            add(context.device->getAccelStructMemoryRequirements(resources->blas).size);add(context.device->getAccelStructMemoryRequirements(resources->tlas).size);
            admission->measuredOwnedScopeBytes=measured;auto capacity=admission->capacity;capacity.requiredBytes=measured;
            admission->error=renderer_clean::CheckCurrentRenderCapacity(admission->prepared,admission->current,capacity);
            if(admission->error)return; // Preparation drained; never record/submit this failed render attempt.
        }
        Check(context.errors==0 && context.warnings==0,"Preloaded upload/AS diagnostics failed");blasAddress=resources->blas->getDeviceAddress();tlasAddress=resources->tlas->getDeviceAddress();Check(blasAddress && tlasAddress,"AS addresses missing");vertexAddress=resources->B("raw1")->getGpuVirtualAddress();indexAddress=resources->B("indices1")->getGpuVirtualAddress();Check(vertexAddress&&indexAddress,"Geometry addresses missing");
        std::map<std::string,std::unique_ptr<OfflineStage>> stages;
        for(const auto& schema:OfflineInterfaces)if(std::string(schema.name)!="combined" && std::string(schema.name)!="startup" && std::string(schema.name)!="shift")stages.emplace(schema.name,std::make_unique<OfflineStage>(*resources,schema,directory));
        Check(context.errors==0 && context.warnings==0,"Retained pipeline diagnostics failed");
        std::array<nvrhi::StagingTextureHandle,2> hdr,common,emission,identityReadback;
        if(!source->nativeTextures.empty())for(unsigned p=0;p<phases;++p){identityReadback[p]=context.device->createStagingTexture(resources->pixels.identity[0]->getDesc(),nvrhi::CpuAccessMode::Read);Check(identityReadback[p]!=nullptr,"Material identity staging allocation failed");}
        std::array<nvrhi::BufferHandle,2> reservoirReadback;
        for(unsigned p=0;p<phases;++p){hdr[p]=context.device->createStagingTexture(resources->pixels.output->getDesc(),nvrhi::CpuAccessMode::Read);common[p]=context.device->createStagingTexture(resources->pixels.common[0]->getDesc(),nvrhi::CpuAccessMode::Read);emission[p]=context.device->createStagingTexture(resources->pixels.emission->getDesc(),nvrhi::CpuAccessMode::Read);nvrhi::BufferDesc d;d.byteSize=SceneInput::Pixels*80;d.cpuAccess=nvrhi::CpuAccessMode::Read;d.initialState=nvrhi::ResourceStates::CopyDest;d.keepInitialState=true;reservoirReadback[p]=context.device->createBuffer(d);Check(hdr[p]!=nullptr && common[p]!=nullptr && emission[p]!=nullptr && reservoirReadback[p]!=nullptr,"Staging allocation failed");}
        renderer_clean::InstanceRegistry identities(1);Check(identities.BeginWorld(1),"World initialization failed");auto handle=identities.Add(0);Check(identities.Contains(handle),"Stable identity failed");renderer_clean::SourceKey sourceKey{engineSource?0x676c746600000002ull:nativeSource?0x676c746600000001ull:1ull,1,1};if(frozen){Check(frozen->handle==handle && frozen->source.Valid(),"Frozen native snapshot identity");sourceKey=frozen->source;}sourceAsset=sourceKey.asset;renderer_clean::SceneTimeline timeline(128);std::vector<renderer_clean::PreparedMesh> products{{sourceKey,source}};
        std::vector<nvrhi::TimerQueryHandle> timers;
        for(unsigned phase=0;phase<phases;++phase)for(uint32_t frame=0;frame<SceneInput::Roots;++frame){
            const auto cpuBegin=std::chrono::steady_clock::now();
            const uint64_t root=phase*SceneInput::Roots+frame+1;
            renderer_clean::RootSnapshot snapshot;snapshot.stamp={1,1,phase+1,root,1};if(admission){snapshot.stamp=admission->prepared;snapshot.stamp.root+=root-1;snapshot.stamp.history+=phase;}renderer_clean::InstanceSnapshot instance;if(frozen)instance=*frozen;else{instance.handle=handle;instance.source=sourceKey;instance.transform={ {1,0,0,0},{0,1,0,0},{0,0,1,0} };}snapshot.instances.push_back(instance);
            Check(timeline.Capture(snapshot.stamp)==renderer_clean::SceneResult::Ok,"Root capture failed");renderer_clean::SceneResources receipts;for(size_t part=0;part<receipts.size();++part)receipts[part]={snapshot.stamp,(part==renderer_clean::Materials || part==renderer_clean::Lights)?phase+1u:1u,(part==renderer_clean::GeometryTable || part==renderer_clean::Tlas)?1u:(part==renderer_clean::Materials?materials:lights),resources,{}};
            std::shared_ptr<const renderer_clean::ScenePublication> publication;Check(timeline.Prepare(snapshot,products,receipts,publication)==renderer_clean::SceneResult::Ok,"Scene sealing failed");unsigned bank=publication->WorkBank();Check(bank==(frame&1u),"Submitted history bank mismatch");Check(timeline.Record(publication)==renderer_clean::SceneResult::Ok,"Scene record failed");
            auto command=context.device->createCommandList();command->open();auto timer=context.device->createTimerQuery();Check(timer!=nullptr,"Timer capacity exhausted");timers.push_back(timer);command->beginTimerQuery(timer);
            const auto primary=PrimaryControls(frame!=0,*source),settings=Settings(frame),native=NativeControls(phase,*source),push=NativePush(*source,frame);command->writeBuffer(resources->B("primaryControls"),primary.data(),primary.size()*4);command->writeBuffer(resources->B("settings"),settings.data(),settings.size()*4);command->writeBuffer(resources->B("nativeControls"),native.data(),native.size()*4);
            stages.at("primary")->Dispatch(command,*resources,phase,bank,nullptr);stages.at("hot48")->Dispatch(command,*resources,phase,bank,nullptr);stages.at("emitter")->Dispatch(command,*resources,phase,bank,push.data());
            const uint32_t nee[]={32768,frame?2u:3u,lights,materials};stages.at("nee")->Dispatch(command,*resources,phase,bank,nee);stages.at("direct")->Dispatch(command,*resources,phase,bank,push.data());stages.at("path")->Dispatch(command,*resources,phase,bank,push.data());const uint32_t best[]={SceneInput::Width,SceneInput::Height,lights,0};stages.at("best")->Dispatch(command,*resources,phase,bank,best);stages.at("temporal")->Dispatch(command,*resources,phase,bank,push.data());stages.at("spatial")->Dispatch(command,*resources,phase,bank,push.data());command->endTimerQuery(timer);
            if(frame+1==SceneInput::Roots){command->copyTexture(hdr[phase],{},resources->pixels.output,{});if(identityReadback[phase])command->copyTexture(identityReadback[phase],{},resources->pixels.identity[bank],{});for(unsigned layer=0;layer<6;++layer){nvrhi::TextureSlice slice;slice.arraySlice=layer;command->copyTexture(common[phase],slice,resources->pixels.common[bank],slice);}command->copyTexture(emission[phase],{},resources->pixels.emission,{});command->copyBuffer(reservoirReadback[phase],0,resources->B("reservoir"+std::to_string(bank)),0,SceneInput::Pixels*80);}
            command->close();Check(context.errors==0 && context.warnings==0,"Root recording diagnostics failed");lastSerial=context.device->executeCommandList(command);Check(lastSerial!=0,"NVRHI submission failed");Check(timeline.Submit(lastSerial,true)==renderer_clean::SceneResult::Ok,"Submitted scene publication failed");const uint64_t completed=context.backend->queueGetCompletedInstance(nvrhi::CommandQueue::Graphics);if(completed<lastSerial)++pendingObservations;timeline.Retire(completed,128);context.device->runGarbageCollection();Check(resources->B("raw1")->getGpuVirtualAddress()==vertexAddress && resources->B("indices1")->getGpuVirtualAddress()==indexAddress,"Unchanged geometry address changed");Check(resources->blas->getDeviceAddress()==blasAddress && resources->tlas->getDeviceAddress()==tlasAddress,"Unchanged AS was replaced");
            cpuSeconds.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now()-cpuBegin).count());
        }
        auto finished=context.device->createEventQuery();context.device->setEventQuery(finished,nvrhi::CommandQueue::Graphics);context.Drain(finished);timeline.Retire(lastSerial,128);Check(timeline.InFlight()==0,"Completed publications not retired");
        for(auto& timer:timers){Check(context.device->pollTimerQuery(timer),"Timestamp query unavailable after completion");gpuSeconds.push_back(context.device->getTimerQueryTime(timer));++timerCount;}
        for(unsigned phase=0;phase<phases;++phase){const std::string prefix=outputDirectory+'/'+(phase?"edited":"base");DumpTexture(context.device,hdr[phase],1,prefix+".rgba32f.bin");if(identityReadback[phase])DumpTexture(context.device,identityReadback[phase],1,prefix+".identity.bin");DumpTexture(context.device,common[phase],6,prefix+".receiver.bin");DumpTexture(context.device,emission[phase],1,prefix+".emission.bin");auto* mapped=context.device->mapBuffer(reservoirReadback[phase],nvrhi::CpuAccessMode::Read);Check(mapped!=nullptr,"Reservoir readback map failed");std::ofstream records(prefix+".reservoir.bin",std::ios::binary);records.write(static_cast<const char*>(mapped),SceneInput::Pixels*80);context.device->unmapBuffer(reservoirReadback[phase]);Check(records.good(),"Reservoir readback write failed");}
        Check(context.errors==0 && context.warnings==0,"Saved-image runtime diagnostics failed");
    }
    source.reset();context.device->runGarbageCollection();Check(weakOwner.expired() && weakSource.expired(),"Scene/source owner retained after drain and teardown");
    std::ofstream addresses(outputDirectory+"/source-addresses.json");Check(addresses.good(),"Source receipt open");
    addresses<<"{\n\"native_format_source\":"<<(nativeSource?"true":"false")<<",\n\"native_engine_surface_source\":"<<(engineSource?"true":"false")<<",\n\"source_asset_key\":"<<sourceAsset<<",\n\"source_reload\":1,\n\"source_topology\":1,\n\"stable_instance\":{\"world\":1,\"slot\":0,\"generation\":1},\n\"dense_instance_ordinal\":0,\n\"legacy_custom_id\":1,\n\"geometry_record_ordinal\":0,\n\"attribute_pool\":1,\n\"material_source_to_dense\":"<<(materials==1?"[0]":"[0,1]")<<",\n\"materials\":"<<materials<<",\n\"emitters\":"<<lights<<",\n\"vertices\":"<<vertices<<",\n\"indices\":"<<triangles*3<<",\n\"triangles\":"<<triangles<<",\n\"vertex_buffer_address\":"<<vertexAddress<<",\n\"index_buffer_address\":"<<indexAddress<<",\n\"blas_address\":"<<blasAddress<<",\n\"tlas_address\":"<<tlasAddress<<",\n\"pool_bytes\":"<<sourcePool.bytes<<",\n\"streams\":[";
    for(unsigned a=0;a<cg::AttributeCount;++a){if(a)addresses<<',';addresses<<"{\"offset\":"<<sourcePool.streams[a].offset<<",\"stride\":"<<sourcePool.streams[a].stride<<",\"extent\":"<<sourcePool.streams[a].count<<"}";}addresses<<"]}\n";Check(addresses.good(),"Source receipt write");
    std::ofstream report(outputDirectory+"/gpu-result.json");Check(report.good(),"GPU receipt open failed");report<<"{\n\"device\":\""<<context.properties.deviceName<<"\",\n\"driver\":\""<<context.driver.driverInfo<<"\",\n\"backend\":\"pinned NVRHI Vulkan with explicit test AS-input barrier\",\n\"submitted_roots\":"<<phases*SceneInput::Roots<<",\n\"settled_roots_per_version\":64,\n\"scene_vertices\":"<<vertices<<",\n\"scene_triangles\":"<<triangles<<",\n\"blas_builds\":1,\n\"tlas_builds\":1,\n\"geometry_conversion_events\":1,\n\"initial_geometry_bytes\":"<<geometryBytes<<",\n\"unchanged_root_geometry_bytes\":0,\n\"unchanged_as_addresses\":true,\n\"history_banks\":2,\n\"material_light_versions\":"<<phases<<",\n\"completion_pending_observations\":"<<pendingObservations<<",\n\"offline_deliberate_completion_drains\":2,\n\"timer_queries_available\":"<<timerCount<<",\n\"owner_released_after_drain\":true,\n\"validation_errors\":"<<context.errors<<",\n\"validation_warnings\":"<<context.warnings<<",\n\"root_gpu_seconds\":[";for(size_t i=0;i<gpuSeconds.size();++i){if(i)report<<',';report<<gpuSeconds[i];}report<<"],\n\"root_cpu_record_submit_seconds\":[";for(size_t i=0;i<cpuSeconds.size();++i){if(i)report<<',';report<<cpuSeconds[i];}report<<"],\n\"production_async_motion_guarantees_proven\":false,\n\"result\":\"passed\"\n}\n";Check(report.good(),"GPU receipt write failed");
}
