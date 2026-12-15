// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>
#include "NativeLights.h"

namespace renderer_clean {

constexpr size_t MaxEffectLightRules = 256;
constexpr char StockEffectLightPath[] = "pt/effects/stock-lights.v1";

constexpr int MaxSpillParticlesPerStage = 64;

enum class EffectLightRule { LegacyPlacement, ArtworkPlacement, DisablePlacement, Particle, Material, AppearanceOnly };

struct PlacedEffectLight {
  EffectLightRule rule = EffectLightRule::LegacyPlacement;
  std::string map, owner, particle;
  float emitterRadius = 0.f, influenceRadius = 0.f;
  std::array<float, 3> offset{}, radiance{};
  float artworkGain = 0.f;
};

inline bool SameEffectLightRule(const PlacedEffectLight &a, const PlacedEffectLight &b) {
  if (!a.owner.empty()) return a.map == b.map && a.owner == b.owner;
  const bool sameDomain = (a.rule == EffectLightRule::Particle) == (b.rule == EffectLightRule::Particle);
  return b.owner.empty() && sameDomain && a.particle == b.particle;
}

inline bool ParsePlacedEffectLights(std::istream &input, std::vector<PlacedEffectLight> &out) {
  std::vector<PlacedEffectLight> parsed;
  std::string line;
  while (std::getline(input, line)) {
    line.erase(std::min(line.find('#'), line.size()));
    std::istringstream row(line);
    row.imbue(std::locale::classic());
    PlacedEffectLight entry;
    if (!(row >> entry.map)) continue;
    auto key = [](std::string &value) {
      if (value.empty() || value.size() > 255 || value.find("..") != std::string::npos)
        return false;
      for (char &c : value) {
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') &&
            c != '/' && c != '_' && c != '-' && c != '.') return false;
      }
      return true;
    };
    if (entry.map == "particle" || entry.map == "material" || entry.map == "appearance") {
      if (entry.map == "particle") entry.rule = EffectLightRule::Particle;
      else if (entry.map == "appearance") entry.rule = EffectLightRule::AppearanceOnly;
      else entry.rule = EffectLightRule::Material;
      entry.map.clear();
      if (!(row >> entry.particle) || !key(entry.particle)) return false;
    } else {
      if (entry.map == "art" || entry.map == "off") {
        entry.rule = entry.map == "art" ? EffectLightRule::ArtworkPlacement : EffectLightRule::DisablePlacement;
        if (!(row >> entry.map)) return false;
      }
      if (!(row >> entry.owner) || !key(entry.map) || !key(entry.owner)) return false;
      if (entry.rule != EffectLightRule::DisablePlacement &&
          (!(row >> entry.particle) || !key(entry.particle))) return false;
    }

    if (entry.rule != EffectLightRule::DisablePlacement && entry.rule != EffectLightRule::AppearanceOnly) {
      if (!(row >> entry.emitterRadius >> entry.influenceRadius
                >> entry.offset[0] >> entry.offset[1] >> entry.offset[2]) ||
          !(entry.emitterRadius >= .01f && entry.emitterRadius <= 64.f &&
            entry.influenceRadius > std::max(1.f, entry.emitterRadius) && entry.influenceRadius <= 2048.f) ||
          std::any_of(entry.offset.begin(), entry.offset.end(), [](float v) { return !(std::abs(v) <= 2048.f); }))
        return false;
      if (entry.rule == EffectLightRule::LegacyPlacement) {
        if (!(row >> entry.radiance[0] >> entry.radiance[1] >> entry.radiance[2]) ||
            std::any_of(entry.radiance.begin(), entry.radiance.end(), [](float v) { return !(v >= 0.f && v <= 65504.f); }) ||
            *std::max_element(entry.radiance.begin(), entry.radiance.end()) == 0.f) return false;
      } else if (!(row >> entry.artworkGain) || !(entry.artworkGain > 0.f && entry.artworkGain <= 100.f)) {
        return false;
      }
    }
    std::string extra;
    if ((row >> extra) || parsed.size() == MaxEffectLightRules ||
        std::any_of(parsed.begin(), parsed.end(), [&](const auto &old) {
          return SameEffectLightRule(entry,old);
        })) return false;
    parsed.push_back(std::move(entry));
  }
  if (input.bad()) return false;
  out = std::move(parsed);
  return true;
}

