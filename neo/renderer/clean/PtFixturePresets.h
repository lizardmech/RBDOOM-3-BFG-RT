// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "PtFixtureProfile.h"
#include "PtFixtureGeometry.h"
#include <vector>

namespace renderer_clean::fixture::preset {
struct Rule {
  bool disc = true, arrays = true, perLight = false, flip = false;
  float widthPercent = 62.5f, heightPercent = 100, clearance = 1, distance = 64;
  float power = 12, recess = 12, beam = 37, recovery = 100, field = 0;
};
using Library = std::map<std::string,Rule>;
inline bool Key(const std::string &s) {
  return !s.empty() && s.size()<=255 && s[0]!='#' &&
      s.find_first_of(" \r\n\t") == std::string::npos && s.find('\0')==std::string::npos;
}
inline std::string BindingKey(const std::string &material,int stage,const std::string &image) {
  if (stage<0 || !Key(material) || !Key(image) || material.find('@')!=std::string::npos ||
      image.find_first_of("@|")!=std::string::npos) return {};
  const auto key=material+"@"+std::to_string(stage)+"@"+image;
  return Key(key)?key:std::string{};
}
// A single aperture may swap art on a breakable prop. Both literal
// comparisons must select exactly one stage. Never collapse a sum of layers.
struct Branch {
  int stage=-1,parm=-1;
  float value=0;
  bool equal=false;
  std::string image;
};
inline std::string SwitchKey(const std::string &material,const Branch &a,const Branch &b) {
  if (a.parm<0 || a.parm!=b.parm || a.equal==b.equal || a.value!=b.value ||
      !std::isfinite(a.value) || a.stage>=b.stage || a.image==b.image ||
      BindingKey(material,b.stage,b.image).empty()) return {};
  auto key=BindingKey(material,a.stage,a.image);
  if (key.empty()) return {};
  key+="|"+std::to_string(b.stage)+"|"+b.image;
  return Key(key)?key:std::string{};
}
inline bool Switched(const std::string &key) {return key.find('|',key.rfind('@'))!=std::string::npos;}
inline bool ValidRule(const Rule &r) {
  return r.widthPercent>=1 && r.widthPercent<=200 && r.heightPercent>=1 && r.heightPercent<=200 &&
      r.clearance>=0 && r.clearance<=64 && r.distance>=1 && r.distance<=2048 &&
      r.power>0 && r.power<=64 && r.recess>=0 && r.recess<=1024 &&
      r.beam>=PtBeam::Narrow && r.beam<=PtBeam::Wide && r.recovery>=0 && r.recovery<=100 &&
      (r.field==0 || (r.field>=PtBeam::MinField(r.beam) && r.field<=PtBeam::MaxField));
}
inline std::string WriteLibrary(const Library &lib) {
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out<<"pt-fixture-presets 1\n# material shape width% height% clearance range intensity recess beam recovery field arrays perCell flip\n"
     <<std::setprecision(9);
  for (const auto &[name,r] : lib)
    out<<name<<(r.disc?" disc ":" rectangle ")<<r.widthPercent<<' '<<r.heightPercent<<' '
       <<r.clearance<<' '<<r.distance<<' '<<r.power<<' '<<r.recess<<' '<<r.beam<<' '
       <<r.recovery<<' '<<r.field<<' '<<r.arrays<<' '<<r.perLight<<' '<<r.flip<<'\n';
  return out.str();
}
inline bool ReadLibrary(const std::string &bytes,Library &lib) {
  if (bytes.size()>MaxBytes) return false;
  std::istringstream in(bytes);
  std::string line;
  if (!std::getline(in,line) || (line!="pt-fixture-presets 1" && line!="pt-fixture-presets 1\r")) return false;
  Library next;
  while (std::getline(in,line)) {
    std::istringstream s(line);
    s.imbue(std::locale::classic());
    if ((s>>std::ws).eof() || s.peek()=='#') continue;
    Rule r;
    std::string name,kind;
    if (!(s>>name>>kind>>r.widthPercent>>r.heightPercent>>r.clearance>>r.distance>>r.power
           >>r.recess>>r.beam>>r.recovery>>r.field>>r.arrays>>r.perLight>>r.flip) ||
        !(s>>std::ws).eof() || !Key(name) || !ValidRule(r) || next.size()>=1024 ||
        (kind!="disc" && kind!="rectangle")) return false;
    r.disc=kind=="disc";
    if (!next.emplace(name,r).second) return false;
  }
  lib.swap(next);
  return true;
}

inline Point Add(Point a,Point b) { return {a[0]+b[0],a[1]+b[1],a[2]+b[2]}; }
inline Point Sub(Point a,Point b) { return {a[0]-b[0],a[1]-b[1],a[2]-b[2]}; }
inline Point Mul(Point a,float s) { return {a[0]*s,a[1]*s,a[2]*s}; }
inline float Dot(Point a,Point b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
inline float Len(Point a) { return std::sqrt(Dot(a,a)); }
inline Point Cross(Point a,Point b) {
  return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}
struct Face {
  Point center{},n{},u{},v{};
  PtArtworkCorners artwork{};
  float w=0,h=0;
};
// Two clockwise triangles must share their diagonal, not just a boundary.
// Both opposite corners must describe the same planar rectangle.
inline bool Quad(const std::array<Point,6> &p,Face &face) {
  int unique=-1,other=-1;
  for (int i=0;i<3;++i) {
    bool left=false,right=false;
    for (int j=0;j<3;++j) {
      left|=p[i]==p[j+3];
      right|=p[i+3]==p[j];
    }
    if (!left) { if (unique!=-1) return false; unique=i; }
    if (!right) { if (other!=-1) return false; other=i+3; }
  }
  if (unique<0 || other<0) return false;
  const Point a=p[unique],x=Sub(p[(unique+1)%3],a),y=Sub(p[(unique+2)%3],a);
  const float w=Len(x),h=Len(y);
  if (!(w>=.25f && h>=.25f && w<=4096 && h<=4096 &&
        std::abs(Dot(x,y))<=.002f*w*h && Len(Sub(Add(a,Add(x,y)),p[other]))<.025f)) return false;
  const auto normal=Cross(y,x);
  face.n=Mul(normal,1/Len(normal));
  if (!(Dot(face.n,Cross(Sub(p[5],p[3]),Sub(p[4],p[3])))>0)) return false;
  face.center=Add(a,Mul(Add(x,y),.5f));
  return true;
}
// Texture-space edges must be one full tile with no shear,
// cropping or interior seam. Check correspondence, not just UV bounds.
using ST = std::array<float,2>;
inline bool SingleTile(const std::array<Point,6> &p,const std::array<ST,6> &uv,Face &face,bool repeat=false) {
  TileOrigin origin;
  if (!Quad(p,face) || !PanelTileOrigin(uv,repeat,origin)) return false;
  Point corner[4]{};
  unsigned seen=0;
  for (int i=0;i<6;i++) {
    const float s=uv[i][0]-origin[0],t=uv[i][1]-origin[1];
    const int x=s>.5f, y=t>.5f, id=x+2*y;
    if (!(std::abs(s-x)<.001f && std::abs(t-y)<.001f)) return false;
    if ((seen&(1u<<id)) && corner[id]!=p[i]) return false;
    corner[id]=p[i]; seen|=1u<<id;
  }
  if (seen!=15) return false;
  const auto u=Sub(corner[1],corner[0]),v=Sub(corner[2],corner[0]);
  if (!(Len(Sub(Add(corner[0],Add(u,v)),corner[3]))<.025f)) return false;
  face.artwork={corner[0],corner[1],corner[3],corner[2]};
  face.w=Len(u); face.h=Len(v);
  face.u=Mul(u,1/face.w);
  face.v=Cross(face.n,face.u);
  return true;
}
// A native material surface may batch many separate panels. Certify each
// connected component independently. Every index in the pair must be used
// only by those two triangles. Never cut a quad out of a connected mesh.
template<class ReadVertex,class Visit>
bool Panels(int vertexCount,const uint16_t *indices,int count,ReadVertex read,Visit visit,int &rejected,bool repeat=false) {
  if (!indices || vertexCount<4 || vertexCount>65536 || count<6 || count%3) {++rejected;return true;}
  struct Use { int first=-1,second=-1; };
  std::vector<Use> uses(vertexCount);
  for (int i=0;i<count;i+=3) {
    for (int j=i;j<i+3;++j) {
      if (indices[j]>=vertexCount) {++rejected;return true;}
      auto &use=uses[indices[j]];
      if (use.first<0) use.first=i;
      else if (use.second==-1) use.second=i;
      else use.second=-2;
    }
  }
  for (int i=0;i<count;i+=3) {
    int other=-1;
    bool valid=true;
    for (int j=i;j<i+3;++j) {
      const auto &use=uses[indices[j]];
      if (use.second==-2 || indices[j]==indices[i+(j-i+1)%3]) valid=false;
      if (use.second>=0) {
        const int sibling=use.first==i?use.second:use.first;
        if (other!=-1 && other!=sibling) valid=false;
        other=sibling;
      }
    }
    if (!valid || other<0) {++rejected;continue;}
    if (other<=i) continue;
    int shared=0;
    for (int j=other;j<other+3;++j) {
      const auto &use=uses[indices[j]];
      if (use.second==-2 || (use.first!=i && use.first!=other) ||
          (use.second>=0 && use.second!=other) || indices[j]==indices[other+(j-other+1)%3]) valid=false;
      if (use.first==i) ++shared;
    }
    if (!valid || shared!=2) {++rejected;continue;}
    std::array<Point,6> p;
    std::array<ST,6> st;
    for (int k=0;k<6;++k) read(indices[k<3?i+k:other+k-3],p[k],st[k]);
    Face face;
    if (!SingleTile(p,st,face,repeat)) {++rejected;continue;}
    if (!visit(face,i,other)) return false;
  }
  return true;
}
inline bool Protected(const Table &rows,const std::string &key) {
  if (rows.count(key)) return true;
  for (const auto &item:rows) if (item.second.muteLinked==key) return true;
  return false;
}
// Early automatic placements and hand edits share the same v1 rows.
// A missing artwork link is a review category, never permission to overwrite.
enum class SavedKind { New, Unlinked, SameBinding, OtherBinding, Locked };
inline SavedKind ClassifySaved(const Table &rows,const std::string &name,const std::string &key) {
  const auto it=rows.find(name);
  if (it==rows.end()) return Protected(rows,name)?SavedKind::Locked:SavedKind::New;
  const auto &e=it->second;
  if (!e.IsPlanar() || e.Off() || e.pairPanel || !e.muteLinked.empty()) return SavedKind::Locked;
  if (e.artwork.empty()) return SavedKind::Unlinked;
  return e.artworkKey==key?SavedKind::SameBinding:SavedKind::OtherBinding;
}
inline bool CanLinkOnly(const PtFixtureEdit &old,const PtFixtureEdit &proposal) {
  return old.IsPlanar() && !old.Off() && !old.pairPanel && old.muteLinked.empty() &&
      old.artwork.empty() && !proposal.artwork.empty() && ValidArtwork(proposal) &&
      size_t(old.Count())==proposal.artwork.size();
}
inline PtFixtureEdit WithPanelLink(PtFixtureEdit old,const PtFixtureEdit &proposal) {
  if (CanLinkOnly(old,proposal)) {
    old.artwork=proposal.artwork;
    old.artworkKey=proposal.artworkKey;
  }
  return old;
}
inline bool Reviewable(SavedKind kind) {
  return kind==SavedKind::Unlinked || kind==SavedKind::SameBinding;
}
inline bool Include(SavedKind kind,bool includeNew,bool checked,bool single) {
  if (kind==SavedKind::New) return includeNew;
  return checked && (Reviewable(kind) || (single && kind==SavedKind::OtherBinding));
}
// The whole saved snapshot must still be current. Compare each affected
// row too, including replacement of an explicitly selected original.
inline bool Unchanged(const Table &before,const Table &now,const Table &updates) {
  for (const auto &[name,edit]:updates) {
    const auto a=before.find(name),b=now.find(name);
    if (a==before.end()) {
      if (Protected(now,name)) return false;
    } else if (b==now.end() || Encode({*a})!=Encode({*b})) return false;
  }
  return true;
}
struct Source {
  std::string name;
  Point origin{};
  int spawn=-1;
  bool locked=false,off=false;
};
enum class Status { Ready, Saved, Ambiguous, Blocked, Missing, Irregular, Conflict, Contested, Rectangle, Array, Placement };
struct Match {
  int owner=-1;
  Status state=Status::Missing;
  float distance=0;
};
template<class Visible>
Match Nearest(const Face &face,const Rule &r,const std::vector<Source> &sources,Visible visible,bool skipOff=false) {
  Match best;
  float next=1.e20f;
  const Point normal=Mul(face.n,r.flip?-1.f:1.f);
  for (size_t i=0;i<sources.size();++i) {
    const auto &src=sources[i];
    if (skipOff && src.off) continue;
    const auto d=Sub(src.origin,face.center);
    const float distance=Len(d);
    if (!(distance<=r.distance && Dot(normal,d)>=-.05f)) continue;
    if (distance>=next) continue;
    if (!visible(Add(face.center,Mul(normal,.05f)),src.origin)) {
      if (best.owner<0) best.state=Status::Blocked;
      continue;
    }
    if (best.owner<0 || distance<best.distance) {
      if (best.owner>=0) next=best.distance;
      best={int(i),src.locked?Status::Saved:Status::Ready,distance};
    } else next=distance;
  }
  if (best.owner>=0 && next-best.distance<std::max(2.f,best.distance*.1f))
    best.state=Status::Ambiguous;
  return best;
}
// One native light can own a grid of identical panels. Never pick a
// winner by map traversal order when two material rules need that light.
struct PanelGroup {
  std::string key;
  std::vector<Face> faces;
  bool conflict=false;
  void Add(const std::string &binding,const Face &face) {
    if (faces.empty()) key=binding;
    if (key!=binding) conflict=true;
    faces.push_back(face);
  }
};
struct Fit {
  Face pose;
  PtFixtureEdit edit;
};
inline bool Stretched(const Face &f) {
  return std::max(f.w,f.h)>1.05f*std::min(f.w,f.h);
}
// Verify an entire Cartesian product. Never silently drop a cell or create
// one where no corresponding source face was observed.
inline bool Grid(const std::vector<Face> &faces,const Rule &r,Fit &fit) {
  if (!ValidRule(r) || faces.empty() || faces.size()>64 || (faces.size()>1 && !r.arrays)) return false;
  auto f=faces.front();
  // Full UV coverage alone is insufficient for a circular lens on a stretched quad.
  if (r.disc && Stretched(f)) return false;
  if (r.flip) { f.n=Mul(f.n,-1); f.v=Mul(f.v,-1); }
  float lo[2]={},hi[2]={};
  std::vector<std::array<float,2>> cells;
  for (const auto &item : faces) {
    auto d=Sub(item.center,f.center);
    if ((r.disc && Stretched(item)) ||
        std::abs(item.w-f.w)>.1f || std::abs(item.h-f.h)>.1f ||
        Dot(item.n,faces.front().n)<.9999f || std::abs(Dot(d,f.n))>.1f ||
        (!r.disc && std::abs(Dot(item.u,f.u))<.9999f)) return false;
    cells.push_back({Dot(d,f.u),Dot(d,f.v)});
    for (int j=0;j<2;++j) {
      lo[j]=std::min(lo[j],cells.back()[j]); hi[j]=std::max(hi[j],cells.back()[j]);
    }
  }
  PtFixtureEdit e;
  e.shape=r.disc?PtShape::Disc:PtShape::Rectangle;
  e.width=(r.disc?std::min(f.w,f.h):f.w)*.01f*r.widthPercent;
  e.length=f.h*.01f*r.heightPercent;
  e.intensity=r.power; e.depth=r.recess; e.beamDegrees=r.beam;
  e.recoveryPercent=r.recovery; e.fieldDegrees=r.field; e.perLight=r.perLight && cells.size()>1;
  auto layout=[&](int axis,int &count,float &step,float opening) {
    float span=hi[axis]-lo[axis];
    if (span<=.1f) return true;
    float minStep=span;
    for (auto p:cells) if (p[axis]-lo[axis]>.1f) minStep=std::min(minStep,p[axis]-lo[axis]);
    count=int(std::round(span/minStep))+1;
    if (count<2 || count>PtFixtureEdit::MaxAxis) return false;
    step=span/(count-1);
    return step>=opening && step<=4096;
  };
  if (!layout(0,e.countX,e.spacingX,e.width) || !layout(1,e.countY,e.spacingY,e.Height()) ||
      size_t(e.Count())!=cells.size() || !Valid(e)) return false;
  uint64_t occupied=0;
  for (auto p:cells) {
    const int x=int(std::round((p[0]-lo[0])/e.spacingX)),y=int(std::round((p[1]-lo[1])/e.spacingY));
    if (x<0 || y<0 || x>=e.countX || y>=e.countY ||
        std::abs(p[0]-lo[0]-x*e.spacingX)>.1f || std::abs(p[1]-lo[1]-y*e.spacingY)>.1f) return false;
    const auto bit=uint64_t(1)<<(y*e.countX+x);
    if (occupied&bit) return false;
    occupied|=bit;
  }
  f.center=Add(Add(f.center,Mul(f.n,r.clearance)),
               Add(Mul(f.u,(hi[0]+lo[0])*.5f),Mul(f.v,(hi[1]+lo[1])*.5f)));
  fit={f,e};
  return true;
}
// Rebuild from the unmodified map and only the previously previewed
// updates. An incomplete array is either skipped or fully unlinked.
template<class Verified>
size_t RefineBatch(const Table &before,const Table &preview,bool keepLit,Verified verified,
                   Table &updates,Table &combined) {
  combined=before;
  updates.clear();
  size_t kept=0;
  for (const auto &[name,edit]:preview) {
    const bool complete=verified(name);
    if (!complete && !keepLit) continue;
    auto next=edit;
    if (!complete) {next.UnlinkArtwork();++kept;}
    updates[name]=next;
    combined[name]=next;
  }
  return kept;
}
} // namespace renderer_clean::fixture::preset
