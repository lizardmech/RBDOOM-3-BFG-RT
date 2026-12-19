// SPDX-License-Identifier: GPL-3.0-or-later
// World-screen ownership, tile scheduling and redraw submission.
// Included by ConnectedStaticRenderer.cpp in its private implementation context.

struct WorldScreenKey {
  int owner;
  uint64_t generation;
  uint64_t model;
  uint32_t surface;
  const idUserInterface *gui;
  bool weapon;
  const idMaterial *marker;
  uint64_t markerRevision;

  bool operator<(const WorldScreenKey &other) const {
    return std::tuple(owner,generation,model,surface,reinterpret_cast<uintptr_t>(gui),weapon,
                      reinterpret_cast<uintptr_t>(marker),markerRevision) <
        std::tuple(other.owner,other.generation,other.model,other.surface,
                   reinterpret_cast<uintptr_t>(other.gui),other.weapon,
                   reinterpret_cast<uintptr_t>(other.marker),other.markerRevision);
  }

  bool operator==(const WorldScreenKey &other) const {
    return owner==other.owner && generation==other.generation && model==other.model &&
        surface==other.surface && gui==other.gui && weapon==other.weapon &&
         marker==other.marker && markerRevision==other.markerRevision;
  }
};

struct ResidentWorldScreen {
  WorldScreenKey key{};
  uint64_t lease = 0, lastDraw = 0;
};

static std::array<ResidentWorldScreen,gpu::WorldScreenTiles> residentWorldScreens;
static uint64_t nextWorldScreenLease = 0, worldScreenFrame = 0;

static WorldScreenLightSlots<WorldScreenKey,gpu::WorldScreenLightCapacity> worldScreenLights;
static std::shared_ptr<const std::vector<gpu::Uint4>> publishedWorldScreenLights;

struct WorldScreenCandidate {
  WorldScreenKey key;
  const WorldScreenSurface *screen;
  idUserInterface *gui;
  const renderEntity_t *videoOwner;
  gpu::Affine transform;
  uint32_t instance;
  WorldScreenRank rank;
  int tile;
  size_t order;
};
using PackedScreenLight = std::array<gpu::Uint4,gpu::WorldScreenRowsPerTile>;

// Joined front end only. Never publish pointers to these buffers. An oversized
// directory is still ranked in full, but its candidate storage is not retained.
static std::vector<WorldScreenCandidate> screenCandidates;
static std::vector<PackedScreenLight> screenLights;
static void ReleaseScreenScratch() {
  std::vector<WorldScreenCandidate>().swap(screenCandidates);
  std::vector<PackedScreenLight>().swap(screenLights);
}

