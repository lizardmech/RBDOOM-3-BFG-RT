// SPDX-License-Identifier: GPL-3.0-or-later
// Included in the joined connected renderer. No native model or image pointer
// survives the first resource-ready publication.
RootStamp compiledRecordedStamp{};
uint64_t compiledRecordedCamera=0;

uint64_t CompiledHash(uint64_t hash,const void *data,size_t bytes) {
  const auto *p=static_cast<const uint8_t *>(data);
  for(size_t i=0;i<bytes;++i)hash=(hash^p[i])*1099511628211ull;
  return hash;
}
uint64_t CompiledCameraHash(const NativeCameraSnapshot &camera) {
  return CompiledHash(CompiledHash(1469598103934665603ull,camera.origin,sizeof(camera.origin)),
                      camera.axes,sizeof(camera.axes));
}
// Stock Enpro acceptance view. The two-sided floor grate is at z=-224.
const idVec3 compiledCutoutView(-1184.f,3999.f,-180.f);
const idVec3 compiledCageView(-312.f,3960.f,-158.f); // Standing eye at the native teleport.
bool CompiledCamera(const renderView_s &view,NativeCameraSnapshot &camera) {
  if(!std::isfinite(view.fov_x) || !std::isfinite(view.fov_y) ||
     view.fov_x<=0 || view.fov_x>=179 || view.fov_y<=0 || view.fov_y>=179 ||
     view.flipProjection || view.viewEyeBuffer || view.stereoScreenSeparation || view.rdflags)return false;
  idMat3 axes=view.viewaxis;
  const bool stockView=!r_cleanStaticEnpro.GetBool();
  const bool fileDoorCheck=CompiledFileDoorProbe();
  const bool emissionCheck=!stockView && r_cleanStaticEnpro.GetBool() && r_cleanCompiledEmission.GetBool();
  const bool cutoutCheck=!stockView && compiledWorld && compiledWorld->cutoutWitness;
  const bool propProbe=compiledWorld && compiledWorld->propProbe;
  const bool gunrackProbe=propProbe && compiledWorld->gunrackProbe;
  const bool skinPropProbe=propProbe && compiledWorld->skinPropProbe;
  const float *skinView=skinPropProbe && compiledSkinViewsReady
      ? compiledSkinViews.data()+5*(compiledAccepted+1>=uint32_t(r_cleanStaticEnproFrames.GetInteger()))
      : nullptr;
  if(fileDoorCheck)axes=idAngles(0,CompiledSkinDoorProbe()?0:180,0).ToMat3();
  else if(skinView)axes=idAngles(skinView[3],skinView[4],0).ToMat3();
  else if(skinPropProbe)axes=idAngles(9,165,0).ToMat3();
  else if(gunrackProbe)axes=idAngles(0,-90,0).ToMat3();
  else if(propProbe)axes=idAngles(43,90,0).ToMat3();
  else if(cutoutCheck)axes=compiledWorld->noShadowCutouts
      ? (idVec3(-363,3920,-118)-compiledCageView).ToAngles().ToMat3()
      : idAngles(90,0,0).ToMat3();
  else if(emissionCheck)axes=idAngles(-65,-90,0).ToMat3();
  else if(!stockView && r_cleanStaticEnpro.GetBool() && compiledAccepted)
    axes=idAngles(0,12,0).ToMat3()*axes;
  const idVec3 doorView=CompiledSkinDoorProbe() ? idVec3(3584.f,192.f,-92.f) :
      fileDoorCheck ? idVec3(-710.f,3968.f,-153.f) : idVec3(1838.f,0.f,-136.f);
  const idVec3 emissionView(2068.f,-455.f,-24.f); // Stock _area19 ceiling strip.
  const idVec3 propView=skinView?idVec3(skinView[0],skinView[1],skinView[2]):
      skinPropProbe?idVec3(-1012.f,4038.f,-190.f):
      gunrackProbe?idVec3(3032.f,-346.f,-89.f):idVec3(-352.f,3957.f,-124.f);
  for(unsigned i=0;i<3;++i) {
    camera.origin[i]=fileDoorCheck?doorView[i]:propProbe?propView[i]:cutoutCheck?(compiledWorld->noShadowCutouts?compiledCageView[i]:compiledCutoutView[i]):
        emissionCheck?emissionView[i]:view.vieworg[i];
    if(!std::isfinite(camera.origin[i]))return false;
    for(unsigned j=0;j<3;++j) {
      const float dot=axes[i]*axes[j];
      if(!std::isfinite(dot) || std::abs(dot-(i==j?1.f:0.f))>=1e-4f)return false;
      camera.axes[i][j]=axes[i][j];
    }
  }
  camera.valid=true;
  camera.cramZNear=view.cramZNear;
  camera.fovX=view.fov_x;
  camera.fovY=view.fov_y;
  camera.viewId=view.viewID;
  camera.scriptCamera=view.scriptCamera;
  camera.scriptPlayback=view.scriptPlayback;
  camera.scriptSegment=view.scriptSegment;
  camera.time[0]=view.time[0];
  camera.time[1]=view.time[1];
  return true;
}

uint64_t CountCompiledDoorPixels(nvrhi::IDevice& device,nvrhi::IStagingTexture& image) {
  const auto row=compiledWorld->rows->doorCheckRow;
  const auto& draw=compiledWorld->map->preparedStatic->draws.at(compiledWorld->rows->moverDraws.at(row));
  const auto desc=image.getDesc();
  size_t pitch=0;
  const auto* bytes=static_cast<const byte*>(device.mapStagingTexture(&image,nvrhi::TextureSlice(),
      nvrhi::CpuAccessMode::Read,&pitch));
  if(!bytes)throw std::runtime_error("Compiled door receiver staging map failed");
  uint64_t hits=0;
  for(uint32_t y=0;y<desc.height;++y)for(uint32_t x=0;x<desc.width;++x) {
    uint32_t key[2];
    std::memcpy(key,bytes+size_t(y)*pitch+size_t(x)*16,sizeof(key));
    hits+=key[0]==draw.stableMaterial && key[1]==draw.material;
  }
  device.unmapStagingTexture(&image);
  return hits;
}

void ReportCompiledFileDoorCoverage(nvrhi::IDevice &device,nvrhi::IStagingTexture &closed,
    nvrhi::IStagingTexture &open,const std::vector<byte> &openFlags) {
  const auto &rows=*compiledWorld->rows;
  const auto &draws=compiledWorld->map->preparedStatic->draws;
  const auto &first=draws.at(rows.moverDraws.at(rows.doorCheckRow));
  const auto &second=draws.at(rows.moverDraws.at(rows.propProbeRows[0]));
  const auto desc=closed.getDesc();
  std::vector<uint8_t> closedLeaf(size_t(desc.width)*desc.height);
  size_t pitch=0;
  const auto* bytes=static_cast<const byte*>(device.mapStagingTexture(&closed,nvrhi::TextureSlice(),
      nvrhi::CpuAccessMode::Read,&pitch));
  if(!bytes)throw std::runtime_error("Closed file door identity is unavailable");
  const auto leaf=[&](const byte* p) {
    uint32_t key[2];
    std::memcpy(key,p,sizeof(key));
    return key[0]==first.stableMaterial && key[1]==first.material?1u:
        key[0]==second.stableMaterial && key[1]==second.material?2u:0u;
  };
  uint64_t closedHits[2]{};
  for(uint32_t y=0;y<desc.height;++y)for(uint32_t x=0;x<desc.width;++x) {
    const auto hit=leaf(bytes+size_t(y)*pitch+x*16);
    closedLeaf[size_t(y)*desc.width+x]=uint8_t(hit);
    if(hit)++closedHits[hit-1];
  }
  device.unmapStagingTexture(&closed);
  if(openFlags.size()!=closedLeaf.size()*16)throw std::runtime_error("File door receiver extent changed");
  bytes=static_cast<const byte*>(device.mapStagingTexture(&open,nvrhi::TextureSlice(),nvrhi::CpuAccessMode::Read,&pitch));
  if(!bytes)throw std::runtime_error("Open file door identity is unavailable");
  uint64_t openHits[2]{}, otherReceiver[2]{};
  std::array<size_t,2> pixel{SIZE_MAX,SIZE_MAX};
  uint32_t receiver[2][2]{};
  for(uint32_t y=0;y<desc.height;++y)for(uint32_t x=0;x<desc.width;++x) {
    const auto i=size_t(y)*desc.width+x;
    const auto* identity=bytes+size_t(y)*pitch+x*16;
    const auto hit=leaf(identity);
    if(hit)++openHits[hit-1];
    uint32_t flags=0;
    std::memcpy(&flags,openFlags.data()+i*16+12,sizeof(flags));
    if(const auto was=closedLeaf[i]; was && !hit && (flags&1u)) {
      ++otherReceiver[was-1];
      if(pixel[was-1]==SIZE_MAX) {
        pixel[was-1]=i;
        std::memcpy(receiver[was-1],identity,sizeof(receiver[0]));
      }
    }
  }
  device.unmapStagingTexture(&open);
  const uint32_t ids[]{first.stableMaterial,second.stableMaterial};
  for(unsigned i=0;i<2;++i)
    common->Printf("Compiled file door receiver: leaf=%u stable=%u closed=%llu open=%llu other_same_ray=%llu pixel=%u/%u receiver=%u/%u\n",
        i,ids[i],(unsigned long long)closedHits[i],(unsigned long long)openHits[i],
        (unsigned long long)otherReceiver[i],unsigned(pixel[i]%desc.width),unsigned(pixel[i]/desc.width),
        receiver[i][0],receiver[i][1]);
  if(CompiledSkinDoorProbe()) {
    if(!compiledClosedDoorPosition || !diagnosticPositionReadback)
      throw std::runtime_error("Skin door positions are unavailable");
    const auto reportPositions=[&](nvrhi::IStagingTexture& image,const char* stage) {
      size_t positionPitch=0;
      const auto* data=static_cast<const byte*>(device.mapStagingTexture(&image,nvrhi::TextureSlice(),
          nvrhi::CpuAccessMode::Read,&positionPitch));
      if(!data)throw std::runtime_error("Skin door position staging map failed");
      for(unsigned i=0;i<2;++i) {
        if(pixel[i]==SIZE_MAX)continue;
        float point[4];
        std::memcpy(point,data+(pixel[i]/desc.width)*positionPitch+(pixel[i]%desc.width)*16,sizeof(point));
        const auto row=i?rows.propProbeRows[0]:rows.doorCheckRow;
        const auto drawIndex=rows.moverDraws.at(row);
        const auto& prepared=*compiledWorld->map->preparedStatic;
        const auto& draw=prepared.draws.at(drawIndex);
        const auto& binding=compiledWorld->map->products.at(draw.parent)->surfaceMaterials.at(draw.surface);
        common->Printf("Compiled skin door position: leaf=%u stage=%s draw_instance=%u declaration=%s "
            "position=%.4f/%.4f/%.4f depth=%.4f\n",i,stage,
            prepared.instances.at(drawIndex).legacyCustomInstanceId,binding.material.declaration.c_str(),
            point[0],point[1],point[2],point[3]);
      }
      device.unmapStagingTexture(&image);
    };
    reportPositions(*compiledClosedDoorPosition,"closed");
    reportPositions(*diagnosticPositionReadback,"open");
  }
}

