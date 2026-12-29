// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone native controls. Build as C++17, no game assets or GPU needed.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../../neo/renderer/clean/NativeLights.h"
#include "../../neo/renderer/clean/PtDynamicLights.h"
#include "../../neo/renderer/clean/PtFixtureProfile.h"
#include "../../neo/renderer/clean/PtFixtureGeometry.h"
#include "../../neo/renderer/clean/PtFixturePresets.h"
#include "../../neo/renderer/clean/PtFixtureInspection.h"
#include "../../neo/renderer/clean/PtPanel.h"
#include "../../neo/framework/InventoryPaths.h"
#include <iostream>
#include <fstream>
#include <iterator>
#include <stdexcept>

using namespace renderer_clean;
#define REQUIRE(x) do { if (!(x)) throw std::runtime_error(#x); } while(0)

static void SurfaceInspection() {
  using namespace fixture::inspection;
  Trigger key;
  REQUIRE(!key.Press(true,true) && !key.Press(false,true));
  REQUIRE(key.Press(true,true) && !key.Press(true,true));
  REQUIRE(!key.Press(false,true) && !key.Press(true,false) && !key.Press(true,true));
  REQUIRE(!key.Press(false,true) && key.Press(true,true));
  const fixture::Point eye{},ray{0,0,1};
  Hit face;
  Intersect(eye,ray,{-1,-1,7},{3,-1,7},{-1,3,7},3,face);
  REQUIRE(face.distance==7 && face.u==.25f && face.v==.25f && face.index==3);
  Intersect(eye,ray,{-1,-1,5},{-1,3,5},{3,-1,5},6,face);
  REQUIRE(face.distance==5 && face.index==6);
  Intersect(eye,ray,{1,1,2},{1,2,2},{2,1,2},9,face);
  Intersect(eye,ray,{-1,-1,-1},{3,-1,-1},{-1,3,-1},12,face);
  Intersect(eye,ray,eye,eye,eye,15,face);
  REQUIRE(face.index==6);
  Layers list;
  list.Insert(Hit{});
  REQUIRE(list.count==0);
  for(int i=20;i>=1;--i) {face.distance=float(i+200);list.Insert(face);}
  REQUIRE(list.count==8 && list.hits[0].distance==201 && list.hits[7].distance==208);
  face.distance=6;list.Insert(face);
  REQUIRE(list.count==1);
  face.distance=7;list.Insert(face);
  face.distance=6;list.Insert(face);
  REQUIRE(list.count==3 && list.hits[1].distance==6 && list.hits[2].distance==7);
}

static void SavePaths() {
  using inventory_paths::PtIndexRename;
  const std::string map = "pt/lights/game/mars_city1.v1";
  const auto tmp = map + ".tmp-90916-10";
  REQUIRE(PtIndexRename("fs_savepath",tmp,map));
  REQUIRE(!PtIndexRename("fs_basepath",tmp,map));
  REQUIRE(!PtIndexRename("fs_savepath",tmp,"pt/lights/game/enpro.v1"));
  for (const auto &name : {"pt/materials/edits.txt","pt/materials/packages.txt","pt/lights/test-map.v1"})
    REQUIRE(PtIndexRename("fs_savepath",std::string(name)+".tmp-1-2",name));
  for (const auto &name : {"pt/lights/../oops.v1","pt/lights/.v1","pt/lights/game/.v1",
       "pt/lights/game//x.v1","pt/lights/con.v1","pt/lights/game/map.cfg","pt/lights/game/m.v1.v1",
       "pt/lights/game/x:v.v1","pt/materials/overrides.v1","maps/game/mars_city1.map"})
    REQUIRE(!PtIndexRename("fs_savepath",std::string(name)+".tmp-1-2",name));
  for (const auto &suffix : {"", ".tmp-", ".tmp-1-", ".tmp-1-2-3", ".tmp-1-a", ".tmp-1-2/xx"})
    REQUIRE(!PtIndexRename("fs_savepath",map+suffix,map));
}

static void FixturePresets() {
  namespace p = fixture::preset;
  using fixture::Point;
  const std::string key="textures/base_light/sterlightdecal@3@textures/base_light/sterlightdecal_add";
  REQUIRE(p::BindingKey("textures/base_light/sterlightdecal",3,"textures/base_light/sterlightdecal_add")==key);
  REQUIRE(p::BindingKey("textures/base_light/sterlightdecal",2,"textures/base_light/sterlightdecal_add")!=key);
  REQUIRE(p::BindingKey("textures/base_light/other",3,"textures/base_light/sterlightdecal_add")!=key);
  REQUIRE(p::BindingKey("textures/base_light/sterlightdecal",3,"textures/base_light/other")!=key);
  const p::Branch intact{0,7,0,true,"textures/base_light/striplight3_add"};
  const p::Branch broken{4,7,0,false,"textures/base_light/striplight3break_add"};
  const std::string strip="textures/base_light/striplight3_break";
  const auto switched=p::SwitchKey(strip,intact,broken);
  REQUIRE(!switched.empty() && p::Switched(switched) && !p::Switched(key));
  auto other=broken;other.equal=true;
  REQUIRE(p::SwitchKey(strip,intact,other).empty());
  other=broken;other.value=1;
  REQUIRE(p::SwitchKey(strip,intact,other).empty());
  other=broken;other.parm=6;
  REQUIRE(p::SwitchKey(strip,intact,other).empty());
  other=broken;other.image="other";
  REQUIRE(p::SwitchKey(strip,intact,other)!=switched);
  REQUIRE(p::BindingKey(strip,0,"image|4|other").empty());
  p::Library rules{{key,p::Rule{}},{switched,p::Rule{}}},loaded;
  const auto text=p::WriteLibrary(rules);
  REQUIRE(p::ReadLibrary(text,loaded) && p::WriteLibrary(loaded)==text);
  REQUIRE(!p::ReadLibrary(text+text.substr(text.find(key)),loaded));
  REQUIRE(!p::ReadLibrary(text+"a disc 62.5 100 1 64 12 12 37 100 0 1 0 2",loaded));
  REQUIRE(!p::ReadLibrary(text+"a disc 62.5 100 1 64 12 12 37 100 36 1 0 0",loaded));
  REQUIRE(p::WriteLibrary(loaded)==text);
  // Mars City single tile, original winding and UV correspondence.
  const Point a={-3778,-3528,391.875f},b={-3762,-3544,391.875f},
              c={-3762,-3528,391.875f},d={-3778,-3544,391.875f};
  std::array<Point,6> q{a,b,c,a,d,b};
  const std::array<p::ST,6> uv{{{0,0},{1,1},{1,0},{0,0},{0,1},{1,1}}};
  p::Face f;
  for (auto scale : {p::ST{2,2},p::ST{2,1},p::ST{1,2},p::ST{1,.5f}}) {
    auto tiled=uv;
    for (auto &v:tiled) { v[0]*=scale[0];v[1]*=scale[1]; }
    REQUIRE(!p::SingleTile(q,tiled,f) && !p::SingleTile(q,tiled,f,true));
  }
  auto seam=uv;seam[3][0]=1;
  REQUIRE(!p::SingleTile(q,seam,f));
  auto twisted=q;twisted[4][2]+=1;
  REQUIRE(!p::SingleTile(twisted,uv,f));
  REQUIRE(p::SingleTile(q,uv,f));
  const auto originalArtwork=f.artwork;
  for (auto delta:{p::ST{-1,0},p::ST{0,-1},p::ST{2,-3}}) {
    auto translated=uv;
    for (auto &point:translated) for (int k=0;k<2;++k) point[k]+=delta[k];
    REQUIRE(!p::SingleTile(q,translated,f) && p::SingleTile(q,translated,f,true));
    REQUIRE(f.artwork==originalArtwork);
    for (auto &point:translated) point[0]+=.25f;
    REQUIRE(!p::SingleTile(q,translated,f,true));
  }
  auto r=loaded.at(key);
  p::Fit fit;
  auto stretched=f;
  stretched.w*=2;
  REQUIRE(!p::Grid({stretched},r,fit));
  REQUIRE(p::Grid({f},r,fit) && fit.edit.Disc() && fit.edit.width==10);
  REQUIRE(fit.pose.center==Point({-3770,-3536,390.875f}) && fit.pose.n[2]==-1);
  const auto clear=[](Point,Point){return true;};
  using State=p::Status;
  std::vector<p::Source> lights{{"near",{-3770,-3536,370}},{"behind",{-3770,-3536,392}}};
  REQUIRE(p::Nearest(f,r,lights,clear).owner==0);
  REQUIRE(p::Nearest(f,r,lights,[](Point,Point){return false;}).state==State::Blocked);
  // Delta5 ceiling, measured panel centre and two saved light centres.
  // BSP visibility is a controlled input here.
  auto ceiling=f;ceiling.center={2752,160,-448.5f};ceiling.n={0,0,-1};
  const std::vector<p::Source> candidates{{"light_2962",{2754,140,-465},1,true,true},
                                          {"light_2961",{2752,153,-480},2,true,false}};
  REQUIRE(p::Nearest(ceiling,r,candidates,clear).owner==0);
  const auto next=p::Nearest(ceiling,r,candidates,clear,true);
  REQUIRE(next.owner==1 && next.state==State::Saved);
  REQUIRE(p::Nearest(ceiling,r,candidates,[](Point,Point){return false;},true).state==State::Blocked);
  lights[0].locked=true;
  REQUIRE(p::Nearest(f,r,lights,clear).state==State::Saved);
  lights.push_back({"other",{-3770,-3536,369}});
  REQUIRE(p::Nearest(f,r,lights,clear).state==State::Ambiguous);
  r.distance=10;
  REQUIRE(p::Nearest(f,r,lights,clear).state==State::Missing);
  r.flip=true;
  REQUIRE(p::Nearest(f,r,lights,clear).owner==1);
  r.flip=false;
  auto g=f,h=f,i=f;
  g.center[0]+=32; h.center[1]+=32; i.center[0]+=32; i.center[1]+=32;
  REQUIRE(p::Grid({f,g},r,fit) && fit.edit.Count()==2 && fit.edit.CellIntensity()==6);
  REQUIRE(fit.pose.center[0]==-3754 && fit.edit.spacingX==32);
  REQUIRE(!p::Grid({f,g,h},r,fit) && !p::Grid({f,f},r,fit));
  r.disc=false;r.perLight=true;r.widthPercent=100;
  REQUIRE(p::Grid({i,h,g,f},r,fit) && fit.edit.Count()==4 && fit.edit.CellIntensity()==12);
  r.arrays=false;
  REQUIRE(!p::Grid({f,g},r,fit));
  // Level matching shares a grid within one binding but never silently
  // selects between two materials that claim the same native light.
  p::PanelGroup group;
  group.Add(key,f);group.Add(key,g);
  REQUIRE(!group.conflict && group.faces.size()==2 && group.key==key);
  group.Add("second@0@image",i);
  REQUIRE(group.conflict);
  p::PanelGroup reverse;
  reverse.Add("second@0@image",i);reverse.Add(key,g);
  REQUIRE(reverse.conflict);
  using K=p::SavedKind;
  fixture::Table saved{{"unlinked",fit.edit},{"aligned",fit.edit},{"off",fit.edit},
                       {"paired",fit.edit},{"muter",fit.edit},{"zero",fit.edit}};
  saved.at("aligned").artworkKey=key;
  saved.at("aligned").artwork.assign(size_t(fit.edit.Count()),f.artwork);
  auto linked=saved.at("aligned");linked.artworkKey=switched;
  fixture::Table roundTrip;
  REQUIRE(fixture::Parse(fixture::Encode({{"test",linked}}),roundTrip));
  REQUIRE(roundTrip.at("test").artworkKey==switched);
  saved.at("off").disabled=true;
  saved.at("paired").pairPanel=true;
  saved.at("muter").muteLinked="partner";
  saved.at("zero").intensity=0;
  saved["sphere"].shape=PtShape::Sphere;
  REQUIRE(p::ClassifySaved(saved,"fresh",key)==K::New);
  REQUIRE(p::ClassifySaved(saved,"unlinked",key)==K::Unlinked);
  REQUIRE(p::ClassifySaved(saved,"aligned",key)==K::SameBinding);
  REQUIRE(p::ClassifySaved(saved,"aligned","second@0@image")==K::OtherBinding);
  for (const auto *name:{"off","paired","muter","partner","zero","sphere"})
    REQUIRE(p::ClassifySaved(saved,name,key)==K::Locked);
  REQUIRE(p::Include(K::New,true,false,false) && !p::Include(K::New,false,true,false));
  for (auto kind:{K::Unlinked,K::SameBinding}) {
    REQUIRE(!p::Include(kind,true,false,false));
    REQUIRE(p::Include(kind,false,true,false) && p::Include(kind,true,true,false));
  }
  REQUIRE(!p::Include(K::Locked,true,true,true) && !p::Include(K::OtherBinding,true,true,false));
  REQUIRE(p::Include(K::OtherBinding,false,true,true));
  fixture::Table original{{"a",fit.edit}},modified=original;
  REQUIRE(p::Unchanged(original,modified,original));
  modified.at("a").depth++;
  REQUIRE(!p::Unchanged(original,modified,original));
  REQUIRE(!p::Unchanged({},modified,original));
  modified.clear();
  modified["b"].muteLinked="a";
  REQUIRE(!p::Unchanged({},modified,original));
  REQUIRE(inventory_paths::PtIndexRename("fs_savepath","pt/lights/presets.txt.tmp-2-3","pt/lights/presets.txt"));
  REQUIRE(!inventory_paths::PtIndexRename("fs_savepath","pt/lights/other.txt.tmp-2-3","pt/lights/other.txt"));
}

