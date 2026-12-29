// SPDX-License-Identifier: GPL-3.0-or-later
// Included after the existing material profile helpers in ConnectedStaticRenderer.cpp.
namespace renderer_clean {
namespace fixture {
namespace {
struct Profile {
  std::string relative, saveRoot;
  std::optional<std::string> disk;
  bool readable = false;
  int selected = -1, inspect = -1, checked = -1;
  uint64_t checkedRevision = 0;
  uint64_t clips = 0;
  std::string selectedName;
  PtFixtureFeedback feedback;
  Snapshot snapshot;
  uint64_t artworkRevision=0,artworkEpoch=0;
  std::shared_ptr<const Snapshot::MaterialKeys> artworkKeys;
} profile;
std::mutex fixtureMutex;
uint64_t revision = 0;

std::string ProfilePath() {
  idStr map = gameLocal.GetMapName();
  map.BackSlashesToSlashes();
  map.StripFileExtension();
  map.ToLower();
  if (!idStr::Icmpn(map.c_str(), "maps/", 5)) map = map.Mid(5, map.Length() - 5);
  const std::string key = map.c_str();
  if (!inventory_paths::FixtureMapKey(key)) return {};
  return "pt/lights/" + key + ".v1";
}

void ResetMatch();
bool Load() {
  const auto path = ProfilePath();
  const char *save = cvarSystem->GetCVarString("fs_savepath");
  if (path.empty() || !save || !*save) return false;
  if (profile.relative == path && profile.saveRoot == save) return profile.readable;
  ResetMatch();
  profile = {};
  profile.relative = path;
  profile.saveRoot = save;
  profile.disk = connected::ReadMaterialFile(path, MaxBytes);
  auto rows = std::make_shared<Table>();
  if (profile.disk && !Parse(*profile.disk, *rows)) {
    common->Warning("Ignoring invalid or unreadable PT light profile %s", path.c_str());
    return false;
  }
  profile.snapshot.entries = std::move(rows);
  profile.snapshot.revision = ++revision;
  profile.readable = true;
  return true;
}

const char *AuthoredName(const idLight &light) {
  return ProfileLightName(gameLocal,light,INVALID_JOINT);
}

const idLight *Selection(void *pointer, bool bind = false) {
  if (bind) profile.selected = -1;
  if (!pointer || !gameRenderWorld) return nullptr;
  for (int i = 0; i < MAX_GENTITIES; ++i) {
    const auto *entity = gameLocal.entities[i];
    if (entity != pointer) continue; // never dereference a stale editor pointer
    if (gameLocal.spawnIds[i] < 0 || !entity->IsType(idLight::Type)) return nullptr;
    const auto *light = static_cast<const idLight *>(entity);
    const char *name = AuthoredName(*light);
    if (!name || !ValidName(name)) return nullptr;
    const int spawn = gameLocal.GetSpawnId(entity);
    if (bind) {
      profile.selected = spawn;
      profile.selectedName = name;
    }
    return profile.selected == spawn && profile.selectedName == name ? light : nullptr;
  }
  return nullptr;
}

struct Pose {
  idVec3 center, normal, u, v;
  float twist;
};

bool Transform(const renderLight_s &light, const PtFixtureEdit &e, Pose &p) {
  const auto axes = idAngles(e.angles[0], e.angles[1], e.angles[2]).ToMat3() * light.axis;
  p.center = light.origin + idVec3(e.offset[0], e.offset[1], e.offset[2]) * light.axis;
  p.normal = axes[0];
  if (!(p.normal.Normalize() > 1.e-6f)) return false;
  p.u = axes[1] - p.normal * (p.normal * axes[1]);
  if (!(p.u.Normalize() > 1.e-6f)) return false;
  p.v = p.normal.Cross(p.u);
  const idVec3 ref = std::abs(p.normal.z) < .99f ? idVec3(0,0,1) : idVec3(0,1,0);
  const idVec3 u0 = ref.Cross(p.normal);
  p.twist = std::atan2(p.u * p.normal.Cross(u0), p.u * u0);
  for (int i=0; i<3; ++i) if (!std::isfinite(p.center[i])) return false;
  return std::isfinite(p.twist);
}

Aperture Corners(const Pose &pose, const PtFixtureEdit &e) {
  Aperture a;
  const auto u = pose.u * (e.width*.5f), v = pose.v * (e.Height()*.5f);
  const idVec3 points[] = {pose.center-u-v,pose.center+u-v,pose.center+u+v,pose.center-u+v};
  for (int i = 0; i < 4; ++i) a[i] = {points[i].x,points[i].y,points[i].z};
  return a;
}

// Only inspect the selected fixture during the renderer's joined capture.
// Avoid Trace/Surface, which can instantiate models or expose writable meshes.
bool ClipsGeometry(const Pose &pose, const PtFixtureEdit &edit) {
  const auto *world = dynamic_cast<const idRenderWorldLocal *>(gameRenderWorld);
  if (!world) return false;
  const auto corners = Corners(pose,edit);
  ApertureProbes probes(.5f*edit.width,.5f*edit.Height(),edit.Disc());
  if (world->areaNodes) {
    for (const auto &p:probes.points) {
      const auto sample = pose.center + pose.u*p.u + pose.v*p.v + pose.normal*probes.clearance;
      if (world->PointInArea(sample) < 0) return true;
    }
  }
  idBounds bounds;
  bounds.Clear();
  for (const auto &p : corners) {
    const idVec3 corner(p[0],p[1],p[2]);
    bounds.AddPoint(corner);
    bounds.AddPoint(corner + pose.normal*probes.reach);
  }
  bounds.ExpandSelf(.01f);
  for (int i=0;i<world->CleanEntityDefCount();++i) {
    const auto *def = world->ReadCleanEntityDef(i);
    if (!def || !bounds.IntersectsBounds(def->globalReferenceBounds)) continue;
    const auto &parms = def->ReadCleanParms();
    if (!parms.hModel || parms.callback || typeid(*parms.hModel)!=typeid(idRenderModelStatic)) continue;
    const auto *model = static_cast<const idRenderModelStatic *>(parms.hModel);
    idMat3 inverse = parms.axis;
    if (!inverse.InverseSelf()) continue;
    idBounds local;
    local.FromTransformedBounds(bounds,(-parms.origin)*inverse,inverse);
    auto project = [&](const idDrawVert &vert) {
      const idVec3 delta = (parms.origin-pose.center) + vert.xyz*parms.axis;
      return Point{delta*pose.u,delta*pose.v,delta*pose.normal};
    };
    for (int j=0;j<model->NumSurfaces();++j) {
      const auto surf = model->ReadCleanSurface(j);
      const auto tri = surf.Geometry();
      if (!tri || !tri.IntersectsBounds(local) || !tri.Vertices() || !tri.Indices()) continue;
      const auto *material = NativeEffectiveMaterial(parms,surf.Shader());
      if (!material || !material->IsDrawn() || material->Coverage()==MC_TRANSLUCENT ||
          material->Deform()!=DFRM_NONE) continue;
      const auto *v = tri.Vertices();
      for (int k=0;k+2<tri.NumIndexes();k+=3) {
        const auto *idx = tri.Indices()+k;
        if (std::max({idx[0],idx[1],idx[2]}) >= tri.NumVerts()) continue;
        const auto a=project(v[idx[0]]), b=project(v[idx[1]]), c=project(v[idx[2]]);
        if (CutsAperture(a,b,c,.5f*edit.width,.5f*edit.Height(),edit.Disc())) return true;
        probes.Test(a,b,c);
      }
    }
  }
  return probes.Embedded();
}

bool CheckEdit(const idLight &light, const PtFixtureEdit &edit) {
  if (!Valid(edit)) return false;
  if (!edit.HasOverride()) return true;
  for (const auto &[name,row] : *profile.snapshot.entries)
    if (row.muteLinked == light.GetName()) return false;
  if (!edit.IsPlanar()) return true;
  if (!edit.muteLinked.empty() && (edit.pairPanel || !ValidName(edit.muteLinked) ||
      edit.muteLinked == light.GetName() || profile.snapshot.entries->count(edit.muteLinked))) return false;
  if (!edit.pairPanel) return true;
  unsigned paired = 0;
  for (const auto &[name,row] : *profile.snapshot.entries)
    if (name != light.GetName() && row.pairPanel) ++paired;
  return paired < MaxPairs;
}

#include "PtFixtureMatch.inl"
#include "PtFixtureInspection.inl"
void ResetMatch() { match::ui={}; }
}

Snapshot Capture() {
  std::lock_guard<std::mutex> lock(fixtureMutex);
  if (!Load()) {
    if (probe::session.pending) {
      probe::session.pending=false;
      probe::session.message="No readable map profile. Check the PT save folder.";
    }
    return {};
  }
  auto &editor=match::ui;
  if (editor.updates && !match::BatchCurrent()) {
    match::Invalidate();
    editor.status="Source changed. Batch discarded. Scan again.";
  }
  Snapshot result = profile.snapshot;
  result.collectSources=editor.request!=match::Request::None;
  result.inspectSurface=probe::session.pending;
  if (editor.updates && result.previewSpawn==-1) {
    result.entries=editor.combined;
    result.batch=editor.updates;
  }
  // Revalidate persisted stage bindings under the joined read lease.
  // No asset creation, material parsing, or per-frame mesh walk.
  const auto epoch=NativeDeclEpoch121::Ready();
  if (epoch && (profile.artworkRevision!=result.revision || profile.artworkEpoch!=epoch)) {
    auto keys=std::make_shared<Snapshot::MaterialKeys>();
    MaterialSurfaceClassifier classifier;
    auto resolve=[&](const PtFixtureEdit &e) {
      if (e.artwork.empty() || keys->count(e.artworkKey)) return;
      const auto name=e.artworkKey.substr(0,e.artworkKey.find('@'));
      const auto *m=dynamic_cast<const idMaterial *>(declManager->FindDeclWithoutParsing(DECL_MATERIAL,name.c_str(),false));
      uint32_t key=0;
      if (m && m->GetState()==DS_PARSED && m->Deform()==DFRM_NONE &&
          match::StageKey(*m,classifier)==e.artworkKey)
        key=classifier.Classify(m).editorMaterialKey;
      keys->emplace(e.artworkKey,key);
    };
    for (const auto &item:*result.entries) resolve(item.second);
    resolve(result.preview);
    profile.artworkKeys=std::move(keys);
    profile.artworkRevision=result.revision;profile.artworkEpoch=epoch;
  }
  if (epoch) result.artworkKeys=profile.artworkKeys;
  result.inspectSpawn = profile.inspect;
  profile.inspect = -1;
  return result;
}

void ReportArtwork(uint64_t version,size_t requested,const std::vector<PanelRequest> &panels,
                   const std::vector<Pair> *matches,const std::vector<PanelIssue> *issues) {
  std::lock_guard<std::mutex> lock(fixtureMutex);
  auto &editor=match::ui;
  if (version!=profile.snapshot.revision || !editor.updates || !editor.captured) return;
  editor.received=ReadPanelReceipt(editor.links,requested,panels,matches,issues);
  editor.resolved=0;
  if (editor.received)
    for (const auto &item:editor.links) editor.resolved+=item.second.resolved;
}

void ReportPreview(uint64_t version, bool matched, const NativeSphereLight &row, bool muted) {
  std::lock_guard<std::mutex> lock(fixtureMutex);
  if (version != profile.snapshot.revision || profile.snapshot.previewSpawn == -1) return;
  auto &diag = profile.feedback;
  const auto &edit = profile.snapshot.preview;
  diag.submitted = matched && (edit.disabled ? !SphereActive(row) :
      edit.IsPlanar() ? row.rectangle.width > 0 && row.rectangle.disc == edit.Disc() :
      edit.IsFlashlight() ? row.projector.slope>0 && !row.rectangle.width :
      edit.shape == PtShape::Sphere && !row.rectangle.width && row.emitterRadius == edit.sphereRadius);
  diag.submittedPeak = *std::max_element(row.radiance.begin(),row.radiance.end());
  diag.muted = muted;
  if (!edit.disabled && edit.pairPanel)
    diag.state = diag.submitted ? PtPreviewState::Captured : PtPreviewState::Unavailable;
}

void FinishPreview(const Snapshot &s) {
  if (s.previewSpawn == -1 && s.inspectSpawn == -1 && !s.collectSources && !s.batch && !s.inspectSurface) return;
  std::lock_guard<std::mutex> lock(fixtureMutex);
  if (s.revision != profile.snapshot.revision) return;
  auto &editor=match::ui;
  if (s.inspectSurface && probe::session.pending) {
    try { probe::Save(); }
    catch (const std::exception &) {
      probe::session.pending=false;
      probe::session.message="Report failed";
    }
  }
  if (s.collectSources && editor.request!=match::Request::None) match::Scan(s);
  if (s.batch && s.batch==editor.updates) {
    editor.captured=!s.batchOverflow && s.appliedBatch==s.batch->size();
    if (!editor.captured) {editor.resolved=0;editor.received=false;}
    editor.status=editor.captured?"Native lights captured.":
        "Some lights were unavailable or exceeded the grid budget. Apply blocked.";
  }
  if (s.inspectSpawn != -1) {
    profile.checked = s.inspectSpawn;
    profile.checkedRevision = s.revision;
    profile.clips = s.clips;
  }
  if (s.previewSpawn == -1) return;
  const auto previous = profile.feedback;
  profile.feedback = s.feedback;
  if (s.applied) {
    profile.feedback.submitted = previous.submitted;
    profile.feedback.submittedPeak = previous.submittedPeak;
    profile.feedback.muted = previous.muted;
  }
  if (s.applied && !s.preview.disabled && s.preview.IsPlanar() && s.preview.pairPanel) {
    // Only the panel resolver can certify paired geometry.
    profile.feedback.state = previous.state;
    profile.feedback.reason = "No unique aligned emissive quad. Stock light retained.";
  } else {
    profile.feedback.state = s.applied ? PtPreviewState::Captured : PtPreviewState::Unavailable;
  }
}

// Shared with the editor guide. A point light has no frustum, so its
// forward, right and up are the fixture-local +X, -Y and +Z.
static bool ProjectBeam(const renderLight_s &p,const PtFixtureEdit &edit,
                        const dynamic_light::Vector &fixed,NativeSphereLight &row) {
  if (p.parallel) return false;
  auto v=[](const idVec3 &a) { return dynamic_light::Vector{a.x,a.y,a.z}; };
  return dynamic_light::ApplyFixtureBeam(edit.flashlight,
      v(p.pointLight?p.axis[0]:p.target*p.axis),
      v(p.pointLight?-p.axis[1]:p.right*p.axis),
      v(p.pointLight?p.axis[2]:p.up*p.axis),edit.beamRange,fixed,row);
}

bool Apply(Snapshot &snapshot, const idLight &light, const renderLight_s &params,
           NativeSphereLight &row, CompiledLightFrame &frame,
           const std::array<float,3> &fixedRadiance) {
  if (!snapshot.entries || (snapshot.entries->empty() && snapshot.previewSpawn == -1 && !snapshot.collectSources)) return true;
  const auto *name = AuthoredName(light);
  if (!name) return true;
  if (snapshot.collectSources) snapshot.sourceNames.emplace_back(name);
  const auto it = snapshot.entries->find(name);
  const auto *edit = snapshot.previewSpawn == gameLocal.GetSpawnId(&light) && snapshot.previewName == name
      ? &snapshot.preview : it != snapshot.entries->end() ? &it->second : nullptr;
  if (!edit) return true;
  if (edit->disabled || !edit->IsPlanar()) {
    if (edit->IsFlashlight() && !edit->disabled) {
      if (!ProjectBeam(params,*edit,fixedRadiance,row)) {
        if (edit==&snapshot.preview) snapshot.feedback.reason="Invalid beam axes or profile. Stock light retained.";
        return true;
      }
    } else if (!ApplySimpleFixture(*edit,row,fixedRadiance)) return false;
    if (!edit->disabled && edit->shape == PtShape::Sphere) {
      const idVec3 delta = idVec3(edit->offset[0],edit->offset[1],edit->offset[2])*params.axis;
      for (int j=0;j<3;++j) row.origin[j]+=delta[j];
    }
    if (edit == &snapshot.preview) {
      snapshot.applied = true;
      if (edit->HasOverride()) frame.previewRow = uint32_t(frame.rows.size());
    }
    return true;
  }
  Pose pose;
  if (!Transform(params, *edit, pose)) return false;
  if (!GridFits(*edit,row.identity.slot,snapshot.extraLimit-snapshot.extraRows.size())) {
    if (snapshot.batch) snapshot.batchOverflow=true; // Includes pre-existing grids later in slot order.
    if (edit == &snapshot.preview) snapshot.feedback.reason = "Grid exceeds the available native light budget. Stock light retained.";
    return true;
  }
  if (snapshot.inspectSpawn != -1 && snapshot.inspectSpawn == gameLocal.GetSpawnId(&light)) {
    for (int i=0;i<edit->Count();++i) {
      Pose cell=pose;
      cell.center+=pose.u*edit->X(i)+pose.v*edit->Y(i);
      if (ClipsGeometry(cell,*edit)) snapshot.clips |= uint64_t(1)<<i;
    }
  }
  if (edit == &snapshot.preview) frame.previewRow = uint32_t(frame.rows.size());
  if (!edit->artwork.empty()) {
    const bool batch=snapshot.batch && snapshot.batch->count(name);
    if (batch) frame.previewArtwork+=edit->artwork.size();
    if (snapshot.artworkKeys) {
      const auto key=snapshot.artworkKeys->find(edit->artworkKey);
      if (key!=snapshot.artworkKeys->end() && key->second)
        for (const auto &quad:edit->artwork)
          frame.fixturePanels.push_back({quad,uint32_t(frame.rows.size()),{},key->second,
              batch?gameLocal.GetSpawnId(&light):-1,preset::Switched(edit->artworkKey)});
    }
  }
  if (!edit->muteLinked.empty() && params.referenceSound) {
    // Resolve under the same joined capture as both analytic rows. Never
    // persist slots or emitter pointers across a load or handle reuse.
    const auto *entity = gameLocal.FindEntity(edit->muteLinked.c_str());
    if (entity && entity != &light && entity->IsType(idLight::Type) &&
        entity->GetSoundEmitter() == params.referenceSound) {
      const auto &partner = *static_cast<const idLight *>(entity);
      const auto *authored = AuthoredName(partner);
      if (authored && edit->muteLinked == authored && partner.GetLightDefHandle() >= 0)
        snapshot.links.push_back({uint32_t(partner.GetLightDefHandle()),
            uint32_t(partner.entityNumber),uint32_t(frame.rows.size())});
    }
  }
  if (edit->pairPanel) {
    if (edit == &snapshot.preview) frame.previewPanel = uint32_t(frame.fixturePanels.size());
    frame.fixturePanels.push_back({Corners(pose,*edit),uint32_t(frame.rows.size()),row});
  }
  row.origin = {pose.center.x, pose.center.y, pose.center.z};
  row.rectangle = {{pose.normal.x, pose.normal.y, pose.normal.z},
                   edit->width, edit->Height(), pose.twist, edit->depth};
  if (snapshot.batch && snapshot.batch->count(name)) ++snapshot.appliedBatch;
  row.rectangle.disc = edit->Disc();
  row.rectangle.beam = edit->beamWord;
  if (edit == &snapshot.preview) snapshot.applied = true;
  if (!ScaleFixture(row,edit->CellIntensity(),edit->legacyPower ? nullptr : &fixedRadiance)) return false;
  if (edit->Count()>1) {
    const std::array<float,3> u{pose.u.x,pose.u.y,pose.u.z},v{pose.v.x,pose.v.y,pose.v.z};
    for (int i=1;i<edit->Count();++i)
      snapshot.extraRows.push_back(GridCell(row,*edit,i,u,v));
    row=GridCell(row,*edit,0,u,v);
  }
  return true;
}
}

namespace {
bool MarkerOff(const fixture::Snapshot &s, const idLight &light) {
  if (!s.entries) return false;
  if (s.previewSpawn != -1 && s.previewSpawn == gameLocal.GetSpawnId(&light) &&
      s.previewName == light.GetName()) return s.preview.Off();
  const auto it = s.entries->find(light.GetName());
  return it != s.entries->end() && it->second.Off();
}
constexpr ImU32 OffColor = IM_COL32(255,55,55,255);

struct MarkerView {
  const renderView_t &view;
  ImGuiViewport *vp = ImGui::GetMainViewport();
  ImDrawList *draw = ImGui::GetBackgroundDrawList(vp);
  float tx = idMath::Tan(DEG2RAD(view.fov_x)*.5f), ty = idMath::Tan(DEG2RAD(view.fov_y)*.5f);