void ReportCompiledPropHits(nvrhi::IDevice &device,nvrhi::IStagingTexture &identity,
    const std::vector<byte> &flags,nvrhi::IStagingTexture* positions,
    nvrhi::IStagingTexture* stagedFlags=nullptr,nvrhi::IStagingTexture* albedo=nullptr,
    const CompiledMoverState* acceptedMovers=nullptr,unsigned witness=0,uint64_t serial=0,
    uint64_t camera=0) {
  const auto &prepared=*compiledWorld->map->preparedStatic;
  const auto* snapshot=witness?acceptedMovers:nullptr;
  struct Probe {
    uint32_t instance=UINT32_MAX, material=UINT32_MAX, stableMaterial=0, ordinal=0;
    idVec3 origin{0,0,0};
    idBounds bounds;
    uint64_t hits=0, finite=0, dominant=0;
    std::array<float,3> sample{};
    bool varying=false;
    idVec3 witnessPosition{0,0,0};
    uint32_t witnessX=0, witnessY=0, witnessTriangle=UINT32_MAX;
  };
  const bool posedPropProbe=false;
  std::array<Probe,9> probes;
  constexpr size_t probeStride=3;
  for(size_t i=0;i<compiledWorld->rows->propProbeRows.size();++i) {
    const auto row=compiledWorld->rows->propProbeRows[i];
    if(row==UINT32_MAX || !snapshot || !snapshot->rows[row].instance.handle.generation)continue;
    const auto drawIndex=compiledWorld->rows->moverDraws.at(row);
    const auto &draw=prepared.draws.at(drawIndex);
    const auto &geometry=prepared.members.at(draw.parent).certificate->GeometryData();
    const auto &transform=snapshot->rows[row].instance.transform;
    const float *axis[]={transform.row0,transform.row1,transform.row2};
    uint32_t firstTriangle=draw.firstTriangle;
    const size_t ordinalCount=compiledWorld->gunrackProbe?3:1;
    for(size_t ordinal=0;ordinal<ordinalCount;++ordinal) {
      const auto &surface=geometry.surfaces.at(ordinal);
      const auto &fact=prepared.facts.at(firstTriangle);
      auto &probe=probes[i*probeStride+ordinal];
      probe.instance=prepared.instances.at(drawIndex).legacyCustomInstanceId;
      probe.material=draw.material==gpu::Absent?fact.materialIndex:draw.material;
      probe.stableMaterial=draw.material==gpu::Absent?fact.stableMaterialId:draw.stableMaterial;
      probe.ordinal=uint32_t(ordinal);
      probe.origin.Set(axis[0][3],axis[1][3],axis[2][3]);
      probe.bounds.Clear();
      for(uint32_t v=0;v<surface.vertexCount;++v) {
        const auto &vertex=geometry.vertices.at(surface.firstVertex+v);
        idVec3 point;
        for(unsigned j=0;j<3;++j)
          point[j]=axis[j][0]*vertex.position[0]+axis[j][1]*vertex.position[1]+
              axis[j][2]*vertex.position[2]+axis[j][3];
        probe.bounds.AddPoint(point);
      }
      probe.bounds.ExpandSelf(.02f);
      firstTriangle+=surface.indexCount/3;
    }
  }
  struct Mapped {
    nvrhi::IDevice& device;
    nvrhi::IStagingTexture* texture;
    size_t pitch=0;
    const byte* data=nullptr;
    Mapped(nvrhi::IDevice& d,nvrhi::IStagingTexture* t) : device(d),texture(t) {
      if(texture) {
        data=static_cast<const byte*>(device.mapStagingTexture(texture,nvrhi::TextureSlice(),
                                                              nvrhi::CpuAccessMode::Read,&pitch));
        if(!data)throw std::runtime_error("Compiled prop staging map failed");
      }
    }
    ~Mapped() { if(data)device.unmapStagingTexture(texture); }
    const byte* Pixel(uint32_t x,uint32_t y) const { return data+size_t(y)*pitch+size_t(x)*16; }
  } ids(device,&identity), pos(device,positions), controls(device,stagedFlags), diffuse(device,albedo);
  if(!pos.data || (witness && (!diffuse.data || !snapshot)))
    throw std::runtime_error("Compiled prop receiver inputs unavailable");
  const auto desc=identity.getDesc();
  // The reduced receiver ABI exposes material identity and world position.
  // Count only unique matches within the disjoint stock prop bounds.
  for(uint32_t y=0;y<desc.height;++y)for(uint32_t x=0;x<desc.width;++x) {
    uint32_t control,key[2];
    idVec3 point;
    const auto* flag=controls.data?controls.Pixel(x,y):flags.data()+16*(size_t(y)*desc.width+x);
    std::memcpy(&control,flag+12,4);
    if(!(control&1u) || ((control>>16)&255u)!=1u)continue;
    std::memcpy(key,ids.Pixel(x,y),sizeof(key));
    std::memcpy(point.ToFloatPtr(),pos.Pixel(x,y),3*sizeof(float));
    if(!std::isfinite(point[0]) || !std::isfinite(point[1]) || !std::isfinite(point[2]))continue;
    Probe *match=nullptr;
    for(auto &probe:probes)
      if(probe.instance!=UINT32_MAX && key[0]==probe.stableMaterial && key[1]==probe.material &&
         probe.bounds.ContainsPoint(point)) {
        if(match) {match=nullptr;break;}
        match=&probe;
      }
    if(!match)continue;
    ++match->hits;
    if(posedPropProbe && match->witnessTriangle==UINT32_MAX) {
      const size_t index=size_t(match-probes.data())/probeStride;
      const auto row=compiledWorld->rows->propProbeRows[index];
      const auto &draw=prepared.draws.at(compiledWorld->rows->moverDraws.at(row));
      const auto &geo=prepared.members.at(draw.parent).certificate->GeometryData();
      const auto &transform=snapshot->rows[row].instance.transform;
      const auto vertex=[&](uint32_t index) {
        const auto &p=geo.vertices.at(index).position;
        const float *axes[]{transform.row0,transform.row1,transform.row2};
        idVec3 out;
        for(unsigned j=0;j<3;++j)out[j]=axes[j][0]*p[0]+axes[j][1]*p[1]+axes[j][2]*p[2]+axes[j][3];
        return out;
      };
      const auto &surface=geo.surfaces.at(match->ordinal);
      for(uint32_t i=0;i<surface.indexCount;i+=3) {
        const uint32_t offset=surface.firstIndex+i;
        const auto a=vertex(geo.indices.at(offset));
        const auto ab=vertex(geo.indices.at(offset+1))-a;
        const auto ac=vertex(geo.indices.at(offset+2))-a;
        const auto normal=ab.Cross(ac);
        const float lengthSquared=normal.LengthSqr();
        if(lengthSquared<=0 || idMath::Fabs(normal*(point-a))>.02f*idMath::Sqrt(lengthSquared))continue;
        const float u=((point-a).Cross(ac)*normal)/lengthSquared;
        const float v=(ab.Cross(point-a)*normal)/lengthSquared;
        if(u<.02f || v<.02f || u+v>.98f)continue;
        match->witnessPosition=point;
        match->witnessTriangle=i/3;
        match->witnessX=x;
        match->witnessY=y;
        break;
      }
    }
    if(witness && match==&probes[witness*probeStride]) {
      std::array<float,3> rgb;
      std::memcpy(rgb.data(),diffuse.Pixel(x,y),sizeof(rgb));
      if(std::all_of(rgb.begin(),rgb.end(),[](float f){return std::isfinite(f) && f>=0;})) {
        const bool expected=rgb[witness-1]>std::max(rgb[2],rgb[2-witness]);
        if(!match->finite)match->sample=rgb;
        else if(rgb!=match->sample)match->varying=true;
        if(expected && !match->dominant)match->sample=rgb;
        ++match->finite;
        match->dominant+=expected;
      }
    }
  }
  if(witness) {
    const auto& hit=probes[witness*probeStride];
    const auto row=compiledWorld->rows->propProbeRows.at(witness);
    if(hit.instance==UINT32_MAX || row==UINT32_MAX)
      throw std::runtime_error("Requested stock diamond box was not present in its recorded scene");
    const auto& draw=prepared.draws.at(compiledWorld->rows->moverDraws.at(row));
    const auto& source=*prepared.members.at(draw.parent).certificate;
    const auto& image=*prepared.textures.at(prepared.responses.at(size_t(hit.material)*28+8)).source;
    const bool omitted=source.surfaceMaterials.size()==2 && source.surfaceMaterials[1].diagnosticOmitted &&
        source.GeometryData().surfaces.at(1).indexCount==0;
    common->Printf("Compiled skin sample: probe=%u serial=%llu camera=%016llx instance=%u stable=%u material=%u "
        "image='%s' hits=%llu finite=%llu dominant=%llu varying=%u rgb=%.8g/%.8g/%.8g triangles=%u collision_omitted=%u\n",
        witness,(unsigned long long)serial,(unsigned long long)camera,hit.instance,hit.stableMaterial,
        hit.material,image.program.c_str(),(unsigned long long)hit.hits,(unsigned long long)hit.finite,
        (unsigned long long)hit.dominant,unsigned(hit.varying),hit.sample[0],hit.sample[1],hit.sample[2],
        draw.indexCount/3,unsigned(omitted));
    return;
  }
  for(size_t i=0;i<probes.size();++i) {
    const auto &probe=probes[i];
    if(probe.instance==UINT32_MAX)continue;
    if(posedPropProbe)
      common->Printf("Compiled %s prop hit: probe=%u instance=%u stable=%u material=%u hits=%llu "
          "triangle=%u pixel=%u/%u position=%.6f/%.6f/%.6f\n","prop",
          unsigned(i/probeStride),probe.instance,
          probe.stableMaterial,probe.material,(unsigned long long)probe.hits,probe.witnessTriangle,
          probe.witnessX,probe.witnessY,probe.witnessPosition.x,probe.witnessPosition.y,probe.witnessPosition.z);
    common->Printf("Compiled prop receiver: probe=%u instance=%u ordinal=%u material=%u origin=%.4f,%.4f,%.4f hits=%llu\n",
        unsigned(i/probeStride),probe.instance,probe.ordinal,probe.material,
        probe.origin.x,probe.origin.y,probe.origin.z,(unsigned long long)probe.hits);
  }
}