// Read only complete reported surfaces. A truncated incident-triangle
// neighborhood cannot prove that a quad is disconnected from the rest.
static void ReplayMark(const std::string &input) {
  using namespace fixture;
  std::istringstream lines(input);
  std::string line;
  bool selected=false,eligible=false,strip=false;
  int vertices=0,count=0,hit=-1;
  std::vector<Point> positions;
  std::vector<preset::ST> uv;
  std::vector<uint16_t> indices;
  while (std::getline(lines,line)) {
    if (!selected) {
      if (line.find("material=")!=0 || line.find(" emission=1 ")==std::string::npos) continue;
      selected=true;
      eligible=line.find("presetKey=rejected")==std::string::npos;
      // Older captures lack the new key. Replay these marked quads with
      // synthetic switched rows, never infer branch logic from a log.
      strip=line.find("material=textures/base_light/striplight3_break ")==0;
    } else if (line.find("verts=")==0) {
      std::istringstream numbers(line);
      numbers.ignore(6);numbers>>vertices;numbers.ignore(9);numbers>>count;
      REQUIRE(numbers && vertices>0 && vertices<=65536 && count>0);
      positions.resize(vertices);uv.resize(vertices);
    } else if (line.find("singleTile=")==0) break;
    else if (vertices && line.size()>2 && line[0]==' ' && (line[1]=='*' || line[1]==' ')) {
      if (line[1]=='*') hit=int(indices.size());
      std::istringstream triangle(line.substr(2));
      int ordinal;triangle>>ordinal;
      for (int i=0;i<3;++i) {
        char h,o,c,b,d;
        int j;
        REQUIRE(triangle>>h>>j>>o && j>=0 && j<vertices);
        auto &p=positions[j];auto &st=uv[j];
        REQUIRE(triangle>>p[0]>>p[1]>>p[2]>>c>>b>>st[0]>>st[1]>>d);
        REQUIRE(h=='#' && o=='(' && c==')' && b=='[' && d==']');
        indices.push_back(uint16_t(j));
      }
    }
  }
  if ((!eligible && !strip) || count!=int(indices.size()) || hit<0) {
    std::cout<<"Mark: skipped (material or partial mesh)\n";return;
  }
  bool found=false,translated=false;
  int rejected=0;
  REQUIRE(preset::Panels(vertices,indices.data(),count,
      [&](int i,Point &p,preset::ST &st){p=positions[i];st=uv[i];},
      [&](const preset::Face &f,int a,int b){
        if (hit!=a && hit!=b) return true;
        found=true;
        // Replay the geometry encoding of NativeEmission::PackTriangle
        // with a synthetic admitted material. This checks corner order,
        // half-precision input UVs and the reconstructed third UV.
        struct Tri {
          bool rigid=false;
          uint8_t panelStages=0;
          bool emissionRepeat=true;
          uint16_t editorMaterialKey=17;
          InstanceHandle owner{1,2,3};
          uint32_t surface=1;
          SphereLightRecord record{};
          std::array<uint32_t,36> replay{};
          std::array<uint32_t,16> geometry{};
        };
        std::vector<Tri> ts;
        for (int start:{a,b}) {
          Tri t;
          t.record.type=1;t.replay[32]=UINT32_MAX;
          for (int i=0;i<3;++i)
            std::memcpy(t.geometry.data()+4*i,positions[indices[start+i]].data(),12);
          for (int j=0;j<2;++j) {
            float u=uv[indices[start]][j],v=uv[indices[start+1]][j];
            float mid=(u+v+uv[indices[start+2]][j])/3;
            std::memcpy(&t.geometry[j?7:3],&u,4);
            std::memcpy(&t.geometry[11+j],&v,4);
            std::memcpy(&t.replay[12+j],&mid,4);
          }
          ts.push_back(t);
        }
        if (strip) {
          const PanelTarget both(f.artwork,17,true);
          REQUIRE(ResolvePanels({both},ts)[0]==Unmatched);
          for (auto &t:ts) { t.rigid=true;t.panelStages=2;t.replay[32]=9; }
          REQUIRE(ResolvePanels({both},ts)[0]!=Unmatched);
          REQUIRE(ResolvePanels({PanelTarget(f.artwork,17)},ts)[0]==Unmatched);
          preset::Rule rule;
          preset::Fit fit;
          if (preset::Stretched(f)) REQUIRE(!preset::Grid({f},rule,fit));
          rule.disc=false;
          REQUIRE(preset::Grid({f},rule,fit));
          // Measured centres for the two marked Delta Labs fixtures.
          // Check the emitting side and range separately from BSP visibility.
          const std::vector<preset::Source> lights{{"light_2781",{3901,274,-582}},
                                                   {"light_5374",{2744,-352,-481}}};
          const auto match=preset::Nearest(f,rule,lights,[](Point,Point){return true;});
          if (f.center==Point({3903.125f,272,-561})) REQUIRE(match.owner==0);
          if (f.center==Point({2740.125f,-352,-476})) REQUIRE(match.owner==1);
          std::cout<<"Strip geometry "<<f.w<<" x "<<f.h<<" synthetic switched receipt OK\n";
          return true;
        }
        const PanelTarget target(f.artwork,17);
        const auto resolved=ResolvePanels({target},ts);
        REQUIRE(resolved[0]!=Unmatched);
        std::vector<SphereLightRecord> records(2);
        MarkPanels(resolved,records);
        REQUIRE(records[0].flags==PtPanelArtworkFlag && records[1].flags==PtPanelArtworkFlag);
        for (auto &t:ts) t.emissionRepeat=false;
        translated=ResolvePanels({target},ts)[0]==Unmatched;
        if (translated) {
          std::cout<<"Translated panel "<<f.w<<" x "<<f.h<<" at "<<f.center[0]<<","<<f.center[1]<<","<<f.center[2]
                   <<" (repeat required, both triangles linked)\n";
        }
        for (auto &t:ts) {t.emissionRepeat=true;t.replay[32]=9;t.panelStages=1;}
        REQUIRE(ResolvePanels({PanelTarget(f.artwork,17)},ts)[0]!=Unmatched);
        ts[1].panelStages=0;
        REQUIRE(ResolvePanels({PanelTarget(f.artwork,17)},ts)[0]==Unmatched);
        return true;
      },rejected,true));
  // This material can also occur on non-panel geometry. Report those skips.
  std::cout<<"Mark: "<<(found?(count==6?"standalone":"batched"):"unsupported layout")<<"\n";
}

static void PanelComponents() {
  using namespace fixture;
  const Point vertices[]={{0,0,0},{0,16,0},{16,16,0},{16,0,0}};
  auto count=[&](std::vector<uint16_t> indices,bool tile=false) {
    int rejected=0,found=0;
    REQUIRE(preset::Panels(8,indices.data(),int(indices.size()),[&](int i,Point &p,preset::ST &st){
      p=vertices[i%4];st={p[0]/16,p[1]/16};
      if (i>=4) {p[0]+=18;if (tile) st[0]*=2;}
    },[&](const preset::Face &face,int,int){
      REQUIRE(face.w==16 && face.h==16 && face.artwork[0][0]==face.center[0]-8);
      ++found;return true;
    },rejected));
    return found;
  };
  std::vector<uint16_t> separated{0,1,2,4,5,6,2,3,0,6,7,4};
  REQUIRE(count(separated)==2 && count(separated,true)==1);
  REQUIRE(count({0,1,2,2,3,0,3,4,5})==0); // Third triangle touches the second half.
  REQUIRE(count({0,1,2,2,3,0,4,5,8})==0);
  REQUIRE(count({0,1,2,2,3,0,0,1,2})==0);
  REQUIRE(count({0,1,2,2,3,0,5,5,6})==1);
  PtFixtureEdit edit;
  edit.shape=PtShape::Disc;edit.width=10;edit.offset[2]=1;
  edit.artworkKey="panel@0@diffuse_add";
  edit.artwork.push_back({vertices[0],vertices[3],vertices[2],vertices[1]});
  Table loaded;
  auto check=[&](){
    const auto encoded=Encode({{"light",edit}});
    REQUIRE(Parse(encoded,loaded) && Encode(loaded)==encoded);
    REQUIRE(loaded.at("light").artwork==edit.artwork);
  };
  check();
  edit.countX=2;
  REQUIRE(!Valid(edit));
  auto second=edit.artwork.front();
  for (auto &c:second) c[0]+=18;
  edit.artwork.push_back(second);
  check();
  const auto before=loaded;
  edit.artwork[1][0][2]+=.25f;check();
  REQUIRE(!preset::Unchanged(before,loaded,loaded));
  // One grid cannot force an unrelated preview to be discarded. Rebuild
  // against the original map, including any pre-existing replacement row.
  Table preview{{"light",edit},{"verified",edit}},updates,combined,parsed;
  const auto isGood=[](const std::string &name){return name=="verified";};
  REQUIRE(preset::RefineBatch(before,preview,false,isGood,updates,combined)==0);
  REQUIRE(updates.size()==1 && updates.count("verified") && combined.size()==2);
  REQUIRE(Parse(Encode(combined),parsed) && parsed.at("verified").artwork==edit.artwork);
  REQUIRE(parsed.at("light").artwork==before.at("light").artwork);
  REQUIRE(preset::RefineBatch(before,preview,true,isGood,updates,combined)==1);
  REQUIRE(updates.size()==2 && Parse(Encode(combined),parsed));
  REQUIRE(parsed.at("light").artwork.empty() && parsed.at("light").Count()==2);
  REQUIRE(parsed.at("verified").artwork==edit.artwork && preview.at("light").artwork==edit.artwork);
  REQUIRE(!preset::Unchanged(before,loaded,updates));
  edit.pairPanel=true;
  REQUIRE(!Valid(edit));
  edit.pairPanel=false;
  edit.UnlinkArtwork();
  REQUIRE(Valid(edit) && edit.artworkKey.empty());
  // Link without changing an earlier automatic or manual placement.
  auto older=edit;
  older.countX=1;older.shape=PtShape::Rectangle;older.width=24;older.length=8;
  older.intensity=4.75f;older.offset[1]=4;older.offset[2]=-66.875f;older.angles[0]=-90;older.angles[1]=90;
  auto proposal=before.at("light");
  REQUIRE(!preset::CanLinkOnly(older,proposal)); // two panels for one light
  proposal.countX=1;proposal.artwork.resize(1);
  REQUIRE(preset::CanLinkOnly(older,proposal));
  auto paired=preset::WithPanelLink(older,proposal);
  REQUIRE(!preset::CanLinkOnly(paired,proposal));
  REQUIRE(Parse(Encode({{"test",paired}}),loaded));
  REQUIRE(loaded.at("test").artwork==proposal.artwork);
  loaded.at("test").UnlinkArtwork();
  REQUIRE(Encode(loaded)==Encode({{"test",older}}));
  older.disabled=true;
  REQUIRE(!preset::CanLinkOnly(older,proposal));
  older.disabled=false;older.pairPanel=true;
  REQUIRE(!preset::CanLinkOnly(older,proposal));
}