  fixture::Point Camera(const idVec3 &world) const {
    const auto d = world-view.vieworg;
    return {-(d*view.viewaxis[1])/tx,-(d*view.viewaxis[2])/ty,d*view.viewaxis[0]};
  }
  ImVec2 Screen(const fixture::Point &uv) const {
    return ImVec2(vp->Pos.x+uv[0]*vp->Size.x,vp->Pos.y+uv[1]*vp->Size.y);
  }
  void Line(fixture::Point a,fixture::Point b,ImU32 color,float width=1.5f) const {
    if (!fixture::ProjectEdge(a,b)) return;
    draw->AddLine(Screen(a),Screen(b),IM_COL32(0,0,0,195),width+2.f);
    draw->AddLine(Screen(a),Screen(b),color,width);
  }
  bool Origins(const idLight &light, const idVec3 *aperture=nullptr, ImVec2 *anchor=nullptr) const {
    const auto &params = light.GetRenderLight();
    const auto start = Camera(light.GetEditOrigin());
    Line(Camera(light.GetPhysics()->GetOrigin()),start,IM_COL32(164,185,255,215));
    // Match GameEdit and R_DeriveLightData, including the rotated light_center.
    idVec3 end = params.origin + params.axis*params.lightCenter;
    if (params.parallel) {
      idVec3 dir = params.lightCenter;
      if (!dir.Normalize()) dir.Set(0,0,1);
      end = params.origin + dir*100000.f;
    }
    auto tip = Camera(end);
    if (aperture) Line(tip,Camera(*aperture),IM_COL32(90,220,255,245));
    const auto yellow = IM_COL32(255,222,50,255);
    Line(start,tip,yellow,2.f);
    auto other = tip;
    if (!params.parallel && fixture::ProjectEdge(tip,other)) {
      if (anchor) *anchor=Screen(tip);
      draw->AddCircleFilled(Screen(tip),5.f,IM_COL32(0,0,0,215));
      draw->AddCircleFilled(Screen(tip),3.f,yellow);
      return true;
    }
    return false;
  }
  void Sphere(const idVec3 &origin, float radius) const {
    for (int plane=0;plane<3;++plane) {
      auto previous=Camera(origin);
      for (int j=0;j<=48;++j) {
        const float angle = j * (idMath::TWO_PI/48.f);
        idVec3 point=origin;
        point[plane]+=radius*idMath::Cos(angle);
        point[(plane+1)%3]+=radius*idMath::Sin(angle);
        const auto next=Camera(point);
        if (j) Line(previous,next,IM_COL32(62,224,255,240));
        previous=next;
      }
    }
  }
  void Cube(const idVec3 &origin, ImU32 color) const {
    fixture::Point v[8];
    for (int i=0;i<8;++i) {
      v[i]=Camera(origin+idVec3(i&1 ? 8 : -8,i&2 ? 8 : -8,i&4 ? 8 : -8));
      for (int bit=1;bit<=4;bit*=2)
        if (i&bit) Line(v[i^bit],v[i],color);
    }
  }
};
}

void DrawPtOrigins(void *pointer,const idVec3 *aperture,float radius,const float *offset) {
  renderView_t view;
  if (!gameEdit->PlayerGetRenderView(view) || !(view.fov_x>0 && view.fov_x<179 &&
      view.fov_y>0 && view.fov_y<179)) return;
  std::lock_guard<std::mutex> lock(fixture::fixtureMutex);
  if (const auto *light = fixture::Selection(pointer)) {
    const MarkerView marker{view};
    marker.Origins(*light,aperture);
    marker.Cube(light->GetEditOrigin(),MarkerOff(fixture::profile.snapshot,*light) ?
        OffColor : IM_COL32(100,255,160,230));
    if (radius > 0 && !light->GetRenderLight().parallel) {
      const auto &p = light->GetRenderLight();
      idVec3 center=p.origin+p.axis*p.lightCenter;
      if (offset) {
        const auto old=center;
        center+=idVec3(offset[0],offset[1],offset[2])*p.axis;
        marker.Line(marker.Camera(old),marker.Camera(center),IM_COL32(90,220,255,245));
      }
      marker.Sphere(center,radius);
    }
  }
}

bool DrawPtFixtureBeam(PtFixtureEdit &edit) {
  using namespace dynamic_light;
  auto &p=edit.flashlight;
  bool changed=false;
  int lens=p.mode==Focused?1:0;
  if (ImGui::Combo("Lens",&lens,"Circular\0Hotspot + spill\0")) {
    p.mode=lens?Focused:Circular;
    changed=true;
  }
  changed|=ImGui::DragFloat("Range",&edit.beamRange,1,16,8192,"%.1f",ImGuiSliderFlags_AlwaysClamp);
  {
    std::lock_guard<std::mutex> lock(editorMutex);
    const auto saved=editor.saved.find(editor.key);
    if (saved!=editor.saved.end() && (saved->second.mode==Circular || saved->second.mode==Focused) &&
        ImGui::Button("Copy saved player lens")) {
      const auto angles=p.angles,offset=p.offset;
      p=saved->second;
      p.angles=angles;
      p.offset=offset;
      changed=true;
    }
  }
  ImGui::TextWrapped("Follows the native target, or local +X for a point light. Cyan shows spill, gold shows hotspot.");
  return DrawLens(p) || changed;
}

void DrawPtBeamGuide(void *pointer,const PtFixtureEdit &edit) {
  renderView_t view;
  if (!gameEdit->PlayerGetRenderView(view) || !(view.fov_x>0 && view.fov_x<179 &&
      view.fov_y>0 && view.fov_y<179)) return;
  std::lock_guard<std::mutex> lock(fixture::fixtureMutex);
  const auto *light=fixture::Selection(pointer);
  if (!light) return;
  const auto &p=light->GetRenderLight();
  const auto origin=p.origin+p.axis*p.lightCenter;
  NativeSphereLight row;
  row.origin={origin.x,origin.y,origin.z};
  if (!fixture::ProjectBeam(p,edit,{},row)) return;
  const auto vec=[](const auto &a) { return idVec3(a[0],a[1],a[2]); };
  const auto center=vec(row.origin), axis=vec(row.projector.axis);
  const MarkerView marker{view};
  marker.Origins(*light,&center);
  marker.Sphere(center,row.emitterRadius);
  const float length=std::min(80.f,edit.beamRange);
  const auto end=center+axis*length;
  idVec3 u,v;
  axis.NormalVectors(u,v);
  auto ring=[&](float slope,ImU32 color) {
    const float r=length*slope;
    auto last=marker.Camera(end+u*r);
    for (int i=1;i<=32;++i) {
      const float t=i*(idMath::TWO_PI/32.f);
      const auto next=marker.Camera(end+(u*idMath::Cos(t)+v*idMath::Sin(t))*r);
      marker.Line(last,next,color);
      if (!(i%8)) marker.Line(marker.Camera(center),next,color);
      last=next;
    }
  };
  ring(row.projector.slope,IM_COL32(90,220,255,225));
  if (edit.flashlight.mode==dynamic_light::Focused)
    ring(std::tan(edit.flashlight.profile.hotspot*.00872664626f),IM_COL32(255,220,90,245));
}

void ClosePtFixturePresets() {
  dynamic_light::Close();
  std::lock_guard<std::mutex> lock(fixture::fixtureMutex);
  fixture::match::Discard();
  fixture::ResetMatch();
}

// A temporary unbound key lets normal noclip movement and mouse look run.
// No command bindings, primary-fire actions or editor selection are changed.
namespace {
bool InspectionButton() {
  const int key=fixture::probe::FreeKey();
  ImGui::BeginDisabled(key<0);
  const bool pressed=ImGui::Button("Fly & mark surfaces",ImVec2(-1,0));
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    ImGui::SetTooltip("%s",key<0?"No free inspection key.":"Save object and material reports, including rejected surfaces.");
  if (pressed && key>=0) {
    auto &s=fixture::probe::session;
    s={};s.key=key;
    s.message="Aim at any surface, including rejected ones.";
    return true;
  }
  return false;
}
bool DrawInspection(const renderView_t &view,bool &open) {
  using namespace fixture::probe;
  if (open) session={};
  if (session.key<0) return false;
  if (*idKeyInput::GetBinding(session.key)) {session={};open=true;return false;}
  if (session.trigger.Press(idKeyInput::IsDown(session.key),
          !session.pending && !console->Active() && !ImGui::GetIO().WantTextInput)) {
    session.eye=fixture::match::P(view.vieworg);
    session.ray=fixture::match::P(view.viewaxis[0]);
    session.pending=true;
  }
  const MarkerView marker{view};
  auto *vp=marker.vp;
  auto *draw=marker.draw;
  const ImVec2 aim(vp->Pos.x+vp->Size.x*.5f,vp->Pos.y+vp->Size.y*.5f);
  const auto color=IM_COL32(110,236,255,255);
  draw->AddCircle(aim,8,IM_COL32_BLACK,20,4);
  draw->AddCircle(aim,8,color,20,2);
  draw->AddCircleFilled(aim,1.5f,color);
  char line[256];
  std::snprintf(line,sizeof(line),"[%s] Mark surface     %d saved     Console: editLights find",
      idKeyInput::KeyNumToString(keyNum_t(session.key)),session.saved);
  const float x=vp->Pos.x+16,y=vp->Pos.y+18,h=ImGui::GetTextLineHeightWithSpacing();
  const char *status=session.pending?"Inspecting...":session.message.c_str();
  const float width=std::max(ImGui::CalcTextSize(line).x,ImGui::CalcTextSize(status).x);
  draw->AddRectFilled(ImVec2(x-7,y-6),ImVec2(x+width+7,y+h*2+3),IM_COL32(0,0,0,220),4);
  draw->AddText(ImVec2(x,y),color,line);
  draw->AddText(ImVec2(x,y+h),IM_COL32_WHITE,status);
  return true;
}
}

#include "PtFixturePresetEditor.inl"

// Only called from the synchronous EDITOR_LIGHT UI, with no active light
// dialog. No entity pointers are retained between calls or across map loads.
void DrawPtLightFinder(bool &open) {
  if (!(com_editors & EDITOR_LIGHT) || !r_pt.GetBool() || !gameRenderWorld ||
      !gameLocal.editEntities || !gameLocal.GetLocalPlayer()) return;
  renderView_t view;
  if (!gameEdit->PlayerGetRenderView(view) || !(view.fov_x > 0 && view.fov_x < 179 &&
      view.fov_y > 0 && view.fov_y < 179)) return;

  struct Item {
    idLight *light;
    float distance;
    bool off;
    idVec3 origin;
  };
  static char filter[128] = {};
  if (!open) filter[0] = 0;
  fixture::Snapshot markers;
  {
    std::lock_guard<std::mutex> lock(fixture::fixtureMutex);
    if (fixture::Load()) markers=fixture::profile.snapshot;
    if (DrawInspection(view,open)) return;
  }
  if (open && dynamic_light::Draw()) return;
  if (open && DrawFixturePresets(view,open)) return;
  std::vector<Item> lights;
  ImGuiViewport *vp = ImGui::GetMainViewport();
  const MarkerView marker{view};
  for (auto *ent = gameLocal.spawnedEntities.Next(); ent; ent = ent->spawnNode.Next()) {
    if (ent->GetType() != &idLight::Type || !gameLocal.editEntities->EntityIsSelectable(ent)) continue;
    auto *light = static_cast<idLight *>(ent);
    const char *name = fixture::AuthoredName(*light);
    if (!name || !fixture::ValidName(name)) continue;
    const auto delta = light->GetEditOrigin() - view.vieworg;
    const float dist = delta.Length();
    if (!std::isfinite(dist) || (!open && dist > 512.f)) continue;
    lights.push_back({light,dist,MarkerOff(markers,*light),light->GetEditOrigin()});
  }
  std::sort(lights.begin(),lights.end(),[](const Item &a,const Item &b) {
    return a.distance != b.distance ? a.distance < b.distance :
        a.light->entityNumber < b.light->entityNumber;
  });

  idLight *picked = nullptr, *hover = nullptr;
  if (open) {
    ImGui::SetNextWindowSize(ImVec2(330,355),ImGuiCond_FirstUseEver);
    if (ImGui::Begin("PT light finder",&open)) {
      if (ImGui::Button("Dynamic lights...",ImVec2(-1,0))) dynamic_light::Open();
      if (ImGui::Button("Texture presets...",ImVec2(-1,0))) {
        std::lock_guard<std::mutex> lock(fixture::fixtureMutex);
        if (fixture::profile.readable) fixture::match::Open();
      }
      {
        std::lock_guard<std::mutex> lock(fixture::fixtureMutex);
        if (InspectionButton()) open=false;
      }
      ImGui::TextWrapped("Click a cube, a yellow light origin or a name. Close to fly and aim.");
      ImGui::SetNextItemWidth(-1.f);
      ImGui::InputTextWithHint("##lightFilter","Filter by light name",filter,sizeof(filter));
      ImGui::TextDisabled("%d map lights, nearest first",int(lights.size()));
      if (ImGui::BeginChild("##lights")) {
        for (const auto &item : lights) {
          const auto *name = item.light->GetName();
          if (*filter && idStr::FindText(name,filter,false) < 0) continue;
          char label[320];
          const auto &p=item.light->GetRenderLight();
          std::snprintf(label,sizeof(label),"%s%s   %s (%.0f)###light%d",item.off ? "[OFF] " : "",name,
              p.parallel?"parallel":p.pointLight?"point":"projected",item.distance,item.light->entityNumber);
          if (ImGui::Selectable(label))
            picked = item.light;
          if (ImGui::IsItemHovered()) hover = item.light;
        }
      }
      ImGui::EndChild();
    }
    ImGui::End();
  }

  const auto mouse = ImGui::GetMousePos();
  const bool canPick = open && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) &&
      !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(1);
  const auto aim = open ? mouse : ImVec2(vp->Pos.x+.5f*vp->Size.x,vp->Pos.y+.5f*vp->Size.y);
  const auto ray = view.viewaxis[0] +
      view.viewaxis[1]*((1-2*(aim.x-vp->Pos.x)/vp->Size.x)*marker.tx) +
      view.viewaxis[2]*((1-2*(aim.y-vp->Pos.y)/vp->Size.y)*marker.ty);
  const Item *focus = nullptr;
  ImVec2 p;
  float best = 1.e30f;
  for (auto it = lights.rbegin(); it != lights.rend(); ++it) {
    const auto &item = *it;
    if ((open && *filter && idStr::FindText(item.light->GetName(),filter,false) < 0) ||
        (item.distance > 512.f && item.light != hover && !(open && *filter))) continue;
    ImVec2 tip;
    const bool tipVisible=marker.Origins(*item.light,nullptr,&tip);
    marker.Cube(item.origin,item.off ? OffColor : IM_COL32(100,255,160,245));
    auto center=marker.Camera(item.origin), copy=center;
    const bool visible=fixture::ProjectEdge(center,copy);
    auto pos=visible ? marker.Screen(center) : aim;
    float hit=0;
    const bool onBox=idBounds(item.origin).Expand(8).RayIntersection(view.vieworg,ray,hit) && hit>0;
    const auto distance2 = [&](ImVec2 pt) {
      const float dx=pt.x-aim.x,dy=pt.y-aim.y;
      return dx*dx+dy*dy;
    };
    float score=visible ? distance2(pos) : 1.e30f;
    if (tipVisible && (!visible || (!hover && distance2(tip)<score))) {
      score=distance2(tip);
      pos=tip;
    }
    if (hover ? item.light==hover && (visible || tipVisible) :
        ((!open || canPick) && (onBox || score<=121.f) && score<=best)) {
      focus=&item;
      best=score;
      p=pos;
    }
  }
  if (focus) {
    marker.Cube(focus->origin,focus->off ? OffColor : IM_COL32(255,195,60,255));
    marker.draw->AddCircle(p,8.f,IM_COL32(255,195,60,255),16,2.f);
    auto *draw = marker.draw;
    char label[320];
    std::snprintf(label,sizeof(label),"%s%s  %.0f units",focus->off ? "[OFF] " : "",focus->light->GetName(),focus->distance);
    const auto size = ImGui::CalcTextSize(label);
    const float x = std::max(vp->Pos.x+4,std::min(p.x+14,vp->Pos.x+vp->Size.x-size.x-4));
    const float y = std::max(vp->Pos.y+3,std::min(p.y-size.y*.5f,vp->Pos.y+vp->Size.y-size.y-3));
    draw->AddRectFilled(ImVec2(x-4,y-3),ImVec2(x+size.x+4,y+size.y+3),IM_COL32(0,0,0,210),3.f);
    draw->AddText(ImVec2(x,y),IM_COL32_WHITE,label);
    if (canPick && !hover && ImGui::IsMouseClicked(0)) picked = focus->light;
  }
  if (picked) {
    gameLocal.editEntities->ClearSelectedEntities();
    gameLocal.editEntities->AddSelectedEntity(picked);
    picked->ShowEditingDialog();
  }
}