void ReportCompiledCutout(nvrhi::IDevice &device,nvrhi::IStagingTexture &identity,
    const std::vector<byte> &flags) {
  const auto &prepared=*compiledWorld->map->preparedStatic;
  const bool cage=compiledWorld->noShadowCutouts;
  const uint32_t area=cage?48u:52u;
  const auto &eye=cage?compiledCageView:compiledCutoutView;
  const unsigned planeAxis=cage?1u:2u, verticalAxis=cage?2u:1u;
  const double plane=cage?3920.0:-224.0;
  const auto &member=prepared.members.at(area);
  const auto &product=*member.certificate;
  const auto &geometry=product.GeometryData();
  std::array<uint32_t,2> grateRows{};
  const native_frontend::Geometry::SurfaceRange *shape=nullptr;
  size_t rows=0, triangle=member.firstTriangle;
  for(size_t ordinal=0;ordinal<product.surfaceMaterials.size();++ordinal) {
    const auto &surface=product.surfaceMaterials[ordinal];
    if(surface.diagnosticOmitted)continue;
    const auto &range=geometry.surfaces.at(ordinal);
    if(surface.material.declaration.Value()==(cage?"textures/object/gotcablecage":"textures/base_floor/sflooralpha_2sided")
       && rows<grateRows.size()) {
      grateRows[rows++]=prepared.facts.at(triangle).materialIndex;
      if(!shape)shape=&range;
    }
    triangle+=range.indexCount/3;
  }
  if(rows!=2 || !shape || !diagnosticPositionReadback)
    throw std::runtime_error("Compiled cutout witness geometry or readback unavailable");
  // The stock witness is planar. Prove the actual receiver ray crosses the
  // interior of one of its stored triangles, away from both triangle edges
  // and silhouette, before counting a more distant hit as a hole.
  const auto onGrate=[&](double x,double y) {
    for(uint32_t i=0;i<shape->indexCount;i+=3) {
      const auto &a=geometry.vertices.at(geometry.indices.at(shape->firstIndex+i)).position;
      const auto &b=geometry.vertices.at(geometry.indices.at(shape->firstIndex+i+1)).position;
      const auto &c=geometry.vertices.at(geometry.indices.at(shape->firstIndex+i+2)).position;
      if(a[planeAxis]!=plane || b[planeAxis]!=plane || c[planeAxis]!=plane)continue;
      const double ay=a[verticalAxis], by=b[verticalAxis], cy=c[verticalAxis];
      const double den=(by-cy)*(a[0]-c[0])+(c[0]-b[0])*(ay-cy);
      if(den==0)continue;
      const double u=((by-cy)*(x-c[0])+(c[0]-b[0])*(y-cy))/den;
      const double v=((cy-ay)*(x-c[0])+(a[0]-c[0])*(y-cy))/den;
      if(u>.02 && v>.02 && u+v<.98)return true;
    }
    return false;
  };
  size_t idPitch=0,posPitch=0;
  const auto slice=nvrhi::TextureSlice();
  const auto *ids=static_cast<const byte *>(device.mapStagingTexture(&identity,slice,nvrhi::CpuAccessMode::Read,&idPitch));
  if(!ids)throw std::runtime_error("Compiled cutout identity map failed");
  const auto *pos=static_cast<const byte *>(device.mapStagingTexture(diagnosticPositionReadback,slice,nvrhi::CpuAccessMode::Read,&posPitch));
  if(!pos) {
    device.unmapStagingTexture(&identity);
    throw std::runtime_error("Compiled cutout position map failed");
  }
  const auto desc=identity.getDesc();
  uint64_t bars=0,holes=0;
  uint32_t barX=0,barY=0,holeX=0,holeY=0,holeRow=UINT32_MAX;
  float barPoint[3]{},holePoint[3]{};
  uint32_t barKey[2]{};
  for(uint32_t y=0;y<desc.height;++y)for(uint32_t x=0;x<desc.width;++x) {
    uint32_t control,key[2];
    float point[3];
    std::memcpy(&control,flags.data()+16*(size_t(y)*desc.width+x)+12,4);
    if(!(control&1u) || ((control>>16)&255u)!=1u)continue;
    std::memcpy(key,ids+size_t(y)*idPitch+size_t(x)*16,sizeof(key));
    std::memcpy(point,pos+size_t(y)*posPitch+size_t(x)*16,sizeof(point));
    const double offset=point[planeAxis]-plane;
    if(!std::isfinite(offset) || offset>.1)continue;
    const double t=(plane-eye[planeAxis])/(point[planeAxis]-eye[planeAxis]);
    const double planeX=eye[0]+t*(point[0]-eye[0]);
    const double planeY=eye[verticalAxis]+t*(point[verticalAxis]-eye[verticalAxis]);
    if(!onGrate(planeX,planeY))continue;
    const bool grate=key[1]==grateRows[0] || key[1]==grateRows[1];
    if(grate && std::abs(offset)<.1) {
      if(!bars++) {
        barX=x;barY=y;
        std::copy_n(point,3,barPoint);
        std::copy_n(key,2,barKey);
      }
    } else if(!grate && offset<-.5) {
      if(!holes++) {
        holeX=x;holeY=y;holeRow=key[1];
        std::copy_n(point,3,holePoint);
      }
    }
  }
  device.unmapStagingTexture(diagnosticPositionReadback);
  device.unmapStagingTexture(&identity);
  diagnosticPositionReadback=nullptr;
  common->Printf("Compiled cutout primary: area=%u bars=%llu holes=%llu bar_xy=%u,%u hole_xy=%u,%u hole_z=%.7g hole_material=%u\n",
      area,(unsigned long long)bars,(unsigned long long)holes,barX,barY,holeX,holeY,holePoint[2],holeRow);
  if(cage)
    common->Printf("Compiled cutout cage: bar=%u/%u at %.7g,%.7g,%.7g hole=%u at %.7g,%.7g,%.7g\n",
        barKey[0],barKey[1],barPoint[0],barPoint[1],barPoint[2],holeRow,holePoint[0],holePoint[1],holePoint[2]);
}