static void Profiles() {
  using namespace fixture;
  Table a, b;
  PtFixtureEdit edit;
  REQUIRE(!edit.HasOverride() && edit.sphereIntensity == 1 && edit.sphereLegacyPower);
  for (const auto shape : {PtShape::Rectangle, PtShape::Disc}) {
    PtFixtureEdit fresh;
    fresh.shape = shape;
    const auto preview = ActiveEdit(fresh);
    Table saved;
    REQUIRE(Parse(Encode({{"new_light",preview}}),saved));
    const auto &light = saved.at("new_light");
    REQUIRE(light.shape == shape && !light.legacyPower && light.Count() == 1);
    REQUIRE(light.depth == 12 && light.intensity == 12 && light.beamDegrees == 37);
    REQUIRE(light.recoveryPercent == 100 && light.fieldDegrees == 0);
    REQUIRE(light.beamWord == preview.beamWord && light.beamWord != 0);
    REQUIRE(light.beamWord == PtBeam::Evaluate(37,100,32,8,12,0,light.Disc()).bits);
  }
  edit.shape = PtShape::Rectangle;
  edit.offset[2] = -9.625f;
  edit.angles[1] = 51.2f;
  edit.intensity = .12345678f;
  edit.depth = 12.5f;
  edit.beamDegrees = 43.25f;
  edit.recoveryPercent = 78.5f;
  edit.pairPanel = true;
  a.emplace("test_light",edit);
  edit.pairPanel = false;
  a.emplace("test_light2",edit);
  REQUIRE(Parse(Encode(a),b) && Encode(a) == Encode(b));
  REQUIRE(b.at("test_light").intensity == edit.intensity);
  REQUIRE(!b.at("test_light").legacyPower && !b.at("test_light2").legacyPower);
  REQUIRE(b.at("test_light").beamDegrees == 43.25f && b.at("test_light2").recoveryPercent == 78.5f);
  REQUIRE(b.at("test_light").pairPanel && !b.at("test_light2").pairPanel);
  const std::string row = "a rectangle 0 0 0 90 0 0 12 24 1 3";
  const std::string head = "pt-fixtures 1\r\n";
  for (const auto &bad : {" 7", " panel 1 1", " panel -3 4", " panel 1 4294967296", " panel 2 1", " panel 1 2 extra"})
    REQUIRE(!Parse(head+row+bad,b));
  Table legacy;
  REQUIRE(Parse(head+row+" panel",legacy) && legacy.at("a").beamDegrees == 120 &&
          legacy.at("a").recoveryPercent == 0 && legacy.at("a").pairPanel);
  REQUIRE(legacy.at("a").legacyPower && legacy.at("a").beamWord == 0);
  REQUIRE(Parse(head+"d disc 0 0 0 90 0 0 10 2 4 fixed",legacy));
  const auto &disc = legacy.at("d");
  REQUIRE(disc.Disc() && disc.intensity == 2 && disc.depth == 4 && !disc.legacyPower);
  REQUIRE(disc.beamDegrees == PtBeam::Wide && disc.recoveryPercent == 0 && disc.beamWord == 0);
  Table fields, reloaded;
  REQUIRE(Parse(head+row+" beam 60 100 field 70 fixed mute sibling",fields));
  REQUIRE(fields.at("a").beamWord == PtBeam::Evaluate(60,100,12,24,3,70).bits);
  REQUIRE(Parse(Encode(fields),reloaded) && Encode(reloaded)==Encode(fields));
  REQUIRE(reloaded.at("a").fieldDegrees == 70 && reloaded.at("a").muteLinked=="sibling");
  REQUIRE(Parse(head+row+" field 140 panel",fields) && fields.at("a").recoveryPercent==0);
  for (auto suffix : {" field 0", " field 120", " field 171", " field nan", " field 160 field 161",
                      " beam 60 100 field 60.5", " fixed field 150"})
    REQUIRE(!Parse(head+row+suffix,b));
  Table mixed;
  REQUIRE(Parse(head+row+" beam 120 100\nb"+row.substr(1)+" fixed",mixed));
  REQUIRE(mixed.at("a").legacyPower && !mixed.at("b").legacyPower);
  REQUIRE(Parse(Encode(mixed),legacy) && Encode(legacy)==Encode(mixed));
  for (const auto &bad : {" fixed fixed", " panel fixed", " fixed beam 60 50", " fixed panel x", " beam", " beam 45", " beam 0 0", " beam 121 0", " beam 15 -1",
       " beam 60 101", " beam nan 0", " beam 45 0 x", " panel beam 50 0", " beam 50 0 panel panel"})
    REQUIRE(!Parse(head+row+bad,b));
  REQUIRE(!Parse(head+row+"\n"+row,b));
  std::string tooMany = head;
  for (unsigned i=0; i<=MaxPairs; ++i) tooMany += std::to_string(i)+row+" panel\n";
  REQUIRE(!Parse(tooMany,b));
  REQUIRE(!Parse(head+"x rectangle nan 0 0 90 0 0 1 1 1 1",b));
  REQUIRE(!Parse(head+"x rectangle 0 0 0 90 0 0 0 1 1 1",b));
  REQUIRE(!Parse(head+"x rectangle 0 0 0 90 0 0 1 1 1 -1",b));
  REQUIRE(!Parse(std::string(MaxBytes+1,'x'),b));
  REQUIRE(Encode(a) == Encode(b)); // no partial publication
  REQUIRE(Parse(Encode({}),b) && b.empty());

  const std::string child = "light_13 rectangle 0 0 6.65 90 90 0 32 8 1 0 beam 60 75 fixed";
  REQUIRE(Parse(head+child+" mute light_5399",b));
  REQUIRE(b.at("light_13").muteLinked == "light_5399");
  PtFixtureFeedback feedback;
  feedback.state = PtPreviewState::Captured;
  REQUIRE(!PtFixtureReadyToSave(b.at("light_13"),feedback));
  feedback.submitted = true;
  REQUIRE(!PtFixtureReadyToSave(b.at("light_13"),feedback));
  feedback.muted = true;
  REQUIRE(PtFixtureReadyToSave(b.at("light_13"),feedback));
  feedback.state = PtPreviewState::Unavailable;
  REQUIRE(!PtFixtureReadyToSave(b.at("light_13"),feedback));
  REQUIRE(PtFixtureReadyToSave(PtFixtureEdit{},feedback));
  REQUIRE(Parse(Encode(b),mixed) && Encode(mixed)==Encode(b));
  REQUIRE(!mixed.at("light_13").legacyPower && mixed.at("light_13").beamDegrees==60);
  for (const auto &suffix : {" mute", " mute light_13", " mute ../wrong", " mute x extra",
        " panel mute light_5399", " mute light_5399 panel",
        " mute light_5399\nlight_5399 rectangle 0 0 0 90 0 0 8 8 1 0"})
    REQUIRE(!Parse(head+child+suffix,mixed));
  REQUIRE(Encode(mixed)==Encode(b));
  b.at("light_13").muteLinked.clear();
  REQUIRE(Parse(Encode(b),mixed) && mixed.at("light_13").muteLinked.empty());
}

static void FixtureModes() {
  using namespace fixture;
  const std::string head="pt-fixtures 1\n";
  Table rows,again;
  REQUIRE(Parse(head+"a disabled\nb disabled sphere 12 3 fixed\nc sphere 8 1\n"
      "d disabled rectangle 1 2 3 90 30 0 10 6 2 5 fixed mute companion\n"
      "e rectangle 0 0 0 90 0 0 12 24 0 3\n",rows));
  REQUIRE(rows.at("a").shape==PtShape::Stock && rows.at("b").shape==PtShape::Sphere &&
          rows.at("c").shape==PtShape::Sphere && rows.at("d").IsRectangle());
  REQUIRE(Parse(Encode(rows),again));
  REQUIRE(Encode(again)==Encode(rows));
  REQUIRE(again.at("a").Off() && again.at("b").Off() && !again.at("c").Off());
  REQUIRE(again.at("d").Off() && again.at("e").Off());
  REQUIRE(again.at("d").muteLinked=="companion" && again.at("d").width==10);
  REQUIRE(!again.at("b").sphereLegacyPower && again.at("c").sphereLegacyPower);
  auto edited=again.at("d");
  edited.disabled=false;
  REQUIRE(!edited.Off() && edited.IsRectangle());
  edited.shape=PtShape::Sphere;
  REQUIRE(ActiveEdit(edited).muteLinked.empty() && edited.muteLinked=="companion");
  REQUIRE(!PtFixtureEdit{}.HasOverride());
  for(const char *bad:{"sphere 0 1","sphere 65 1","sphere 1 -1","sphere 4 65","sphere 4 nan",
      "sphere 8 1 fixed extra","disabled disabled","disabled sphere","disabled panel"})
    REQUIRE(!Parse(head+"x "+bad,again));
  REQUIRE(Encode(again)==Encode(rows));

  NativeSphereLight source{};
  source.identity = {5,4,11};
  source.revision=1;
  source.emitterRadius=4;
  source.influenceRadius=160;
  source.origin={2096,104,-568};
  source.radiance={4,2,1};
  std::array<float,3> fixed{1,.5f,.25f};
  auto row=source;
  REQUIRE(ApplySimpleFixture(PtFixtureEdit{},row,fixed) && SameSphereState(row,source));
  REQUIRE(ApplySimpleFixture(rows.at("c"),row,fixed));
  REQUIRE(row.emitterRadius==8 && row.radiance[0]==1 && row.origin==source.origin);
  REQUIRE(row.radiance[0]*64==source.radiance[0]*16);
  SphereLightTable table;
  REQUIRE(PackSphereLights({row},{source},table) && table.records.size()==1);
  REQUIRE(table.records[0].positionAndRadius[3]==8);
  for (const auto name:{"a","b","d"}) {
    row=source;
    REQUIRE(ApplySimpleFixture(rows.at(name),row,fixed) && !SphereActive(row));
    REQUIRE(PackSphereLights({row},{source},table) && table.records.empty());
    REQUIRE(table.previousToCurrent.at(0)==UINT32_MAX);
  }
  edited=rows.at("b");
  edited.disabled=false;
  REQUIRE(edited.sphereRadius==12 && edited.sphereIntensity==3);
  row=source;
  REQUIRE(ApplySimpleFixture(edited,row,fixed) && std::abs(row.radiance[0]-1.f/3)<.00001f);
  REQUIRE(row.radiance[1]==row.radiance[0]*.5f);
  REQUIRE(ApplySimpleFixture(edited,row,{}) && !SphereActive(row));
  REQUIRE(source.radiance[0]==4 && source.emitterRadius==4);
}

static void EditorGeometry() {
  using namespace fixture;
  // Translate an outward-facing panel from below a parallel roof to
  // flush, just through, and embedded. Reversing winding tests an object
  // facing the light in free space. A nearer front hit blocks a farther exit.
  auto roof=[](ApertureProbes &p,float z,bool front=false) {
    Point a{-12,-12,z},b{0,12,z},c{12,-12,z};
    if (front) std::swap(a,c);
    p.Test(a,b,c);
  };
  for(float z:{-1.f,0.f,.01f,.125f,2.f,7.99f,9.f}) {
    ApertureProbes p(2,1);
    roof(p,z);
    REQUIRE(p.Embedded()==(z>.02f && z<8));
  }
  ApertureProbes blocked(2,1);
  roof(blocked,4);
  roof(blocked,2,true);
  REQUIRE(!blocked.Embedded());
  ApertureProbes forward(2,1);
  roof(forward,2,true);
  roof(forward,4);
  REQUIRE(!forward.Embedded());
  ApertureProbes corner(2,1);
  corner.Test({1.6f,.7f,2},{1.9f,1.2f,2},{2.2f,.7f,2});
  REQUIRE(corner.Embedded());
  ApertureProbes outside(2,1);
  outside.Test({3,0,1},{4,1,1},{5,0,1});
  REQUIRE(!outside.Embedded());
  // Front and rear edges of the actual +/-8 cube at fixed FOV.
  float previous = 0;
  for (float z : {480.f,240.f,120.f,60.f,30.f,18.f}) {
    Point a{-8,8,z-8},b{8,8,z-8},c{-8,8,z+8},d{8,8,z+8};
    REQUIRE(ProjectEdge(a,b) && ProjectEdge(c,d));
    REQUIRE(b[0]-a[0] > previous && b[0]-a[0] > d[0]-c[0]);
    previous = b[0]-a[0];
  }
  Point a{0,0,-1},b{0,0,1};
  REQUIRE(ProjectEdge(a,b) && a[2]>0 && a[0]==.5f);
  a={-100,0,2}; b={100,0,2};
  REQUIRE(ProjectEdge(a,b) && a[0]==0 && b[0]==1);
  a={0,0,-3}; b={0,0,-2}; REQUIRE(!ProjectEdge(a,b));
  a={3,0,2}; b={5,0,2}; REQUIRE(!ProjectEdge(a,b));
  // A triangle through the middle need not touch any aperture edge.
  REQUIRE(CutsAperture({-.2f,0,-1},{.2f,0,-1},{0,0,1},2,1));
  REQUIRE(CutsAperture({-12,0,-1},{12,0,-1},{0,0,1},2,1));
  REQUIRE(CutsAperture({0,0,0},{1,1,1},{0,0,-1},2,1));
  REQUIRE(!CutsAperture({-12,3,-1},{12,3,-1},{0,3,1},2,1));
  REQUIRE(!CutsAperture({-2,-1,0},{2,-1,0},{2,1,0},2,1));
  REQUIRE(!CutsAperture({-2,1,0},{2,1,-2},{0,1,1},2,1));
  REQUIRE(!CutsAperture({-3,0,.001f},{3,0,-.001f},{0,0,0},2,1));
}