// Two native lights may occupy exactly the same pick position. Offer
// direct selection by joint without storing entity pointers between frames.
void DrawPtJointLights(void *pointer) {
  idLight *picked=nullptr;
  {
    std::lock_guard<std::mutex> lock(fixture::fixtureMutex);
    const auto *light=fixture::Selection(pointer);
    if (!light || !light->GetBindMaster() || light->GetBindJoint()==INVALID_JOINT ||
        !gameLocal.editEntities) return;
    for (auto *ent=gameLocal.spawnedEntities.Next();ent;ent=ent->spawnNode.Next()) {
      if (ent==light || ent->GetType()!=&idLight::Type || ent->GetBindMaster()!=light->GetBindMaster() ||
          ent->GetBindJoint()!=light->GetBindJoint() || !gameLocal.editEntities->EntityIsSelectable(ent)) continue;
      auto *other=static_cast<idLight *>(ent);
      const char *name=fixture::AuthoredName(*other);
      if (!name || !fixture::ValidName(name)) continue;
      ImGui::Text("Same joint (%s)",other->GetRenderLight().pointLight?"point":"projected");
      ImGui::SameLine();
      if (ImGui::Button(name)) picked=other;
    }
  }
  if (picked) {
    gameLocal.editEntities->ClearSelectedEntities();
    gameLocal.editEntities->AddSelectedEntity(picked);
    picked->ShowEditingDialog();
  }
}