void ReportCompiledPaint(nvrhi::IDevice *device,nvrhi::IStagingTexture *identity,
    uint32_t width,uint32_t height,const std::vector<byte> &flags,const std::vector<byte> &ldr) {
  // Runs after the single final GPU readback. These are owned map rows and the
  // actual resolved primary receiver. No native material or model is queried.
  const auto &p=*compiledWorld->map->preparedStatic;
  using Sample=std::array<uint32_t,3>;
  struct SurfaceHit {
    size_t area=0,ordinal=0;
    uint32_t material=0,hits=0;
    size_t first=0,other=SIZE_MAX;
    Sample firstColor{},otherColor{};
  };
  std::map<uint32_t,SurfaceHit> fixed;
  for(size_t area=0;area<compiledWorld->rows->first.size();++area) {
    const auto &member=p.members[area];
    const auto &product=*member.certificate;
    size_t triangle=member.firstTriangle;
    for(size_t ordinal=0;ordinal<product.surfaceMaterials.size();++ordinal) {
      const auto &surface=product.surfaceMaterials[ordinal];
      if(surface.diagnosticOmitted)continue;
      const auto &fact=p.facts.at(triangle);
      triangle+=product.GeometryData().surfaces.at(ordinal).indexCount/3;
      const uint32_t diffSlot = (size_t(fact.materialIndex) * 28 + 8 < p.responses.size())
          ? p.responses[size_t(fact.materialIndex) * 28 + 8] : gpu::Absent;
      const auto *img = (diffSlot < p.textures.size()) ? p.textures[diffSlot].source.get() : surface.image.get();
      if(img && img->program!="compiled-world neutral diagnostic")
        fixed.emplace(fact.stableMaterialId,SurfaceHit{area,ordinal,fact.materialIndex});
    }
  }
  struct Mapped {
    nvrhi::IDevice *device;
    nvrhi::IStagingTexture *texture;
    size_t pitch=0;
    const byte *data;
    Mapped(nvrhi::IDevice *d,nvrhi::IStagingTexture *t):device(d),texture(t),
        data(static_cast<const byte *>(device->mapStagingTexture(t,nvrhi::TextureSlice(),nvrhi::CpuAccessMode::Read,&pitch))) {}
    ~Mapped(){if(data)device->unmapStagingTexture(texture);}
    void Read(uint32_t x,uint32_t y,uint32_t *out,size_t words) const {
      std::memcpy(out,data+size_t(y)*pitch+size_t(x)*16,words*4);
    }
  } ids(device,identity),albedo(device,compiledAlbedoReadback);
  if(!ids.data || !albedo.data)throw std::runtime_error("Compiled world surface readback map failed");
  uint64_t fixedPixels=0;
  for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x) {
    const size_t pixel=size_t(y)*width+x;
    uint32_t control;
    std::memcpy(&control,flags.data()+16*pixel+12,4);
    if((control&1u)==0 || ((control>>16)&255u)!=1u)continue; // Pinned primary receiver has the separate identity plane.
    uint32_t key[2];
    ids.Read(x,y,key,2);
    auto found=fixed.find(key[0]);
    if(found==fixed.end() || found->second.material!=key[1])continue;
    auto &row=found->second;
    Sample rgb;
    albedo.Read(x,y,rgb.data(),rgb.size());
    if(!row.hits++) {row.first=pixel;row.firstColor=rgb;}
    else if(row.other==SIZE_MAX && row.firstColor!=rgb) {row.other=pixel;row.otherColor=rgb;}
    ++fixedPixels;
  }
  if(compiledEmissionReadback) {
    Mapped emission(device,compiledEmissionReadback);
    if(!emission.data)throw std::runtime_error("Compiled primary emitter readback map failed");
    // This is the primary material's separate emission plane, before direct
    // lights or indirect illumination. Match only the stock _area19 witness.
    uint64_t pixels=0,positive=0,invalid=0;
    uint32_t stable=0,material=0;
    std::array<float,3> low{INFINITY,INFINITY,INFINITY},high{};
    for(const auto &[id,row]:fixed) {
      const auto &member=p.members[row.area];
      const auto &product=*member.certificate;
      if(!row.hits || row.area!=19 ||
         product.surfaceMaterials[row.ordinal].material.declaration!="textures/base_wall/lfwall2glow")continue;
      stable=id;
      material=row.material;
      for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x) {
        uint32_t key[2],control;
        ids.Read(x,y,key,2);
        if(key[0]!=stable || key[1]!=material)continue;
        std::memcpy(&control,flags.data()+16*(size_t(y)*width+x)+12,4);
        if(!(control&1u) || ((control>>16)&255u)!=1u)continue;
        ++pixels;
        uint32_t words[3];
        emission.Read(x,y,words,3);
        float value[3];
        std::memcpy(value,words,sizeof(value));
        if(!std::isfinite(value[0]) || !std::isfinite(value[1]) || !std::isfinite(value[2])) {
          ++invalid;
          continue;
        }
        positive+=std::max({value[0],value[1],value[2]})>0;
        for(unsigned c=0;c<3;++c) {
          low[c]=std::min(low[c],value[c]);
          high[c]=std::max(high[c],value[c]);
        }
      }
    }
    common->Printf("Compiled emitter primary: serial=%llu area=19 stable=%u material=%u hits=%llu positive=%llu invalid=%llu varying=%u min=%.7g/%.7g/%.7g max=%.7g/%.7g/%.7g\n",
        (unsigned long long)LastGpuFrame().serial,stable,material,(unsigned long long)pixels,
        (unsigned long long)positive,(unsigned long long)invalid,bool(positive && low!=high),
        positive?low[0]:0.f,positive?low[1]:0.f,positive?low[2]:0.f,high[0],high[1],high[2]);
  }
  const SurfaceHit *best=nullptr;
  uint32_t stable=0;
  for(const auto &[id,row]:fixed) {
    if(row.other!=SIZE_MAX && (!best || row.hits>best->hits)) {
      best=&row;
      stable=id;
    }
  }
  common->Printf("Compiled world textured receiver: serial=%llu fixed_pixels=%llu varying_surface=%u\n",
      (unsigned long long)LastGpuFrame().serial,(unsigned long long)fixedPixels,best!=nullptr);
  if(!best)return;
  const auto &member=p.members[best->area];
  const auto &product=*member.certificate;
  const auto &surface=product.surfaceMaterials[best->ordinal];
  const auto &range=product.GeometryData().surfaces[best->ordinal];
  const auto response=size_t(best->material)*28;
  const auto diffuse=p.responses.at(response+8),normal=p.responses.at(response+10),specular=p.responses.at(response+11);
  const auto &texture=p.textures.at(diffuse);
  const auto &image=*texture.source;
  const auto &uv=p.compact.streams[gpu::Uv];
  const auto &first=product.GeometryData().vertices[range.firstVertex];
  const auto &last=product.GeometryData().vertices[range.firstVertex+range.vertexCount-1];
  uint32_t unchanged=0;
  for(uint32_t i=0;i<range.vertexCount;++i) {
    const auto vertex=range.firstVertex+i;
    const auto *packed=reinterpret_cast<const byte *>(p.raw.data())+uv.offset+size_t(member.firstVertex+vertex)*uv.stride;
    unchanged+=std::memcmp(product.GeometryData().vertices[vertex].uv,packed,sizeof(first.uv))==0;
  }
  common->Printf("Compiled world paint: area=_area%zu slot=%u ordinal=%zu declaration='%s' stage=%u stable=%u material=%u hits=%u uv_unchanged=%u/%u first_uv=(%.7g,%.7g) last_uv=(%.7g,%.7g)\n",
      best->area,member.instance.handle.slot,best->ordinal,surface.material.declaration.c_str(),
      surface.material.diffuseStage,stable,best->material,best->hits,unchanged,range.vertexCount,
      first.uv[0],first.uv[1],last.uv[0],last.uv[1]);
  common->Printf("Compiled world paint image: program='%s' binary='%s' revision=%llu/%llu size=%ux%u mips=%zu diffuse=%u normal=%u specular=%u same_owner=%u native_repeat=%u sampler=%u/%u/%u/%u anisotropy=%.3g\n",
      image.program.c_str(),image.binaryName.c_str(),(unsigned long long)image.revision.identity,
      (unsigned long long)image.revision.revision,image.width,image.height,image.mips.size(),
      diffuse,normal,specular,texture.source==surface.image,image.sampler.repeat,
      p.sampler.minLinear,p.sampler.magLinear,p.sampler.mipLinear,p.sampler.repeat,p.sampler.anisotropy);
  if (r_cleanCompiledAuthoredLights.GetBool()) {
    Mapped hdr(device,diagnosticHdrReadback);
    if (!hdr.data) throw std::runtime_error("Compiled painted receiver HDR map failed");
    uint64_t positive = 0, invalid = 0;
    for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x) {
      uint32_t key[2], words[3];
      ids.Read(x,y,key,2);
      if (key[0]!=stable || key[1]!=best->material) continue;
      const size_t pixel = size_t(y)*width+x;
      uint32_t control;
      std::memcpy(&control,flags.data()+16*pixel+12,4);
      if ((control&1u)==0 || ((control>>16)&255u)!=1u) continue;
      hdr.Read(x,y,words,3);
      float rgb[3];
      std::memcpy(rgb,words,sizeof(rgb));
      if (!std::isfinite(rgb[0]) || !std::isfinite(rgb[1]) || !std::isfinite(rgb[2])) ++invalid;
      else if (std::max({rgb[0],rgb[1],rgb[2]}) > 0) ++positive;
    }
    common->Printf("Compiled painted HDR: serial=%llu stable=%u material=%u hits=%u positive=%llu invalid=%llu\n",
        (unsigned long long)LastGpuFrame().serial,stable,best->material,best->hits,
        (unsigned long long)positive,(unsigned long long)invalid);
  }
  auto printPixel=[&](size_t pixel,const Sample &rgb) {
    float linear[3];
    std::memcpy(linear,rgb.data(),sizeof(linear));
    common->Printf("Compiled world paint pixel: x=%u y=%u receiver_rgb=(%.7g,%.7g,%.7g) ldr_rgb=(%u,%u,%u)\n",
        uint32_t(pixel%width),uint32_t(pixel/width),linear[0],linear[1],linear[2],
        unsigned(ldr[4*pixel]),unsigned(ldr[4*pixel+1]),unsigned(ldr[4*pixel+2]));
  };
  printPixel(best->first,best->firstColor);
  printPixel(best->other,best->otherColor);
}

