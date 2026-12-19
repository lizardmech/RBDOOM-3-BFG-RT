// SPDX-License-Identifier: GPL-3.0-or-later
namespace {

void PrepareAreaDecalReceivers(idRenderWorldLocal &world, const OwnedNativeRoot &root, CompiledWorldPublication &plan) {
  uint32_t first=0;
  for (const auto &product : root.products) {
    if (!product->nativeStaticArea) break;
    auto &receiver=plan.areaDecalReceivers[int(product->instance.handle.slot)];
    const auto *def=world.ReadCleanEntityDef(int(product->instance.handle.slot));
    receiver.model=def ? def->ReadCleanParms().hModel : nullptr;
    for (const auto &surface : product->GeometryData().surfaces) {
      if (product->surfaceMaterials[surface.ordinal].diagnosticOmitted) continue;
      const auto count=surface.indexCount/3;
      receiver.ranges.push_back({surface.ordinal,first,count});
      if (def && receiver.model && world.CleanAreaDirectoryOwned() && def->CleanOwnedAreaInputs()) {
        const auto source = NativeSurface(receiver.model, int(surface.ordinal));
        WorldScreenSurface screen;
        if (source.Shader() && CertifyStandaloneVideo(*source.Shader(), source.Geometry(), first, count, screen))
          plan.areaVideoScreens.push_back({int(product->instance.handle.slot),def,receiver.model,screen});
      }
      first+=count;
    }
  }
}

using ProjectedDecalKey=std::pair<uint32_t,uint32_t>;
struct ProjectedFootprint {
  gpu::Uint4 u, v, uv, color;
  idBounds bounds;
  // CPU only. Indices into the current, revision-checked native batch.
  uint16_t entry=0, firstIndex=0;
};
// Keep ordinary RGB-only stages in one row. Source alpha and
// independent UV transforms share two optional rows in the same stage stream.
enum class ProjectedBlend : uint32_t {
  Filter, InverseRgb, Add, InverseAlpha, AlphaOver, AlphaAdd, IrisFilter, IrisAdd
};
enum ProjectedStageFlags : uint32_t {
  ProjectedVertexColor = 1u << 3, ProjectedInverseVertex = 1u << 4,
  ProjectedYCoCg = 1u << 5, ProjectedRepeat = 1u << 6,
  ProjectedBlackBorder = 1u << 7, ProjectedStageHasParameters = 1u << 8,
  ProjectedImageShift = 9
};

struct ProjectedStages {
  std::vector<gpu::Uint4> rows;
  uint32_t count = 0;
  bool additive = false;
  bool wetOnly = false;
};

struct ProjectedDecalBatch {
  ProjectedStages stages;
  std::vector<ProjectedFootprint> footprints;
  std::shared_ptr<const ProjectedStages> film;
  // A pool contributes at most one borrowed batch per key. The front end
  // copies its rows into the frame publication before another pool update.
  const std::vector<ProjectedFootprint> *borrowed=nullptr;
  const std::vector<ProjectedFootprint> &Footprints() const {
    return borrowed ? *borrowed : footprints;
  }
};

ProjectedStages ReadProjectedDecalStages(const idMaterial &material, const renderEntity_t &owner,
    const renderView_t &view, UnifiedShadingCache &shading, UnifiedShadingAppend &append,
    const LiquidPoolRecipe *wet=nullptr,const shaderStage_t *dryPrefix=nullptr) {
  if (material.GetState()!=DS_PARSED || !material.CleanMutationComplete() ||
      material.GetNumRegisters()>MAX_EXPRESSION_REGISTERS ||
      material.GetSort()<SS_DECAL || material.GetSort()>=SS_FAR ||
      (!wet && !material.TestMaterialFlag(MF_POLYGONOFFSET) &&
          !(dryPrefix && material.GetSort()==SS_DECAL && !(material.GetContentFlags() & CONTENTS_SOLID))) ||
      material.SurfaceCastsShadow() ||
      material.HasSubview() || material.HasGui() || material.GetEntityGui() ||
      material.Deform()!=DFRM_NONE || material.Spectrum()!=0) return {};

  float inputs[MAX_ENTITY_SHADER_PARMS];
  std::copy_n(owner.shaderParms,MAX_ENTITY_SHADER_PARMS,inputs);
  const int time=owner.timeGroup>=0 && owner.timeGroup<2 ? view.time[owner.timeGroup] : view.time[0];
  if (!material.ConstantRegisters() && owner.referenceShader &&
      !EvaluateReferenceShaderRgb(*owner.referenceShader,inputs,view.shaderParms,time*0.001f,owner.referenceSound))
    return {};

  float evaluated[MAX_EXPRESSION_REGISTERS];
  const auto *regs=material.ConstantRegisters();
  if (!regs) {
    material.EvaluateRegisters(evaluated,inputs,view.shaderParms,time*0.001f,owner.referenceSound);
    regs=evaluated;
  }
  uint32_t wetMask=0;
  if (wet) {
    for (const auto *stage : {wet->pigment,wet->mask,wet->reflection}) {
      const float value=regs[stage->conditionRegister];
      if (!std::isfinite(value) || value==0.f) return {};
    }
    const auto mask=ResolveLiquidPoolMask(*wet->mask->texture.image,shading,append);
    if (!mask.valid) return {};
    wetMask=gpu::EncodeDecalWetMask(mask.bindlessIndex,mask.repeat);
  }
  ProjectedStages stages;
  stages.wetOnly=wetMask!=0u;
  for (int i=0;i<material.GetNumStages();++i) {
    const auto &stage=*material.GetStage(i);
    if (wet && &stage!=wet->pigment) continue;
    if (dryPrefix && &stage!=dryPrefix) continue;
    if (!std::isfinite(regs[stage.conditionRegister])) return {};
    if (regs[stage.conditionRegister]==0) continue;

    const auto blend=stage.drawStateBits & (GLS_SRCBLEND_BITS|GLS_DSTBLEND_BITS);
    ProjectedBlend operation;
    switch (blend) {
      case GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE:
        continue;
      case GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO:
        operation=ProjectedBlend::Filter;
        break;
      case GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE_MINUS_SRC_COLOR:
        operation=ProjectedBlend::InverseRgb;
        break;
      case GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE:
        operation=ProjectedBlend::Add;
        break;
      case GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA:
        operation=ProjectedBlend::InverseAlpha;
        break;
      case GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA:
        operation=ProjectedBlend::AlphaOver;
        break;
      case GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE:
        operation=ProjectedBlend::AlphaAdd;
        break;
      default:
        return {};
    }

    constexpr uint64_t unsupported=GLS_COLORMASK|GLS_BLENDOP_BITS|GLS_OVERRIDE|
        GLS_POLYMODE_LINE|GLS_STENCIL_FUNC_BITS|GLS_STENCIL_OP_BITS;
    if (stage.lighting!=SL_AMBIENT || !stage.texture.image ||
        stage.texture.dynamic!=DI_STATIC || stage.texture.cinematic || stage.texture.videoMap ||
        stage.texture.texgen!=TG_EXPLICIT || stage.hasAlphaTest || stage.newStage || stage.stencilStage ||
        stage.privatePolygonOffset || (stage.drawStateBits & unsupported))
      return {};

    const bool needsAlpha=operation>=ProjectedBlend::InverseAlpha;
    const bool hasParameters=needsAlpha || stage.texture.hasMatrix || wetMask;
    const auto repeat=stage.texture.image->GetDeclaredRepeat();
    if (repeat!=TR_REPEAT && repeat!=TR_CLAMP && repeat!=TR_CLAMP_TO_ZERO) return {};
    using I=native_frontend::Image;
    auto image=shading.ResolveImage(stage.texture.image,I::Usage::Diffuse,I::Encoding::Rgba,append,true);
    if (!image.valid && !needsAlpha)
      image=shading.ResolveImage(stage.texture.image,I::Usage::Diffuse,I::Encoding::YCoCg,append,true);
    if (!image.valid) image=shading.ResolveImage(stage.texture.image,I::Usage::Emission,I::Encoding::Rgba,append,true);
    if (!image.valid) return {};

    float color[4]={0.f,0.f,0.f,1.f};
    for (int channel=0;channel<(needsAlpha || wetMask ? 4 : 3);++channel) {
      const float value=regs[stage.color.registers[channel]];
      if (!std::isfinite(value)) return {};
      color[channel]=std::clamp(value,0.f,1.f);
    }
    const uint32_t flags=uint32_t(operation) |
        (stage.vertexColor!=SVC_IGNORE ? uint32_t(ProjectedVertexColor) : 0u) |
        (stage.vertexColor==SVC_INVERSE_MODULATE ? uint32_t(ProjectedInverseVertex) : 0u) |
        (image.encoding==I::Encoding::YCoCg ? uint32_t(ProjectedYCoCg) : 0u) |
        (repeat==TR_REPEAT ? uint32_t(ProjectedRepeat) : 0u) |
        (repeat==TR_CLAMP_TO_ZERO ? uint32_t(ProjectedBlackBorder) : 0u) |
        (hasParameters ? uint32_t(ProjectedStageHasParameters) : 0u);
    stages.rows.push_back({(image.bindlessIndex<<ProjectedImageShift)|flags,
        DecalFloat(color[0]),DecalFloat(color[1]),DecalFloat(color[2])});
    if ((operation==ProjectedBlend::Add || operation==ProjectedBlend::AlphaAdd) &&
        (color[0]>0 || color[1]>0 || color[2]>0) && (!needsAlpha || color[3]>0))
      stages.additive=true;
    if (hasParameters) {
      float matrix[2][3]={{1,0,0},{0,1,0}};
      if (stage.texture.hasMatrix) {
        for (int row=0;row<2;++row) {
          for (int column=0;column<3;++column) {
            const float value=regs[stage.texture.matrix[row][column]];
            if (!std::isfinite(value)) return {};
            matrix[row][column]=value;
          }
          // Same translation reduction as RB_GetShaderTextureMatrix.
          if (std::abs(matrix[row][2])>40.f)
            matrix[row][2]-=std::trunc(matrix[row][2]);
        }
      }
      stages.rows.push_back({DecalFloat(matrix[0][0]),DecalFloat(matrix[0][1]),
          DecalFloat(matrix[0][2]),DecalFloat(color[3])});
      stages.rows.push_back({DecalFloat(matrix[1][0]),DecalFloat(matrix[1][1]),
          DecalFloat(matrix[1][2]),wetMask});
    }
    ++stages.count;
  }
  return stages;
}

float ProjectedDecalFade(const decalInfo_t &info,int elapsed) {
  return elapsed<=info.stayTime ? 0.f :
      std::clamp(float(elapsed-info.stayTime)/float(std::max(info.fadeTime,1)),0.f,1.f);
}

uint32_t ProjectedDecalVertexColor(const decalInfo_t &info,float progress,float depth) {
  uint32_t packed=0;
  for (unsigned c=0;c<4;++c) {
    const float value=std::clamp((info.start[c]+progress*(info.end[c]-info.start[c]))*depth,0.f,1.f);
    packed|=uint32_t(std::nearbyint(value*255.f))<<(c*8);
  }
  return packed;
}

uint32_t PackProjectedDecalUv(const idDrawVert &vertex) {
  const auto uv=vertex.GetTexCoord();
  return F32toF16(uv.x)|(uint32_t(F32toF16(uv.y))<<16);
}


// A native ring appends immutable triangles to the last mark and increments
// its sequence when replacing a slot, including after ReUse(). Padding indices
// and rejected triangles can leave holes, so populate only visited offsets.
struct ProjectedMarkCache {
  static_assert(MAX_DECAL_INDEXES/3<=32);
  uint64_t sequence=0;
  uint32_t ready=0;
  bool transformed=false;
  idVec3 origin;
  idMat3 axis;
  ProjectedFootprint triangles[MAX_DECAL_INDEXES/3];