void ResetPtFixtures() {
  dynamic_light::Clear();
  std::lock_guard<std::mutex> lock(fixture::fixtureMutex);
  fixture::ResetMatch();
  fixture::probe::session={};
  fixture::profile = {};
}

bool ReadPtFixture(void *pointer, PtFixtureEdit &edit, bool newSelection) {
  using namespace fixture;
  std::lock_guard<std::mutex> lock(fixtureMutex);
  if (newSelection) { fixture::match::Discard(); fixture::ResetMatch(); }
  edit = {};
  if (!r_pt.GetBool() || !Load()) return false;
  const auto *light = Selection(pointer, newSelection);
  if (!light) return false;
  const auto &rows = *profile.snapshot.entries;
  const auto it = rows.find(light->GetName());
  if (it != rows.end()) edit = it->second;
  return true;
}

bool PreviewPtFixture(void *pointer, const PtFixtureEdit &edit) {
  using namespace fixture;
  std::lock_guard<std::mutex> lock(fixtureMutex);
  const auto *light = Selection(pointer);
  if (!light || !profile.readable || !CheckEdit(*light,edit)) return false;
  auto &s = profile.snapshot;
  s.previewName = light->GetName();
  s.previewSpawn = profile.selected;
  s.preview = ActiveEdit(edit);
  profile.feedback = {};
  s.revision = ++revision;
  return true;
}