static void FieldFlux() {
  constexpr double pi = 3.14159265358979323846;
  double low = 1., high = 0.;
  for (int i=30;i<=240;++i) for (int j=i+2;j<=340;++j) {
    const float b = i*.5f, f = j*.5f;
    const auto beam = PtBeam::Evaluate(b,100,16,4,0,f);
    REQUIRE(PtBeam::Valid(beam.bits) && beam.Field()==f);
    REQUIRE(std::abs(beam.Relative(std::cos(b*PtBeam::Rad))-.5)<1.e-10);
    REQUIRE(std::abs(beam.Relative(std::cos(f*PtBeam::Rad))-.1)<1.e-10);
    REQUIRE(beam.Recovery() <= 1.+1.e-12 && beam.Recovery() > .9956);
    REQUIRE(beam.Peak()*64. < std::exp2(2015./160.));
    low = std::min(low,beam.Recovery());
    high = std::max(high,beam.Recovery());
  }
  std::cout << "Manual field normalized packed power " << low << " to " << high << "\n";
  REQUIRE(!PtBeam::Valid(PtBeam::Shaped|(120u<<23)|(120u<<14)));
  constexpr float w=36.5f,h=12.75f,d=16;
  // Integrate the real angular response with an independent uniform cosine
  // and azimuth grid, without the analytic overlap or integral.
  for (float b : {15.f,60.f,120.f}) for (float f : {b+1.f,b+10.f,b+50.f}) {
    const auto beam = PtBeam::Evaluate(b,100,w,h,d,f);
    constexpr int N=32768, M=128;
    double power=0.,clear=0.,last=0.;
    for (int i=0;i<N;++i) {
      const double mu=(i+.5)/N, relative=beam.Relative(mu);
      REQUIRE(relative>=last && relative<=1.);
      last=relative;
      const double flux=2.*relative*beam.Peak()/N;
      power+=flux;
      const double shift=d*std::sqrt(1.-mu*mu)/mu;
      if (shift>std::hypot(w,h)) continue;
      for (int k=0;k<M;++k) {
        const double phi=(pi*.5)*(k+.5)/M;
        clear+=flux*std::max(0.,1.-shift*std::cos(phi)/w)*
            std::max(0.,1.-shift*std::sin(phi)/h)/M;
      }
    }
    REQUIRE(std::abs(power-1.)<.00005 && std::abs(clear-beam.transmission)<.0001);
    REQUIRE(clear*beam.Recovery()>.995 && clear*beam.Recovery()<1.0001);
  }
  REQUIRE(PtBeam::Evaluate(60,100,.25f,.25f,1024,70).limited);
  REQUIRE(PtBeam::Evaluate(60,100,w,h,d,70).Relative(.7) <
          PtBeam::Evaluate(60,100,w,h,d,110).Relative(.7));
}

static void BeamFlux() {
  // Independent cosine-weighted integration over outgoing rays. For every
  // direction, count the exact fraction of rear points clearing the front.
  constexpr double pi = 3.14159265358979323846;
  constexpr int N = 8192, M = 128;
  constexpr float w = 36.5f, h = 12.75f, d = 16.f;
  double previous = 0;
  for (float angle : {120.f,90.f,60.f,45.f,30.f,15.f}) {
    auto b = PtBeam::Evaluate(angle,0,w,h,d);
    REQUIRE(PtBeam::Valid(b.bits) && b.Recovery()==1 && (b.bits == 0) == (angle == 120.f));
    if (angle==60) REQUIRE(b.bits == (647u<<17));
    const double g = b.Peak(), c = std::cos(pi*angle/360.);
    REQUIRE(std::abs(c/std::pow(1+(g-1)*(1-c*c),2)-.5) < .001);
    double power = 0, escaped = 0;
    for (int i=0;i<N;++i) {
      const double s2 = (i+.5)/N;
      const double gain = g/std::pow(1+(g-1)*s2,2);
      power += gain/N;
      const double shift = d*std::sqrt(s2/(1.-s2));
      for (int j=0;j<M;++j) {
        const double phi = (pi*.5)*(j+.5)/M;
        escaped += gain*std::max(0.,1.-shift*std::cos(phi)/w)*
            std::max(0.,1.-shift*std::sin(phi)/h)/(N*M);
      }
    }
    REQUIRE(std::abs(power-1) < 1.e-6 && std::abs(escaped-b.transmission)<.0001);
    REQUIRE(b.transmission > previous);
    previous = b.transmission;
    REQUIRE(PtBeam::Evaluate(angle,100,w,h,0).bits == b.bits);
    for (float pct : {50.f,100.f}) {
      auto recovered = PtBeam::Evaluate(angle,pct,w,h,d);
      const double target = b.transmission+(1-b.transmission)*pct*.01;
      const double actual = recovered.transmission*recovered.Recovery();
      REQUIRE(!recovered.limited && actual <= target+1.e-12 && target-actual < 1./256.);
    }
    std::cout << angle << " degrees, normalized power " << power << ", clear fraction " << escaped << "\n";
  }
  auto tiny = PtBeam::Evaluate(120,100,.25f,.25f,1024);
  REQUIRE(tiny.limited && tiny.Recovery() == 64 && tiny.transmission > 0);
  REQUIRE(tiny.transmission < 2.e-8 && PtBeam::Valid(tiny.bits));
  REQUIRE(!PtBeam::Valid(7u) && !PtBeam::Valid(16383u << 3));
}

static void GridAndDisc() {
  using namespace fixture;
  const std::string head="pt-fixtures 1\n";
  const std::string disc="a disc 1 2 3 90 30 0 16 1 8 beam 60 100 field 85 fixed";
  Table rows,again;
  REQUIRE(Parse(head+disc+" grid 2 3 32 48 0 mute other\n"
      "b sphere 7 2 offset -4 0 9 fixed\n"
      "c disabled rectangle 0 0 0 0 0 0 4 8 2 0 grid 8 8 10 10 1",rows));
  REQUIRE(Parse(Encode(rows),again) && Encode(rows)==Encode(again));
  REQUIRE(again.at("b").offset[0]==-4 && again.at("b").offset[2]==9 && !again.at("b").sphereLegacyPower);
  REQUIRE(again.at("c").Count()==64 && again.at("c").CellIntensity()==2 && again.at("c").disabled);
  for (const auto &bad : {" panel"," grid 0 2 1 1 0"," grid 9 8 1 2 1"," grid 2 2 0 2 0",
        " grid 2 2 1 1 3"," grid 1 2 3 4 0 panel"})
    REQUIRE(!Parse(head+disc+bad,again));
  REQUIRE(!Parse(head+"b sphere 4 1 offset 0 1",again));
  REQUIRE(!Parse(head+"b sphere 4 1 offset 0 0 4097",again));
  REQUIRE(!Parse(head+"c rectangle 0 0 0 0 0 0 2 3 1 0 grid 2 1 16 16 0 panel",again));
  auto e=rows.at("a");
  REQUIRE(e.Disc() && e.Height()==16 && e.Count()==6 && e.X(0)==-16 && e.Y(0)==-48 && e.Y(5)==48);
  REQUIRE(e.beamWord==PtBeam::Evaluate(60,100,16,16,8,85,true).bits);
  REQUIRE(GridFits(e,11,5) && !GridFits(e,11,4) && !GridFits(e,1u<<24,10));
  NativeSphereLight base{};
  base.identity={23,11,45}; base.revision=7; base.emitterRadius=2;
  base.entityNumber=56; base.influenceRadius=100; base.radiance={1,2,3};
  base.rectangle={{0,0,-1},16,16,0,8,e.beamWord,true};
  REQUIRE(ScaleFixture(base,e.CellIntensity()));
  std::vector<NativeSphereLight> cells;
  for (int i=0;i<e.Count();++i) cells.push_back(GridCell(base,e,i,{0,1,0},{-1,0,0}));
  REQUIRE(cells[0].origin[0]==48 && cells[0].origin[1]==-16 && cells[5].origin[0]==-48);
  SphereLightTable table;
  REQUIRE(PackSphereLights(cells,{},table) && table.records.size()==6);
  REQUIRE((table.records[0].flags & PtDiscFlag) && table.records[0].identityA==11);
  REQUIRE(std::abs(table.records[0].normalAndArea[3]-201.06193f)<.001f);
  REQUIRE(std::abs(6*table.records[0].radianceAndLuminance[0]*table.records[0].normalAndArea[3]-50.26548f)<.001f);
  e.countX=3;
  auto same=GridCell(base,e,3,{0,1,0},{-1,0,0});
  REQUIRE(same.identity==cells[2].identity && same.origin!=cells[2].origin);
  REQUIRE(PackSphereLights({same},cells,table) && table.currentToPrevious[0]==2 && (table.records[0].flags&(1u<<26)));
  same.identity.generation++;
  REQUIRE(PackSphereLights({same},cells,table) && table.currentToPrevious[0]==UINT32_MAX);
  const auto diffuse=PtBeam::Evaluate(120,0,16,16,8,0,true);
  REQUIRE(std::abs(diffuse.transmission-.38196601125)<1e-8);
  for (float field : {70.f,110.f}) {
    const auto beam=PtBeam::Evaluate(60,100,16,16,8,field,true);
    double escaped=0.;
    for (int j=0;j<32768;++j) {
      const double mu=(j+.5)/32768;
      escaped+=2.*beam.Relative(mu)*beam.Peak()*PtBeam::Curve::DiscClear(.5*std::sqrt(1.-mu*mu)/mu)/32768;
    }
    REQUIRE(std::abs(escaped-beam.transmission)<1e-5 && escaped*beam.Recovery()>.995);
  }
  const Point a{7,7,-1},b{7,7,1},c{7,8,1};
  REQUIRE(CutsAperture(a,b,c,8,8) && !CutsAperture(a,b,c,8,8,true));
  REQUIRE(CutsAperture({0,0,-1},{0,0,1},{1,1,1},8,8,true));
  std::cout<<"PT grid, disc, sphere offset and history controls passed\n";
}

static void JointLightIdentity() {
  struct Entity {
    struct Args {
      const char *name;
      const char *GetString(const char *,const char *) const { return name; }
    } spawnArgs;
    const char *name;
    int entityNumber;
    const char *GetName() const { return name; }
  };
  struct Light : Entity {
    const Entity *master=nullptr;
    int joint=-1;
    bool restored=false;
    const Entity *GetBindMaster() const { return master; }
    int GetBindJoint() const { return joint; }
    bool RestoredFromSave() const { return restored; }
  };
  struct World {
    int initial=5;
    std::map<std::string,const Entity *> live;
    bool IsInitialMapEntity(int n) const { return n==initial; }
    const Entity *FindEntity(const char *name) const {
      auto it=live.find(name);
      return it==live.end()?nullptr:it->second;
    }
  } world;
  Entity owner{{"char_sentry_1"},"char_sentry_1",5};
  Light light{{{"char_sentry_1_light"},"char_sentry_1_light",45}};
  world.live={{owner.name,&owner},{light.name,&light}};
  auto key=[&]{return fixture::ProfileLightName(world,light,-1);};
  fixture::Table rows;
  REQUIRE(fixture::Parse("pt-fixtures 1\nchar_sentry_1_light disc 0 0 0 20 0 0 32 12 12 beam 30.9 100 fixed\n",rows));
  REQUIRE(!key()); // runtime spawn before bind
  light.master=&owner;
  REQUIRE(!key()); // ordinary bind, missing joint
  light.joint=3;
  REQUIRE(key() && rows.at(key()).Disc());
  light.entityNumber=67; // new map instance, different slot
  REQUIRE(key() && rows.at(key()).width==32);
  world.initial=-1; // stale or runtime parent
  REQUIRE(!key());
  light.restored=true;
  REQUIRE(key() && rows.at(key()).Disc());
  light.restored=false;
  world.initial=5;
  owner.spawnArgs.name="";
  REQUIRE(!key());
  owner.spawnArgs.name=owner.name;
  world.live[owner.name]=&light;
  REQUIRE(!key());
  world.live[owner.name]=&owner;
  world.live[light.name]=&owner;
  REQUIRE(!key());
  world.live[light.name]=&light;
  light.spawnArgs.name="";
  REQUIRE(!key());
  light.spawnArgs.name=light.name="char_sentry_10_light";
  world.live[light.name]=&light;
  REQUIRE(!key()); // different owner with a common prefix
  light.master=nullptr;
  world.initial=light.entityNumber;
  REQUIRE(key()); // original named map light
  light.name="renamed";
  REQUIRE(!key());
  std::cout<<"Joint fixture fresh map, restart, restore and stale names passed\n";
}

