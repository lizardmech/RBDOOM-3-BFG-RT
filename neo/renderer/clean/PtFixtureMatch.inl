// SPDX-License-Identifier: GPL-3.0-or-later
// Included inside renderer_clean::fixture's private namespace.
// Only the joined capture can read model geometry. The editor keeps values.
namespace match {
using namespace preset;
constexpr char File[]="pt/lights/presets.txt";
enum class Request { None, Pick, Scan, PickedOnly, Catalog, Quick, Level };
struct Result {
  Face face;
  Match match;
  std::string key;
  Rule rule;
};
struct Proposal {
  PtFixtureEdit edit;
  int spawn=-1;
  Point origin{};
  idVec3 base;
  idMat3 axis;
  SavedKind saved=SavedKind::New;
  std::string key;
};
struct Session {
  bool open=false, selecting=false, readable=false, captured=false;
  bool linkArtwork=true,skipOff=false;
  size_t expected=0,resolved=0;
  PanelBatch links;
  bool received=false;
  size_t keptLit=0;
  bool CanApply() const {return captured && (!expected || (received && resolved==expected));}
  Request request=Request::None;
  std::optional<std::string> disk;
  Library library;
  std::string key, status, selected;
  char filter[128]{};
  Rule rule;
  Point eye{},ray{};
  std::map<std::string,int> catalog;
  std::vector<Result> results;
  std::vector<Source> sources;
  std::map<std::string,Proposal> proposals;
  std::shared_ptr<const Table> scanned,before,updates,combined;
  std::set<std::string> checked;
  bool includeNew=false,level=false,linkOnly=false,previewLinksOnly=false,scrollToPick=false;
  uint64_t epoch=0;
  std::optional<Aperture> picked;
  std::set<std::string> stretched;
  int rejected=0;
} ui;

Point P(const idVec3 &a) {return {a.x,a.y,a.z};}
idVec3 V(const Point &a) {return idVec3(a[0],a[1],a[2]);}
void Discard() {
  if (ui.updates) profile.snapshot.revision=++revision;
  ui.before.reset();ui.updates.reset();ui.combined.reset();ui.captured=false;
  ui.links.clear();ui.received=false;ui.keptLit=0;ui.previewLinksOnly=false;
}
void Invalidate() {
  Discard();
  ui.results.clear();ui.proposals.clear();ui.sources.clear();ui.selected.clear();
  ui.request=Request::None;ui.scanned.reset();ui.checked.clear();ui.level=false;
}
void Select(const std::string &key) {
  Invalidate();
  ui.key=key;ui.picked.reset();
  const auto it=ui.library.find(key);
  ui.rule=it!=ui.library.end()?it->second:Rule{};
  if (it==ui.library.end() && ui.stretched.count(key)) ui.rule.disc=false;
  ui.status=it!=ui.library.end()?"Loaded global preset.":"New preset. Choose a shape, then scan.";
}
void Open() {
  ui={};ui.open=true;
  ui.disk=connected::ReadMaterialFile(File,MaxBytes);
  ui.readable=!ui.disk || ReadLibrary(*ui.disk,ui.library);
  ui.request=Request::Catalog;
}
bool Store(bool remove) {
  auto next=ui.library;
  if (remove) next.erase(ui.key); else next[ui.key]=ui.rule;
  auto bytes=WriteLibrary(next);
  Library check;
  if (!ui.readable || !ReadLibrary(bytes,check) || !connected::WriteMaterialText(File,ui.disk,bytes)) {
    ui.status="Could not save presets. Check the file and reopen this panel.";return false;
  }
  Invalidate();ui.library.swap(next);ui.disk=std::move(bytes);
  ui.status=remove?"Preset deleted. Map overrides unchanged.":"Saved across maps. Scan to apply here.";
  return true;
}

// A fixed additive image, or a rigid prop with two mutually exclusive
// images on the same UVs. The renderer still evaluates the native switch.
std::string StageKey(const idMaterial &m,MaterialSurfaceClassifier &classifier) {
  const auto &c=classifier.Classify(&m);
  if (!c.IsDrawableSolid() || !c.emissiveEnabled || !c.emissive || c.emissiveStage<0 ||
      c.emissiveStage>=m.GetNumStages() || c.hasPrimaryUv || c.twoSided) return {};
  const auto *stage=m.GetStage(c.emissiveStage);
  if (!stage || stage->lighting!=SL_AMBIENT || stage->texture.image!=c.emissive ||
      stage->texture.texgen!=TG_EXPLICIT || stage->texture.hasMatrix || stage->texture.cinematic ||
      stage->newStage || stage->stencilStage || stage->hasAlphaTest || c.emissive->IsDefaulted()) return {};
  const int condition=stage->conditionRegister;
  if (condition<0 || condition>=m.GetNumRegisters() || stage->texture.dynamic!=DI_STATIC ||
      stage->texture.dynamicFrameCount>0) return {};
  int ambient=0;
  for (int i=0;i<m.GetNumStages();++i) {
    const auto *s=m.GetStage(i);
    if (!s || s->texture.hasMatrix) return {};
    if (s->lighting==SL_AMBIENT) ++ambient;
  }
  if (ambient==2) {
    const auto layers=FindLayeredEmission(m,c,true);
    if (layers.stages.size()!=2 || layers.stages[0]!=c.emissiveStage || layers.images[0]!=c.emissive) return {};
    Branch b[2];
    for (int i=0;i<2;++i) {
      auto &branch=b[i];
      branch.stage=layers.stages[i];
      const auto *image=layers.images[i];
      if (!image || image->IsDefaulted() || image->GetDeclaredRepeat()!=TR_REPEAT ||
          !m.CleanReadEntityParmComparison(m.GetStage(branch.stage)->conditionRegister,
              branch.parm,branch.value,branch.equal)) return {};
      branch.image=image->GetName();
    }
    return SwitchKey(m.GetName(),b[0],b[1]);
  }
  if (ambient!=1) return {};
  float enabled=0;
  if (const auto *values=m.ConstantRegisters()) enabled=values[condition];
  else if (!m.ReadLiteralRegister(condition,enabled)) return {};
  if (!std::isfinite(enabled) || enabled==0) return {};
  return BindingKey(m.GetName(),c.emissiveStage,c.emissive->GetName());
}
bool RepeatingImage(const idMaterial &material,MaterialSurfaceClassifier &classifier) {
  const auto *image=classifier.Classify(&material).emissive;
  return image && image->GetDeclaredRepeat()==TR_REPEAT;
}
bool LineClear(const idRenderWorldLocal &world,Point start,Point end) {
  if (!world.areaNodes) return false;
  modelTrace_t trace;
  return world.PointInArea(V(start))>=0 && world.PointInArea(V(end))>=0 &&
      !world.FastWorldTrace(trace,V(start),V(end));
}
bool StaticOwner(const idEntity &owner) {
  return !owner.IsBound() && !owner.IsHidden() && owner.GetPhysics() &&
      owner.GetPhysics()->GetType()==&idPhysics_Static::Type;
}
bool Locate(const idLight &light,Fit &fit) {
  const auto &p=light.GetRenderLight();
  const auto inverse=p.axis.Transpose();
  auto &e=fit.edit;
  const auto delta=(V(fit.pose.center)-p.origin)*inverse;
  const auto angles=(idMat3(V(fit.pose.n),V(fit.pose.u),V(fit.pose.v))*inverse).ToAngles();
  for (int i=0;i<3;++i) { e.offset[i]=delta[i]; e.angles[i]=angles[i]; }
  Pose pose;
  return Valid(e) && Transform(p,e,pose) && (pose.center-V(fit.pose.center)).Length()<.02f &&
      pose.normal*V(fit.pose.n)>.9999f && pose.u*V(fit.pose.u)>.9999f;
}
void Preview(bool single,bool replace,bool review=false);
void QueueScan(Request request) {
  Invalidate();ui.selecting=false;ui.request=request;
}
void Scan(const Snapshot &s) {
  const auto action=ui.request;
  Invalidate();
  auto *world=dynamic_cast<const idRenderWorldLocal *>(gameRenderWorld);
  if (!world || !s.entries) {ui.status="No active world.";return;}
  ui.catalog.clear();ui.stretched.clear();ui.rejected=0;
  ui.epoch=NativeDeclEpoch121::bulk.load();
  float nearest=1.e20f;
  std::string picked;
  Aperture pickedFace{};
  MaterialSurfaceClassifier classifier;
  ui.level=action==Request::Level;
  std::map<std::string,std::vector<Face>> faces;
  size_t total=0;
  for (int slot=0;slot<world->CleanEntityDefCount();++slot) {
    const auto *def=world->ReadCleanEntityDef(slot);
    if (!def) continue;
    const auto &e=def->ReadCleanParms();
    if (!e.hModel || e.callback || typeid(*e.hModel)!=typeid(idRenderModelStatic) ||
        e.weaponDepthHack || e.suppressSurfaceInViewID || e.allowSurfaceInViewID) continue;
    const auto *model=static_cast<const idRenderModelStatic *>(e.hModel);
    if (!model->IsStaticWorldModel()) {
      auto *owner=e.entityNum>=0 && e.entityNum<MAX_GENTITIES ? gameLocal.entities[e.entityNum]:nullptr;
      if (!owner || owner->GetModelDefHandle()!=slot || !StaticOwner(*owner)) continue;
    }
    for (int j=0;j<model->NumSurfaces();++j) {
      const auto surf=model->ReadCleanSurface(j);
      const auto tri=surf.Geometry();
      if (!tri || tri.HasJoints() || !tri.Vertices() || !tri.Indices()) continue;
      const auto *m=NativeEffectiveMaterial(e,surf.Shader());
      if (!m || m->Deform()!=DFRM_NONE) continue;
      const auto key=StageKey(*m,classifier);
      if (key.empty() || (model->IsStaticWorldModel() && Switched(key))) continue;
      auto read=[&](int idx,Point &p,ST &st) {
        const auto &v=tri.Vertices()[idx];
        p=P(e.origin+v.xyz*e.axis);
        const auto uv=v.GetTexCoord();
        st={uv.x,uv.y};
      };
      auto visit=[&](const Face &f,int,int) {
        if (Stretched(f)) ui.stretched.insert(key);
        if (++ui.catalog[key]>1024 || ui.catalog.size()>1024) {
          ui.catalog.clear();ui.status="Too many matching faces or materials. No changes.";return false;
        }
        if (action==Request::Pick) {
          const float denom=Dot(ui.ray,f.n);
          if (denom>=-.0001f) return true;
          const float t=Dot(Sub(f.center,ui.eye),f.n)/denom;
          if (!(t>0 && t<nearest)) return true;
          const Point hit=Add(ui.eye,Mul(ui.ray,t)),delta=Sub(hit,f.center);
          if (std::abs(Dot(delta,f.u))<=f.w*.5f && std::abs(Dot(delta,f.v))<=f.h*.5f &&
              LineClear(*world,ui.eye,Add(hit,Mul(f.n,.05f)))) {nearest=t;picked=key;pickedFace=f.artwork;}
        } else if (ui.level?ui.library.count(key)!=0:
                   (key==ui.key && (action==Request::Scan || action==Request::Quick ||
                    (action==Request::PickedOnly && ui.picked && *ui.picked==f.artwork)))) {
          if (++total>MaxEntries) {
            ui.status="Too many faces for one preview. Choose a material instead.";return false;
          }
          faces[key].push_back(f);
        }
        return true;
      };
      if (!Panels(tri.NumVerts(),tri.Indices(),tri.NumIndexes(),read,visit,ui.rejected,RepeatingImage(*m,classifier))) return;
    }
  }
  if (action==Request::Pick) {
    if (picked.empty()) {
      ui.picked.reset();ui.key.clear();
      ui.status="No eligible emissive quad there. Try the map list.";
    } else {
      Select(picked);ui.picked=pickedFace;ui.filter[0]=0;ui.scrollToPick=true;
    }
    return;
  }
  if (action==Request::Catalog) {ui.status="Pick a surface or select a material below.";return;}
  if (faces.empty()) {ui.status=ui.level?"No saved presets match this level.":"No comparable single-tile faces here.";return;}
  if (action==Request::PickedOnly && total!=1) {ui.status="Picked face is not unique. Pick again.";return;}
  ui.scanned=s.entries;
  for (const auto &name:s.sourceNames) {
    auto *ent=gameLocal.FindEntity(name.c_str());
    if (!ent || !ent->IsType(idLight::Type)) continue;
    const auto &light=*static_cast<const idLight *>(ent);
    const auto &params=light.GetRenderLight();
    if (params.parallel || !StaticOwner(light)) continue;
    const auto saved=s.entries->find(name);
    ui.sources.push_back({name,P(params.origin+params.axis*params.lightCenter),gameLocal.GetSpawnId(ent),
                          Protected(*s.entries,name),saved!=s.entries->end() && saved->second.Off()});
  }
  // Only an explicit rescan can exclude a saved Off override. Never use
  // instantaneous native brightness to redirect animated lights.
  std::map<int,PanelGroup> groups;
  std::set<int> contested;
  for (const auto &[key,panels]:faces) {
    const Rule &rule=ui.level?ui.library.at(key):ui.rule;
    for (const auto &f:panels) {
      const auto best=Nearest(f,rule,ui.sources,[&](Point a,Point b){return LineClear(*world,a,b);},ui.skipOff);
      ui.results.push_back({f,best,key,rule});
      if (!ui.level && ui.picked && *ui.picked==f.artwork && best.owner>=0 && best.state!=Status::Ambiguous)
        ui.selected=ui.sources[best.owner].name;
      if (best.state==Status::Ambiguous) contested.insert(best.owner);
      if (best.state==Status::Ready || best.state==Status::Saved) groups[best.owner].Add(key,f);
    }
  }
  for (const auto &[id,group]:groups) {
    const auto &source=ui.sources[id];
    const auto *light=static_cast<const idLight *>(gameLocal.FindEntity(source.name.c_str()));
    Fit fit;
    const auto &rule=ui.level?ui.library.at(group.key):ui.rule;
    const auto problem=group.conflict?Status::Conflict:contested.count(id)?Status::Contested:
        rule.disc && std::any_of(group.faces.begin(),group.faces.end(),Stretched)?Status::Rectangle:
        !rule.arrays && group.faces.size()>1?Status::Array:
        !Grid(group.faces,rule,fit)?Status::Irregular:
        !light || !Locate(*light,fit)?Status::Placement:Status::Ready;
    if (problem!=Status::Ready) {
      for (auto &r:ui.results) if (r.match.owner==id && r.match.state!=Status::Ambiguous)
        r.match.state=problem;
      continue;
    }
    if (ui.linkArtwork) {
      fit.edit.artworkKey=group.key;
      for (const auto &face:group.faces) fit.edit.artwork.push_back(face.artwork);
    }
    ui.proposals.emplace(source.name,Proposal{ActiveEdit(fit.edit),source.spawn,source.origin,light->GetRenderLight().origin,light->GetRenderLight().axis,
        ClassifySaved(*s.entries,source.name,group.key),group.key});
  }
  ui.status="Select a match or preview all new lights.";
  if (ui.level || action==Request::Quick) Preview(false,false);
}
bool Current(const std::string &name,const Proposal &proposal) {
  auto *ent=gameLocal.FindEntity(name.c_str());
  if (!ent || !ent->IsType(idLight::Type) || gameLocal.GetSpawnId(ent)!=proposal.spawn ||
      !StaticOwner(*ent)) return false;
  const auto &light=*static_cast<const idLight *>(ent);
  const auto &params=light.GetRenderLight();
  return AuthoredName(light) && !params.parallel && params.origin==proposal.base && params.axis==proposal.axis &&
      P(params.origin+params.axis*params.lightCenter)==proposal.origin;
}
void PublishPreview(const std::shared_ptr<Table> &updates,const std::shared_ptr<Table> &combined,size_t keptLit,bool linksOnly) {
  if (updates->empty() || combined->size()>MaxEntries || !ValidLinks(*combined)) {
    ui.status="No available matches or too many map overrides.";return;
  }
  if (Encode(*combined).size()>MaxBytes) {ui.status="Map file would exceed 1 MiB.";return;}
  PanelBatch links;
  size_t expected=0;
  for (const auto &[name,edit]:*updates) {
    if (edit.artwork.empty()) continue;
    const int spawn=ui.proposals.at(name).spawn;
    if (spawn==-1 || !links.emplace(spawn,PanelProgress{edit.artwork.size()}).second) {
      ui.status="Light identity changed. Scan again.";return;
    }
    expected+=edit.artwork.size();
  }
  ui.previewLinksOnly=linksOnly;
  ui.links.swap(links);ui.expected=expected;ui.resolved=0;ui.keptLit=keptLit;
  ui.before=profile.snapshot.entries;ui.updates=updates;ui.combined=combined;
  ui.captured=ui.received=false;
  profile.snapshot.revision=++revision;
  ui.status="Waiting for native light capture.";
}
void Preview(bool single,bool replace,bool review) {
  const auto &saved=profile.snapshot.entries;
  if (!saved || saved!=ui.scanned || profile.snapshot.previewSpawn!=-1 || ui.epoch!=NativeDeclEpoch121::bulk.load()) {
    ui.status="Selection changed. Scan again.";return;
  }
  auto updates=std::make_shared<Table>();
  const bool linksOnly=review && ui.linkOnly;
  auto combined=std::make_shared<Table>(*saved);
  for (const auto &[name,proposal]:ui.proposals) {
    if (single && name!=ui.selected) continue;
    const bool checked=review?ui.checked.count(name)!=0:(single && replace);
    if (!Include(proposal.saved,!review || (!linksOnly && ui.includeNew),checked,single)) continue;
    if (linksOnly && (proposal.saved!=SavedKind::Unlinked || !CanLinkOnly(saved->at(name),proposal.edit))) {
      ui.status="Panel or grid changed. Review again.";return;
    }
    if (!Current(name,proposal)) {ui.status="A light changed. Scan again.";return;}
    auto &next=(*updates)[name];
    next=linksOnly?WithPanelLink(saved->at(name),proposal.edit):proposal.edit;
    (*combined)[name]=next;
  }
  if (updates->empty()) {
    ui.status="No new matches. Review saved lights or check skipped faces.";return;
  }
  PublishPreview(updates,combined,0,linksOnly);
}
bool BatchCurrent() {
  if (!ui.updates || ui.epoch!=NativeDeclEpoch121::bulk.load() ||
      ui.before!=profile.snapshot.entries || profile.snapshot.previewSpawn!=-1) return false;
  for (const auto &item:*ui.updates) {
    const auto it=ui.proposals.find(item.first);
    if (it==ui.proposals.end() || !Current(it->first,it->second)) return false;
  }
  return true;
}
const char *IssueName(PanelIssue issue) {
  switch (issue) {
    case PanelIssue::Binding: return "Stage binding unavailable";
    case PanelIssue::Absent: return "No submitted emitter for material";
    case PanelIssue::Geometry: return "No matching face in scene";
    case PanelIssue::Stages: return "Multiple or unverified stages";
    case PanelIssue::UV: return "UV layout changed";
    case PanelIssue::Pairing: return "Incomplete or ambiguous triangle pair";
    case PanelIssue::Conflict: return "Panel already claimed";
    default: return "Unverified";
  }
}
// Always re-preview a changed set. An unmatched cell rejects its entire
// fixture. Carry over no other proposals, especially protected rows.
void Refine(bool keepLit) {
  if (!ui.captured || !ui.received || ui.CanApply() || !BatchCurrent()) {
    Invalidate();ui.status="Preview changed. Scan again.";return;
  }
  auto updates=std::make_shared<Table>();
  auto combined=std::make_shared<Table>();
  const auto kept=RefineBatch(*ui.before,*ui.updates,keepLit,[](const std::string &name) {
    const auto p=ui.links.find(ui.proposals.at(name).spawn);
    return p!=ui.links.end() && p->second.Complete();
  },*updates,*combined);
  PublishPreview(updates,combined,kept,ui.previewLinksOnly);
}
void Commit() {
  const auto &saved=profile.snapshot.entries;
  if (!ui.CanApply() || !BatchCurrent() || !saved || !Unchanged(*ui.before,*saved,*ui.updates) ||
      ProfilePath()!=profile.relative ||
      profile.saveRoot!=cvarSystem->GetCVarString("fs_savepath")) {
    Invalidate();ui.status="Map or edits changed. Preview cancelled.";return;
  }
  auto text=Encode(*ui.combined);
  Table roundTrip;
  if (!Parse(text,roundTrip) || !connected::WriteMaterialText(profile.relative,profile.disk,text)) {
    Discard();ui.status="Map file changed or write failed. Nothing saved. Reload the map.";return;
  }
  profile.disk=std::move(text);
  profile.snapshot.entries=ui.combined;
  Invalidate();
  ui.status="Map overrides saved. Scan again to refresh.";
}
} // namespace match