  void Match(uint64_t current,const renderEntity_t *owner) {
    if (ready && sequence==current && transformed==(owner!=nullptr) &&
        (!owner || (!memcmp(&origin,&owner->origin,sizeof(origin)) &&
                    !memcmp(&axis,&owner->axis,sizeof(axis))))) return;
    sequence=current;
    ready=0;
    transformed=owner!=nullptr;
    if (owner) {
      origin=owner->origin;
      axis=owner->axis;
    }
  }
};

// Front-end scratch only. Receiver identity, span admission, material stages,
// wet eligibility and layer order are still resolved from the current frame.
using MarkCacheRing=std::array<std::unique_ptr<ProjectedMarkCache>,MAX_DECALS>;
std::array<MarkCacheRing,idRenderWorldLocal::MAX_DECAL_SURFACES> projectedMarks;

constexpr size_t MaxAnimatedDecalOwners = 64;
constexpr size_t MaxAnimatedDecalFootprints = 256;

using ProjectedCharts=std::map<ProjectedDecalKey,std::vector<ProjectedDecalBatch>>;
using ProjectedFootprints=std::map<ProjectedDecalKey,std::vector<ProjectedFootprint>>;

// Geometry only. Revision covers ring reuse, sub-triangle appends and
// retirement. Static ranges are immutable within a compiled world. Rigid
// publication can change both the instance and its receiver model.
struct ProjectedGroupKey {
  const idRenderModelDecal *ring;
  uint64_t revision;
  int slot;
  const idRenderEntityLocal *definition;
  const idRenderModel *model;
  uint64_t generation;
  uint32_t instance,modelId;
  const gpu::DecalReceiverRange *ranges;
  const idMaterial *material;
  uint64_t materialRevision;
  idVec3 origin;
  idMat3 axis;