static void WeaponGlows() {
  namespace e=dynamic_light::effects;
  const auto nozzle=e::GlowKey("Weapon_PlasmaGun",nullptr);
  const auto side=e::GlowKey("weapon_grabber","light_side");
  const auto blue=e::GlowKey("weapon_grabber","gLightBlue");
  const auto display=e::Key("display","weapon_plasmagun");
  REQUIRE(nozzle=="glow/weapon_plasmagun/nozzle");
  REQUIRE(side=="glow/weapon_grabber/light/light_side" && blue=="glow/weapon_grabber/light/glightblue");
  REQUIRE(nozzle!=e::GlowKey("weapon_plasmagun","nozzle"));
  REQUIRE(e::GlowKey(nullptr,nullptr).empty() && e::GlowKey("weapon_grabber","").empty());
  REQUIRE(e::GlowKey("weapon/grabber","light").empty());
  e::Draft draft;
  std::string disk;
  auto save=[&](const std::string &bytes){disk=bytes;return true;};
  draft.Select("glow");
  draft.edit.mode=e::Off;
  REQUIRE(draft.Preview(false) && draft.Save(save));
  e::Frame disabled;
  disabled.rows=draft.saved;
  REQUIRE(disabled.Observe(nozzle).mode==e::Off && disabled.Observe(side).mode==e::Off);
  REQUIRE(disabled.Observe(display).mode==e::Stock);
  REQUIRE(disabled.Observe("muzzle/weapon_plasmagun").mode==e::Stock);
  REQUIRE(disabled.Observe("flight/projectile_plasma").mode==e::Stock);
  e::History recent;
  recent.Record(disabled);
  REQUIRE(std::find(recent.recent.begin(),recent.recent.end(),side)!=recent.recent.end());
  draft.Select("glow/weapon_grabber");
  REQUIRE(draft.edit.mode==e::Off);
  draft.edit.mode=e::Custom;
  draft.edit.intensity=.125f;
  draft.edit.diameter=4;
  REQUIRE(draft.Preview(false) && draft.Save(save));
  draft.Select(blue);
  REQUIRE(draft.edit.mode==e::Custom);
  draft.edit.mode=e::Stock;
  REQUIRE(draft.Preview(false) && draft.Save(save));
  e::Rows reloaded;
  REQUIRE(e::Parse(disk,reloaded) && e::Encode(reloaded)==disk);
  REQUIRE(e::Resolve(reloaded,blue).mode==e::Stock && e::Resolve(reloaded,nozzle).mode==e::Off);
  REQUIRE(disabled.Observe(side).mode==e::Off); // earlier frame keeps its own snapshot
  const auto p=e::Resolve(reloaded,side);
  NativeSphereLight row{};
  row.emitterRadius=4;
  row.radiance={8,4,0};
  REQUIRE(dynamic_light::ApplyEffect(p,row) && row.emitterRadius==2);
  REQUIRE(row.radiance[0]==4 && row.radiance[1]==2 && row.radiance[2]==0);
  REQUIRE(draft.Preview(true) && draft.edit.intensity==.125f && draft.Save(save));
  REQUIRE(e::Resolve(*draft.saved,blue).mode==e::Custom);

  // Native display centered away from the world origin. Width 6 -> 3.
  struct Projection {
    std::array<float,4> s{.16666667f,0,0,-.5f}, t{0,.16666667f,0,1.5f}, falloff{0,0,.16666667f,.5f};
    std::array<float,3> rgb{4,0,2};
  } gui;
  const auto stock=gui;
  REQUIRE(dynamic_light::ApplyDisplay({},3,gui) && gui.rgb==stock.rgb && gui.s==stock.s);
  auto d=p;
  d.diameter=3;
  REQUIRE(dynamic_light::ApplyDisplay(d,3,gui));
  REQUIRE(gui.s[0]*6+gui.s[3]==.5f && gui.t[1]*-6+gui.t[3]==.5f);
  REQUIRE(gui.falloff[2]*1.5f+gui.falloff[3]==1.f);
  REQUIRE(gui.rgb[0]==.5f && gui.rgb[1]==0 && gui.rgb[2]==.25f);
  d.mode=e::Off;
  REQUIRE(dynamic_light::ApplyDisplay(d,3,gui) && gui.rgb[0]==0 && gui.rgb[2]==0);
  REQUIRE(dynamic_light::ApplyEffect(d,row) && !SphereActive(row));
}

static void CombatLights() {
  namespace e=dynamic_light::effects;
  const auto flight=e::Key("flight","FireBall");
  const auto hit=e::Key("explosion","FireBall");
  REQUIRE(flight=="flight/fireball" && hit=="explosion/fireball");
  REQUIRE(e::Key("fx","FX\\BURST")=="fx/fx/burst");
  REQUIRE(e::Key("muzzle",nullptr).empty() && e::Key("flight","*unknown*").empty());
  REQUIRE(!e::ValidKey("muzzle/") && !e::ValidKey("flashlight/test"));
  REQUIRE(inventory_paths::PtIndexRename("fs_savepath",std::string(e::Path)+".tmp-1-3",e::Path));
  REQUIRE(!inventory_paths::PtIndexRename("fs_basepath",std::string(e::Path)+".tmp-1-3",e::Path));
  REQUIRE(!inventory_paths::PtIndexRename("fs_savepath","pt/lights/dynamic.txt.tmp-1-3",e::Path));
  e::Draft d;
  d.Select("flight");
  d.edit.mode=e::Custom;
  d.edit.intensity=2;
  REQUIRE(d.Preview(false));
  e::Frame frame;
  frame.rows=d.active;
  REQUIRE(frame.Observe(flight).intensity==2 && frame.Observe(hit).mode==e::Stock);
  REQUIRE(frame.Observe(flight).mode==e::Custom && frame.seen.size()==2);
  // The held and airborne projectile are one light across multiple
  // frames. Impact replaces it and must not evict its editable entry.
  e::History sequence;
  for (const auto &phase:{flight,flight,hit}) {
    e::Frame current;
    current.rows=d.active;
    const auto preset=current.Observe(phase);
    REQUIRE(preset.intensity==(phase==flight?2.f:1.f));
    sequence.Record(current);
  }
  sequence.Record({});
  REQUIRE(sequence.recent.size()==2 && sequence.recent[0]==hit && sequence.recent[1]==flight);
  std::string disk;
  auto write=[&](const std::string &text){disk=text;return true;};
  REQUIRE(d.Save(write));
  d.Select(flight);
  REQUIRE(d.edit.intensity==2);
  d.edit.mode=e::Off;
  REQUIRE(d.Preview(false) && e::Resolve(*d.active,flight).mode==e::Off);
  REQUIRE(!d.Save([](const auto&){return false;}) && d.saved==frame.rows);
  REQUIRE(e::Resolve(*frame.rows,flight).mode==e::Custom);
  REQUIRE(d.Save(write));
  e::Rows parsed;
  REQUIRE(e::Parse(disk,parsed) && e::Encode(parsed)==disk);
  REQUIRE(e::Resolve(parsed,flight).mode==e::Off && e::Resolve(parsed,"flight/other").intensity==2);
  REQUIRE(e::Resolve(parsed,"fx/fireball").mode==e::Stock && e::Resolve(parsed,hit).mode==e::Stock);
  REQUIRE(d.Preview(true) && d.edit.intensity==2 && d.edit.mode==e::Custom);
  d.Select("muzzle/rifle"); // discard unsaved reset
  REQUIRE(e::Resolve(*d.active,flight).mode==e::Off);
  d.Select(flight);
  REQUIRE(d.Preview(true) && d.Save(write) && !d.saved->count(flight));
  REQUIRE(!e::Parse(disk+"flight 1 1 0 6500 1 1 1\n",parsed));
  REQUIRE(!e::Parse(disk+"explosion 1 1 129 6500 1 1 1\n",parsed));
  REQUIRE(!e::Parse(disk+"fx 1 1 0 6500 1 1 1 extra\n",parsed));
  REQUIRE(parsed.size()==2 && parsed.at(flight).mode==e::Off);
  e::History history;
  history.Record(frame);
  REQUIRE(history.recent.front()==hit);
  for (size_t i=0;i<e::MaxRecent+5;++i) {
    e::Frame next;
    next.equipped="muzzle/rifle";
    next.Observe("ai_muzzle/"+std::to_string(i));
    history.Record(next);
  }
  REQUIRE(history.recent.size()==e::MaxRecent && history.equipped=="muzzle/rifle");
  e::Frame quiet;
  history.Record(quiet);
  REQUIRE(history.equipped.empty() && !history.recent.empty());
  NativeSphereLight base{};
  base.identity={8,3,100};
  base.revision=1;
  base.emitterRadius=4;
  base.influenceRadius=200;
  base.radiance={8,4,0};
  base.origin={3,4,5};
  auto row=base;
  REQUIRE(dynamic_light::ApplyEffect({},row) && SameSphereState(base,row));
  e::Settings p;
  p.mode=e::Custom;
  REQUIRE(dynamic_light::ApplyEffect(p,row) && SameSphereState(base,row));
  p.diameter=16;
  p.intensity=3;
  p.tint[1]=.5f;
  REQUIRE(dynamic_light::ApplyEffect(p,row));
  REQUIRE(row.radiance[0]==6 && row.radiance[1]==1.5f && row.radiance[2]==0);
  REQUIRE(row.emitterRadius==8 && row.influenceRadius==base.influenceRadius && row.origin==base.origin);
  SphereLightTable packed;
  REQUIRE(PackSphereLights({row},{base},packed) && packed.records.size()==1);
  REQUIRE(packed.records[0].flags&(1u<<26));
  auto faded=base;
  faded.radiance[0]*=.25f;
  REQUIRE(dynamic_light::ApplyEffect(p,faded) && faded.radiance[0]==row.radiance[0]*.25f);
  auto replacement=base;
  ++replacement.identity.generation;
  REQUIRE(PackSphereLights({replacement},{row},packed));
  REQUIRE(packed.previousToCurrent[0]==UINT32_MAX && packed.currentToPrevious[0]==UINT32_MAX);
  auto muted=row;
  p.mode=e::Off;
  REQUIRE(dynamic_light::ApplyEffect(p,muted) && !SphereActive(muted));
  REQUIRE(PackSphereLights({muted},{row},packed) && packed.records.empty() &&
          packed.previousToCurrent[0]==UINT32_MAX);
  p.mode=e::Custom;
  REQUIRE(dynamic_light::ApplyEffect(p,muted) && !SphereActive(muted));
  row.projector.slope=.5f;
  REQUIRE(!dynamic_light::ApplyEffect(p,row));
  std::cout<<"Combat light scopes, save, history, fade, mute and replacement passed\n";
}

static void FixtureFlashlights() {
  namespace d=dynamic_light;
  PtFixtureEdit edit;
  edit.shape=PtShape::Flashlight;
  edit.flashlight.profile.rings[0]={54,7,65};
  edit.flashlight.profile.rings[1]={68,6,-50};
  edit.flashlight.offset={2,3,4};
  edit.flashlight.intensity=2;
  edit.beamRange=640;
  auto off=edit;
  off.disabled=true;
  PtFixtureEdit point;
  point.shape=PtShape::Sphere;
  fixture::Table parsed;
  const auto text=fixture::Encode({{"beam",edit},{"fill",point},{"disabled",off}});
  REQUIRE(fixture::Parse(text,parsed) && fixture::Encode(parsed)==text);
  REQUIRE(parsed.at("disabled").Off() && parsed.at("disabled").IsFlashlight());
  REQUIRE(!parsed.at("fill").IsFlashlight() && !parsed.at("beam").Off());
  REQUIRE(!fixture::Parse(text+"bad flashlight 640 4 2 8\n",parsed));
  auto bad=edit;
  bad.flashlight.mode=d::Texture;
  REQUIRE(!fixture::Parse(fixture::Encode({{"bad",bad}}),parsed));
  bad=edit;
  bad.beamRange=0;
  REQUIRE(!fixture::Parse(fixture::Encode({{"bad",bad}}),parsed));
  NativeSphereLight base{};
  base.identity={23,14,55};
  base.revision=1;
  base.emitterRadius=4;
  base.influenceRadius=32;
  base.radiance={4,4,4};
  base.origin={8,16,32};
  const d::Vector rgb{1,.5f,0};
  auto sentry=base;
  REQUIRE(d::ApplyFixtureBeam(edit.flashlight,{1,0,0},{0,-.5f,0},{0,0,.5f},640,rgb,sentry));
  REQUIRE(sentry.origin[0]==12 && sentry.origin[1]==14 && sentry.origin[2]==35);
  REQUIRE(sentry.projector.axis[0]==1 && sentry.influenceRadius==640 && sentry.radiance[2]==0);
  REQUIRE(sentry.radiance[0]==512 && sentry.radiance[1]==256);
  REQUIRE(!SameSphereState(base,sentry));
  // Both stock flashlight zombies, including the slightly skewed right axis.
  for (float x:{264.f,272.f}) {
    auto beam=base;
    REQUIRE(d::ApplyFixtureBeam(edit.flashlight,{x,0,272},{200,0,-200},{0,-208,0},640,rgb,beam));
    REQUIRE(std::abs(beam.projector.axis[0]/beam.projector.axis[2]-x/272)<.00001f);
    auto fill=base;
    ++fill.identity.slot;
    SphereLightTable packed;
    REQUIRE(PackSphereLights({beam,fill},{},packed) && packed.records.size()==2);
    REQUIRE((packed.records[0].flags&PtProjectorFlag) && !(packed.records[1].flags&PtProjectorFlag));
    REQUIRE(fixture::ApplySimpleFixture(off,fill,rgb) && !SphereActive(fill));
    REQUIRE(PackSphereLights({beam,fill},{},packed) && packed.records.size()==1);
    REQUIRE(packed.records[0].padding0&PtRadialLens);
  }
  auto invalid=base;
  REQUIRE(!d::ApplyFixtureBeam(edit.flashlight,{1,0,0},{2,0,0},{0,0,1},640,rgb,invalid));
  REQUIRE(SameSphereState(invalid,base));
  edit.flashlight.mode=d::Circular;
  auto dark=base;
  REQUIRE(d::ApplyFixtureBeam(edit.flashlight,{1,0,0},{0,-1,0},{0,0,1},640,{},dark));
  REQUIRE(!SphereActive(dark) && !(dark.projector.lens&PtRadialLens));
}

