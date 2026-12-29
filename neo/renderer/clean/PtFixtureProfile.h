// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "PtFixture.h"
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <string>
#include <string_view>

namespace renderer_clean::fixture {
using Table = std::map<std::string, PtFixtureEdit, std::less<>>;
constexpr int MaxBytes = 1 << 20;
constexpr size_t MaxEntries = 4096;
constexpr unsigned MaxPairs = 16;

// Shared by capture, picking and editing. Scripts can create joint lights
// after MapPopulate has closed the initial spawn range. Accept those only
// with an explicit owner-derived name and a live, named map parent.
template<class World,class Light,class Joint>
const char *ProfileLightName(const World &world,const Light &light,Joint invalidJoint) {
  const auto liveName=[&](const auto &entity) -> const char * {
    const char *name=entity.spawnArgs.GetString("name","");
    return *name && std::string_view(name)==entity.GetName() && world.FindEntity(name)==&entity
        ? name : nullptr;
  };
  if (world.IsInitialMapEntity(light.entityNumber) || light.RestoredFromSave())
    return liveName(light);
  const auto *parent=light.GetBindMaster();
  if (!parent || light.GetBindJoint()==invalidJoint ||
      !world.IsInitialMapEntity(parent->entityNumber)) return nullptr;
  const auto *owner=liveName(*parent);
  const auto *name=liveName(light);
  if (!owner || !name) return nullptr;
  const std::string_view prefix(owner), child(name);
  return child.size()>prefix.size()+1 && child[prefix.size()]=='_' &&
      child.substr(0,prefix.size())==prefix ? name : nullptr;
}

inline bool ValidArtwork(const PtFixtureEdit &e) {
  if (e.artwork.empty()) return e.artworkKey.empty();
  if (!e.IsPlanar() || e.pairPanel || !e.muteLinked.empty() || e.artwork.size()!=size_t(e.Count()) ||
      e.artworkKey.size()>255 || e.artworkKey.find_first_of(" \t\n\r")!=std::string::npos ||
      e.artworkKey.find('\0')!=std::string::npos) return false;
  const auto split=e.artworkKey.find('@'),last=e.artworkKey.rfind('@');
  if (!split || split==std::string::npos || last<=split+1 || last+1>=e.artworkKey.size() ||
      e.artworkKey.find_first_not_of("0123456789",split+1)!=last) return false;
  for (const auto &quad:e.artwork) for (const auto &p:quad) for (float c:p)
    if (!std::isfinite(c) || std::abs(c)>1.e7f) return false;
  return true;
}
inline bool Valid(const PtFixtureEdit &e) {
  if (e.countX<1 || e.countX>PtFixtureEdit::MaxAxis || e.countY<1 || e.countY>PtFixtureEdit::MaxAxis ||
      !(e.spacingX>=.25f && e.spacingX<=4096 && e.spacingY>=.25f && e.spacingY<=4096)) return false;
  if (!ValidArtwork(e)) return false;
  if (e.IsFlashlight() && (!(e.beamRange>=16 && e.beamRange<=8192) ||
      (e.flashlight.mode!=dynamic_light::Focused && e.flashlight.mode!=dynamic_light::Circular) ||
      !e.flashlight.Valid())) return false;
  for (float v : e.offset) if (!(std::abs(v) <= 4096)) return false;
  for (float v : e.angles) if (!(std::abs(v) <= 360)) return false;
  if (!(e.sphereRadius >= .25f && e.sphereRadius <= 64 &&
        e.sphereIntensity >= 0 && e.sphereIntensity <= 64)) return false;
  return e.width >= .25f && e.width <= 4096 && e.length >= .25f && e.length <= 4096 &&
      e.intensity >= 0 && e.intensity <= 64 && e.depth >= 0 && e.depth <= 1024 &&
      e.beamDegrees >= PtBeam::Narrow && e.beamDegrees <= PtBeam::Wide &&
      (e.fieldDegrees == 0 || (e.fieldDegrees >= PtBeam::MinField(e.beamDegrees) &&
       e.fieldDegrees <= PtBeam::MaxField)) &&
      e.recoveryPercent >= 0 && e.recoveryPercent <= 100;
}

inline bool ValidName(const std::string &name) {
  return !name.empty() && name.size() <= 255 &&
      name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-.:") == std::string::npos;
}

// A mute is owned by the replacement. A companion with its own
// override must never be silently suppressed or replaced.
inline bool ValidLinks(const Table &rows) {
  size_t artwork=0;
  for (const auto &[name,e] : rows) {
    if (!ValidArtwork(e) || (artwork+=e.artwork.size())>MaxEntries) return false;
    if (!e.muteLinked.empty() && (!ValidName(e.muteLinked) || e.pairPanel ||
        rows.count(e.muteLinked))) return false;
  }
  return true;
}

// Keep dormant controls in the dialog only. Disabled rows retain the
// selected fixture shape for a reversible re-enable after reload.
inline PtFixtureEdit ActiveEdit(PtFixtureEdit e) {
  if (!e.IsPlanar()) {
    e.muteLinked.clear();
    e.UnlinkArtwork();
    e.pairPanel = false;
  }
  if (!e.CanPair()) e.pairPanel = false;
  e.PrepareBeam();
  return e;
}

inline bool Parse(const std::string &text, Table &result) {
  if (text.size() > MaxBytes) return false;
  std::istringstream input(text);
  std::string line;
  if (!std::getline(input, line)) return false;
  if (!line.empty() && line.back() == '\r') line.pop_back();
  if (line != "pt-fixtures 1") return false;
  Table rows;
  unsigned paired = 0;
  while (std::getline(input, line)) {
    std::istringstream row(line);
    row.imbue(std::locale::classic());
    if ((row >> std::ws).eof() || row.peek() == '#') continue;
    PtFixtureEdit e;
    std::string name, shape;
    if (!(row >> name >> shape) || !ValidName(name) || rows.size() >= MaxEntries) return false;
    if (shape == "disabled") {
      e.disabled = true;
      if ((row >> std::ws).eof()) {
        if (!rows.emplace(name,e).second) return false;
        continue;
      }
      if (!(row >> shape)) return false;
    }
    if (shape == "flashlight") {
      e.shape=PtShape::Flashlight;
      std::string extra;
      if (!(row>>e.beamRange) || !dynamic_light::ReadPreset(row,e.flashlight) ||
          (row>>extra) || !Valid(e) || !rows.emplace(name,e).second) return false;
      continue;
    }
    if (shape == "sphere") {
      e.shape = PtShape::Sphere;
      if (!(row >> e.sphereRadius >> e.sphereIntensity)) return false;
      if (!(row >> std::ws).eof()) {
        std::string tag;
        if (!(row >> tag)) return false;
        if (tag == "offset") {
          for (float &v : e.offset) if (!(row >> v)) return false;
          tag.clear();
          if (!(row >> std::ws).eof() && !(row >> tag)) return false;
        }
        if (tag == "fixed") e.sphereLegacyPower = false;
        else if (!tag.empty()) return false;
        if (!(row >> std::ws).eof()) return false;
      }
      if (!Valid(e) || !rows.emplace(name,e).second) return false;
      continue;
    }
    if (shape != "rectangle" && shape != "disc") return false;
    e.shape = shape == "disc" ? PtShape::Disc : PtShape::Rectangle;
    // Missing beam in v1 always means unrecovered diffuse, regardless of editor defaults.
    e.beamDegrees = PtBeam::Wide;
    e.recoveryPercent = 0;
    e.legacyPower = true; // Existing v1 rows depended on raster radius.
    for (float &v : e.offset) if (!(row >> v)) return false;
    for (float &v : e.angles) if (!(row >> v)) return false;
    if (!(row >> e.width) || (!e.Disc() && !(row >> e.length)) ||
        !(row >> e.intensity >> e.depth)) return false;
    if (!(row >> std::ws).eof()) {
      std::string tag;
      if (!(row >> tag)) return false;
      if (tag == "beam") {
        if (!(row >> e.beamDegrees >> e.recoveryPercent)) return false;
        tag.clear();
        if (!(row >> std::ws).eof() && !(row >> tag)) return false;
      }
      if (tag == "field") {
        if (!(row >> e.fieldDegrees) || !(e.fieldDegrees > 0)) return false;
        tag.clear();
        if (!(row >> std::ws).eof() && !(row >> tag)) return false;
      }
      if (tag == "fixed") {
        e.legacyPower = false;
        tag.clear();
        if (!(row >> std::ws).eof() && !(row >> tag)) return false;
      }
      if (tag == "grid") {
        int perLight;
        if (!(row >> e.countX >> e.countY >> e.spacingX >> e.spacingY >> perLight) ||
            (perLight != 0 && perLight != 1) || !Valid(e)) return false;
        e.perLight = perLight != 0;
        tag.clear();
        if (!(row >> std::ws).eof() && !(row >> tag)) return false;
      }
      if (tag == "art") {
        int n;
        if (!(row >> e.artworkKey >> n) || n<1 || n>64 || n!=e.Count()) return false;
        e.artwork.resize(n);
        for (auto &quad:e.artwork) for (auto &p:quad) for (float &v:p)
          if (!(row>>v)) return false;
        if (!(row>>std::ws).eof()) return false;
      } else if (tag == "mute") {
        if (!(row >> e.muteLinked) || !(row >> std::ws).eof()) return false;
      } else if (!tag.empty()) {
        if (tag != "panel" || !e.CanPair() || !(row >> std::ws).eof() || ++paired > MaxPairs) return false;
        e.pairPanel = true;
      }
    }
    if (!Valid(e) || !rows.emplace(name,ActiveEdit(e)).second) return false;
  }
  if (!ValidLinks(rows)) return false;
  result.swap(rows);
  return true;
}

inline std::string Encode(const Table &rows) {
  std::ostringstream text;
  text.imbue(std::locale::classic());
  text << "pt-fixtures 1\n# name [disabled] sphere radius intensity [offset x y z] [fixed]\n# name [disabled] rectangle|disc x y z pitch yaw roll width [length] intensity recess [beam degrees recoveryPercent] [field degrees] [fixed] [grid nx ny dx dy perLight] [panel | mute name | art binding count corners...]\n"
       << std::setprecision(9);
  for (const auto &[name, e] : rows) {
    text << name;
    if (e.disabled) text << " disabled";
    if (!e.IsPlanar()) {
      if (e.IsFlashlight()) {
        text << " flashlight " << e.beamRange;
        dynamic_light::WritePreset(text,e.flashlight);
      } else if (e.shape == PtShape::Sphere) {
        text << " sphere " << e.sphereRadius << ' ' << e.sphereIntensity;
        if (e.offset[0] || e.offset[1] || e.offset[2])
          text << " offset " << e.offset[0] << ' ' << e.offset[1] << ' ' << e.offset[2];
        if (!e.sphereLegacyPower) text << " fixed";
      }
      text << '\n';
      continue;
    }
    text << (e.Disc() ? " disc" : " rectangle");
    for (float v : e.offset) text << ' ' << v;
    for (float v : e.angles) text << ' ' << v;
    text << ' ' << e.width;
    if (!e.Disc()) text << ' ' << e.length;
    text << ' ' << e.intensity << ' ' << e.depth;
    if (e.beamDegrees != PtBeam::Wide || e.recoveryPercent != 0)
      text << " beam " << e.beamDegrees << ' ' << e.recoveryPercent;
    if (e.fieldDegrees > 0) text << " field " << e.fieldDegrees;
    if (!e.legacyPower) text << " fixed";
    if (e.Count()>1 || e.perLight || e.spacingX!=32 || e.spacingY!=32)
      text << " grid " << e.countX << ' ' << e.countY << ' ' << e.spacingX << ' ' << e.spacingY << ' ' << int(e.perLight);
    if (!e.artwork.empty()) {
      text<<" art "<<e.artworkKey<<' '<<e.artwork.size();
      for (const auto &quad:e.artwork) for (const auto &p:quad) for (float c:p) text<<' '<<c;
    } else if (e.pairPanel) text << " panel";
    else if (!e.muteLinked.empty()) text << " mute " << e.muteLinked;
    text << '\n';
  }
  return text.str();
}
}