  bool Matches(const ProjectedGroupKey &other) const {
    return ring==other.ring && revision==other.revision && slot==other.slot &&
        definition==other.definition && model==other.model && generation==other.generation &&
        instance==other.instance && modelId==other.modelId && ranges==other.ranges &&
        material==other.material && materialRevision==other.materialRevision &&
        (!instance || (!memcmp(&origin,&other.origin,sizeof(origin)) &&
                       !memcmp(&axis,&other.axis,sizeof(axis))));
  }
};

struct ProjectedGroupCache {
  ProjectedGroupKey key;
  int lastTime,oldest;
  ProjectedFootprints groups;
};
constexpr size_t MaxGroupedFootprintsPerPool=1024;
std::array<std::unique_ptr<ProjectedGroupCache>,idRenderWorldLocal::MAX_DECAL_SURFACES> projectedGroups;

struct PendingWetDecal {
  const idMaterial *material;
  const renderEntity_t *owner;
  LiquidPoolRecipe recipe;
  const ProjectedFootprints *cachedFootprints;
};

struct AnimatedDecalSurface {
  const idMaterial *material;
  uint64_t revision;
  uint32_t ordinal;
  bool wetOnly;
  std::map<ProjectedDecalKey,std::vector<ProjectedFootprint>> footprints;
};
struct AnimatedDecalOwner {
  const idRenderEntityLocal *definition;
  const idRenderModel *model;
  ID_TIME_T timestamp;
  int entity, spawn;
  idVec3 origin;
  idMat3 axis;
  std::vector<AnimatedDecalSurface> surfaces;
};

std::map<int,AnimatedDecalOwner> animatedDecalOwners;

void ObserveAnimatedDecalOwner(int slot,const idRenderEntityLocal *def,bool liquidPools) {
  if (!def) {
    animatedDecalOwners.erase(slot);
    animatedDecalDirty.erase(slot);
    return;
  }
  if (animatedDecalOwners.count(slot) || animatedDecalDirty.count(slot)) {
    animatedDecalDirty.insert(slot);
    return;
  }
  const auto &owner=def->ReadCleanParms();
  if (!CardOwnerAvailable(owner) || owner.hModel->IsStaticWorldModel() ||
      owner.entityNum<0 || owner.entityNum>=MAX_GENTITIES || !gameLocal.entities[owner.entityNum]) return;
  for (int ordinal=0;ordinal<NativeSurfaceCount(owner.hModel);++ordinal) {
    const auto *material=NativeSurface(owner.hModel,ordinal).Shader();
    if (material && (IsAnimatedCardFilter(*material) ||
        (liquidPools && ReadLiquidPoolRecipe(*material)))) {
      animatedDecalDirty.insert(slot);
      return;
    }
  }
}

uint32_t PackAnimatedDecalColor(const idDrawVert &a,const idDrawVert &b,
    const idDrawVert &c,const Point &p) {
  uint32_t packed=0;
  for (unsigned channel=0;channel<4;++channel) {
    const double value=(1.0-p[0]-p[1])*a.color[channel]+p[0]*b.color[channel]+p[1]*c.color[channel];
    packed|=uint32_t(std::clamp(std::lround(value),0l,255l))<<(8*channel);
  }
  return packed;
}

bool BuildAnimatedDecalFootprints(idRenderWorldLocal &world,const CompiledWorldPublication &plan,
    const renderEntity_t &owner,int ordinal,AnimatedDecalSurface &surface,bool useVertexAlpha) {
  const auto mesh=NativeSurface(owner.hModel,ordinal).Geometry();
  if (!mesh || !mesh.Vertices() || !mesh.Indices() || mesh.NumIndexes()%3 ||
      mesh.NumIndexes()/3>int(MaxAnimatedDecalFootprints)) return false;
  size_t count=0;
  for (int tri=0;tri<mesh.NumIndexes();tri+=3) {
    const idDrawVert *verts[3];
    CardTriangle card{};
    for (int corner=0;corner<3;++corner) {
      const int index=mesh.Indices()[tri+corner];
      if (index<0 || index>=mesh.NumVerts()) return false;
      verts[corner]=&mesh.Vertices()[index];
      card.world[corner]=CardPoint(CardWorldPoint(verts[corner]->xyz,&owner));
      card.uv[corner]=verts[corner]->GetTexCoord();
      if (!std::isfinite(card.uv[corner].x) || !std::isfinite(card.uv[corner].y) ||
          !std::all_of(card.world[corner].begin(),card.world[corner].end(),
              [](double v) { return std::isfinite(v); })) return false;
    }
    Chart chart;
    std::vector<CardBacking> backing;
    if (!Chart::FromTriangle(card.world,chart) ||
        !FindCardBacking(card,chart,world,*plan.map,plan.decalAreaBases,
            plan.decalReceiverMaterials,false,nullptr,backing,surface.wetOnly)) continue;
    for (const auto &entry : backing) {
      // The projected footprint has no exclusion polygons. A radiance-adding
      // cold layer would also make reordering this filter observable.
      if (!entry.exclusions.empty() || plan.decalRadiancePrimitives.count(entry.primitive))
        return false;
      for (size_t i=1;i+1<entry.footprint.size();++i) {
        const Point *corners[]={&entry.footprint[0],&entry.footprint[i],&entry.footprint[i+1]};
        Triangle points;
        uint32_t uv[3],color[3];
        for (int corner=0;corner<3;++corner) {
          const auto &p=*corners[corner];
          const double w=1.0-p[0]-p[1];
          for (unsigned axis=0;axis<3;++axis)
            points[corner][axis]=w*card.world[0][axis]+p[0]*card.world[1][axis]+p[1]*card.world[2][axis];
          const auto st=card.uv[0]*float(w)+card.uv[1]*float(p[0])+card.uv[2]*float(p[1]);
          uv[corner]=F32toF16(st.x)|(uint32_t(F32toF16(st.y))<<16);
          color[corner]=PackAnimatedDecalColor(*verts[0],*verts[1],*verts[2],p);
          if (!useVertexAlpha) color[corner]|=0xff000000u;
        }
        Chart clipped;
        if (!Chart::FromTriangle(points,clipped)) continue;
        if (++count>MaxAnimatedDecalFootprints) return false;
        surface.footprints[{0,entry.primitive}].push_back({
            DecalAffineRow(clipped.u,clipped.origin),DecalAffineRow(clipped.v,clipped.origin),
            {uv[0],uv[1],uv[2],CardEdgeOwnership(points)},{color[0],color[1],color[2],0},{}});
      }
    }
  }
  return !surface.footprints.empty();
}

void UpdateAnimatedDecalFootprints(idRenderWorldLocal &world,const CompiledWorldPublication &plan) {
  for (const int slot : animatedDecalDirty) {
    const auto *def=world.ReadCleanEntityDef(slot);
    auto old=animatedDecalOwners.find(slot);
    const auto *owner=def ? &def->ReadCleanParms() : nullptr;
    const auto *entity=owner ? CardGameOwner(world,slot,*owner) : nullptr;
    if (owner && entity && !entity->IsHidden() && !entity->GetBindMaster() && CardOwnerAvailable(*owner)) {
      const int spawn=gameLocal.spawnIds[owner->entityNum];
      if (old!=animatedDecalOwners.end() && old->second.definition==def &&
          old->second.entity==owner->entityNum && old->second.spawn==spawn &&
          old->second.model==owner->hModel && old->second.timestamp==owner->hModel->Timestamp() &&
          old->second.origin==owner->origin && old->second.axis==owner->axis &&
          std::all_of(old->second.surfaces.begin(),old->second.surfaces.end(),[&](const auto &surface) {
            return surface.material==NativeSurface(owner->hModel,surface.ordinal).Shader() &&
                surface.material->CleanMutationVersion()==surface.revision;
          })) continue;
      if (old!=animatedDecalOwners.end()) animatedDecalOwners.erase(old);
      const auto ownersWith=[&](bool wet) {
        return std::count_if(animatedDecalOwners.begin(),animatedDecalOwners.end(),[&](const auto &entry) {
          return std::any_of(entry.second.surfaces.begin(),entry.second.surfaces.end(),
              [&](const auto &surface){return surface.wetOnly==wet;});
        });
      };
      const bool ordinaryRoom=(plan.liquidPools ? size_t(ownersWith(false)) : animatedDecalOwners.size())
          <MaxAnimatedDecalOwners;
      const bool wetRoom=plan.liquidPools && size_t(ownersWith(true))<MaxAnimatedDecalOwners;
      if (!ordinaryRoom && !wetRoom) continue;
      AnimatedDecalOwner value{def,owner->hModel,owner->hModel->Timestamp(),
          owner->entityNum,spawn,owner->origin,owner->axis,{}};
      for (int ordinal=0;ordinal<NativeSurfaceCount(owner->hModel);++ordinal) {
        const auto *material=NativeSurface(owner->hModel,ordinal).Shader();
        if (!material) continue;
        const bool ordinary=IsAnimatedCardFilter(*material);
        const auto recipe=!ordinary && wetRoom ? ReadLiquidPoolRecipe(*material) : LiquidPoolRecipe{};
        if (ordinary ? !ordinaryRoom : !recipe) continue;
        if (!ordinary) {
          // A valid sealed chart already carries this occurrence. If the
          // render def or transform changes, fall back to the dirty late path.
          const auto sealed=decalOwnerSlots.find(slot);
          if (sealed!=decalOwnerSlots.end() && std::any_of(sealed->second.begin(),sealed->second.end(),
              [&](size_t i) {
                const auto &entry=plan.decalOwners[i];
                return entry.ordinal==uint32_t(ordinal) && entry.identity==def &&
                    entry.material==material && entry.revision==material->CleanMutationVersion() &&
                    entry.model==owner->hModel && entry.origin==owner->origin && entry.axis==owner->axis;
              })) continue;
        }
        AnimatedDecalSurface surface{material,material->CleanMutationVersion(),uint32_t(ordinal),!ordinary,{}};
        const bool useVertexAlpha=ordinary || recipe.pigment->vertexColor!=SVC_IGNORE;
        if (BuildAnimatedDecalFootprints(world,plan,*owner,ordinal,surface,useVertexAlpha))
          value.surfaces.push_back(std::move(surface));
      }
      if (!value.surfaces.empty()) animatedDecalOwners.emplace(slot,std::move(value));
    } else if (old!=animatedDecalOwners.end()) {
      animatedDecalOwners.erase(old);
    }
  }
  animatedDecalDirty.clear();
}

void AppendAnimatedDecals(idRenderWorldLocal &world,const renderView_t &view,
    const CompiledWorldPublication &plan,UnifiedShadingCache &shading,UnifiedShadingAppend &append,
    ProjectedCharts &charts,std::vector<PendingWetDecal> &pendingWet) {
  for (const auto &[slot,owner] : animatedDecalOwners)
    if (std::any_of(owner.surfaces.begin(),owner.surfaces.end(),[](const auto &surface) {
          return surface.material->CleanMutationVersion()!=surface.revision;
        })) animatedDecalDirty.insert(slot);
  if (!animatedDecalDirty.empty()) UpdateAnimatedDecalFootprints(world,plan);
  if (animatedDecalOwners.empty()) return;

  size_t rows=1+charts.size();
  for (const auto &[key,batches] : charts)
    for (const auto &batch : batches) rows+=1+batch.stages.rows.size()+4*batch.Footprints().size();
  std::map<ProjectedDecalKey,std::vector<ProjectedDecalBatch>> lateCharts;
  size_t chartCount=charts.size();
  for (const auto &[slot,owner] : animatedDecalOwners) {
    const auto *def=world.ReadCleanEntityDef(slot);
    if (def!=owner.definition || gameLocal.spawnIds[owner.entity]!=owner.spawn) continue;
    for (const auto &surface : owner.surfaces) {
      if (surface.wetOnly) {
        const auto recipe=ReadLiquidPoolRecipe(*surface.material);
        if (recipe) pendingWet.push_back({surface.material,&def->ReadCleanParms(),recipe,&surface.footprints});
        continue;
      }
      auto stages=ReadProjectedDecalStages(*surface.material,def->ReadCleanParms(),view,shading,append);
      if (!stages.count) continue;
      size_t extraRows=0,extraCharts=0;
      for (const auto &[key,items] : surface.footprints) {
        extraRows+=1+stages.rows.size()+4*items.size();
        if (!charts.count(key) && !lateCharts.count(key)) ++extraCharts;
      }
      if (rows+extraRows+extraCharts>gpu::CompiledProjectedDecalRows ||
          chartCount+extraCharts>gpu::CompiledProjectedDecalCharts) continue;
      rows+=extraRows+extraCharts;
      chartCount+=extraCharts;
      // The admitted native operations are component-wise multipliers.
      // Keep their stage order and place them before projected material batches.
      for (const auto &[key,items] : surface.footprints)
        lateCharts[key].push_back({stages,items});
    }
  }
  for (auto &[key,batches] : lateCharts) {
    auto &projected=charts[key];
    projected.insert(projected.begin(),std::make_move_iterator(batches.begin()),std::make_move_iterator(batches.end()));
  }
}

// Preserve the ordinary rows and spill directory if optional marks overflow.
// The wet batches are appended only after all ordinary producers are admitted.
void AppendWetProjectedDecals(ProjectedCharts &charts,std::vector<PendingWetDecal> &pending,
    size_t permanentSpillCount,const renderView_t &view,UnifiedShadingCache &shading,
    UnifiedShadingAppend &append) {
  size_t rows=1+charts.size()+5*permanentSpillCount;
  const auto batchRows=[](const ProjectedDecalBatch &batch) {
    return 1+batch.stages.rows.size()+4*batch.Footprints().size();
  };
  for (const auto &[key,batches] : charts) {
    bool spill=false;
    for (const auto &batch : batches) {
      rows+=batchRows(batch);
      spill|=batch.stages.additive;
    }
    if (spill) rows+=5;
  }
  // Upgrade in place. A masked film, unsupported backing, or exhausted
  // optional budget must never erase or double the ordinary impact pigment.
  for (auto &[key,batches] : charts) for (auto &batch : batches) {
    if (!batch.film) continue;
    const auto upgraded=rows-batch.stages.rows.size()+batch.film->rows.size();
    if (upgraded>gpu::CompiledProjectedDecalRows) continue;
    batch.stages=*batch.film;
    rows=upgraded;
  }
  for (auto &mark : pending) {
    size_t extraCharts=0, extraRows=0;
    const auto &footprintMap=*mark.cachedFootprints;
    for (const auto &[key,footprints] : footprintMap) {
      extraCharts+=charts.count(key)==0;
      // One batch, one pigment stage with two parameter rows, and its clipped footprints.
      extraRows+=4+4*footprints.size();
    }
    if (rows+extraRows+extraCharts>gpu::CompiledProjectedDecalRows ||
        charts.size()+extraCharts>gpu::CompiledProjectedDecalCharts) continue;
    auto stages=ReadProjectedDecalStages(*mark.material,*mark.owner,view,shading,append,&mark.recipe);
    if (!stages.count) continue;
    rows+=extraRows+extraCharts;
    for (const auto &[key,footprints] : footprintMap) charts[key].push_back({stages,footprints});
  }
}

#include "CompiledSkinnedOverlays.inl"

std::shared_ptr<const std::vector<gpu::Uint4>> PrepareProjectedDecals(idRenderWorldLocal &world,
    const renderView_t &view,const CompiledWorldPublication &plan,const UnifiedRigidRuntime &rigid,
    UnifiedShadingCache &shading,UnifiedShadingAppend &append,
    const std::map<uint32_t,gpu::Uint4> *boundRows,UnifiedSkinnedFrameUpdate *skin) {
  const bool decals=!r_skipDecals.GetBool();
  const bool overlays=skin && !skin->overlaySlots.empty() && !r_skipOverlays.GetBool();
  const bool eyes=skin && !skin->eyeSlots.empty();
  const unsigned active=decals ? world.CleanProjectedDecalMask() : 0u;
  for (size_t pool=0;pool<projectedGroups.size();++pool)
    if (!(active&(1u<<pool))) projectedGroups[pool].reset();
  if (!decals && !overlays && !eyes) return {};
  std::map<ProjectedDecalKey,std::vector<ProjectedDecalBatch>> charts;
  std::vector<PendingWetDecal> pendingWet;
  bool hasFilm=false;
  for (unsigned mask=active,pool=0;mask;mask>>=1,++pool) {
    if (!(mask&1u)) continue;
    int slot=-1;
    const auto *ring=world.ReadCleanProjectedDecals(pool,slot);
    const auto *def=world.ReadCleanEntityDef(slot);
    auto &poolCache=projectedGroups[pool];
    if (!ring || !def || ring->FirstEntry()==ring->EndEntry()) {
      poolCache.reset();
      continue;
    }
    const auto &owner=def->ReadCleanParms();
    const auto area=plan.areaDecalReceivers.find(slot);
    uint32_t instance=0,modelId=gpu::Absent;
    uint64_t generation=def->CleanAreaInputRevision();
    const std::vector<gpu::DecalReceiverRange> *ranges=nullptr;
    if (area!=plan.areaDecalReceivers.end() && area->second.model==owner.hModel) {
      ranges=&area->second.ranges;
    } else if (const auto *model=rigid.table.FindDecalReceiver(slot,owner.hModel,rigid.cache,instance,nullptr,&generation)) {
      ranges=&model->decalReceiverRanges;
      modelId=model->modelId;
    }
    if (!ranges) {
      poolCache.reset();
      continue;
    }

    struct MaterialBatch {
      const idMaterial *material;
      std::vector<const decal_t *> entries;
    };
    std::vector<MaterialBatch> batches;
    for (auto i=ring->FirstEntry();i!=ring->EndEntry();++i) {
      const auto *mark=ring->ReadEntry(i);
      if (!mark) continue;
      auto batch=std::find_if(batches.begin(),batches.end(),[&](const auto &b){return b.material==mark->material;});
      if (batch==batches.end()) batch=batches.insert(batches.end(),{mark->material,{}});
      batch->entries.push_back(mark);
    }
    // Native draw surfaces are prepended in material discovery order.
    std::reverse(batches.begin(),batches.end());
    std::stable_sort(batches.begin(),batches.end(),[](const auto &a,const auto &b){
      return a.material->GetSort()<b.material->GetSort();
    });
    // Keep one group per ring, preferring the first largest batch in draw
    // order. Other materials must never invalidate its borrowed footprints.
    const auto largest=std::max_element(batches.begin(),batches.end(),[](const auto &a,const auto &b){
      return a.entries.size()<b.entries.size();
    });
    for (const auto &batch : batches) {
      const bool selected=&batch==&*largest;
      std::unique_ptr<ProjectedGroupCache> uncached;
      auto &retained=selected ? poolCache : uncached;
      auto stages=ReadProjectedDecalStages(*batch.material,owner,view,shading,append);
      std::shared_ptr<const ProjectedStages> film;
      if (!stages.count) {
        // Native projected splats use vertex colour for lifetime and depth
        // fade. Permanent card prefixes intentionally disallow that input.
        const auto recipe=ReadLiquidPoolRecipe(*batch.material);
        if (const auto *dry=recipe ? recipe.pigment : ReadDryReflectionPrefix(*batch.material))
          stages=ReadProjectedDecalStages(*batch.material,owner,view,shading,append,nullptr,dry);
        if (stages.count && recipe && plan.liquidPools) {
          auto wet=ReadProjectedDecalStages(*batch.material,owner,view,shading,append,&recipe);
          if (wet.count) film=std::make_shared<ProjectedStages>(std::move(wet));
        }
      }
      if (!stages.count) {
        retained.reset();
        continue;
      }
      const auto lifetime=batch.material->GetDecalInfo();
      const bool retainGroups=selected && !film;
      const ProjectedGroupKey groupKey{ring,ring->Revision(),slot,def,owner.hModel,generation,
          instance,modelId,ranges->data(),batch.material,batch.material->CleanMutationVersion(),owner.origin,owner.axis};
      const int now=view.time[0];
      if (retained && (!retainGroups || !retained->key.Matches(groupKey) || now<retained->lastTime ||
          now-retained->oldest>lifetime.stayTime+lifetime.fadeTime)) retained.reset();

      ProjectedFootprints rebuilt;
      std::set<ProjectedDecalKey> filmReceivers;
      std::array<float,MAX_DECALS> progress;
      int oldest=batch.entries.front()->startTime;
      size_t count=0;
      for (size_t entry=0;entry<batch.entries.size();++entry) {
        const auto *mark=batch.entries[entry];
        oldest=std::min(oldest,mark->startTime);
        const int elapsed=now-mark->startTime;
        if (elapsed>lifetime.stayTime+lifetime.fadeTime) continue;
        progress[entry]=ProjectedDecalFade(lifetime,elapsed);
        if (retained) continue;
        auto &cached=projectedMarks[pool][mark->sequence%MAX_DECALS];
        if (!cached) cached.reset(new ProjectedMarkCache);
        cached->Match(mark->sequence,instance ? &owner : nullptr);
        const auto tint=[&](uint32_t i) {
          return ProjectedDecalVertexColor(lifetime,progress[entry],mark->vertDepthFade[mark->indexes[i]]);
        };
        for (int spanIndex=0;spanIndex<mark->numReceiverSpans;++spanIndex) {
          const auto &span=mark->receiverSpans[spanIndex];
          const auto range=std::find_if(ranges->begin(),ranges->end(),
              [&](const auto &r){return r.ordinal==uint32_t(span.surfaceOrdinal);});
          if (range==ranges->end() || uint32_t(span.primitive)>=range->count) continue;
          const ProjectedDecalKey key{instance,range->first+uint32_t(span.primitive)};
          if (film) {
            const auto *material=instance ? range->permanentMaterial :
                NativeSurface(owner.hModel,span.surfaceOrdinal).Shader();
            if (material && material->Coverage()==MC_OPAQUE) {
              const auto &classification=GlobalMaterialSurfaceClassifier().Classify(material);
              if (classification.surfaceClass==SurfaceClass::Opaque && !classification.emissiveEnabled)
                filmReceivers.insert(key);
            }
          }
          for (uint32_t i=span.firstIndex;i<span.firstIndex+span.numIndexes;i+=3) {
            const auto indexInMark=i/3;
            const uint32_t bit=1u<<indexInMark;
            if (cached->ready&bit) {
              auto hit=cached->triangles[indexInMark];
              hit.color={tint(i),tint(i+1),tint(i+2),0};
              hit.entry=uint16_t(entry);
              hit.firstIndex=uint16_t(i);
              rebuilt[key].push_back(hit);
              ++count;
              continue;
            }
            Triangle triangle;
            uint32_t uv[3],color[3];
            for (unsigned corner=0;corner<3;++corner) {
              const auto index=mark->indexes[i+corner];
              const auto &v=mark->verts[index];
              triangle[corner]=CardPoint(CardWorldPoint(v.xyz,instance ? &owner : nullptr));
              uv[corner]=PackProjectedDecalUv(v);
              color[corner]=ProjectedDecalVertexColor(lifetime,progress[entry],mark->vertDepthFade[index]);
            }
            Chart chart;
            if (!Chart::FromTriangle(triangle,chart)) continue;
            idBounds bounds;
            bounds.Clear();
            for (const auto &point : triangle)
              bounds.AddPoint(idVec3(float(point[0]),float(point[1]),float(point[2])));
            auto &items=rebuilt[key];
            items.push_back({
                DecalAffineRow(chart.u,chart.origin),DecalAffineRow(chart.v,chart.origin),
                {uv[0],uv[1],uv[2],CardEdgeOwnership(triangle)},{color[0],color[1],color[2],0},bounds,
                uint16_t(entry),uint16_t(i)});
            ++count;
            cached->triangles[indexInMark]=items.back();
            cached->ready|=bit;
          }
        }
      }
      // Native expiry normally invalidates the ring first. Do not cache a
      // partial group if the view and native clocks straddle that boundary.
      if (retained) {
        if (now!=retained->lastTime && now-oldest>lifetime.stayTime) {
          for (auto &[key,items] : retained->groups) for (auto &item : items) {
            const auto &mark=*batch.entries[item.entry];
            const auto tint=[&](int corner) {
              return ProjectedDecalVertexColor(lifetime,progress[item.entry],
                  mark.vertDepthFade[mark.indexes[item.firstIndex+corner]]);
            };
            item.color={tint(0),tint(1),tint(2),0};
          }
        }
        retained->lastTime=now;
      } else if (retainGroups && count && count<=MaxGroupedFootprintsPerPool &&
          now-oldest<=lifetime.stayTime+lifetime.fadeTime) {
        retained.reset(new ProjectedGroupCache{groupKey,now,oldest,std::move(rebuilt)});
      }
      auto &footprints=retained ? retained->groups : rebuilt;
      for (auto &[key,items] : footprints) {
        const bool useFilm=film && filmReceivers.count(key);
        if (retained) charts[key].push_back({stages,{},nullptr,&items});
        else charts[key].push_back({stages,std::move(items),useFilm ? film : nullptr});
        hasFilm|=useFilm;
      }
    }
  }
  if (decals) AppendAnimatedDecals(world,view,plan,shading,append,charts,pendingWet);
  if (hasFilm || !pendingWet.empty())
    AppendWetProjectedDecals(charts,pendingWet,plan.decalSpillBounds.size(),view,shading,append);
  std::vector<gpu::Uint4> irisRows;
  decal_geometry::PosedDirectory directory;
  size_t used=(overlays || eyes) ? ProjectedRowsWithSpill(charts,decals ? plan.decalSpillBounds.size() : 0u) : 0u;
  if (overlays) AppendPosedWounds(world,view,*skin,plan.map->preparedStatic->rigidCount,shading,append,
      charts.size(),directory,used);
  if (eyes) AppendPosedEyes(*skin,*plan.map,charts.size(),directory,irisRows,used);
  struct SpillSource {
    uint32_t permanent=0, projected=0;
    idBounds world;
  };
  std::map<ProjectedDecalKey,SpillSource> spill;
  if (decals && !plan.decalSpillBounds.empty()) {
    for (const auto &[primitive,chart] : plan.areaDecalSpill)
      spill[{0,primitive}].permanent=chart;
    if (boundRows) for (const auto &owner : boundDecalInstances) {
      const uint32_t instance=owner.second;
      const auto route=boundRows->find(plan.decalRows[0].y+instance-2);
      if (route==boundRows->end()) continue;
      for (uint32_t i=0;i<route->second.y;++i) {
        const auto &entry=boundRows->at(route->second.x+i);
        if (plan.decalSpillBounds.count(entry.y)) spill[{instance,entry.x}].permanent=entry.y;
      }
    }
  }
  if (charts.empty() && !directory.charts && spill.empty()) return {};
  auto rows=std::make_shared<std::vector<gpu::Uint4>>(
      1+std::min<size_t>(charts.size()+directory.charts,gpu::CompiledProjectedDecalCharts));
  // The directory is now final. All batch references use the existing
  // projected-row ABI, even on a primitive that also carries wounds.
  const uint32_t irisBase=uint32_t(rows->size());
  rows->reserve(rows->size()+irisRows.size()+directory.batchRows);
  rows->insert(rows->end(),irisRows.begin(),irisRows.end());
  size_t cursor=0;
  unsigned chartIndex=0;
  for (const auto &[key,batches] : charts) {
    directory.PublishBefore(key.first,cursor,*rows,chartIndex,irisBase);
    if (chartIndex==gpu::CompiledProjectedDecalCharts) break;
    size_t size=batches.size();
    for (const auto &batch : batches) size+=batch.stages.rows.size()+4*batch.Footprints().size();
    if (size>gpu::CompiledProjectedDecalRows-rows->size()) continue;
    const auto first=uint32_t(rows->size());
    const bool hasWet=plan.liquidPools && std::any_of(batches.begin(),batches.end(),[](const auto &batch) {
      return batch.stages.wetOnly;
    });
    (*rows)[0].w |= gpu::ProjectedOwnerBit(key.first) | (hasWet ? gpu::ProjectedWetFlag : 0u);
    (*rows)[++chartIndex]={key.first,key.second,first,uint32_t(batches.size()) |
        (hasWet ? gpu::CompiledDecalChartHasWet : 0u)};
    rows->resize(rows->size()+batches.size());
    for (size_t b=0;b<batches.size();++b) {
      const auto &batch=batches[b];
      if (batch.stages.additive) {
        auto &source=spill[key];
        if (!source.projected) source.world.Clear();
        source.projected=chartIndex;
        for (const auto &footprint : batch.Footprints()) source.world.AddBounds(footprint.bounds);
      }
      const auto stageStart=uint32_t(rows->size());
      rows->insert(rows->end(),batch.stages.rows.begin(),batch.stages.rows.end());
      const auto footprintStart=uint32_t(rows->size());
      for (const auto &v : batch.Footprints()) rows->insert(rows->end(),{v.u,v.v,v.uv,v.color});
      (*rows)[first+b]={stageStart,batch.stages.count,footprintStart,uint32_t(batch.Footprints().size())};
    }
  }
  directory.PublishBefore(gpu::Absent,cursor,*rows,chartIndex,irisBase);
  (*rows)[0].x=chartIndex;
  // Overflow keeps visual charts and leaves first-diffuse BSDF sampling in charge.
  constexpr size_t spillStride=5;
  const size_t capacity=gpu::CompiledProjectedDecalRows-rows->size();
  if (!spill.empty() && spill.size()<=capacity/spillStride) {
    (*rows)[0].y=uint32_t(rows->size());
    (*rows)[0].z=uint32_t(spill.size());
    const auto appendBounds=[&](const idBounds *bounds) {
      if (!bounds) {
        rows->resize(rows->size()+2);
        return;
      }
      for (int i=0;i<2;++i) {
        const auto &point=(*bounds)[i];
        rows->push_back({DecalFloat(point.x),DecalFloat(point.y),DecalFloat(point.z),0});
      }
    };
    for (const auto &[key,source] : spill) {
      rows->push_back({key.first,key.second,source.permanent,source.projected});
      appendBounds(source.permanent ? &plan.decalSpillBounds.at(source.permanent) : nullptr);
      appendBounds(source.projected ? &source.world : nullptr);
    }
  }
  return chartIndex || (*rows)[0].z ? std::move(rows) : nullptr;
}
} // namespace