static void FlashlightProfile() {
  using namespace dynamic_light;
  const std::string old="pt-dynamic-1\r\nflashlight classic 1 2 4 60 0.25 5200 1 0.8 0.5 1 -2 0 3 0 0\r\n";
  Table entries;
  REQUIRE(Parse(old,entries) && entries.at("classic").mode==Circular);
  const auto &oldLens=entries.at("classic");
  REQUIRE(oldLens.tint[1]==.8f && oldLens.offset[1]==-2 && oldLens.angles[0]==3);
  REQUIRE(oldLens.profile.spill==12 && oldLens.profile.rings[0].contrast==0);
  Preset p;
  p.mode=Focused;
  auto build=[](const Preset &edit) {
    NativeSphereLight result{};
    result.identity={11,22,33};
    result.revision=1;
    REQUIRE(Apply(edit,{0,0,1},{-1,0,0},{0,1,0},1280,0x00040002u,{1,1,1},result));
    return result;
  };
  auto profile=[](const NativeSphereLight &light,float r) {
    const auto &lens=light.projector;
    return radial::PtRadialProfile(r,lens.lens,lens.textures,lens.right);
  };
  const auto base=build(p);
  REQUIRE(base.projector.lens&PtRadialLens);
  REQUIRE(profile(base,0)==1 && profile(base,.1f)==1);
  REQUIRE(profile(base,.2f)<1 && profile(base,.2f)>.13f);
  REQUIRE(std::abs(profile(base,.5f)-.12f)<.001f);
  REQUIRE(profile(base,.95f)>0 && profile(base,.95f)<profile(base,.5f));
  REQUIRE(profile(base,1)==0 && profile(base,1.01f)==0);
  const float radius=std::tan(8.f*.01745329252f)/base.projector.slope;
  REQUIRE(std::fabs(profile(base,radius*(1-.45f*.5f))-.56f)<.004f);
  p.profile.rings[0]={54,7,65};
  p.profile.rings[1]={68,6,-100};
  const auto rings=build(p);
  REQUIRE(profile(rings,0)==1 && profile(rings,.4f)==profile(base,.4f));
  REQUIRE(std::fabs(profile(rings,.54f)-1.65f*profile(base,.54f))<.001f);
  // 68% rounds to sample 173/255 with a 15/255 half-width. The
  // -100% notch is black at that packed center, just off the input.
  REQUIRE((rings.projector.right&0xffffu)==(173u|(15u<<8)));
  REQUIRE(profile(rings,173.f/255.f)==0);
  const float x=.4f/15.f;
  REQUIRE(std::fabs(profile(rings,.68f)-profile(base,.68f)*x*x*(3-2*x))<1.e-6f);
  REQUIRE(rings.radiance==base.radiance);
  entries["mounted"]=p;
  const auto text=Encode(entries);
  REQUIRE(Parse(text,entries) && entries.size()==2 && Encode(entries)==text);
  REQUIRE(entries.at("classic").offset[1]==-2 && SameSphereState(build(entries.at("mounted")),rings));
  REQUIRE(!Parse(text+"flashlight short 4 1 8 53 0 6500 1 1 1 0 0 0 0 0 0\n",entries));
  REQUIRE(Encode(entries)==text);
  SphereLightTable packed,remap;
  REQUIRE(PackSphereLights({rings},{},packed) && packed.records.size()==1);
  const auto &row=packed.records[0];
  REQUIRE(row.instanceId==rings.projector.textures && row.primitiveIndex==rings.projector.right);
  REQUIRE((row.padding0&~7u)==rings.projector.lens);
  REQUIRE(RemapPreparedSphereLights({rings},{rings},packed,remap));
  REQUIRE(remap.records[0].flags&(1u<<25));
  for (int i=0;i<7;++i) {
    auto edited=p;
    switch (i) {
      case 0: edited.profile.hotspot+=1; break;
      case 1: edited.profile.softness+=.1f; break;
      case 2: edited.profile.spill+=2; break;
      case 3: edited.profile.rings[0].center+=1; break;
      case 4: edited.profile.rings[1].halfWidth+=1; break;
      case 5: edited.profile.rings[1].contrast+=5; break;
      case 6: edited.mode=Circular; break;
    }
    const auto changed=build(edited);
    REQUIRE(!SameSphereState(rings,changed) && !PreparedSphereMatches({changed},packed));
    REQUIRE(RemapPreparedSphereLights({rings},{changed},packed,remap));
    REQUIRE(remap.records[0].flags&(1u<<26));
    REQUIRE((remap.records[0].padding0&~7u)==rings.projector.lens);
  }
  auto invalid=rings;
  invalid.projector.textures&=~0xff00u;
  REQUIRE(!PackSphereLights({invalid},{},remap));
  p.profile.rings[0].contrast=-101;
  REQUIRE(!Parse(Encode({{"bad",p}}),entries));
  p.profile.rings[0].contrast=0;
  p.profile.hotspot=p.degrees;
  REQUIRE(!p.Valid());
  // Exercise hard edges, coincident rings, max gain and narrowest hotspot.
  for (float softness:{0.f,.5f,1.f}) for (float spill:{0.f,12.f,100.f})
    for (float contrast:{-100.f,0.f,150.f}) {
      p.edge=p.profile.softness=softness;
      p.profile.spill=spill;
      p.profile.hotspot=2;
      p.degrees=150;
      p.profile.rings[0]=p.profile.rings[1]={50,25,contrast};
      const auto light=build(p);
      REQUIRE(profile(light,0)==1 && profile(light,1)==0);
      for (int j=0;j<=4096;++j) {
        const auto v=profile(light,float(j)/4096);
        REQUIRE(v>=0 && v<=6.25f);
      }
    }
  std::cout<<"Flashlight hotspot, spill, rings, v1 migration and history passed\n";
}