static bool PackWorldScreenRows(const WorldScreenSurface &screen, const gpu::Affine &a,
    uint32_t instance, gpu::Uint4 *rows) {
  // UV and plane coefficients are covectors, including under an authored scale.
  const idVec3 x(a.row0[0],a.row1[0],a.row2[0]), y(a.row0[1],a.row1[1],a.row2[1]),
               z(a.row0[2],a.row1[2],a.row2[2]), translation(a.row0[3],a.row1[3],a.row2[3]);
  const idVec3 dualX=y.Cross(z), dualY=z.Cross(x), dualZ=x.Cross(y);
  const float determinant=x*dualX;
  if (!std::isfinite(determinant) || fabsf(determinant)<1e-8f) return false;
  const auto covector = [&](const std::array<float,3> &value) {
    const idVec3 v=(dualX*value[0]+dualY*value[1]+dualZ*value[2])*(1.f/determinant);
    return Point{v.x,v.y,v.z};
  };
  const idVec3 center=x*screen.origin[0]+y*screen.origin[1]+z*screen.origin[2]+translation;
  const Point origin{center.x,center.y,center.z};
  const auto u=covector(screen.u), v=covector(screen.v);
  const auto normal=covector(screen.normal);
  const float length=sqrtf(normal[0]*normal[0]+normal[1]*normal[1]+normal[2]*normal[2]);
  if (!(length>0.f) || !std::isfinite(length)) return false;
  rows[0] = {instance,screen.firstPrimitive,screen.primitiveCount,DecalFloat(ptLightScales.screen)};
  rows[1] = DecalAffineRow(u,origin);
  rows[2] = DecalAffineRow(v,origin);
  const float offset=normal[0]*origin[0]+normal[1]*origin[1]+normal[2]*origin[2];
  rows[3] = {DecalFloat(normal[0]/length),DecalFloat(normal[1]/length),
             DecalFloat(normal[2]/length),DecalFloat(-offset/length)};
  rows[4] = {DecalFloat(screen.bounds[0]),DecalFloat(screen.bounds[1]),
             DecalFloat(screen.bounds[2]),DecalFloat(screen.bounds[3])};
  uint32_t backingCount = screen.backingRanges.empty() ? screen.primitiveCount : 0u;
  rows[5] = {uint32_t(screen.backingRanges.size()),DecalFloat(screen.recess/length),0,0};
  for (size_t i=0;i<screen.backingRanges.size();i+=2) {
    const auto &range=screen.backingRanges[i];
    auto &packed=rows[6+i/2];
    packed.x=range[0]; packed.y=range[1];
    backingCount += range[1];
    if (i+1<screen.backingRanges.size()) {
      const auto &next=screen.backingRanges[i+1];
      packed.z=next[0]; packed.w=next[1];
      backingCount += next[1];
    }
  }
  rows[5].z = backingCount;
  return true;
}

