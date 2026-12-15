// SPDX-License-Identifier: GPL-3.0-or-later
// Build material UV planes and charge newly owned payloads.
// Included by StaticWorldPrepare.cpp in its private implementation context.

using MaterialUvPlanSink=bool(*)(void *,const native_frontend::Products &,
    const std::shared_ptr<PreparedStaticWorld::UvPlanes> &);
static AdmissionError BuildMaterialUvs(const OwnedNativeRoot &root,const StaticPrepareLimits &limits,
    const PreparedStaticWorld &prepared,uint64_t preparedBytes,const PreparedStaticWorld *previousUvs,
    std::shared_ptr<PreparedStaticWorld::MaterialUvs> &output,uint64_t &outputBytes,
    MaterialUvPlanSink planSink=nullptr,void *planContext=nullptr) {
  using U=PreparedStaticWorld;
  output.reset();outputBytes=0;
  auto flags=[](const native_frontend::Products &p){return std::any_of(p.opaqueSurfaces.begin(),p.opaqueSurfaces.end(),[](const auto &m){return m.hasPrimaryUv||m.hasNormalUv;});};
  bool staticUv=false,rigidUv=false,skinNormal=false;
  for(const auto &p:root.products) {
    if(p->GeometryData().skinJointCount){for(const auto &m:p->opaqueSurfaces)skinNormal|=m.hasNormalUv;}
    else if(flags(*p)){if(p->nativeStaticArea)staticUv=true;else rigidUv=true;}
  }
  // Initial immutable source bytes may contain the initial bake. A later
  // identity/no-matrix state must explicitly restore native coordinates.
  const auto &catalogue=prepared.catalogue?*prepared.catalogue:prepared;
  for(const auto &m:catalogue.members)if(m.certificate && !m.certificate->GeometryData().skinJointCount && flags(*m.certificate)) {
    if(m.certificate->nativeStaticArea)staticUv=true;else rigidUv=true;
  }
  if(!staticUv && !rigidUv && !skinNormal)return {};
  const bool profiling=root.timings.captureProfile.enabled;
  const auto started=profiling?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
  auto fail=[&](AdmissionCode c,const char *reason,uint64_t n=0,uint64_t max=0){return AdmissionError{c,root.snapshot.stamp,{},n,max,reason,"Provide complete current material UVs within explicit preparation capacity; no stale coordinates"};};
  try {
    auto out=image_lease_audit::MakeSharedOwned<U::MaterialUvs>(image_lease_audit::OwnedTrackingActive()?prepare_owned::Uvs(root,prepared):0);out->stamp=root.snapshot.stamp;out->staticPool=staticUv;out->rigidPool=rigidUv;
    // These immutable borrowed caches are owned by the caller/catalogue for
    // this call. No cache/member/materialUvs mutation is permitted during the
    // call. Readers never escape or survive mutation; public copies are
    // validated afresh. A broken private binding is a cache miss, not authority
    // to substitute the fixed source's older evaluated UVs.
    const bool scopedCache=ScopedUvCacheValidationEnabled();
    const PreparedCurrentUvFactory::CacheReader previousReader(scopedCache?previousUvs:nullptr);
    const PreparedCurrentUvFactory::CacheReader catalogueReader(scopedCache?&catalogue:nullptr);
    uint64_t charged=sizeof(U::MaterialUvs),vertices=0;
    for(uint32_t parent=0;parent<root.products.size();++parent) {
      const auto &p=*root.products[parent];const auto &g=p.GeometryData();
      const bool skin=g.skinJointCount!=0;bool normal=false;for(const auto &m:p.opaqueSurfaces)normal|=m.hasNormalUv;
      if(p.completedEmptyStaticArea || (skin?!normal:p.nativeStaticArea?!staticUv:!rigidUv))continue;
      if(g.vertices.size()>UINT32_MAX || vertices>limits.vertices || g.vertices.size()>limits.vertices-vertices)
        return fail(AdmissionCode::CapacityExceeded,"Current UV vertex capacity exceeded",vertices+g.vertices.size(),limits.vertices);
      vertices+=g.vertices.size();
      const uint64_t bytes=sizeof(U::UvMember);
      if(charged>limits.payloadBytes || bytes>limits.payloadBytes-charged || preparedBytes>limits.payloadBytes-charged-bytes)
        return fail(AdmissionCode::CapacityExceeded,"Current UV worker payload capacity exceeded",charged+bytes+preparedBytes,limits.payloadBytes);
      charged+=bytes;
      U::UvMember member;member.source=p.instance.source;member.parent=parent;member.pool=skin?3:p.nativeStaticArea?0:2;member.vertexCount=uint32_t(g.vertices.size());
      if(!skin) {
        auto draw=std::find_if(prepared.draws.begin(),prepared.draws.end(),[&](const auto &d){return d.parent==parent && d.indexCount;});
        if(draw==prepared.draws.end())continue; // Explicit selected-empty member has no physical attributes.
        auto surface=std::find_if(g.surfaces.begin(),g.surfaces.end(),[&](const auto &s){return s.ordinal==draw->surface;});
        if(surface==g.surfaces.end() || surface->firstIndex>=g.indices.size())return fail(AdmissionCode::InvalidEvaluation,"Current UV source surface is absent");
        uint32_t sourceIndex=UINT32_MAX;
        const auto &storage=catalogue.baseStorage?*catalogue.baseStorage:catalogue;
        if(draw->firstIndex<storage.indices.size())sourceIndex=storage.indices[draw->firstIndex];
        else for(const auto &batch:catalogue.rigidBatches)if(draw->firstIndex>=batch->indexBase && draw->firstIndex-batch->indexBase<batch->indices.size())
          sourceIndex=batch->indices[draw->firstIndex-batch->indexBase];
        if(sourceIndex==UINT32_MAX || sourceIndex<g.indices[surface->firstIndex])return fail(AdmissionCode::InvalidEvaluation,"Current UV immutable source address is unavailable");
        member.sourceVertexBase=sourceIndex-g.indices[surface->firstIndex];
        if(member.pool==0)member.vertexBase=member.sourceVertexBase;
      }
      if(member.pool==2){member.vertexBase=out->rigidVertices;out->rigidVertices+=member.vertexCount;}
      auto sameUv=[skin](const native_frontend::Products &a,const auto &surfaces,SourceKey source) {
        if(!(a.instance.source==source) || a.opaqueSurfaces.size()!=surfaces.size())return false;
        for(size_t i=0;i<a.opaqueSurfaces.size();++i) {
          const auto &x=a.opaqueSurfaces[i];const auto &y=surfaces[i];
          if(x.ordinal!=y.ordinal || (!skin && x.hasPrimaryUv!=y.hasPrimaryUv) || x.hasNormalUv!=y.hasNormalUv ||
             (!skin && std::memcmp(x.primaryUvMatrix.data(),y.primaryUvMatrix.data(),6*sizeof(float))) ||
             std::memcmp(x.normalUvMatrix.data(),y.normalUvMatrix.data(),6*sizeof(float)))return false;
        }return true;
      };
      if(scopedCache) {
      for(const auto *reader:{&previousReader,&catalogueReader})if(const auto *cache=reader->Get())if(!member.planes)for(const auto &old:cache->materialUvs->members) {
        if(old.pool!=member.pool || old.vertexCount!=member.vertexCount || old.parent>=cache->members.size())continue;
        const auto &before=cache->members[old.parent].certificate;
        if(!before)continue;
        const auto source=cache->HasCurrentUvWitness()?cache->members[old.parent].instance.source:before->instance.source;
        if(!(p.instance.source==source))continue;
        bool same=false;
        if(cache->HasCurrentUvWitness()) {
          const auto rows=reader->Rows(old.parent);
          same=rows.valid && sameUv(p,rows,source);
        } else same=sameUv(p,before->opaqueSurfaces,before->instance.source);
        if(same){member.planes=old.planes;break;}
      }
      } else {
      for(const auto *cache:{previousUvs,&catalogue})if(cache && cache->materialUvs && !member.planes)for(const auto &old:cache->materialUvs->members) {
        if(old.pool!=member.pool || old.vertexCount!=member.vertexCount || old.parent>=cache->members.size())continue;
        const auto &before=cache->members[old.parent].certificate;
        if(!before)continue;
        bool same=false;
        if(cache->HasCurrentUvWitness()) {
          const auto rows=PreparedCurrentUvFactory::Rows(*cache,old.parent);
          same=rows.valid && sameUv(p,rows,cache->members[old.parent].instance.source);
        } else same=sameUv(p,before->opaqueSurfaces,before->instance.source);
        if(same){member.planes=old.planes;break;}
      }
      }
      const uint64_t payload=sizeof(U::UvPlanes)+g.vertices.size()*(skin?8:16);
      if(charged>limits.payloadBytes || payload>limits.payloadBytes-charged || preparedBytes>limits.payloadBytes-charged-payload)
        return fail(AdmissionCode::CapacityExceeded,"Current UV numeric payload capacity exceeded");
      charged+=payload;
      // Payload is conservatively charged per current root even when shared;
      // copied bytes and allocation counts report the actual preparation work.
      if(member.planes){++out->reusedPlanes;out->members.push_back(std::move(member));continue;}
      ++out->allocatedPlanes;
      const auto planesBody=image_lease_audit::OwnedTrackingActive()?owned_output::Sum({
          image_lease_audit::PlanVectorBytes<std::array<float,2>>(g.vertices.size()),
          skin?0:image_lease_audit::PlanVectorBytes<std::array<float,2>>(g.vertices.size())}):0;
      auto planes=image_lease_audit::MakeSharedOwned<U::UvPlanes>(planesBody);
      planes->normal.resize(g.vertices.size());if(!skin)planes->primary.resize(g.vertices.size());
      if(planSink) {
        // Empty numeric range performs only the original integer surface-range
        // checks. Any plan error causes a complete serial numeric replay.
        if(const auto *reason=FillMaterialUvRange(p,*planes,0,0))return fail(AdmissionCode::InvalidEvaluation,reason);
        if(!planSink(planContext,p,planes))return fail(AdmissionCode::AllocationExhausted,"Current UV task metadata capacity exceeded");
      } else if(const auto *reason=FillMaterialUvRange(p,*planes,0,g.vertices.size()))return fail(AdmissionCode::InvalidEvaluation,reason);
      member.planes=std::move(planes);out->copiedBytes+=g.vertices.size()*(skin?8:16);out->members.push_back(std::move(member));
    }
    out->staticPool=std::any_of(out->members.begin(),out->members.end(),[](const auto &m){return m.pool==0 && m.vertexCount;});
    out->rigidPool=std::any_of(out->members.begin(),out->members.end(),[](const auto &m){return m.pool==2 && m.vertexCount;});
    if(out->members.empty())return {}; // Logical empty members need no attribute allocation.
    for(uint32_t d=0;d<prepared.draws.size();++d) {
      const auto &draw=prepared.draws[d];if(!draw.rigid || !draw.indexCount || root.products[draw.parent]->skinPose || !rigidUv)continue;
      auto member=std::find_if(out->members.begin(),out->members.end(),[&](const auto &v){return v.parent==draw.parent;});
      const auto &g=root.products[draw.parent]->GeometryData();
      auto surface=std::find_if(g.surfaces.begin(),g.surfaces.end(),[&](const auto &v){return v.ordinal==draw.surface;});
      if(member==out->members.end() || surface==g.surfaces.end() || surface->indexCount!=draw.indexCount || !gpu::RangeValid(surface->firstIndex,surface->indexCount,uint32_t(g.indices.size())))
        return fail(AdmissionCode::InvalidEvaluation,"Current UV rigid index range is invalid");
      if(out->indices.size()>limits.indices || draw.indexCount>limits.indices-out->indices.size())return fail(AdmissionCode::CapacityExceeded,"Current UV index capacity exceeded");
      const uint64_t extra=uint64_t(draw.indexCount)*4+sizeof(U::UvDraw);
      if(charged>limits.payloadBytes || extra>limits.payloadBytes-charged || preparedBytes>limits.payloadBytes-charged-extra)
        return fail(AdmissionCode::CapacityExceeded,"Current UV route/index payload capacity exceeded");
      charged+=extra;
      out->draws.push_back({d,member->vertexBase,member->vertexCount,uint32_t(out->indices.size())});
      out->indices.insert(out->indices.end(),g.indices.begin()+surface->firstIndex,g.indices.begin()+surface->firstIndex+surface->indexCount);
    }
    out->copiedBytes+=out->indices.size()*4;
    if(profiling)out->preparationUs=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-started).count());
    outputBytes=charged;output=std::move(out);return {};
  } catch(const std::bad_alloc &) {return fail(AdmissionCode::AllocationExhausted,"Current UV worker allocation failed");}
}
static AdmissionError PrepareMaterialUvs(const OwnedNativeRoot &root,const StaticPrepareLimits &limits,
    PreparedStaticWorld &prepared,const PreparedStaticWorld *previousUvs=nullptr) {
  prepared.materialUvs.reset();
  std::shared_ptr<PreparedStaticWorld::MaterialUvs> output;uint64_t bytes=0;
  if(auto error=BuildMaterialUvs(root,limits,prepared,prepared.ownedPayloadBytes,previousUvs,output,bytes))return error;
  prepared.ownedPayloadBytes+=bytes;prepared.materialUvs=std::move(output);return {};
}