PtFixtureFeedback PtFixturePreviewState() {
  std::lock_guard<std::mutex> lock(fixture::fixtureMutex);
  return fixture::profile.feedback;
}

void CancelPtFixturePreview() {
  using namespace fixture;
  std::lock_guard<std::mutex> lock(fixtureMutex);
  auto &s = profile.snapshot;
  if (s.previewSpawn == -1) return;
  s.previewSpawn = -1;
  s.previewName.clear();
  s.revision = ++revision;
}

bool SavePtFixture(void *pointer, const PtFixtureEdit &edit) {
  using namespace fixture;
  std::lock_guard<std::mutex> lock(fixtureMutex);
  const auto *light = Selection(pointer);
  if (!light || !profile.readable || !CheckEdit(*light,edit) || ProfilePath() != profile.relative ||
      profile.saveRoot != cvarSystem->GetCVarString("fs_savepath")) return false;
  // Removal must still work if the selected light is no longer admitted.
  if (profile.snapshot.previewSpawn != profile.selected ||
      profile.snapshot.previewName != light->GetName()) return false;
  if (edit.shape != profile.snapshot.preview.shape || edit.disabled != profile.snapshot.preview.disabled ||
      !PtFixtureReadyToSave(profile.snapshot.preview,profile.feedback)) return false;
  auto rows = std::make_shared<Table>(*profile.snapshot.entries);
  if (edit.HasOverride()) (*rows)[light->GetName()] = profile.snapshot.preview;
  else rows->erase(light->GetName());
  if (rows->size() > MaxEntries || !ValidLinks(*rows)) return false;
  auto text = Encode(*rows);
  if (!connected::WriteMaterialText(profile.relative, profile.disk, text)) return false;
  profile.disk = std::move(text);
  profile.snapshot.entries = std::move(rows);
  profile.snapshot.revision = ++revision;
  return true;
}

