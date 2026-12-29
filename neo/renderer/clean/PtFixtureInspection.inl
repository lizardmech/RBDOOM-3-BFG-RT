// SPDX-License-Identifier: GPL-3.0-or-later
// Included inside renderer_clean::fixture's private namespace. Only the eye,
// ray and UI feedback cross the joined world boundary.
namespace probe {
using namespace inspection;
using namespace preset;
using match::P;
using match::V;
struct Session {
  int key=-1, saved=0;
  bool pending=false;
  Trigger trigger;
  Point eye{},ray{};
  std::string message;
} session;

int FreeKey() {
  for (int k:{K_P,K_O,K_J,K_K,K_L,K_U,K_H,K_N,K_M})
    if (!*idKeyInput::GetBinding(k)) return k;
  return -1;
}

void Vector(std::ostream &out,Point v) {
  out<<'('<<v[0]<<' '<<v[1]<<' '<<v[2]<<')';
}
void Describe(std::ostream &out,const idMaterial &m,MaterialSurfaceClassifier &classifier) {
  const auto &c=classifier.Classify(&m);
  const auto key=match::StageKey(m,classifier);
  out<<"material="<<m.GetName()<<" decl="<<m.GetFileName()<<":"<<m.GetLineNum()<<" class="<<int(c.surfaceClass)<<" solid="<<c.IsDrawableSolid()
     <<" deform="<<int(m.Deform())<<" twoSided="<<c.twoSided<<" primaryUV="<<c.hasPrimaryUv
     <<" emission="<<c.emissiveEnabled<<" stage="<<c.emissiveStage
     <<" image="<<(c.emissive?c.emissive->GetName():"-")
     <<" artwork="<<(c.additiveArtwork?c.additiveArtwork->GetName():"-")
     <<" presetKey="<<(key.empty()?"rejected":key)<<" stages="<<m.GetNumStages()<<'\n';
  for (int i=0;i<m.GetNumStages() && i<32;++i) {
    const auto *s=m.GetStage(i);
    if (!s) continue;
    const auto &t=s->texture;
    out<<" stage="<<i<<" image="<<(t.image?t.image->GetName():"-")
       <<" default="<<(t.image && t.image->IsDefaulted())<<" lighting="<<int(s->lighting)
       <<" ambient="<<(s->lighting==SL_AMBIENT)<<" draw=0x"<<std::hex<<s->drawStateBits<<std::dec
       <<" gen="<<int(t.texgen)<<" explicit="<<(t.texgen==TG_EXPLICIT)
       <<" matrix="<<t.hasMatrix<<" cinematic="<<bool(t.cinematic)<<" dynamic="<<int(t.dynamic)
       <<" frames="<<t.dynamicFrameCount<<" alphaTest="<<s->hasAlphaTest
       <<" program="<<bool(s->newStage)<<" stencil="<<bool(s->stencilStage)
       <<" condition["<<s->conditionRegister<<"]=";
    const int r=s->conditionRegister;
    float literal=0;
    if (r<0 || r>=m.GetNumRegisters()) out<<"invalid";
    else if (const auto *values=m.ConstantRegisters()) out<<values[r];
    else if (m.ReadLiteralRegister(r,literal)) out<<literal;
    else out<<"runtime";
    out<<'\n';
  }
}
const idEntity *Owner(const renderEntity_t &e,int slot) {
  auto *owner=e.entityNum>=0 && e.entityNum<MAX_GENTITIES?gameLocal.entities[e.entityNum]:nullptr;
  return owner && owner->GetModelDefHandle()==slot?owner:nullptr;
}
const char *MaterialName(const idMaterial *m) {
  return m && DeclManagerMaterialIndex(m)>=0?m->GetName():"-";
}
void Identity(std::ostream &out,const renderEntity_t &e,int slot) {
  const auto *owner=Owner(e,slot);
  out<<"slot="<<slot<<" entityNum="<<e.entityNum<<" entity="<<(owner?owner->GetName():"-")
     <<" model="<<(e.hModel?e.hModel->Name():"-")<<" callback="<<bool(e.callback)
     <<" allow="<<e.allowSurfaceInViewID<<" suppress="<<e.suppressSurfaceInViewID
     <<" skin="<<(e.customSkin && NativeSkinReady(e)?e.customSkin->GetName():"-")
     <<" shader="<<MaterialName(e.customShader)<<" origin=";
  Vector(out,P(e.origin));
  out<<" axes=";
  for (int k=0;k<3;++k) Vector(out,P(e.axis[k]));
  out<<'\n';
}
bool ValidTriangle(NativeTriangleView t,int i) {
  return t.Indices()[i]<t.NumVerts() && t.Indices()[i+1]<t.NumVerts() && t.Indices()[i+2]<t.NumVerts();
}
void Geometry(std::ostream &out,const renderEntity_t &e,NativeTriangleView t,const Hit &hit,bool repeat) {
  out<<"verts="<<t.NumVerts()<<" indices="<<t.NumIndexes()<<" triangle="<<hit.index/3
     <<" barycentric="<<1-hit.u-hit.v<<' '<<hit.u<<' '<<hit.v<<'\n';
  std::array<Point,6> corners{};
  std::array<ST,6> uv{};
  bool valid=t.NumVerts()==4 && t.NumIndexes()==6;
  const auto *ids=t.Indices();
  // Report the hit plus incident triangles. A proc surface can batch many
  // otherwise independent panels with one material.
  int reported=0;
  for (int i=0;i<=t.NumIndexes()-3 && reported<16;i+=3) {
    bool adjacent=false;
    for (int j=0;j<3;++j) for (int k=0;k<3;++k) adjacent|=ids[i+j]==ids[hit.index+k];
    if (!adjacent && t.NumIndexes()>48) continue;
    if (!ValidTriangle(t,i)) {valid=false;continue;}
    if (i!=hit.index && reported==15 && i<hit.index) continue;
    ++reported;
    out<<(i==hit.index?" *":"  ")<<i/3;
    for (int j=i;j<i+3;++j) {
      const auto &v=t.Vertices()[ids[j]];
      const auto p=P(e.origin+v.xyz*e.axis);
      const auto st=v.GetTexCoord();
      out<<" #"<<ids[j];Vector(out,p);out<<"["<<st.x<<' '<<st.y<<"]";
      if (valid) { corners[j]=p;uv[j]={st.x,st.y}; }
    }
    out<<'\n';
  }
  Face face;
  out<<"singleTile="<<(valid && SingleTile(corners,uv,face,repeat))<<" repeat="<<repeat<<'\n';
}

void Lights(std::ostream &out,Point hit) {
  std::vector<std::pair<float,const idLight *>> nearby;
  for (auto *ent=gameLocal.spawnedEntities.Next();ent;ent=ent->spawnNode.Next()) {
    if (ent->GetType()!=&idLight::Type) continue;
    const auto *light=static_cast<const idLight *>(ent);
    const auto &p=light->GetRenderLight();
    const auto d=(p.origin+p.axis*p.lightCenter-V(hit)).Length();
    if (!p.parallel && d<=256) nearby.emplace_back(d,light);
  }
  std::stable_sort(nearby.begin(),nearby.end(),[](const auto &a,const auto &b){return a.first<b.first;});
  out<<"\nNearby native lights (proximity only)\n";
  for (size_t i=0;i<nearby.size() && i<8;++i) {
    const auto [d,light]=nearby[i];
    const auto &p=light->GetRenderLight();
    out<<"name="<<light->GetName()<<" distance="<<d<<" shader="<<MaterialName(p.shader)
       <<" center=";Vector(out,P(p.origin+p.axis*p.lightCenter));out<<'\n';
  }
}

void Collect(const idRenderWorldLocal &world,std::ostream &out,std::string &label) {
  const auto eye=session.eye,ray=session.ray;
  out<<"PT surface inspection 1\nmap="<<gameLocal.GetMapName()<<" eye=";
  Vector(out,eye);out<<" ray=";Vector(out,ray);out<<'\n';
  Layers layers;
  std::vector<std::pair<float,int>> bounds;
  for (int slot=0;slot<world.CleanEntityDefCount();++slot) {
    const auto *def=world.ReadCleanEntityDef(slot);
    if (!def) continue;
    const auto &e=def->ReadCleanParms();
    if (e.weaponDepthHack) continue;
    if (!e.hModel || typeid(*e.hModel)!=typeid(idRenderModelStatic)) {
      const auto &box=def->globalReferenceBounds;
      float d=0;
      if (!box.IsCleared() && box.LineIntersection(V(eye),V(Add(eye,Mul(ray,Range)))) &&
          (box.ContainsPoint(V(eye)) || box.RayIntersection(V(eye),V(ray),d)))
        bounds.emplace_back(std::max(0.f,d),slot);
      continue;
    }
    const auto *model=static_cast<const idRenderModelStatic *>(e.hModel);
    const auto local=(V(eye)-e.origin)*e.axis.Transpose();
    const auto end=local+(V(ray)*e.axis.Transpose())*Range;
    for (int j=0;j<model->NumSurfaces();++j) {
      const auto t=model->ReadCleanSurface(j).Geometry();
      if (!t || !t.Vertices() || !t.Indices() || t.HasJoints() || t.NumIndexes()<3 ||
          (!t.Bounds().IsCleared() && !t.Bounds().Expand(.05f).LineIntersection(local,end))) continue;
      Hit best;
      best.slot=slot;best.surface=j;
      for (int i=0;i<=t.NumIndexes()-3;i+=3) {
        if (!ValidTriangle(t,i)) continue;
        auto vertex=[&](int k) {return P(e.origin+t.Vertices()[t.Indices()[i+k]].xyz*e.axis);};
        Intersect(eye,ray,vertex(0),vertex(1),vertex(2),i,best);
      }
      layers.Insert(best);
    }
  }
  MaterialSurfaceClassifier classifier;
  out<<"Static mesh layers="<<layers.count<<" (two-sided base mesh, visibility and opacity untested)\n";
  label="No static triangle. Saved view and bounds.";
  for (int i=0;i<layers.count;++i) {
    const auto &hit=layers.hits[i];
    const auto &e=world.ReadCleanEntityDef(hit.slot)->ReadCleanParms();
    const auto *model=static_cast<const idRenderModelStatic *>(e.hModel);
    const auto surface=model->ReadCleanSurface(hit.surface);
    const auto *source=surface.Shader();
    if (source && DeclManagerMaterialIndex(source)<0) source=nullptr;
    const auto *m=source && (!e.customShader || DeclManagerMaterialIndex(e.customShader)>=0)?
        NativeEffectiveMaterial(e,source):nullptr;
    if (m && DeclManagerMaterialIndex(m)<0) m=nullptr;
    const auto *owner=Owner(e,hit.slot);
    out<<"\nLayer "<<i<<" distance="<<hit.distance<<" hit=";
    Vector(out,Add(eye,Mul(ray,hit.distance)));out<<'\n';
    Identity(out,e,hit.slot);
    out<<"world="<<model->IsStaticWorldModel()<<" staticOwner="<<(owner && match::StaticOwner(*owner))
       <<" surface="<<hit.surface<<" source="<<(source?source->GetName():"-")<<'\n';
    if (m) Describe(out,*m,classifier); else out<<"material=unresolved\n";
    if (source && source!=m) {out<<"Original ";Describe(out,*source,classifier);}
    Geometry(out,e,surface.Geometry(),hit,m && match::RepeatingImage(*m,classifier));
    if (!i) label=std::string(m?m->GetName():model->Name())+"  ("+std::to_string(layers.count)+" layers)";
  }
  if (layers.count) Lights(out,Add(eye,Mul(ray,layers.hits[0].distance)));
  std::sort(bounds.begin(),bounds.end());
  out<<"\nOther model bounds on ray (approximate only, no posed intersection)\n";
  for (size_t i=0;i<bounds.size() && i<8;++i) {
    const auto [distance,slot]=bounds[i];
    if (layers.count && distance>layers.hits[0].distance+LayerDepth) break;
    out<<"distance="<<distance<<' ';
    Identity(out,world.ReadCleanEntityDef(slot)->ReadCleanParms(),slot);
  }
}

void Save() {
  session.pending=false;
  const auto *world=dynamic_cast<const idRenderWorldLocal *>(gameRenderWorld);
  if (!world || profile.relative.empty() || ProfilePath()!=profile.relative) {
    session.message="World changed. Mark again.";return;
  }
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out<<std::setprecision(9);
  std::string label;
  Collect(*world,out,label);
  const auto bytes=out.str();
  constexpr size_t prefix=sizeof("pt/lights/")-1, suffix=sizeof(".v1")-1;
  const auto map=profile.relative.substr(prefix,profile.relative.size()-prefix-suffix);
  const auto path="pt/fixture-inspections/"+map+"/mark-"+std::to_string(Sys_Microseconds())+
      "-"+std::to_string(session.saved+1)+".txt";
  constexpr int limit=256*1024;
  session.message="Report write failed. Check the PT save folder.";
  if (!out || bytes.empty() || bytes.size()>limit || connected::ReadMaterialFile(path,limit)) return;
  auto *file=fileSystem->OpenFileWrite(path.c_str(),"fs_savepath");
  if (!file) return;
  const bool complete=file->Write(bytes.data(),int(bytes.size()))==int(bytes.size());
  fileSystem->CloseFile(file);
  if (!complete || connected::ReadMaterialFile(path,limit)!=bytes) return;
  ++session.saved;
  session.message=label;
  common->Printf("PT surface mark %d saved to %s\n",session.saved,path.c_str());
}
}