static std::shared_ptr<const native_frontend::Image> MakeCompiledNeutralImage(float anisotropy) {
  using Image = native_frontend::Image;
  auto gray = std::make_shared<Image>();
  gray->width = gray->height = 4;
  gray->revision = {NewNativeSourceIdentity(), 1};
  gray->program = "compiled-world neutral diagnostic";
  gray->packedFormat = Image::PackedFormat::BC3;
  gray->encoding = Image::Encoding::YCoCg;
  gray->sampler.anisotropy = anisotropy;
  gray->packed = {160,160,0,0,0,0,0,0,0,132,0,132,0,0,0,0}; // BC3 Y=160, neutral chroma.
  gray->mips.push_back({4,4,0,16,16});
  return gray;
}

// Evaluate only an authored, view-independent camera cube at activation.
bool CompiledSky(const idMaterial &material, NativeSkyStage &out, const idImage *&cube, UnifiedShadingCache &cache) {
  if(!material.IsDrawn() || material.Coverage()!=MC_OPAQUE || material.IsPortalSky() ||
     material.HasSubview() || material.HasGui() || material.Deform()!=DFRM_NONE ||
     material.GetNumStages()!=1 || !material.ConstantRegisters())return false;
  const auto &stage=*material.GetStage(0);
  const auto &texture=stage.texture;
  const bool wobble=texture.texgen==TG_WOBBLESKY_CUBE;
  const auto blend=stage.drawStateBits&(GLS_SRCBLEND_BITS|GLS_DSTBLEND_BITS);
  if(stage.lighting!=SL_AMBIENT || (!wobble && texture.texgen!=TG_SKYBOX_CUBE) || texture.hasMatrix ||
     !texture.image || texture.image->GetCubeFiles()!=CF_CAMERA || texture.cinematic ||
     texture.dynamic!=DI_STATIC || texture.dynamicFrameCount || stage.newStage || stage.stencilStage ||
     stage.hasAlphaTest || stage.ignoreAlphaTest || stage.vertexColor!=SVC_IGNORE ||
     (blend!=(GLS_SRCBLEND_ONE|GLS_DSTBLEND_ONE) && blend!=(GLS_SRCBLEND_ONE|GLS_DSTBLEND_ZERO)))
    return false;
  const auto *registers=material.ConstantRegisters();
  const auto count=material.GetNumRegisters();
  const auto valid=[&](int index){return index>=0 && index<count && std::isfinite(registers[index]);};
  if(!valid(stage.conditionRegister) || registers[stage.conditionRegister]!=1.f)return false;
  for(unsigned channel=0;channel<4;++channel) {
    const int index=stage.color.registers[channel];
    if(!valid(index) || registers[index]<0.f)return false;
    out.color[channel]=registers[index];
  }
  if(wobble) {
    const int *p=material.GetTexGenRegisters();
    if(!p || !valid(p[0]) || !valid(p[1]) || !valid(p[2]))return false;
    const auto slot=cache.RegisterAnimation(material);
    if(slot==gpu::Absent)return false;
    out.wobbleRow=slot+1;
  }
  for(unsigned axis=0;axis<3;++axis)out.rows[axis*5]=out.localRows[axis*5]=1.f;
  out.enabled=true;
  cube=texture.image;
  return true;
}

struct CompiledWorldPackInputs {
  StaticPrepareLimits limits;
  std::vector<uint32_t> sourceMembers, moverVariants;
  std::vector<CompiledPropBinding> variantBindings;
  SkySettings skyLimits;
  uint32_t skyApertures=0;
  uint32_t reservedRigidSlots=0;
  uint32_t reservedSkinSlots=0;
  UnifiedRigidArenaLimits rigidLimits{};
  UnifiedSkinnedArenaLimits skinnedLimits{};
  UnifiedShadingAppend *preEncodedShading=nullptr;
  native_frontend::Image::Sampler preEncodedSampler{};
};

static AdmissionError PackCompiledWorld(OwnedNativeRoot *root,CompiledWorldPublication *plan,
        const CompiledWorldPackInputs &input,std::vector<uint32_t> &moverDraws) {
  const uint64_t limit=config.assets.admission.ownedPayloadLimitBytes;
  const uint32_t width=plan->width,height=plan->height,skyApertures=input.skyApertures;
  const auto &visibleSkyLimits=input.skyLimits;
  moverDraws.clear();
  if(auto status=PrepareCompiledStaticWorld(*root,input.limits,input.sourceMembers,moverDraws,
      root->preparedStatic,true,input.variantBindings,input.moverVariants,
      input.reservedRigidSlots,input.reservedSkinSlots,
      input.preEncodedShading,input.preEncodedShading ? &input.preEncodedSampler : nullptr))return status;
  const auto prepared=root->preparedStatic->ownedPayloadBytes;
  if(prepared>limit-root->ownedPayloadBytes)
    return Error(AdmissionCode::CapacityExceeded,"Compiled world and prepared payload exceed CPU capacity");
  root->ownedPayloadBytes+=prepared;
  if(root->emission.Enabled()) {
    uint64_t surfaces=0;
    for(const auto &product:root->products)
      for(const auto &surface:product->opaqueSurfaces)
        surfaces+=bool(surface.emission) || (surface.emissionEnabled && surface.emissionRevision.Valid());
    const auto reserve=uint64_t(root->emission.triangles)*2048+surfaces*512+4096;
    if(reserve>limit-root->ownedPayloadBytes)
      return Error(AdmissionCode::CapacityExceeded,"Fixed emitter preparation exceeds CPU capacity");
    root->ownedPayloadBytes+=reserve;
    if(auto status=PrepareNativeEmission(*root,*root->preparedStatic,reserve,root->preparedEmission))return status;
    size_t layeredTriangles = 0;
    for (const auto &triangle : root->preparedEmission->triangles)
      layeredTriangles += triangle.replay[32] != gpu::Absent;
    common->Printf("Compiled layered areas: surfaces=%llu triangles=%llu\n",
        (unsigned long long)plan->layeredAreaEmitters.size(), (unsigned long long)layeredTriangles);
    if(!PackCombinedEmissionLights(root->preparedEmission.get(),root->preparedEmission.get(),{},plan->emission))
      return Error(AdmissionCode::InvalidIdentity,"Fixed emitter packing failed");
    common->Printf("Compiled emission sealed: surfaces=%llu triangles=%u cdf=%u lookup=%u\n",
        (unsigned long long)surfaces,plan->emission.emissiveCount,plan->emission.cdfCount,
        plan->emission.lookupCapacity);
  }
  if(skyApertures) {
    const auto reserve=uint64_t(root->preparedStatic->geometryCounts.responseCount)*128+
        uint64_t(skyApertures)*512+4096;
    if(reserve>limit-root->ownedPayloadBytes)
      return Error(AdmissionCode::CapacityExceeded,"Compiled primary sky exceeds CPU capacity");
    root->ownedPayloadBytes+=reserve;
    root->sky=visibleSkyLimits;
    auto status=PrepareNativeSky(*root,*root->preparedStatic,reserve,plan->visibleSky);
    root->sky={};
    if(status)return status;
    plan->visibleSkyGpuBytes=config.assets.sky->LiveBytes();
  }
  if(auto status=BuildCompiledWorldGpuPlan(*root,width,height,limit,
      plan->unifiedRigid ? &input.rigidLimits : nullptr,
      plan->unifiedSkinned ? &input.skinnedLimits : nullptr, plan))return status;
  return {};
}