bool PtFixtureBasis(void *pointer, idVec3 &origin, idMat3 &axis, char *sharedSound, int capacity, bool sphere) {
  using namespace fixture;
  std::lock_guard<std::mutex> lock(fixtureMutex);
  const auto *light = Selection(pointer);
  if (!light) return false;
  const auto &params = light->GetRenderLight();
  origin = params.origin;
  if (sphere) {
    if (params.parallel) return false;
    origin += params.axis*params.lightCenter;
  }
  axis = params.axis;
  // Resolve the optional linked emitter by live identity, never by a name
  // heuristic. Only the name is copied back to the editor.
  if (sharedSound && capacity > 0) {
    *sharedSound = 0;
    if (params.referenceSound && params.referenceSound != light->GetSoundEmitter()) {
      for (auto *ent = gameLocal.spawnedEntities.Next(); ent; ent = ent->spawnNode.Next()) {
        if (ent->IsType(idLight::Type) && ent->GetSoundEmitter() == params.referenceSound) {
          idStr::Copynz(sharedSound,ent->GetName(),capacity);
          break;
        }
      }
    }
  }
  return true;
}

bool PtFixtureGuide(void *pointer, const PtFixtureEdit &edit, idVec3 points[6], uint64_t &clips) {
  using namespace fixture;
  std::lock_guard<std::mutex> lock(fixtureMutex);
  const auto *light = Selection(pointer);
  Pose p;
  if (!light || !Valid(edit) || !Transform(light->GetRenderLight(), edit, p)) return false;
  const auto u = p.u * (.5f * edit.width), v = p.v * (.5f * edit.Height());
  if (edit.Count()==1 || profile.checked!=profile.selected || profile.checkedRevision!=profile.snapshot.revision)
    profile.inspect = profile.selected;
  // Dragging can publish a new pose every UI frame. Keep the last joined
  // result for one edit of this same spawn while the next check is pending.
  const auto &snapshot = profile.snapshot;
  clips = profile.checked == profile.selected &&
      (profile.checkedRevision == snapshot.revision ||
       (snapshot.previewSpawn == profile.selected && profile.checkedRevision+1 == snapshot.revision)) ? profile.clips : 0;
  points[0] = p.center - u - v;
  points[1] = p.center + u - v;
  points[2] = p.center + u + v;
  points[3] = p.center - u + v;
  points[4] = p.center;
  points[5] = p.center + p.normal * 12.f;
  return true;
}
}
