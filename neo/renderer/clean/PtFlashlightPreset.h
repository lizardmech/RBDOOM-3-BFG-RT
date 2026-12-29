// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <istream>
#include <ostream>

namespace renderer_clean {
struct PtProjector;
namespace dynamic_light {
using Vector = std::array<float,3>;
enum Mode { Texture, Circular, LegacySphere, Disabled, Focused };
struct Ring {
  float center, halfWidth, contrast; // percentages
  bool Valid() const {
    return center>=0 && center<=100 && halfWidth>=1 && halfWidth<=50 &&
        contrast>=-100 && contrast<=150;
  }
  uint32_t Pack() const {
    return uint32_t(std::round(center*255.f/100.f)) |
        (uint32_t(std::round(halfWidth*255.f/100.f))<<8) |
        (uint32_t(std::round(contrast+100.f))<<16);
  }
};
struct Profile {
  float hotspot=16.f, softness=.45f, spill=12.f;
  Ring rings[2]{{50,6,0},{75,4,0}};
  bool Valid() const {
    return hotspot>=2 && hotspot<=149 && softness>=0 && softness<=1 &&
        spill>=0 && spill<=100 && rings[0].Valid() && rings[1].Valid();
  }
  // Use the same three words for the plot, the shader and temporal checks.
  // Radial distance is measured on a plane, so divide half-angle tangents.
  void Pack(float edge,PtProjector &lens) const;
};
struct Preset {
  int mode = Texture;
  Profile profile;
  float intensity = 1, diameter = 8, degrees = 53.130102f, edge = .15f, kelvin = 6500;
  Vector tint{1,1,1}, offset{}, angles{}; // right, up, forward / yaw, pitch, roll
  bool Valid() const {
    auto within = [](Vector value,float low,float high) {
      for (float f:value) if (!(f >= low && f <= high)) return false;
      return true;
    };
    return mode >= Texture && mode <= Focused && profile.Valid() &&
        (mode!=Focused || profile.hotspot<=degrees-1.f) && intensity >= 0 && intensity <= 64 &&
        diameter >= .5f && diameter <= 32 && degrees >= 5 && degrees <= 150 &&
        edge >= 0 && edge <= 1 && kelvin >= 2000 && kelvin <= 12000 &&
        within(tint,0,1) && within(offset,-32,32) && within(angles,-180,180);
  }
};

inline bool ReadPreset(std::istream &row,Preset &p,bool profiles=true) {
  if (!(row>>p.mode>>p.intensity>>p.diameter>>p.degrees>>p.edge>>p.kelvin)) return false;
  for (auto *v:{&p.tint,&p.offset,&p.angles}) for (auto &f:*v) if (!(row>>f)) return false;
  if (profiles) {
    auto &f=p.profile;
    if (!(row>>f.hotspot>>f.softness>>f.spill)) return false;
    for (auto &r:f.rings)
      if (!(row>>r.center>>r.halfWidth>>r.contrast)) return false;
  } else if (p.mode>Disabled) return false;
  return p.Valid();
}
inline void WritePreset(std::ostream &file,const Preset &p) {
  file<<' '<<p.mode<<' '<<p.intensity<<' '<<p.diameter<<' '<<p.degrees
      <<' '<<p.edge<<' '<<p.kelvin;
  for (const auto &v:{p.tint,p.offset,p.angles}) for (float f:v) file<<' '<<f;
  const auto &f=p.profile;
  file<<' '<<f.hotspot<<' '<<f.softness<<' '<<f.spill;
  for (const auto &r:f.rings) file<<' '<<r.center<<' '<<r.halfWidth<<' '<<r.contrast;
}
} // namespace dynamic_light
} // namespace renderer_clean