AdmissionError BeginCompiledWorld(idRenderWorldLocal &world,const renderView_s &view) {
  if(registeredWorld==&world && compiledWorld)return {};
  if(registeredWorld)WorldUnloading();
  const auto &areas=world.CleanCompiledAreas();
  if(!areas.Num() || areas.Num()!=world.NumAreas() ||
     uint64_t(areas.Num())>config.staticLimits.members || epoch==UINT64_MAX)
    return Error(AdmissionCode::InvalidRoot,"Exact compiled map membership is unavailable");
  const auto width=uint32_t(renderSystem->GetWidth()),height=uint32_t(renderSystem->GetHeight());
  const auto limit=config.assets.admission.ownedPayloadLimitBytes;
  auto plan=std::make_shared<CompiledWorldPublication>();
  plan->cutouts=true;
  plan->noShadowCutouts=true;
  plan->frontCutouts=true;
  const bool enproProbe=r_cleanStaticEnpro.GetBool() && world.mapName.Find("game/enpro")!=-1;
  plan->cutoutWitness=enproProbe;
  plan->unifiedRigid=true;
  plan->unifiedSkinned=true;
  plan->mergedRigid=true;
  UnifiedRigidArenaLimits rigidLimits{};
  UnifiedSkinnedArenaLimits skinnedLimits = configuredSkinnedLimits;
  if(config.staticLimits.skin.bytes)
    skinnedLimits.maxGpuBytes=std::max(skinnedLimits.maxGpuBytes,config.staticLimits.skin.bytes);
  const auto memberCount=uint64_t(areas.Num());
  if(memberCount>config.staticLimits.members)
    return Error(AdmissionCode::CapacityExceeded,"Compiled world exceeds membership capacity");
  auto root=MakeOwnedNativeRoot(memberCount,memberCount,1);
  auto rows=std::make_shared<FixedMapSceneRows>();
  rows->first.reserve(areas.Num());
  rows->continuous.reserve(areas.Num());
  rows->meshes.reserve(memberCount);
  root->filteredStaticDiagnostic=true;
  if(r_cleanCompiledEmission.GetBool())root->emission=config.assets.admission.emission;
  root->snapshot.stamp={epoch+1,config.config,config.history,1,1};
  root->ownedPayloadBytes=sizeof(*root)+sizeof(*plan)+sizeof(*rows)+4096+
      memberCount*(sizeof(InstanceSnapshot)+sizeof(void*)*2+sizeof(PublishedInstance)*2+sizeof(PreparedMesh));
  if(root->ownedPayloadBytes>limit)
    return Error(AdmissionCode::CapacityExceeded,"Compiled world membership exceeds CPU capacity");
  const auto seed=NativeDeclEpoch121::Ready();
  if(!seed)return Error(AdmissionCode::StaleCurrentRoot,"Declaration write in progress at compiled world activation");

  const float anisotropy = float(std::max(1, cvarSystem->GetCVarInteger("r_maxAnisotropicFiltering")));
  auto neutralImage = MakeCompiledNeutralImage(anisotropy);
  auto shadingCache = std::make_unique<UnifiedShadingCache>();
  shadingCache->InitializeEmpty(
      neutralImage,
      2048u,
      uint32_t(std::min<uint64_t>(config.staticLimits.materials, 65535u)),
      config.staticLimits.imagePixels,
      config.assets.admission.ownedPayloadLimitBytes,
      anisotropy);
  UnifiedShadingAppend staticShading{};

  uint64_t fixed=0,neutral=0,omitted=0,empty=0,noDrawAreas=0,ordinals=0,cutouts=0,witnessOrdinals=0;
  uint64_t noShadowCutouts=0,frontCutouts=0,emissiveTrianglesPlanned=0,emissiveLightCapped=0;
  const bool visibleSky=CompiledVisibleSkyEnabled();
  SkySettings visibleSkyLimits;
  visibleSkyLimits.sources=std::max<uint32_t>(16u,config.assets.admission.sky.sources);
  visibleSkyLimits.versions=std::max<uint32_t>(32u,config.assets.admission.sky.versions);
  visibleSkyLimits.gpuBytes=std::min<uint64_t>(gpuBytes,std::max<uint64_t>(config.assets.admission.sky.gpuBytes,256ull<<20));
  visibleSkyLimits.brightness=1.f;
  visibleSkyLimits.material=true;
  std::map<const idImage *,std::shared_ptr<const NativeSkyImage>> visibleCubes;
  uint32_t skyApertures=0,skyRefused=0;
  auto &classifier = GlobalMaterialSurfaceClassifier();

  for(const auto &area:areas) {
    const auto *def=world.ReadCleanEntityDef(area.slot);
    if(!area.model || !def || def->ReadCleanParms().hModel!=area.model)
      return Error(AdmissionCode::StaleCurrentRoot,"Compiled area membership changed before activation");
    const int count=NativeSurfaceCount(area.model);
    if(count<0 || uint64_t(count)>config.staticLimits.surfaces-ordinals)
      return Error(AdmissionCode::CapacityExceeded,"Compiled area ordinals exceed capacity");
    ordinals+=count;
    const auto charge=owned_output::Sum({sizeof(native_frontend::Products)+256,
        uint64_t(count)*(sizeof(native_frontend::SurfaceMaterial)+sizeof(native_frontend::OpaqueSurface)+512)});
    if(charge>limit-root->ownedPayloadBytes)
      return Error(AdmissionCode::CapacityExceeded,"Compiled area binding rows exceed capacity");
    root->ownedPayloadBytes+=charge;
    auto product=std::make_shared<native_frontend::Products>();
    product->nativeStaticArea=true;
    product->instance.handle={epoch+1,uint32_t(area.slot),1};
    product->instance.source={NewNativeSourceIdentity(),1,1};
    product->instance.transform={{1,0,0,0},{0,1,0,0},{0,0,1,0}};
    product->surfaceMaterials.resize(count);
    product->opaqueSurfaces.reserve(count);
    std::vector<GlassPane> glassPanes;
    SpectrumMeshes spectrumMeshes;
    for(int ordinal=0;ordinal<count;++ordinal) {
      const auto surfView = NativeSurface(area.model, ordinal);
      const auto *material = surfView.Shader();
      const auto report=[&](const char *outcome,const char *reason) {
        native_coverage::Emit("area_ordinal",[&](auto &row) {
          using native_coverage::Text;
          Text(row,"area",area.model->Name());
          row.Key("definition_slot"); row.Uint(area.slot);
          row.Key("ordinal"); row.Int(ordinal);
          Text(row,"material",material ? material->GetName() : nullptr);
          Text(row,"source_material_role",native_coverage::MaterialRole(material));
          Text(row,"outcome",outcome);
          Text(row,"reason",reason);
        });
      };
      if(!material) {
        report("refused","missing_material");
        return Error(AdmissionCode::MissingMaterial,"Compiled area has no authored surface declaration");
      }
      auto &surface=product->surfaceMaterials[ordinal];
      surface.ordinal=uint32_t(ordinal);
      if (HasTransientCardDeform(*material) && world.CleanAreaDirectoryOwned() && def->CleanOwnedAreaInputs())
        plan->areaCards.push_back({area.slot,ordinal,def,area.model,material,material->CleanMutationVersion()});
      auto cls = classifier.Classify(material);
      if (material->Deform()==DFRM_TURB || (material->Deform()==DFRM_NONE &&
        material->GetNumStages()==3 && material->GetStage(0)->texture.hasMatrix))
        shadingCache->ResolveFlow(*material,cls);
      const bool mirror = material->IsMirrorSubView() && world.CleanAreaDirectoryOwned() &&
          def->CleanOwnedAreaInputs() && AppendOpaqueMirror(glassPanes, root->snapshot.stamp.world,
              product->instance.source, uint32_t(ordinal), surfView.Geometry(), *material,
              *shadingCache, staticShading, cls);

      if(visibleSky && cls.surfaceClass==SurfaceClass::Sky) {
        NativeSkyStage stage;
        const idImage *cube=nullptr;
        if(CompiledSky(*material,stage,cube,*shadingCache)) {
          auto found=visibleCubes.find(cube);
          if(found==visibleCubes.end() && visibleCubes.size()<visibleSkyLimits.sources) {
            if(!config.assets.sky)config.assets.sky=std::make_shared<NativeSkyPool>();
            std::vector<std::shared_ptr<const NativeSkyImage>> loaded;
            const auto status=config.assets.sky->Snapshot(deviceManager->GetDevice(),{cube},visibleSkyLimits,
                root->snapshot.stamp,loaded);
            if(status && !skyRefused)
              common->Printf("Compiled sky cube declined: %s\n",status.reason);
            found=visibleCubes.emplace(cube,status?nullptr:loaded.at(0)).first;
          }
          if(found!=visibleCubes.end() && found->second) {
            const uint32_t skyMat = shadingCache->EncodeSkyMaterial(staticShading);
            if(skyMat != gpu::Absent) {
              stage.image=found->second;
              surface.sky=std::make_shared<const NativeSkyStage>(std::move(stage));
              surface.material.sky=true;
              surface.material.declaration=material->GetName();
              surface.preResolvedMaterial=skyMat;
              native_frontend::OpaqueSurface selected;
              selected.ordinal=surface.ordinal;
              product->opaqueSurfaces.push_back(std::move(selected));
              ++skyApertures;
              report("admitted","visible_sky");
              continue;
            }
          }
        }
        ++skyRefused;
      }

      if (world.CleanAreaDirectoryOwned() && def->CleanOwnedAreaInputs())
        if (auto spectrum = CaptureSpectrumMesh(*material, surfView.Geometry()))
          spectrumMeshes.push_back(std::move(spectrum));
      if ((!cls.IsDrawableSolid() || cls.surfaceClass == SurfaceClass::Cutout) &&
          world.CleanAreaDirectoryOwned() && def->CleanOwnedAreaInputs()) {
        const auto pane = FindOrdinaryGlassStages(*material);
        if (AppendGlassPane(glassPanes, uint32_t(ordinal), surfView.Geometry(), pane,
                            *shadingCache, staticShading)) {
          surface.diagnosticOmitted = true;
          ++omitted;
          report("admitted", pane.coverage.image ? "ordinary_glass_clip" : "ordinary_glass");
          continue;
        }
      }
      if(!cls.IsDrawableSolid()) {
        surface.diagnosticOmitted=true;
        ++omitted;
        report("omitted",
            cls.surfaceClass==SurfaceClass::NonDrawn ? "non_drawn" :
            cls.surfaceClass==SurfaceClass::DeferredEffect ? "deferred_effect" :
            cls.surfaceClass==SurfaceClass::Sky ? (visibleSky ? "sky_binding_or_policy" : "visible_sky_disabled") :
            "non_drawable");
        continue;
      }

      const bool isCutout = (cls.surfaceClass == SurfaceClass::Cutout);
      const uint32_t surfaceTris = surfView.Geometry() ? uint32_t(std::max(0, surfView.Geometry().NumIndexes()) / 3) : 0u;
      LayeredEmissionRecipe layers;
      gpu::RigidConditionalEmission layerRow;
      const auto &parms = def->ReadCleanParms();
      auto uvRecipe = FindAnimatedUvCutout(*material, cls);
      const bool animatedUv = uvRecipe.Valid() && def->CleanOwnedAreaInputs() &&
          parms.timeGroup >= 0 && parms.timeGroup < 2;
      if (uvRecipe.Valid() && !animatedUv) {
        surface.diagnosticOmitted = true;
        ++omitted;
        report("omitted", "animated_uv_owner");
        continue;
      }
      if (root->emission.Enabled() && def->CleanOwnedAreaInputs() &&
          parms.timeGroup >= 0 && parms.timeGroup < 2)
        layers = FindLayeredEmission(*material, cls);
      const bool layered = shadingCache->ResolveLayeredEmission(layers, staticShading, layerRow);
      const bool artworkCompatible = cls.additiveArtwork && !cls.hasPrimaryUv && !animatedUv;
      const bool layeredArtwork = artworkCompatible && layered && cls.additiveArtworkStages == layers.stages.size();
      // The legacy single-stage area evaluator has no owner or sound inputs
      // and uses clock zero. Certify only expressions for which that is enough.
      const bool singleArtwork = artworkCompatible && !layered && cls.additiveArtworkStages == 1 &&
          cls.emissiveDynamic && cls.emissiveStage >= 0 && parms.timeGroup == 0 &&
          !parms.referenceShader && !material->CleanReadsLocalParms() &&
          !material->UsesSoundExpressions();
      if (layeredArtwork || singleArtwork) cls.artworkPower = gpu::ArtworkBoundPower;
      const int clock = layered ? view.time[parms.timeGroup] : 0;
      if (layered) {
        cls.emissive = layers.images[0];
        cls.emissiveEnabled = cls.emissiveLightCandidate = true;
        cls.emissiveDynamic = false;
        cls.emissiveStage = layers.stages[0];
        cls.emissiveColor = EvaluateLayeredEmission(*material, layers, layerRow,
            parms.shaderParms, view.shaderParms, float(clock) * .001f).TotalRgb();
      }
      const bool emissionActive = root->emission.Enabled() && cls.emissiveEnabled && cls.emissive != nullptr;
      bool allowLightCandidate = false;
      if (emissionActive && cls.emissiveLightCandidate) {
        if (emissiveTrianglesPlanned + surfaceTris <= root->emission.triangles) {
          allowLightCandidate = true;
        } else {
          ++emissiveLightCapped;
        }
      }

      ResidentTextureInfo emissiveInfo{};
      bool usedNeutralFallback = false;
      const uint32_t matIdx = shadingCache->ResolveAndEncodeSurface(
          cls, staticShading,
          root->emission.Enabled(),
          /*uniqueIfEmissive=*/true,
          allowLightCandidate,
          &emissiveInfo,
          &usedNeutralFallback, false, false, layered, animatedUv);

      if(matIdx == gpu::Absent) {
        if (mirror) glassPanes.pop_back();
        surface.diagnosticOmitted=true;
        ++omitted;
        report("omitted", isCutout ? "cutout_unresolvable" : "material_capacity");
        continue;
      }

      native_frontend::OpaqueSurface ordinary;
      ordinary.ordinal = surface.ordinal;
      ordinary.frontCutout = isCutout && cls.frontCutout;
      ordinary.noEmitterShadow = isCutout && !cls.castsShadow;
      ordinary.cutoutShadow = isCutout && cls.structuralCutout && !animatedUv;
      ordinary.alphaCutoff = isCutout ? cls.alphaCutoff : 0.0f;
      if (animatedUv) {
        gpu::AreaAnimatedUv uv;
        uv.head.material = uv.tail.material = matIdx;
        const int time = view.time[parms.timeGroup];
        EvaluateAnimatedUv(*material, uvRecipe, uv, parms.shaderParms, view.shaderParms, float(time) * .001f);
        plan->animatedAreaUvs.push_back({area.slot, def, area.model, material, material->CleanMutationVersion(),
                                         uvRecipe, uv, def->CleanAreaInputRevision(), time});
      }
      if(!animatedUv && cls.hasPrimaryUv) {
        ordinary.hasPrimaryUv = true;
        ordinary.primaryUvMatrix = cls.primaryUvMatrix;
      }
      if(!animatedUv && cls.hasNormalUv) {
        ordinary.hasNormalUv = true;
        ordinary.normalUvMatrix = cls.normalUvMatrix;
      }
      ordinary.specularUsesSecondaryUv = !animatedUv && isCutout && cls.specularUsesSecondaryUv;
      ordinary.animatedUv = animatedUv;
      ordinary.flowDomain = cls.flowDomain;
      ordinary.flowSlot = cls.flowSlot;
      if(emissiveInfo.valid && root->emission.Enabled()) {
        ordinary.emissionRevision = emissiveInfo.revision;
        ordinary.emissionWidth = emissiveInfo.width;
        ordinary.emissionHeight = emissiveInfo.height;
        ordinary.emissionColor = cls.emissiveColor;
        ordinary.emissionStage = cls.emissiveStage >= 0 ? uint32_t(cls.emissiveStage) : 0u;
        ordinary.emissionEnabled = true;
        ordinary.emissionRepeat = emissiveInfo.repeat && cls.emissive && cls.emissive->GetDeclaredRepeat()==TR_REPEAT;
        ordinary.emissionLightCandidate = allowLightCandidate;
        if(allowLightCandidate) emissiveTrianglesPlanned += surfaceTris;
        if (layered) {
          layerRow.materialIndex = matIdx;
          ordinary.singleStageRow = layers.stages.size()==1;
          ordinary.emissionStageRow = rigidLimits.maxSlots * gpu::RigidConditionalBindingsPerSlot + matIdx;
          auto value = EvaluateLayeredEmission(*material, layers, layerRow, parms.shaderParms,
                                               view.shaderParms, float(clock) * .001f,
                                               nullptr, -1, gpu::Absent, layeredArtwork);
          plan->layeredAreaEmitters.push_back({area.slot, def, area.model, material,
              material->CleanMutationVersion(), std::move(layers), layerRow, value,
              def->CleanAreaInputRevision(), clock, layeredArtwork});
        }
        if(cls.emissiveDynamic && cls.emissiveStage >= 0) {
          auto artworkIndex = gpu::Absent;
          if (singleArtwork) {
            artworkIndex = uint32_t(plan->initialAreaArtworkRows.size());
            gpu::RigidConditionalEmission row;
            row.materialIndex = matIdx;
            plan->initialAreaArtworkRows.push_back(row);
          }
          plan->dynamicAreaEmitters.push_back({matIdx, material, cls.emissiveStage, cls.emissiveColor,
                                             artworkIndex, material->CleanMutationVersion()});
        }
      }

      surface.preResolvedMaterial = matIdx;
      surface.material.stages = uint32_t(std::max(1, material->GetNumStages()));
      surface.material.diffuseStage = cls.diffuseStage >= 0 ? uint32_t(cls.diffuseStage) : 0u;
      surface.material.declaration = material->GetName();

      if(usedNeutralFallback) {
        ++neutral;
        report("neutral", "unified_neutral_fallback");
      } else {
        ++fixed;
        if(isCutout) {
          ++cutouts;
          if(ordinary.noEmitterShadow) ++noShadowCutouts;
          if(ordinary.frontCutout) ++frontCutouts;
          const size_t probeArea = 48u;
          const char *probeMaterial = "textures/object/gotcablecage";
          if(root->products.size() == probeArea && !idStr::Icmp(material->GetName(), probeMaterial)) {
            ++witnessOrdinals;
          }
          report("admitted", animatedUv ? "unified_cutout_animated_uv" : ordinary.specularUsesSecondaryUv ? "unified_cutout_stage_uv" :
              ordinary.frontCutout ? "unified_front_cutout" : "unified_cutout");
        } else {
          report("admitted", mirror ? "opaque_mirror" : cls.flowSlot != gpu::Absent ? "opaque_flow" : layered ? "unified_layered_emissive" :
              ordinary.emissionEnabled ? "unified_emissive" : "unified_opaque");
        }
      }
      product->opaqueSurfaces.push_back(std::move(ordinary));
    }
    if (!spectrumMeshes.empty())
      plan->spectrumAreas.emplace(uint32_t(area.slot), SpectrumArea{def, area.model, std::move(spectrumMeshes)});
    if (!glassPanes.empty() && world.CleanAreaDirectoryOwned() && def->CleanOwnedAreaInputs()) {
      plan->glass.emplace(uint32_t(area.slot), GlassOwner{1, product->instance.transform,
          std::make_shared<const std::vector<GlassPane>>(std::move(glassPanes)), def, area.model});
    }
    if(product->opaqueSurfaces.empty()) {
      if(!count)++empty;
      else ++noDrawAreas;
      product->surfaceMaterials.clear();
      product->completedEmptyStaticArea=product->instance.completedEmptyStaticArea=true;
    } else {
      auto status=FreezeCompiledAreaGeometry(area.model,root->snapshot.stamp,*product,
                                             root->ownedPayloadBytes,limit);
      if(status)return status;
      ++rows->drawables;
      rows->meshes.push_back({product->instance.source,product});
    }
    root->snapshot.instances.push_back(product->instance);
    rows->first.push_back({product->instance,product->instance.transform,false});
    rows->continuous.push_back({product->instance,product->instance.transform,!product->completedEmptyStaticArea});
    root->products.push_back(std::move(product));
  }
  for (uint32_t i = 0; i < plan->animatedAreaUvs.size(); ++i)
    plan->animatedAreaUvs[i].value.head.tail = shadingCache->TotalMaterials() + i;
  if (!plan->animatedAreaUvs.empty())
    common->Printf("Compiled animated UV: surfaces=%u\n", unsigned(plan->animatedAreaUvs.size()));
  common->Printf("Compiled cutouts: admitted=%llu no_shadow=%llu front=%llu\n",
      (unsigned long long)cutouts,(unsigned long long)noShadowCutouts,(unsigned long long)frontCutouts);
  if(emissiveLightCapped)
    common->Printf("Compiled emission NEE cap: visual_emissive_kept_non_nee=%llu planned_tris=%llu/%u\n",
        (unsigned long long)emissiveLightCapped,(unsigned long long)emissiveTrianglesPlanned,root->emission.triangles);
  const uint64_t areaModelCount=root->products.size();
  auto prepareLimits=config.staticLimits;
  if(!rows->drawables || NativeDeclEpoch121::Ready()!=seed)
    return Error(AdmissionCode::StaleCurrentRoot,"Compiled world has no drawable areas or declarations changed during activation");
  if (r_cleanCompiledAuthoredLights.GetBool()) {
    const uint64_t capacity = config.assets.admission.maxNativeLights;
    if (!capacity || capacity > UINT32_MAX || world.cleanCompiledLightOwners.size() > capacity)
      return Error(AdmissionCode::CapacityExceeded,"Compiled light owners exceed the configured capacity");
    plan->lightCapacity = uint32_t(capacity);
    if(root->emission.Enabled()) {
      if(!root->emission.Valid() ||
         uint64_t(root->emission.triangles)+capacity>root->emission.combinedLights)
        return Error(AdmissionCode::CapacityExceeded,"Fixed emitter and point-light capacities exceed the combined light extent");
      plan->lightCapacity=root->emission.combinedLights;
    }
    for (int area=0; area<world.NumAreas(); ++area) {
      const int count = world.NumPortalsInArea(area);
      if (count < 0 || uint64_t(count) > config.portal.adjacencyCapacity-plan->lightPortalAdjacency)
        return Error(AdmissionCode::CapacityExceeded,"Compiled light portal extent exceeds capacity");
      plan->lightPortalAdjacency += uint64_t(count);
    }
    const uint64_t frameBody = sizeof(CompiledLightFrame)+capacity*sizeof(NativeSphereLight)+128;
    const uint64_t held = uint64_t(rootSlots)+gpuSceneVersions+5;
    const uint64_t ownerScratch = capacity*(sizeof(NativeGameLightOwner)+128);
    const uint64_t scratchLimit = config.assets.captureScratchBytes;
    if (ownerScratch > scratchLimit || config.portal.scratchBytes > scratchLimit-ownerScratch ||
        config.assets.admission.maxRegisters > (scratchLimit-ownerScratch-config.portal.scratchBytes)/sizeof(float) ||
        frameBody > (limit-root->ownedPayloadBytes)/held)
      return Error(AdmissionCode::CapacityExceeded,"Compiled point-light frame or scratch exceeds CPU scope");
    root->ownedPayloadBytes += held*frameBody;
  } else {
    NativeSphereLight light;
    light.identity={epoch+1,0,1};
    light.revision=1;
    light.radiance={512.f,512.f,512.f};
    light.emitterRadius=8.f;
    light.influenceRadius=2048.f;
    for(unsigned i=0;i<3;++i)light.origin[i]=view.vieworg[i];
    root->lights.push_back(light);
  }
  plan->width=width;
  plan->height=height;
  CompiledWorldPackInputs pack;
  pack.limits=prepareLimits;
  pack.skyApertures=skyApertures;
  pack.skyLimits=visibleSkyLimits;
  pack.reservedRigidSlots=rigidLimits.maxSlots;
  pack.reservedSkinSlots=skinnedLimits.maxSlots;
  pack.rigidLimits=rigidLimits;
  pack.skinnedLimits=skinnedLimits;
  pack.preEncodedShading=&staticShading;
  pack.preEncodedSampler={true,true,true,true,anisotropy};
  PrepareAreaDecalReceivers(world,*root,*plan);
  PrepareCompiledDecals(world,*root,*plan,*shadingCache,staticShading,rigidLimits.maxSlots);
  if(auto status=PackCompiledWorld(root.get(),plan.get(),pack,rows->moverDraws))
    return status;
  if(visibleSky)
    common->Printf("Compiled visible sky sealed: apertures=%u refused=%u cubes=%u peak_cube_bytes=%llu\n",
        skyApertures,skyRefused,plan->visibleSky?unsigned(plan->visibleSky->cubes.size()):0u,
        (unsigned long long)plan->visibleSkyGpuBytes);
  plan->width=width;
  plan->height=height;
  const auto &p=*root->preparedStatic;
  const bool hasSuffix=areaModelCount<p.members.size();
  const size_t areaIndices=hasSuffix?p.members[areaModelCount].firstIndex:p.indices.size();
  const size_t areaFacts=hasSuffix?p.members[areaModelCount].firstTriangle:p.facts.size();
  uint64_t hash=CompiledHash(1469598103934665603ull,p.indices.data(),areaIndices*sizeof(p.indices[0]));
  plan->primitiveMapping=CompiledHash(hash,p.facts.data(),areaFacts*sizeof(p.facts[0]));

  unifiedShading = std::move(shadingCache);

  unifiedRigid = std::make_unique<UnifiedRigidRuntime>();
  unifiedRigid->worldEpoch = epoch + 1;
  unifiedRigid->cache.Initialize(
      epoch + 1,
      uint32_t(p.geometries.size()),
      uint32_t(p.facts.size()),
      rigidLimits);
  unifiedRigid->table.Initialize(epoch + 1, rigidLimits.maxSlots);
  unifiedRigid->table.PrimeFromWorld(world);

  unifiedSkinned = std::make_unique<UnifiedSkinnedRuntime>();
  unifiedSkinned->worldEpoch = epoch + 1;
  unifiedSkinned->cache.Initialize(epoch + 1, skinnedLimits);
  unifiedSkinned->table.Initialize(
      epoch + 1,
      skinnedLimits.maxSlots,
      skinnedLimits.maxOutputVertices,
      std::max<uint32_t>(gpuSceneVersions, 2u));
  unifiedSkinned->table.PrimeFromWorld(world);

  common->Printf("Unified dynamic scenes initialized: static_mats=%u static_imgs=%u rigid_slots=%u geom_base=%u fact_base=%u rigid_dirty=%llu "
      "skin_slots=%u skin_draw_base=%u skin_geom_base=%u skin_live_candidates=%u\n",
      unifiedShading->TotalMaterials(), unifiedShading->TotalImages(),
      rigidLimits.maxSlots, uint32_t(p.geometries.size()), uint32_t(p.facts.size()),
      (unsigned long long)unifiedRigid->table.DirtyObservations(),
      skinnedLimits.maxSlots, p.unifiedSkinDrawBase, p.unifiedSkinGeomBase,
      unifiedSkinned->table.LiveCandidateCount());

  native_coverage::Emit("sealed",[&](auto &record) {
    record.Key("owned_payload_bytes"); record.Uint64(root->ownedPayloadBytes);
    record.Key("areas"); record.Int(areas.Num());
    record.Key("empty_areas"); record.Uint64(empty);
    record.Key("fully_omitted_areas"); record.Uint64(noDrawAreas);
    record.Key("rigid_rows_including_reserved_transients"); record.Uint64(rigidLimits.maxSlots);
    record.Key("unified_skin_slots"); record.Uint(p.unifiedSkinSlots);
  });
  plan->rows=std::move(rows);
  plan->map=std::move(root);
  for (size_t i=0;i<plan->decalOwners.size();++i) {
    const auto &entry=plan->decalOwners[i];
    if (entry.masterSlot<0) {
      decalOwnerSlots[entry.slot].push_back(i);
    } else if (const auto bound=plan->boundDecalReceivers.find(entry.masterSlot);
               bound!=plan->boundDecalReceivers.end()) {
      boundDecalSources[entry.masterSlot].push_back(i);
      if (entry.fixedArea) decalOwnerSlots[entry.slot].push_back(i);
      else boundDecalEntities[entry.entity].insert(entry.masterSlot);
      boundDecalEntities[bound->second.entity].insert(entry.masterSlot);
      boundDecalDirty.insert(entry.masterSlot);
    }
  }
  compiledWorld=std::move(plan);
  registeredWorld=&world;
  config.epoch=++epoch;
  common->Printf("Compiled world sealed: world=%llu areas=%d empty=%llu omitted_areas=%llu ordinals=%llu fixed=%llu neutral=%llu omitted=%llu mapping=%016llx\n",
      (unsigned long long)epoch,areas.Num(),(unsigned long long)empty,(unsigned long long)noDrawAreas,
      (unsigned long long)ordinals,(unsigned long long)fixed,(unsigned long long)neutral,
      (unsigned long long)omitted,(unsigned long long)compiledWorld->primitiveMapping);
  return {};
}
