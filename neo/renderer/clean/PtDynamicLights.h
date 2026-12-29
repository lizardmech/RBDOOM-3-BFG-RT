// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "NativeLights.h"
#include "PtEffectLights.h"
#include "PtFlashlightPreset.h"
#include "shaders/PtRadialProfile.hlsli"
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>

namespace renderer_clean::dynamic_light {
constexpr char Path[] = "pt/lights/dynamic.txt";
constexpr size_t Limit = 128;
inline void Profile::Pack(float edge,PtProjector &lens) const {
  const float ratio=std::tan(hotspot*.00872664626f)/lens.slope;
  const auto radius=uint32_t(std::round(std::clamp(ratio,0.f,1.f)*65535.f));
  lens.lens=PtRadialLens | (uint32_t(std::round(edge*1023.f))<<4) |
      (uint32_t(std::round(softness*255.f))<<14) |
      (uint32_t(std::round(spill*511.f/100.f))<<22);
  lens.textures=rings[0].Pack() | ((radius&255u)<<24);
  lens.right=rings[1].Pack() | ((radius>>8)<<24);
}
using Table = std::map<std::string,Preset>;
inline bool KeyValid(const std::string &key) {
  return !key.empty() && key.size() <= 160 &&
      key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./-") == std::string::npos;
}
inline bool Parse(const std::string &bytes, Table &out) {
  std::istringstream file(bytes);
  file.imbue(std::locale::classic());
  std::string line;
  if (!std::getline(file,line)) return false;
  if (!line.empty() && line.back()=='\r') line.pop_back();
  const bool profiles=line=="pt-dynamic-2";
  if (!profiles && line!="pt-dynamic-1") return false;
  Table parsed;
  while (std::getline(file,line)) {
    std::istringstream row(line);
    row.imbue(std::locale::classic());
    std::string role,key,extra;
    Preset p;
    if (!(row>>role>>key) || role!="flashlight" || !KeyValid(key) ||
        !ReadPreset(row,p,profiles) || (row>>extra) || parsed.size()>=Limit ||
        !parsed.emplace(key,p).second) return false;
  }
  out=std::move(parsed);
  return true;
}
inline std::string Encode(const Table &entries) {
  std::ostringstream file;
  file.imbue(std::locale::classic());
  file<<"pt-dynamic-2\n"<<std::setprecision(9);
  for (const auto &[key,p]:entries) {
    file<<"flashlight "<<key;
    WritePreset(file,p);
    file<<'\n';
  }
  return file.str();
}

inline float Dot(Vector a,Vector b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
inline uint32_t Oct(Vector v) {
  const float d = std::fabs(v[0])+std::fabs(v[1])+std::fabs(v[2]);
  auto encode = [&](float a,float b) {
    const float f = v[2]<0 ? (1-std::fabs(b)/d)*(a<0?-1.f:1.f) : a/d;
    return uint32_t(std::round(std::clamp(.5f+.5f*f,0.f,1.f)*65535.f));
  };
  return encode(v[0],v[1]) | (encode(v[1],v[0])<<16);
}
// Three-band blackbody tint relative to neutral. Normalize the peak so
// changing temperature cannot amplify the selected output.
inline Vector Temperature(float kelvin) {
  Vector value{620,540,460};
  for (auto &nm:value) {
    const float k = 1.438777e7f/nm;
    nm=std::expm1(k/6500.f)/std::expm1(k/kelvin);
  }
  const float peak=*std::max_element(value.begin(),value.end());
  for (auto &f:value) f/=peak;
  return value;
}
// Power is relative to the existing native PT approximation. Preserve
// far-field power across diameter edits. Never revive a dark channel.
inline bool ApplyEffect(const effects::Settings &p,NativeSphereLight &row) {
  if (!p.Valid() || row.rectangle.width || row.projector.slope) return false;
  if (p.mode==effects::Stock) return true;
  if (p.mode==effects::Off) { row.radiance={}; return true; }
  const float radius=p.diameter>0?p.diameter*.5f:row.emitterRadius;
  if (!(radius>0 && std::isfinite(radius))) return false;
  const float ratio=row.emitterRadius/radius;
  const auto color=Temperature(p.kelvin);
  auto rgb=row.radiance;
  for (int i=0;i<3;++i) {
    rgb[i]*=p.intensity*ratio*ratio*p.tint[i]*color[i];
    if (!std::isfinite(rgb[i])) return false;
  }
  row.radiance=rgb;
  row.emitterRadius=radius;
  return true;
}

// The weapon display uses a centered projected texture, not an area
// emitter. Resize around UVW = (0.5,0.5,0.5) without changing peak output.
template<class Binding>
inline bool ApplyDisplay(const effects::Settings &p,float radius,Binding &binding) {
  if (!p.Valid()) return false;
  if (p.mode==effects::Stock) return true;
  if (p.mode==effects::Off) { binding.rgb={}; return true; }
  const auto color=Temperature(p.kelvin);
  for (int i=0;i<3;++i) {
    binding.rgb[i]*=p.intensity*p.tint[i]*color[i];
    if (!std::isfinite(binding.rgb[i])) return false;
  }
  if (p.diameter>0) {
    const float ratio=2.f*radius/p.diameter;
    if (!(ratio>0 && std::isfinite(ratio))) return false;
    for (auto *plane:{&binding.s,&binding.t,&binding.falloff}) {
      for (int i=0;i<4;++i) {
        const float center=i==3?.5f:0.f;
        (*plane)[i]=((*plane)[i]-center)*ratio+center;
        if (!std::isfinite((*plane)[i])) return false;
      }
    }
  }
  return true;
}

inline bool Apply(const Preset &p,Vector axis,Vector right,Vector up,float range,
                  uint32_t textures,const Vector &fixed,NativeSphereLight &row) {
  if (!p.Valid() || row.rectangle.width) return false;
  if (p.mode==LegacySphere) return true;
  if (p.mode==Disabled) { row.radiance={}; return true; }
  if (!(range>=16 && std::isfinite(range) && std::fabs(Dot(axis,right))<.001f &&
        std::fabs(Dot(axis,up))<.001f && std::fabs(Dot(right,up))<.001f)) return false;
  for (auto v:{axis,right,up})
    if (!(std::fabs(Dot(v,v)-1.f)<.0001f)) return false;
  NativeSphereLight result=row;
  for (int i=0;i<3;++i)
    result.origin[i]+=right[i]*p.offset[0]+up[i]*p.offset[1]+axis[i]*p.offset[2];
  constexpr float rad=.01745329252f;
  auto rotate=[](Vector &a,Vector &b,float radians) {
    const float c=std::cos(radians),s=std::sin(radians);
    for (int i=0;i<3;++i) {
      const float x=a[i];
      a[i]=c*x+s*b[i];
      b[i]=c*b[i]-s*x;
    }
  };
  rotate(axis,right,p.angles[0]*rad);
  rotate(axis,up,p.angles[1]*rad);
  rotate(right,up,p.angles[2]*rad);
  const Vector cross{axis[1]*right[2]-axis[2]*right[1],axis[2]*right[0]-axis[0]*right[2],
                     axis[0]*right[1]-axis[1]*right[0]};
  auto &lens=result.projector;
  lens.axis=axis;
  lens.right=Oct(right);
  lens.slope=std::tan(p.degrees*.5f*rad);
  lens.textures=p.mode==Texture?textures:UINT32_MAX;
  lens.lens=(Dot(cross,up)>0?8u:0u) | (uint32_t(std::round(p.edge*1023.f))<<4);
  if (p.mode==Focused) p.profile.Pack(p.edge,lens);
  if (!lens.Valid(false)) return false;
  result.influenceRadius=range;
  result.emitterRadius=p.diameter*.5f;
  // 1x matches the legacy long-range flashlight's unfiltered peak at
  // the same diameter. Neither beam angle nor reach drives source power.
  const float ratio=64.f/result.emitterRadius;
  const auto color=Temperature(p.kelvin);
  for (int i=0;i<3;++i) {
    result.radiance[i]=fixed[i]*ratio*ratio*p.intensity*color[i]*p.tint[i];
    if (!std::isfinite(result.origin[i]) || !std::isfinite(result.radiance[i])) return false;
  }
  row=result;
  return true;
}

// Map projectors may have a non-square, skewed native frustum. Keep
// the target axis and the signs of right/up, fitting a circular lens.
inline bool ApplyFixtureBeam(const Preset &p,Vector axis,Vector right,Vector up,
                             float range,const Vector &fixed,NativeSphereLight &row) {
  if (p.mode!=Focused && p.mode!=Circular) return false;
  auto unit=[](Vector &v) {
    const float n=std::sqrt(Dot(v,v));
    if (!(n>1.e-6f && std::isfinite(n))) return false;
    for (float &f:v) f/=n;
    return true;
  };
  auto perpendicular=[](Vector &v,const Vector &normal) {
    const float d=Dot(v,normal);
    for (int i=0;i<3;++i) v[i]-=normal[i]*d;
  };
  if (!unit(axis) || !unit(right) || !unit(up)) return false;
  perpendicular(right,axis);
  if (!unit(right)) return false;
  perpendicular(up,axis);
  perpendicular(up,right);
  if (!unit(up)) return false;
  return Apply(p,axis,right,up,range,UINT32_MAX,fixed,row);
}

// One editable role across weapon definitions. Keep drafts out of the
// saved table until the exact bytes have been accepted by the profile store.
struct Selection {
  std::string key;
  Table saved;
  Preset draft;
  bool preview=false, reset=false;
  const char *feedback=nullptr, *status=nullptr;
  void Revert() {
    const auto it=saved.find(key);
    draft=it==saved.end()?Preset{}:it->second;
    preview=reset=false;
    feedback=nullptr;
  }
  Preset PlayerBeam(bool classic) const {
    // Placement belongs to the shoulder mount. Keep the shared saved
    // preset and any pending edits intact across weapon switches.
    Preset beam=draft;
    if (classic) {
      beam.offset={};
      beam.angles={};
    }
    return beam;
  }
  bool Select(const char *definition) {
    if (key==definition) return false;
    std::string next=definition;
    if (!KeyValid(next)) next.clear();
    if (next==key) return false;
    key=std::move(next);
    status=nullptr;
    Revert();
    return true;
  }
  template<class Writer> bool Save(Writer write) {
    if (!preview || !KeyValid(key) || !draft.Valid()) return false;
    Table changed=saved;
    if (reset) changed.erase(key);
    else changed[key]=draft;
    const auto bytes=Encode(changed);
    Table checked;
    if (bytes.size()>65536 || !Parse(bytes,checked) || Encode(checked)!=bytes ||
        !write(bytes)) return false;
    saved=std::move(checked);
    Revert();
    return true;
  }
};

struct Snapshot {
  effects::Frame effectsFrame;
  bool selected=false;
  uint64_t revision=0;
  Preset preset;
  const char *status="No flashlight light in this view. Turn it on to preview.";
};
Snapshot Capture(const char *definition,bool classic);
void Report(const Snapshot &snapshot);
} // namespace renderer_clean::dynamic_light