// Read the two sources independently so a malformed mod file cannot
// erase the shipped defaults. Reusable rows replace the same exact key.
inline void MergeEffectLightRules(std::vector<PlacedEffectLight> &rules,
    const std::vector<PlacedEffectLight> &overrides) {
  for (const auto &entry : overrides) {
    const auto prior = std::find_if(rules.begin(),rules.end(),[&](const auto &old) {
      return SameEffectLightRule(entry,old);
    });
    if (prior==rules.end()) rules.push_back(entry);
    else *prior = entry;
  }
}

// Use the native stage clock and emission interval without creating particles.
// Counts are a deterministic temporal envelope for one authored source.
template<class Visit>
void VisitPlacedEffectParticles(int now, float ownerOffset, float stop,
    float stageOffset, float life, float bunching, float cycles, int cycleMsec, int count, Visit visit) {
  constexpr float MaxClockMsec = 1.e9f;
  const float age = now + ownerOffset * 1000.f - stageOffset * 1000.f;
  const float lifeMsec = life * 1000.f;
  const float stopMsec = stop * 1000.f;
  if (!(std::abs(age) < MaxClockMsec && std::abs(stopMsec) < MaxClockMsec &&
        lifeMsec > 0.f && lifeMsec <= MaxClockMsec && cycles >= 0.f &&
        bunching >= 0.f && bunching <= 1.f) || cycleMsec <= 0 ||
      count <= 0 || count > MaxSpillParticlesPerStage) return;
  for (int i = 0; i < count; ++i) {
    const int local = int(age) - int(lifeMsec * bunching * i / count);
    if (local < 0) continue;
    const int cycle = local / cycleMsec;
    const int elapsed = local % cycleMsec;
    if ((cycles == 0.f || cycle < cycles) && elapsed <= lifeMsec &&
        (stop == 0.f || float(now) - elapsed < stopMsec)) visit(i, float(elapsed) / lifeMsec);
  }
}

inline float PlacedEffectStageFraction(int now, float ownerOffset, float stop,
    float stageOffset, float life, float bunching, float cycles, int cycleMsec, int count) {
  int active = 0;
  VisitPlacedEffectParticles(now, ownerOffset, stop, stageOffset, life, bunching, cycles,
      cycleMsec, count, [&](int, float) { ++active; });
  return count > 0 ? float(active) / count : 0.f;
}
// Under pressure offer each area one slot per round, with stable owner order
// rotated by a hash within each area. Inactive effects never enter this list.
inline size_t AppendEffectLightRows(std::vector<NativeSphereLight> &rows,
    std::vector<NativeSphereLight> &active, size_t limit) {
  const size_t available = limit - std::min(rows.size(),limit);
  const size_t admitted = std::min(available,active.size());
  if (admitted && admitted < active.size()) {
    auto hash = [](uint32_t slot) { return (slot ^ (slot >> 16)) * 0x9e3779b9u; };
    std::sort(active.begin(),active.end(),[&](const auto &a,const auto &b) {
      if (a.portalArea != b.portalArea) return a.portalArea < b.portalArea;
      return hash(a.identity.slot) < hash(b.identity.slot);
    });
    struct Rank { size_t round, index; uint32_t order; };
    std::vector<Rank> ranks;
    ranks.reserve(active.size());
    for (size_t i=0, first=0; i<active.size(); ++i) {
      if (i && active[i].portalArea != active[i-1].portalArea) first=i;
      ranks.push_back({i-first,i,hash(uint32_t(active[i].portalArea))});
    }
    std::sort(ranks.begin(),ranks.end(),[](const Rank &a,const Rank &b) {
      return a.round != b.round ? a.round < b.round : a.order < b.order;
    });
    for (size_t i=0; i<admitted; ++i) rows.push_back(active[ranks[i].index]);
  } else {
    rows.insert(rows.end(),active.begin(),active.begin()+admitted);
  }
  return active.size()-admitted;
}

inline std::optional<float> LiveEffectBirthFraction(int now, int start, float life) {
  if (!(life>0.f && life<=60.f)) return {};
  const float fraction = float(int64_t(now)-start)/(life*1000.f);
  if (!(fraction>=0.f && fraction<1.f)) return {};
  return fraction;
}

struct NativeEffectMeasure {
  float area = 0.f;
  float midpoint = 0.f;
};

// Native zero beam width uses the unscaled unit minor vector on both sides.
inline NativeEffectMeasure MeasureNativeEffect(bool beam, float width, float extent) {
  if (beam && width==0.f) width=2.f;
  const float area = std::abs(width*extent);
  if (!(area>0.f && area<=1.e7f)) return {};
  return {area,beam ? .5f : 0.f};
}

enum class EffectStageBlend { Add, AlphaAdd, AlphaOver, InverseRgb };

} // namespace renderer_clean