static void PrepareWorldScreens(idRenderWorldLocal &world, const renderView_t &view,
    const NativeCameraSnapshot &camera, const CompiledWorldPublication &plan, UnifiedRigidFrameUpdate &update,
    const UnifiedSkinnedFrameUpdate *skin) {
  static_assert(gpu::WorldScreenTiles == globalFramebuffers_t::WorldScreenTiles);
  static_assert(2*gpu::WorldScreenLightCapacity <=
      globalFramebuffers_t::WorldScreenWidth*globalFramebuffers_t::WorldScreenColumns);
  static_assert(2*gpu::WorldScreenLightCapacity+8*gpu::WorldScreenTiles <=
      globalFramebuffers_t::WorldScreenWidth*globalFramebuffers_t::WorldScreenColumns);
  if (!globalFramebuffers.ptWorldScreenFBO || !globalFramebuffers.ptWorldScreenAtlas ||
      unifiedShading->TotalImages() >= gpu::WorldScreenAtlasTexture) return;
  using Candidate = WorldScreenCandidate;
  const WorldScreenProjection projection(camera,renderSystem->GetWidth(),renderSystem->GetHeight());
  const idVec3 eye(camera.origin[0],camera.origin[1],camera.origin[2]);
  const idVec3 forwardAxis(camera.axes[0][0],camera.axes[0][1],camera.axes[0][2]);
  auto &candidates = screenCandidates;
  candidates.clear();
  std::array<WorldScreenSurface,gpu::WorldScreenTiles> weaponScreens;
  size_t weaponCount=0;
  const auto add = [&](const WorldScreenSurface &screen, const renderEntity_t &parms,
      const gpu::Affine &affine, uint32_t instance, int owner, uint64_t generation,
      uint64_t model, uint32_t surface, bool weapon=false) {
    if (screen.marker->CleanMutationVersion() != screen.markerRevision) return;
    const bool standalone = screen.guiSlot < 0;
    auto *gui = standalone ? nullptr : parms.gui[screen.guiSlot];
    if (!standalone && !gui) return;
    if (standalone && (parms.timeGroup < 0 || parms.timeGroup >= 2 ||
        (parms.referenceShader && !screen.marker->ConstantRegisters()))) return;
    const auto &p = screen.origin;
    const idVec3 marker(affine.row0[0]*p[0]+affine.row0[1]*p[1]+affine.row0[2]*p[2]+affine.row0[3],
                        affine.row1[0]*p[0]+affine.row1[1]*p[1]+affine.row1[2]*p[2]+affine.row1[3],
                        affine.row2[0]*p[0]+affine.row2[1]*p[1]+affine.row2[2]*p[2]+affine.row2[3]);
    const WorldScreenKey key{owner,generation,model,surface,gui,weapon,screen.marker,screen.markerRevision};
    const auto resident=std::find_if(residentWorldScreens.begin(),residentWorldScreens.end(),
        [&](const auto &slot){ return slot.lease && slot.key==key; });
    const int tile=resident==residentWorldScreens.end() ? -1 : int(resident-residentWorldScreens.begin());
    const idVec3 delta=marker-eye;
    const float distance=delta.LengthSqr();
    const float forward=delta*forwardAxis;
    // Spare tiles still cover nearby screens outside the primary view for reflections.
    const auto priority=weapon ? WorldScreenPriority::Weapon :
        projection.Readable(screen.footprint,affine,tile>=0)
            ? WorldScreenPriority::Direct : WorldScreenPriority::Offscreen;
    const float directionWeight=forward>0 && forward*forward>.4f*distance ? .3f : 1.f;
    const WorldScreenRank rank{priority,directionWeight*distance*(tile>=0 ? .75f : 1.f)};
    candidates.push_back({key,&screen,gui,gui ? nullptr : &parms,affine,instance,rank,tile,candidates.size()});
  };
  if (world.CleanAreaDirectoryOwned()) {
    const gpu::Affine identity{{1,0,0,0},{0,1,0,0},{0,0,1,0}};
    for (const auto &area : plan.areaVideoScreens) {
      const auto *def = world.ReadCleanEntityDef(area.slot);
      if (def && def == area.owner && def->CleanOwnedAreaInputs() && def->ReadCleanParms().hModel == area.model)
        add(area.screen,def->ReadCleanParms(),identity,0u,area.slot,0,0,area.screen.firstPrimitive);
    }
  }
  for (const auto handle : unifiedRigid->table.ScreenOwners()) {
    const auto *def = world.ReadCleanEntityDef(int(handle));
    if (!def) continue;
    const auto &parms = def->ReadCleanParms();
    uint32_t instance = 0;
    uint64_t generation = 0;
    gpu::Affine affine;
    const auto *model = unifiedRigid->table.FindWorldScreenOwner(int(handle), parms.hModel,
        unifiedRigid->cache, instance, affine, generation);
    if (!model) continue;
    for (uint32_t i=0;i<model->screens.size();++i)
      add(model->screens[i],parms,affine,instance,int(handle),generation,model->sourceKey.asset,i);
  }

  if (skin && skin->viewmodelNearPlane>0.f && r_skipGuiShaders.GetInteger()!=1) {
    for (const auto &slot : skin->activeSlots) {
      if (!slot.isViewmodel || !slot.variant) continue;
      const auto *def=world.ReadCleanEntityDef(int(slot.entityHandle));
      if (!def) continue;
      const auto &parms=def->ReadCleanParms();
      for (const auto &marker : slot.variant->guiMarkers) {
        if (weaponCount==weaponScreens.size()) break;
        if (marker.material->CleanMutationVersion()!=marker.materialRevision ||
            !parms.gui[marker.material->GetEntityGui()-1]) continue;
        auto vertices=marker.vertices;
        for (auto &vertex : vertices) {
          const auto bind=vertex.xyz;
          vertex.xyz.Zero();
          for (size_t k=0; k<4; ++k) {
            const uint32_t joint=vertex.color[k];
            if (joint>=slot.jointCount || vertex.color2[k]==0) continue;
            const auto &a=skin->currentJoints[slot.currentJointOffset+joint];
            const float weight=float(vertex.color2[k])/255.f;
            for (size_t axis=0; axis<3; ++axis) {
              const auto *r=axis==0 ? a.row0 : axis==1 ? a.row1 : a.row2;
              vertex.xyz[axis]+=weight*(r[0]*bind.x+r[1]*bind.y+r[2]*bind.z+r[3]);
            }
          }
        }
        auto indices=marker.indices;
        srfTriangles_t posed{};
        // Positions above are already in the current pose. The native GUI
        // axis helper would skin them a second time if it saw a joint owner.
        posed.staticModelWithJoints = nullptr;
        posed.numVerts=int(vertices.size());
        posed.numIndexes=int(indices.size());
        posed.verts=vertices.data();
        posed.indexes=indices.data();
        auto &screen=weaponScreens[weaponCount];
        if (!BuildPlanarScreen(*marker.material,posed,screen)) continue;
        ++weaponCount;
        add(screen,parms,slot.currentTransform,slot.entityHandle+1u,int(slot.entityHandle),
            slot.generation,slot.variant->variantId,marker.ordinal,true);
      }
    }
  }

  // Reconcile only this screen directory, before camera ranking or eviction.
  worldScreenLights.BeginFrame();
  for (const auto &candidate : candidates) worldScreenLights.Keep(candidate.key);
  worldScreenLights.RetireMissing();
  using PackedLight = PackedScreenLight;
  auto &lightRows = screenLights;
  lightRows.clear();
  if (ptLightScales.screen>0.f) lightRows.reserve(std::min<size_t>(candidates.size(),gpu::WorldScreenLightCapacity));
  for (const auto &candidate : candidates) {
    if (candidate.key.weapon) continue;
    const auto *light=worldScreenLights.Add(candidate.key);
    if (!light || ptLightScales.screen<=0.f) continue;
    PackedLight packed{};
    if (!PackWorldScreenRows(*candidate.screen,candidate.transform,candidate.instance,packed.data())) continue;
    packed[0].w=light->slot;
    packed[5].w=light->generation;
    lightRows.push_back(packed);
  }
  std::sort(lightRows.begin(),lightRows.end(),[](const PackedLight &a,const PackedLight &b) {
    return std::pair(a[0].x,a[5].w)<std::pair(b[0].x,b[5].w);
  });
  // Compare the sorted, zero-padded active rows in place. The immutable
  // publication can still be in flight when the next picture is scheduled.
  static_assert(sizeof(PackedLight)==gpu::WorldScreenRowsPerTile*sizeof(gpu::Uint4));
  const gpu::Uint4 header{uint32_t(lightRows.size()),DecalFloat(ptLightScales.screen),0,0};
  const size_t count=1+lightRows.size()*gpu::WorldScreenRowsPerTile;
  if (!publishedWorldScreenLights || publishedWorldScreenLights->size()!=count ||
      std::memcmp(publishedWorldScreenLights->data(),&header,sizeof(header)) ||
      (!lightRows.empty() && std::memcmp(publishedWorldScreenLights->data()+1,
          lightRows.data(),lightRows.size()*sizeof(PackedLight)))) {
    auto snapshot=std::make_shared<std::vector<gpu::Uint4>>();
    snapshot->reserve(count);
    snapshot->push_back(header);
    for (const auto &light : lightRows) snapshot->insert(snapshot->end(),light.begin(),light.end());
    publishedWorldScreenLights=std::move(snapshot);
  }
  update.worldScreenLightRows=publishedWorldScreenLights;

  // A tile lease follows the camera. The light snapshot above follows the
  // world owner and retains its last completed RGB when a picture is evicted.
  // Only the resident prefix is consumed. Keep the old stable order on ties.
  const size_t selected=std::min<size_t>(candidates.size(),gpu::WorldScreenTiles);
  std::partial_sort(candidates.begin(),candidates.begin()+selected,candidates.end(),
      [](const Candidate &a,const Candidate &b) {
        if (a.rank<b.rank) return true;
        if (b.rank<a.rank) return false;
        return a.order<b.order;
      });
  candidates.resize(selected);
  std::array<bool,gpu::WorldScreenTiles> keep{};
  for (const auto &candidate : candidates) {
    if (candidate.tile>=0) keep[candidate.tile]=true;
  }
  for (size_t i=0;i<keep.size();++i) {
    if (!keep[i]) residentWorldScreens[i]={};
  }
  if (candidates.empty()) return;
  constexpr uint32_t redrawBudget=8, immediateRedraws=4;
  ++worldScreenFrame;
  std::array<bool,gpu::WorldScreenTiles> redraw{};
  uint32_t scheduled=0;
  const auto schedule=[&](Candidate &candidate) {
    if (scheduled==redrawBudget) return;
    if (candidate.tile<0) {
      const auto free=std::find(keep.begin(),keep.end(),false);
      if (free==keep.end()) return;
      candidate.tile=int(free-keep.begin());
      *free=true;
      residentWorldScreens[candidate.tile]={candidate.key,++nextWorldScreenLease,0};
    }
    redraw[candidate.tile]=true;
    ++scheduled;
  };
  for (auto &candidate : candidates) {
    if (!candidate.key.weapon) break;
    schedule(candidate);
  }
  for (auto &candidate : candidates)
    if (candidate.tile<0) schedule(candidate);
  for (size_t i=0;i<std::min<size_t>(immediateRedraws,candidates.size()) && scheduled<redrawBudget;++i) {
    const int tile=candidates[i].tile;
    if (tile<0 || redraw[tile]) continue;
    redraw[tile]=true;
    ++scheduled;
  }
  while (scheduled<redrawBudget) {
    int oldest=-1;
    for (const auto &candidate : candidates) {
      const int tile=candidate.tile;
      if (tile>=0 && !redraw[tile] &&
          (oldest<0 || residentWorldScreens[tile].lastDraw<residentWorldScreens[oldest].lastDraw))
        oldest=tile;
    }
    if (oldest<0) break;
    redraw[oldest]=true;
    ++scheduled;
  }

  auto &rows = update.worldScreenRows;
  rows[0].z = DecalFloat(ptScreenViewGain); // Picture header: occupied, free, camera gain, weapon.
  tr.guiModel->EmitFullScreen();
  tr.guiModel->Clear();
  for (const auto &candidate : candidates) {
    if (candidate.tile<0) continue;
    const uint32_t tile=uint32_t(candidate.tile);
    const auto &screen = *candidate.screen;
    const uint32_t row = 1 + tile * gpu::WorldScreenRowsPerTile;
    if (!PackWorldScreenRows(screen,candidate.transform,candidate.instance,&rows[row])) continue;
    const auto *light=worldScreenLights.Find(candidate.key);
    if (light) rows[row+5].w=light->generation;
    auto &resident=residentWorldScreens[tile];
    update.worldScreenLeases[tile]=resident.lease;
    rows[0].x |= 1u<<tile;
    if (candidate.key.weapon) {
      rows[0].w |= 1u<<tile;
      // Weapon rows have no backing range. Match the same stable ID published by the MD5 draw.
      rows[row].y = uint32_t(candidate.key.generation);
      rows[row+5].w = ptLightScales.screen>0.f ? 1u : 0u;
    } else if (screen.primitiveCount==0u) rows[0].y |= 1u<<tile;
    if (!redraw[tile]) continue;
    resident.lastDraw=worldScreenFrame;
    if (candidate.gui) {
      candidate.gui->Redraw(view.time[0]);
    } else {
      const uint64 oldState = tr.currentGLState;
      const uint32 oldColor = tr.currentColorNativeBytesOrder;
      tr.SetGLState(0);
      tr.SetColor(colorWhite);
      tr.DrawStretchPic(0.f,0.f,SCREEN_WIDTH,SCREEN_HEIGHT,0.f,0.f,1.f,1.f,screen.marker);
      tr.currentGLState = oldState;
      tr.currentColorNativeBytesOrder = oldColor;
    }
    tr.guiModel->EmitFullScreen(globalFramebuffers.ptWorldScreenFBO, &view, int(tile+1),candidate.videoOwner,
        resident.lease,light ? light->slot : 0u,light ? light->generation : 0u,candidate.key.weapon);
    tr.guiModel->Clear();
  }
  candidates.clear();
  if (candidates.capacity()>gpu::WorldScreenLightCapacity)
    std::vector<Candidate>().swap(candidates);
}