static void Flashlight() {
  using namespace dynamic_light;
  Table parsed;
  Preset p;
  p.offset={1,2,3};
  p.angles={90,0,0};
  const auto text=Encode({{"weapon_flashlight",p},{"weapon_flashlight_new",Preset{}}});
  REQUIRE(Parse(text,parsed) && parsed.size()==2 && Encode(parsed)==text);
  REQUIRE(!Parse(text+text.substr(text.find('\n')+1),parsed) && parsed.size()==2);
  Selection selection;
  selection.saved=parsed;
  REQUIRE(selection.Select("weapon_flashlight") && selection.draft.offset==p.offset);
  selection.draft.intensity=3.f;
  selection.preview=true;
  REQUIRE(!selection.Select("weapon_flashlight") && selection.preview);
  REQUIRE(!selection.Save([](const auto &) {return false;}));
  REQUIRE(selection.preview && selection.draft.intensity==3.f && Encode(selection.saved)==text);
  std::string disk;
  auto write=[&](const std::string &data){disk=data;return true;};
  REQUIRE(selection.Save(write) && !selection.preview && Parse(disk,parsed));
  REQUIRE(parsed.at("weapon_flashlight").intensity==3.f && parsed.at("weapon_flashlight_new").intensity==1.f);
  selection.preview=true;
  selection.draft.intensity=5.f;
  selection.Revert();
  REQUIRE(selection.draft.intensity==3.f && !selection.preview);
  REQUIRE(selection.Select("weapon_flashlight_new") && selection.draft.intensity==1.f);
  selection.draft={};
  selection.preview=selection.reset=true;
  REQUIRE(selection.Save(write) && Parse(disk,parsed) && parsed.size()==1 && parsed.count("weapon_flashlight"));
  REQUIRE(selection.Select("") && selection.key.empty() && !selection.Save(write));
  REQUIRE(!Parse(text+"other broken",parsed));
  REQUIRE(!Parse(Encode({{"unknown role",p}}),parsed));
  REQUIRE(inventory_paths::PtIndexRename("fs_savepath",std::string(Path)+".tmp-12-34",Path));
  REQUIRE(!inventory_paths::PtIndexRename("fs_savepath",std::string(Path)+".tmp-12-34","pt/lights/custom.txt"));
  REQUIRE(!inventory_paths::PtIndexRename("fs_basepath",std::string(Path)+".tmp-12-34",Path));
  const Vector z{0,0,1},right{-1,0,0},up{0,1,0},rgb{4,2,1};
  const uint32_t images=4u|(8u<<16);
  NativeSphereLight base{};
  base.identity={23,14,55};
  base.revision=1;
  base.portalDepth=2;
  base.portalArea=9;
  base.emitterRadius=4;
  base.influenceRadius=1280;
  base.radiance=rgb;
  auto build=[&](Preset edit) {
    auto beam=base;
    REQUIRE(Apply(edit,z,right,up,1280,images,rgb,beam));
    return beam;
  };
  // Switch shoulder -> classic -> shoulder with a pending lens edit.
  // Classic must reproduce native placement even with pitch and roll.
  for (int mode:{Texture,Circular,Focused}) {
    Selection shared;
    auto &saved=shared.saved["mounted"];
    saved.mode=mode;
    saved.offset={-6.05f,1.35f,8.55f};
    saved.angles={10.7f,-4.f,12.f};
    saved.diameter=11.5f;
    saved.degrees=61.33f;
    saved.kelvin=7920;
    saved.profile.rings[0]={54,7,65};
    REQUIRE(shared.Select("mounted"));
    shared.draft.intensity=6.91f;
    shared.preview=true;
    const auto shoulder=build(shared.PlayerBeam(false));
    auto native=shared.draft;
    native.offset={};
    native.angles={};
    const auto classic=build(shared.PlayerBeam(true));
    REQUIRE(classic.origin==base.origin && classic.projector.axis==z);
    REQUIRE(SameSphereState(classic,build(native)));
    REQUIRE(shoulder.origin!=classic.origin && shoulder.projector.axis!=classic.projector.axis);
    REQUIRE(shoulder.radiance==classic.radiance && shoulder.emitterRadius==classic.emitterRadius);
    REQUIRE(shared.preview && shared.draft.offset==saved.offset && shared.draft.angles==saved.angles);
    REQUIRE(SameSphereState(shoulder,build(shared.PlayerBeam(false))));
  }
  const auto beam=build({});
  SphereLightTable packed,history;
  REQUIRE(PackSphereLights({beam},{},packed));
  const auto &r=packed.records.at(0);
  REQUIRE((r.flags&PtProjectorFlag) && r.normalAndArea[2]==1 && r.instanceId==images);
  REQUIRE(std::abs(r.uvOrDoomParams[1]-.5f)<.00001f && r.uvOrDoomParams[0]==1280);
  REQUIRE(r.uvOrDoomParams[2]==2 && r.uvOrDoomParams[3]==9 && !(r.padding0&8));
  REQUIRE(r.primitiveIndex==0x80000000u && r.radianceAndLuminance[0]==1024);
  // Compare the packed shader coordinates to the native projection for
  // rotated attachments, including a roll across the lower octahedral fold.
  auto cross=[](Vector a,Vector b) {
    return Vector{a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
  };
  auto decode=[](uint32_t bits) {
    float x=float(bits&65535u)*(2.f/65535.f)-1, y=float(bits>>16)*(2.f/65535.f)-1;
    const float h=1-std::fabs(x)-std::fabs(y);
    if (h<0) {
      const float oldX=x;
      x=std::copysign(1-std::fabs(y),x);
      y=std::copysign(1-std::fabs(oldX),y);
    }
    const float length=std::sqrt(x*x+y*y+h*h);
    return Vector{x/length,y/length,h/length};
  };
  for (int k=0;k<360;k+=5) {
    const float a=float(k)*.01745329252f;
    const Vector forward{std::cos(a),std::sin(a),0};
    const Vector side{std::sin(a)*std::cos(a),-std::cos(a)*std::cos(a),std::sin(a)};
    const Vector vertical=cross(side,forward);
    auto lamp=base;
    REQUIRE(Apply({},forward,side,vertical,1280,images,rgb,lamp));
    SphereLightTable table;
    REQUIRE(PackSphereLights({lamp},{},table));
    const auto &packet=table.records.at(0);
    const Vector n{packet.normalAndArea[0],packet.normalAndArea[1],packet.normalAndArea[2]};
    const auto horizontal=decode(packet.primitiveIndex);
    auto down=cross(n,horizontal);
    if (packet.padding0&8u) for (auto &f:down) f=-f;
    // At depth 128, positive/right 32 and positive/up 16 map to (.75,.375).
    Vector q{};
    for (int i=0;i<3;++i) q[i]=128*forward[i]+32*side[i]+16*vertical[i];
    const float scale=.5f/(Dot(q,n)*packet.uvOrDoomParams[1]);
    REQUIRE(std::fabs(.5f+Dot(q,horizontal)*scale-.75f)<.00015f);
    REQUIRE(std::fabs(.5f+Dot(q,down)*scale-.375f)<.00015f);
  }
  const auto moved=build(p);
  REQUIRE((moved.origin==Vector{-1,2,3}) && Dot(moved.projector.axis,right)>.9999f);
  REQUIRE(RemapPreparedSphereLights({beam},{beam},packed,history));
  REQUIRE(history.records[0].flags & (1u<<25));
  for (int test=0;test<6;++test) {
    Preset change;
    if (test==0) change.angles[2]=45;
    if (test==1) change.degrees=66;
    if (test==2) change.mode=Circular;
    if (test==3) change.edge=.5f;
    if (test==4) change.mode=LegacySphere;
    auto other=build(change);
    if (test==5) other.projector.textures=5u|(8u<<16);
    REQUIRE(!SameSphereState(beam,other) && !PreparedSphereMatches({other},packed));
    REQUIRE(RemapPreparedSphereLights({beam},{other},packed,history));
    REQUIRE(history.records[0].flags&(1u<<26));
  }
  p={};
  p.diameter=16;
  REQUIRE(build(p).radiance[2]*4==beam.radiance[2]);
  p.kelvin=2700;
  REQUIRE(build(p).radiance[2]*4<beam.radiance[2]);
  p.mode=Disabled;
  REQUIRE(!SphereActive(build(p)));
  p.mode=LegacySphere;
  REQUIRE(SameSphereState(build(p),base));
  p.mode=Texture;
  p.degrees=180;
  REQUIRE(!Parse(Encode({{"bad",p}}),parsed));
  auto copy=base;
  REQUIRE(!Apply({},z,z,up,1280,images,rgb,copy) && SameSphereState(copy,base));
  REQUIRE(Apply({},z,right,up,1280,UINT32_MAX,{},copy) && !SphereActive(copy));
  REQUIRE(copy.projector.textures==UINT32_MAX && copy.projector.slope>0);
  copy.projector.textures=2047;
  REQUIRE(!PackSphereLights({copy},{},history));
  std::cout<<"Flashlight profile, aim, packing, fallback, power and history checks passed\n";
}

static void Packing() {
  NativeSphereLight stock{};
  stock.identity = {23, 14, 55};
  stock.entityNumber = 19;
  stock.revision = 1;
  stock.emitterRadius = 2;
  stock.influenceRadius = 300;
  stock.portalDepth = 2;
  stock.portalArea = 9;
  stock.radiance = {1,2,3};
  SphereLightTable packed, joined;
  REQUIRE(PackSphereLights({stock},{},packed));
  const auto sphere = packed.records.at(0);
  REQUIRE(sphere.type == 2 && sphere.positionAndRadius[3] == 2 && sphere.instanceId == 0 &&
          sphere.primitiveIndex == 0 && !(sphere.flags & PtRectangleFlag));
  auto rect = stock;
  rect.rectangle = {{0,0,-1},16,4,.25f,5};
  auto tinted = rect;
  REQUIRE(ScaleFixture(tinted,1));
  REQUIRE(std::fabs(tinted.radiance[2]*64 - 3*sphere.normalAndArea[3]) < .001f);
  REQUIRE(tinted.radiance[1] == 2*tinted.radiance[0]);
  tinted.radiance = {};
  REQUIRE(ScaleFixture(tinted,64) && !SphereActive(tinted));
  // Delta 5 light_13 / light_5399 at equal instantaneous input, modelled
  // after native evaluation. Legacy 32 vs 160 extent gives a 10.24x ratio.
  auto a = rect, b = rect;
  a.emitterRadius = b.emitterRadius = 4;
  a.influenceRadius = 32;
  b.influenceRadius = 160;
  const std::array<float,3> fixed{.76f,.96f,1.f};
  a.radiance = b.radiance = fixed;
  for (float &v : b.radiance) v *= 10.24f;
  auto oldA = a, oldB = b;
  REQUIRE(ScaleFixture(oldA,1) && ScaleFixture(oldB,1));
  REQUIRE(std::abs(oldB.radiance[2]/oldA.radiance[2]-10.24f)<.0001f);
  REQUIRE(ScaleFixture(a,1,&fixed) && ScaleFixture(b,1,&fixed));
  REQUIRE(a.radiance == b.radiance && a.radiance == oldA.radiance);
  const std::array<float,3> off{};
  REQUIRE(ScaleFixture(b,64,&off) && !SphereActive(b));
  REQUIRE(PackSphereLights({rect},{},packed) && PreparedSphereMatches({rect},packed));
  REQUIRE(!PreparedSphereMatches({stock},packed));
  const auto &r = packed.records.at(0);
  REQUIRE(packed.records.size() == 1 && (r.flags & PtRectangleFlag) && r.type == 2);
  REQUIRE(r.normalAndArea[3] == 64 && r.normalAndArea[2] == -1 && r.uvOrDoomParams[1] == 5);
  REQUIRE(r.uvOrDoomParams[2] == 2 && r.uvOrDoomParams[3] == 9 && r.sourceWeight == 3*64*300);
  float width,twist;
  std::memcpy(&width,&r.instanceId,4);
  std::memcpy(&twist,&r.primitiveIndex,4);
  REQUIRE(width == 16 && twist == .25f);
  REQUIRE(RemapPreparedSphereLights({rect},{rect},packed,joined));
  REQUIRE(joined.records[0].flags & (1u<<25));
  for (auto prev : {stock,rect}) {
    if (prev.rectangle.width) { prev.rectangle.width = 4; prev.rectangle.length = 16; }
    REQUIRE(RemapPreparedSphereLights({rect},{prev},packed,joined));
    REQUIRE(joined.records[0].flags & (1u<<26));
    REQUIRE(joined.currentToPrevious.at(0) == 0);
  }
  auto changed = rect;
  changed.rectangle.beam = PtBeam::Evaluate(60,100,16,4,5).bits;
  REQUIRE(!SameSphereState(changed,rect) && !PreparedSphereMatches({changed},packed));
  REQUIRE(PackSphereLights({changed},{rect},joined));
  REQUIRE((joined.records[0].padding0 & ~7u)==changed.rectangle.beam);
  REQUIRE((joined.records[0].flags & (1u<<26)) && joined.records[0].sourceWeight==r.sourceWeight);
  REQUIRE(PackSphereLights({changed},{},joined));
  SphereLightTable remapped;
  REQUIRE(RemapPreparedSphereLights({changed},{changed},joined,remapped));
  REQUIRE(remapped.records[0].padding0==(changed.rectangle.beam|7u));
  REQUIRE(remapped.records[0].flags & (1u<<25));
  changed.rectangle.beam = PtBeam::Evaluate(60,100,16,4,5,70).bits;
  auto wide = changed;
  wide.rectangle.beam = PtBeam::Evaluate(60,100,16,4,5,110).bits;
  REQUIRE(PackSphereLights({wide},{},joined) && !PreparedSphereMatches({changed},joined));
  REQUIRE(RemapPreparedSphereLights({wide},{changed},joined,remapped));
  REQUIRE(remapped.records[0].flags & (1u<<26));
  REQUIRE(remapped.records[0].padding0 == (wide.rectangle.beam|7u));
  REQUIRE(remapped.records[0].sourceWeight == r.sourceWeight);
  changed = rect;
  changed.rectangle.depth++;
  REQUIRE(!SameSphereState(changed,rect));
  changed = rect;
  changed.rectangle.twist *= -1;
  REQUIRE(!SameSphereState(changed,rect));
  changed = rect;
  changed.radiance = {0,0,0};
  REQUIRE(PackSphereLights({changed},{rect},joined) && joined.records.empty());
  REQUIRE(joined.previousToCurrent.at(0) == UINT32_MAX);
  changed = rect;
  changed.identity.generation++;
  REQUIRE(RemapPreparedSphereLights({rect},{changed},packed,joined));
  REQUIRE(joined.currentToPrevious.at(0) == UINT32_MAX);
  changed.rectangle.normal[2] = 0;
  REQUIRE(!PackSphereLights({changed},{},joined));
}

static void Panel() {
  using namespace fixture;
  struct Triangle {
    bool rigid = false;
    uint8_t panelStages=0;
    bool emissionRepeat=false;
    uint16_t editorMaterialKey=0;
    InstanceHandle owner{1,2,3};
    uint32_t surface = 0;
    SphereLightRecord record{};
    std::array<uint32_t,36> replay{};
    std::array<uint32_t,16> geometry{};
  };
  const Aperture corners{{{-5,-1,10},{5,-1,10},{5,1,10},{-5,1,10}}};
  auto tri = [&](int i,int j,int k) {
    Triangle t;
    t.record.type = 1;
    t.replay[32] = UINT32_MAX;
    int v = 0;
    for (int corner : {i,j,k}) std::memcpy(t.geometry.data()+4*v++,corners[corner].data(),12);
    return t;
  };
  std::vector<Triangle> ts{tri(0,1,2),tri(2,3,0)};
  std::array<uint32_t,2> ids;
  REQUIRE(FindPanel(corners,ts,ids) && ids[0] == 0 && ids[1] == 1);
  REQUIRE(!MatchesPanel(corners,ts,{0,2}));
  auto moved = corners;
  moved[2][2] += .1f;
  REQUIRE(!MatchesPanel(moved,ts,ids));
  ts.push_back(ts[1]);
  REQUIRE(!FindPanel(corners,ts,ids));
  ts.pop_back();
  ts[1] = tri(0,1,3);
  REQUIRE(!MatchesPanel(corners,ts,ids)); // adjacent edge, not diagonal
  ts[1] = tri(2,3,0);
  ts[1].owner.generation++;
  REQUIRE(!MatchesPanel(corners,ts,ids));
  ts[1] = tri(2,3,0);
  ts[1].rigid = true;
  REQUIRE(!MatchesPanel(corners,ts,ids));
  ts[0].rigid = true;
  REQUIRE(MatchesPanel(corners,ts,ids));
  auto art=ts;
  auto encode=[](uint32_t &word,float v) {std::memcpy(&word,&v,4);};
  for (auto &t:art) {
    t.editorMaterialKey=17;
    float uv[3][2]{};
    for (int j=0;j<3;++j) {
      float p[3];std::memcpy(p,t.geometry.data()+j*4,12);
      uv[j][0]=p[0]>0;uv[j][1]=p[1]>0;
    }
    encode(t.geometry[3],uv[0][0]);encode(t.geometry[7],uv[0][1]);
    encode(t.geometry[11],uv[1][0]);encode(t.geometry[12],uv[1][1]);
    for(int j=0;j<2;++j) encode(t.replay[12+j],(uv[0][j]+uv[1][j]+uv[2][j])/3);
  }
  const PanelTarget target(corners,17);
  auto translatedArt=art;
  auto shiftU=[&](Triangle &t,float offset) {
    auto shift=[&](uint32_t &word) {float x;std::memcpy(&x,&word,4);encode(word,x+offset);};
    shift(t.geometry[3]);shift(t.geometry[11]);shift(t.replay[12]);
  };
  for (auto &t:translatedArt) shiftU(t,-1);
  REQUIRE(ResolvePanels({target},translatedArt)[0]==Unmatched); // clamp
  for (auto &t:translatedArt) t.emissionRepeat=true;
  REQUIRE(ResolvePanels({target},translatedArt)[0]==ids);
  shiftU(translatedArt[1],1); // two individually valid but inconsistent origins
  REQUIRE(ResolvePanels({target},translatedArt)[0]==Unmatched);
  shiftU(translatedArt[0],.5f);
  REQUIRE(ResolvePanels({target},translatedArt)[0]==Unmatched);
  auto both=art;
  for(auto t:art) {
    for (int j=0;j<3;++j) encode(t.geometry[j*4+2],50);
    both.push_back(t);
  }
  std::vector<SphereLightRecord> linked(4);
  MarkPanels(ResolvePanels({target},both),linked);
  REQUIRE(linked[0].flags==PtPanelArtworkFlag && linked[1].flags==PtPanelArtworkFlag);
  REQUIRE(!linked[2].flags && !linked[3].flags);
  REQUIRE(ResolvePanels({target,target},art)==std::vector<Pair>(2,Unmatched));
  REQUIRE(ResolvePanels({PanelTarget(corners,18)},art)[0]==Unmatched);
  REQUIRE(ResolvePanels({target,corners},art)[0]==Unmatched);
  REQUIRE(ResolvePanels({target,corners},art)[1]==ids);
  auto altered=art;
  encode(altered[0].replay[12],1.f);
  REQUIRE(ResolvePanels({target},altered)[0]==Unmatched);
  altered=art;altered[0].replay[32]=0;
  REQUIRE(ResolvePanels({target},altered)[0]==Unmatched);
  // A single RGB-driven stage can occupy a bound row. Require the
  // same certified row on both halves and keep manual matching strict.
  std::vector<PanelIssue> issues;
  for (auto &t:altered) {t.replay[32]=3;t.panelStages=1;}
  REQUIRE(ResolvePanels({target},altered,&issues)[0]==ids && issues[0]==PanelIssue::None);
  REQUIRE(ResolvePanels({corners},altered)[0]==Unmatched);
  REQUIRE(TouchesPanel({target},altered[0],altered[0].geometry.data()));
  altered[0].replay[32]=4;
  REQUIRE(ResolvePanels({target},altered,&issues)[0]==Unmatched && issues[0]==PanelIssue::Pairing);
  for (auto &t:altered) t.panelStages=0;
  REQUIRE(ResolvePanels({target},altered,&issues)[0]==Unmatched && issues[0]==PanelIssue::Stages);
  const PanelTarget switched(corners,17,true);
  REQUIRE(!(target==switched));
  REQUIRE(ResolvePanels({switched},art)[0]==Unmatched);
  for (auto &t:altered) {t.rigid=true;t.panelStages=2;t.replay[32]=3;}
  REQUIRE(ResolvePanels({switched},altered)[0]==ids);
  REQUIRE(ResolvePanels({corners},altered)[0]==Unmatched);
  REQUIRE(ResolvePanels({target},altered)[0]==Unmatched);
  altered[0].replay[32]=4;
  REQUIRE(ResolvePanels({switched},altered)[0]==Unmatched);
  altered[0].replay[32]=3;
  altered[0].panelStages=1;
  REQUIRE(ResolvePanels({switched},altered)[0]==Unmatched);
  altered[0].panelStages=2;
  altered[0].rigid=false;
  REQUIRE(ResolvePanels({switched},altered)[0]==Unmatched);
  REQUIRE(ResolvePanels({target,target},art,&issues)[0]==Unmatched && issues[0]==PanelIssue::Conflict);
  REQUIRE(ResolvePanels({PanelTarget(moved,17)},art,&issues)[0]==Unmatched);
  // The saved link, missing material and partial grid must not affect a
  // verified sibling. A new publication replaces rather than adds receipts.
  Aperture otherPanel=corners;
  for (auto &p:otherPanel) p[2]=50;
  std::vector<PanelRequest> requests{
      {corners,0,{},90,-1},{corners,1,{},17,101},{otherPanel,2,{},17,202},{corners,2,{},18,202}};
  PanelBatch batch{{101,{1}},{202,{2}},{303,{1}}};
  auto receipt=ResolvePanels({PanelTarget(corners,90),target,PanelTarget(otherPanel,17),PanelTarget(corners,18)},both,&issues);
  REQUIRE(ReadPanelReceipt(batch,4,requests,&receipt,&issues));
  REQUIRE(batch.at(101).Complete() && !batch.at(202).Complete() && batch.at(202).resolved==1);
  REQUIRE(batch.at(202).issue==PanelIssue::Absent && batch.at(303).issue==PanelIssue::Binding);
  REQUIRE(!batch.at(303).Complete() && batch.at(303).submitted==0);
  receipt[1]=receipt[2]=Unmatched;
  receipt[3]=ids;
  REQUIRE(ReadPanelReceipt(batch,4,requests,&receipt,&issues));
  REQUIRE(!batch.at(101).Complete() && batch.at(202).resolved==1 && !batch.at(202).Complete());
  REQUIRE(!ReadPanelReceipt(batch,3,requests,&receipt,&issues));
  requests[2].batchSpawn=404;
  REQUIRE(!ReadPanelReceipt(batch,4,requests,&receipt,&issues));
  requests[2].batchSpawn=101;
  REQUIRE(!ReadPanelReceipt(batch,4,requests,&receipt,&issues));
  requests[2].batchSpawn=202;
  REQUIRE(ReadPanelReceipt(batch,4,requests,nullptr,nullptr) && !batch.at(101).Complete());
  REQUIRE(batch.at(101).issue==PanelIssue::Absent);
  altered=art;altered[0].surface++;
  REQUIRE(ResolvePanels({target},altered)[0]==Unmatched);
  art[0].rigid=art[1].rigid=false;
  REQUIRE(ResolvePanels({target},art)[0]==ids);
  auto away = ts;
  float z = 50;
  for (auto &t : away)
    for (int j = 0; j < 3; ++j) std::memcpy(&t.geometry[j*4+2],&z,4);
  REQUIRE(TouchesPanel({corners},ts[0],away[0].geometry.data()));
  REQUIRE(TouchesPanel({corners},away[0],ts[0].geometry.data()));
  REQUIRE(!TouchesPanel({corners},away[0],away[1].geometry.data()));
  REQUIRE(ResolvePanels({corners},away)[0] == Unmatched);
  REQUIRE(ResolvePanels({corners},ts)[0] == ids);
  const auto matches = ResolvePanels({corners,corners,moved},ts);
  REQUIRE(matches[0] == ids && matches[1] == Unmatched && matches[2] == Unmatched);
  std::vector<SphereLightRecord> packed(3);
  for (auto &r : packed) r.flags = 8;
  MarkPanels(matches, packed);
  REQUIRE(packed[0].flags == (8|PtPanelArtworkFlag) && packed[1].flags == packed[0].flags && packed[2].flags == 8);
  struct Frame {
    std::vector<PanelRequest> fixturePanels;
    std::vector<NativeSphereLight> rows;
    uint32_t eligible = 1, muzzleDense = 0;
  } frame;
  NativeSphereLight lit{};
  lit.radiance = {2,1,3};
  frame.rows = {{},{},lit,{}};
  frame.fixturePanels = {{corners,0,lit},{corners,1,lit},{moved,3,lit}};
  const auto old = frame;
  frame.fixturePanels[1].material=17;
  RestoreUnmatched(frame,matches);
  REQUIRE(!SphereActive(frame.rows[1]));
  frame=old;
  RestoreUnmatched(frame,matches);
  REQUIRE(!SphereActive(frame.rows[0]) && SphereActive(frame.rows[1]) && SphereActive(frame.rows[3]));
  REQUIRE(frame.muzzleDense == 1 && frame.eligible == 3 && old.muzzleDense == 0);
  REQUIRE(!SphereActive(old.rows[1]));
  NativeSphereLight selected = lit;
  selected.rectangle = {{0,0,-1},16,4,.25f,5};
  frame.rows = {lit,selected,lit};
  frame.eligible = 3;
  frame.muzzleDense = 2;
  frame.rows[0].identity.slot=3; frame.rows[0].entityNumber=37;
  frame.rows[1].identity.slot=5; frame.rows[1].entityNumber=45;
  frame.rows[2].identity.slot=7; frame.rows[2].entityNumber=73;
  const auto before = frame;
  REQUIRE(!MuteLinkedStock(frame,3,38,1) && !MuteLinkedStock(frame,4,37,1));
  REQUIRE(!MuteLinkedStock(frame,5,45,1) && !MuteLinkedStock(frame,7,73,UINT32_MAX));
  REQUIRE(MuteLinkedStock(frame,3,37,1) && frame.muzzleDense==1 && frame.eligible==2);
  REQUIRE(SameSphereState(frame.rows[1],before.rows[1]) && !SphereActive(frame.rows[0]));
  frame=before;
  REQUIRE(MuteLinkedStock(frame,7,73,1) && !SphereActive(frame.rows[2]));
  REQUIRE(SameSphereState(frame.rows[0],before.rows[0]) && frame.muzzleDense==2);
  frame=before;
  REQUIRE(!MutePreviewPartner(frame,0,UINT32_MAX) && !MutePreviewPartner(frame,1,1));
  REQUIRE(!MutePreviewPartner(frame,1,0) && !MutePreviewPartner(frame,0,2));
  REQUIRE(MutePreviewPartner(frame,0,1) && !SphereActive(frame.rows[0]));
  REQUIRE(frame.eligible == 2 && frame.muzzleDense == 1 && SphereActive(before.rows[0]));
  REQUIRE(SameSphereState(before.rows[1],frame.rows[1]) && SameSphereState(before.rows[2],frame.rows[2]));
  REQUIRE(MutePreviewPartner(frame,0,1) && frame.eligible == 2 && frame.muzzleDense == 1);
  frame = before;
  frame.muzzleDense = 0;
  frame.rows[2].portalDepth = -1;
  frame.eligible = 2;
  REQUIRE(MutePreviewPartner(frame,2,1) && frame.eligible == 2 && frame.muzzleDense == 0);
  ts[1].rigid = ts[0].rigid = false;
  ts[1].replay[32] = 1;
  REQUIRE(!MatchesPanel(corners,ts,ids));
}
int main(int argc,char **argv) try {
  for (int i=1;i<argc;++i) {
    std::ifstream file(argv[i],std::ios::binary);
    REQUIRE(file.good());
    const std::string input((std::istreambuf_iterator<char>(file)),std::istreambuf_iterator<char>());
    if (input.find("pt-dynamic-")==0) {
      dynamic_light::Table rows,again;
      REQUIRE(dynamic_light::Parse(input,rows) && dynamic_light::Parse(dynamic_light::Encode(rows),again));
      REQUIRE(dynamic_light::Encode(rows)==dynamic_light::Encode(again));
      std::cout<<"Read-only flashlight profile check: "<<rows.size()<<" presets\n";
      continue;
    }
    if (input.find("PT surface inspection 1")==0) {ReplayMark(input);continue;}
    if (input.find("pt-fixture-presets 1")==0) {
      fixture::preset::Library library,again;
      REQUIRE(fixture::preset::ReadLibrary(input,library));
      const auto encoded=fixture::preset::WriteLibrary(library);
      REQUIRE(fixture::preset::ReadLibrary(encoded,again) && fixture::preset::WriteLibrary(again)==encoded);
      std::cout<<"Read-only global preset count: "<<library.size()<<"\n";
      continue;
    }
    fixture::Table a,b;
    REQUIRE(fixture::Parse(input,a) && fixture::Parse(fixture::Encode(a),b));
    REQUIRE(fixture::Encode(a)==fixture::Encode(b));
    size_t unlinked=0,linked=0;
    for (const auto &[name,edit]:a) {
      const auto kind=fixture::preset::ClassifySaved(a,name,edit.artworkKey);
      REQUIRE(!fixture::preset::Include(kind,true,false,false));
      unlinked+=kind==fixture::preset::SavedKind::Unlinked;
      linked+=kind==fixture::preset::SavedKind::SameBinding;
    }
    std::cout<<"Before geometry matching: "<<unlinked<<" unlinked, "<<linked<<" linked, "
             <<a.size()-unlinked-linked<<" locked, zero automatic replacements\n";
    std::cout<<"Read-only profile check: "<<a.size()<<" lights, "
             <<std::count_if(a.begin(),a.end(),[](const auto &item){return item.second.Off();})<<" off\n";
  }
  FixtureModes();
  SavePaths();
  Profiles();
  JointLightIdentity();
  WeaponGlows();
  CombatLights();
  FixtureFlashlights();
  FlashlightProfile();
  Flashlight();
  SurfaceInspection();
  std::cout << "PT inspection: mark edge, two-sided hit, misses and bounded layers passed\n";
  PanelComponents();
  FixturePresets();
  std::cout << "PT fixture presets: single-tile, beam, spacing, selection and conflict checks passed\n";
  EditorGeometry();
  BeamFlux();
  FieldFlux();
  GridAndDisc();
  Packing();
  Panel();
  std::cout << "PT preview: single and switched rows, mixed receipts, partial grids and conflicts passed\n";
  std::cout << "PT fixtures: profile, editor projection/clipping, power, history, linked mute and panel checks passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << "PT fixture test failed on " << error.what() << std::endl;
  return 1;
}
