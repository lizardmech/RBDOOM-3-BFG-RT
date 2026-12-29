// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include <map>
#include "NativeLights.h"
#include "PtFixture.h"

namespace renderer_clean::fixture {
// Resolve the explicitly requested aperture against this publication's
// admitted area and rigid emitters. Never persist a dense triangle ordinal.
using Aperture = PtArtworkCorners;
struct PanelTarget {
  Aperture corners;
  uint32_t material; // 0 is the manual aligned aperture mode.
  bool switched;
  PanelTarget(const Aperture &a,uint32_t key=0,bool alt=false):corners(a),material(key),switched(alt) {}
  bool operator==(const PanelTarget &b) const {return material==b.material && switched==b.switched && corners==b.corners;}
};
struct PanelRequest {
  Aperture corners;
  uint32_t row;
  NativeSphereLight stock;
  uint32_t material=0;
  int batchSpawn=-1;
  bool switched=false;
};
using Pair = std::array<uint32_t,2>;
inline constexpr Pair Unmatched{UINT32_MAX,UINT32_MAX};
enum class PanelIssue : uint8_t { None, Binding, Absent, Geometry, Stages, UV, Pairing, Conflict };
struct PanelProgress {
  size_t expected=0,submitted=0,resolved=0;
  PanelIssue issue=PanelIssue::Binding;
  bool Complete() const {return expected && submitted==expected && resolved==expected;}
};
using PanelBatch=std::map<int,PanelProgress>;
// Built only for a batch preview. Refresh all counts from one accepted
// publication, without retaining scene pointers or combining partial receipts.
inline bool ReadPanelReceipt(PanelBatch &batch,size_t requested,const std::vector<PanelRequest> &panels,
                             const std::vector<Pair> *matches,const std::vector<PanelIssue> *issues) {
  size_t expected=0;
  for (auto &[id,p]:batch) {
    expected+=p.expected;
    p=PanelProgress{p.expected};
  }
  if (!expected || requested!=expected || (matches && matches->size()!=panels.size())) return false;
  for (size_t i=0;i<panels.size();++i) {
    if (panels[i].batchSpawn==-1) continue;
    auto found=batch.find(panels[i].batchSpawn);
    if (found==batch.end()) return false;
    auto &p=found->second;
    if (++p.submitted>p.expected) return false;
    if (matches && (*matches)[i]!=Unmatched) ++p.resolved;
    else p.issue=issues && i<issues->size()?(*issues)[i]:PanelIssue::Absent;
  }
  return true;
}
void ReportArtwork(uint64_t revision,size_t requested,const std::vector<PanelRequest> &panels,
                   const std::vector<Pair> *matches,const std::vector<PanelIssue> *issues);
void ReportPreview(uint64_t revision, bool matched, const NativeSphereLight &row, bool muted);

// Size changes the solid angle and penumbra. Preserve total power at
// intensity 1, including the native animation evaluated for this frame.
inline bool ApplySimpleFixture(const PtFixtureEdit &edit, NativeSphereLight &row,
                               const std::array<float,3> &fixedRadiance) {
  if (edit.disabled) {
    row.radiance = {};
    return true;
  }
  if (edit.shape == PtShape::Stock) return true;
  if (edit.shape != PtShape::Sphere || !(edit.sphereRadius >= .25f && edit.sphereRadius <= 64 &&
      edit.sphereIntensity >= 0 && edit.sphereIntensity <= 64)) return false;
  if (!edit.sphereLegacyPower) row.radiance = fixedRadiance;
  const float ratio = row.emitterRadius / edit.sphereRadius;
  row.emitterRadius = edit.sphereRadius;
  for (float &v : row.radiance) {
    v *= ratio * ratio * edit.sphereIntensity;
    if (!std::isfinite(v)) return false;
  }
  return true;
}

// Native slots are nonnegative signed indices. Keep their sorted prefix
// intact for linked-light lookup. Effect lights use bit 31. Reserve bit 30
// for additional cells only when the entire native slot range is below it.
inline bool GridFits(const PtFixtureEdit &e, uint32_t slot, size_t available) {
  return e.Count()==1 || (slot < (1u<<24) && size_t(e.Count()-1)<=available);
}

inline NativeSphereLight GridCell(const NativeSphereLight &base, const PtFixtureEdit &e,
    int i, const std::array<float,3> &u, const std::array<float,3> &v) {
  NativeSphereLight cell=base;
  if (i) {
    const unsigned index=unsigned(i/e.countX)*8u+unsigned(i%e.countX);
    cell.identity.slot=0x40000000u | (base.identity.slot<<6) | index;
  }
  for (int j=0;j<3;++j) cell.origin[j]+=u[j]*e.X(i)+v[j]*e.Y(i);
  return cell;
}

// Only the explicitly selected sound owner's stock analytic contribution.
// Called after both identities have been resolved and before packing, so
// either capture order preserves the active-light index of the muzzle.
template<class Frame>
bool MutePreviewPartner(Frame &frame, uint32_t partner, uint32_t preview) {
  if (partner >= frame.rows.size() || preview >= frame.rows.size() ||
      preview == partner || !frame.rows[preview].rectangle.width) return false;
  auto &other = frame.rows[partner];
  if (other.rectangle.width) return false;
  if (SphereActive(other)) {
    if (SphereCurrentEligible(other)) --frame.eligible;
    if (frame.muzzleDense != UINT32_MAX) {
      uint32_t dense = 0;
      for (uint32_t j=0; j<partner; ++j) dense += SphereActive(frame.rows[j]);
      if (dense < frame.muzzleDense) --frame.muzzleDense;
    }
    other.radiance = {};
  }
  return true;
}

template<class Triangle>
unsigned PanelCorners(const Aperture &corners, const Triangle &t, bool presetLink=false) {
  // Manual pairs never take layered emitters. ArtworkTriangle also
  // verifies the requested stage layout before claiming a preset pair.
  if (t.record.type != 1 || (t.replay[32] != UINT32_MAX && !(presetLink && t.panelStages))) return 0;
  unsigned mask = 0;
  for (int i = 0; i < 3; ++i) {
    float p[3];
    std::memcpy(p, t.geometry.data() + i*4, sizeof(p));
    unsigned bit = 0;
    for (int j = 0; j < 4; ++j) {
      const auto &q = corners[j];
      float d2 = 0;
      for (int c = 0; c < 3; ++c) d2 += (p[c]-q[c])*(p[c]-q[c]);
      if (d2 <= .0625f*.0625f) bit |= 1u << j;
    }
    if (!bit || (bit & (bit-1)) || (mask & bit)) return 0;
    mask |= bit;
  }
  return mask;
}

template<class Triangle>
bool TouchesPanel(const std::vector<PanelTarget> &requests, const Triangle &next,
                  const uint32_t *oldGeometry) {
  auto old = next;
  std::memcpy(old.geometry.data(),oldGeometry,sizeof(old.geometry));
  for (const auto &panel : requests)
    if ((!panel.material || panel.material==next.editorMaterialKey) &&
        (PanelCorners(panel.corners,next,panel.material!=0) || PanelCorners(panel.corners,old,panel.material!=0))) return true;
  return false;
}

template<class Triangles>
bool MatchesPanel(const Aperture &corners, const Triangles &ts, std::array<uint32_t, 2> ids, bool presetLink=false) {
  if (ids[0] >= ids[1] || ids[1] >= ts.size()) return false;
  const auto &a = ts[ids[0]], &b = ts[ids[1]];
  const unsigned x = PanelCorners(corners,a,presetLink), y = PanelCorners(corners,b,presetLink);
  return (!presetLink || a.replay[32]==b.replay[32]) && (x|y) == 15 && ((x&y) == 5 || (x&y) == 10) &&
         a.owner == b.owner && a.rigid == b.rigid && a.surface == b.surface &&
         a.record.materialOrLightId == b.record.materialOrLightId;
}

template<class Triangles>
bool FindPanel(const Aperture &corners, const Triangles &ts, std::array<uint32_t, 2> &ids) {
  unsigned count = 0;
  std::array<uint32_t,2> found{};
  for (size_t i = 0; i < ts.size(); ++i) {
    if (!PanelCorners(corners,ts[i])) continue;
    if (count == 2 || i >= UINT32_MAX) return false;
    found[count++] = uint32_t(i);
  }
  if (count != 2 || !MatchesPanel(corners,ts,found)) return false;
  ids = found;
  return true;
}

// Preset corners are stored in UV order (00,10,11,01), independently
// of aperture size, grid spacing, normal flip and clearance. Check the
// current packed source, including the third UV encoded by the centroid.
template<class Triangle>
bool ArtworkTriangle(const PanelTarget &target,const Triangle &t,PanelIssue &issue,TileOrigin &origin) {
  if (!target.material || target.material!=t.editorMaterialKey) return false;
  const bool layered=t.replay[32]!=UINT32_MAX;
  if (target.switched ? (!t.rigid || !layered || t.panelStages!=2) :
      (layered ? t.panelStages!=1 : t.panelStages!=0)) {
    issue=PanelIssue::Stages;
    return false;
  }
  if (!PanelCorners(target.corners,t,true)) {
    if (issue==PanelIssue::Absent) issue=PanelIssue::Geometry;
    return false;
  }
  issue=PanelIssue::UV;
  auto value=[](uint32_t bits) {float f;std::memcpy(&f,&bits,sizeof(f));return f;};
  const auto &g=t.geometry;
  const float u=value(g[3]), v=value(g[7]), s=value(g[11]), r=value(g[12]);
  const float uv[3][2]={{u,v},{s,r},{3*value(t.replay[12])-u-s,3*value(t.replay[13])-v-r}};
  if (!PanelTileOrigin(uv,t.emissionRepeat,origin)) return false;
  for (int i=0;i<3;++i) {
    const float a=uv[i][0]-origin[0],b=uv[i][1]-origin[1];
    int x=a>.5f,y=b>.5f;
    if (!(std::abs(a-x)<.00101f && std::abs(b-y)<.00101f)) return false;
    const auto &corner=target.corners[y?3-x:x];
    float d2=0;
    for (int j=0;j<3;++j) {
      const float d=value(g[i*4+j])-corner[j];d2+=d*d;
    }
    if (!(d2<=.0625f*.0625f)) return false;
  }
  return true;
}

// Manual aligned pairs retain priority and their stock fallback. Presets
// compete only for their own material and must have unique triangle claims.
template<class Triangles>
std::vector<Pair> ResolvePanels(const std::vector<PanelTarget> &requests, const Triangles &ts,
                                std::vector<PanelIssue> *report=nullptr) {
  std::vector<PanelIssue> scratch;
  auto &issues=report?*report:scratch;
  issues.assign(requests.size(),PanelIssue::Absent);
  std::vector<Pair> result(requests.size(), Unmatched);
  if (requests.empty()) return result;
  std::map<uint32_t,std::vector<size_t>> byMaterial;
  std::map<uint32_t,unsigned> claims;
  for (size_t i=0;i<requests.size();++i) {
    const auto &target=requests[i];
    if (target.material) {byMaterial[target.material].push_back(i);continue;}
    Pair pair;
    if (!FindPanel(target.corners,ts,pair) || claims.count(pair[0]) || claims.count(pair[1])) continue;
    result[i]=pair;
    for (auto id:pair) claims[id]=1;
  }
  if (byMaterial.empty()) return result;
  std::vector<unsigned> counts(requests.size());
  std::vector<TileOrigin> origins(requests.size());
  for (size_t j=0;j<ts.size();++j) {
    const auto it=byMaterial.find(ts[j].editorMaterialKey);
    if (it==byMaterial.end()) continue;
    for (size_t i:it->second) {
      TileOrigin origin;
      if (counts[i]>2 || !ArtworkTriangle(requests[i],ts[j],issues[i],origin)) continue;
      if (!counts[i]) origins[i]=origin;
      else if (origin!=origins[i]) { counts[i]=3;continue; }
      if (counts[i]<2) result[i][counts[i]]=uint32_t(j);
      ++counts[i];
    }
  }
  for (size_t i=0;i<requests.size();++i) {
    if (!requests[i].material) continue;
    if (counts[i]) issues[i]=PanelIssue::Pairing;
    if (counts[i]!=2 || !MatchesPanel(requests[i].corners,ts,result[i],true)) result[i]=Unmatched;
    else for (auto id:result[i]) ++claims[id];
  }
  for (size_t i=0;i<requests.size();++i) {
    if (!requests[i].material || result[i]==Unmatched) continue;
    if (claims[result[i][0]]!=1 || claims[result[i][1]]!=1) {
      result[i]=Unmatched;
      issues[i]=PanelIssue::Conflict;
    } else issues[i]=PanelIssue::None;
  }
  return result;
}

inline void MarkPanels(const std::vector<Pair> &matches, std::vector<SphereLightRecord> &rows) {
  for (const auto &pair : matches)
    if (pair != Unmatched)
      for (auto i : pair) rows.at(i).flags |= PtPanelArtworkFlag;
}

// Source owners are emitted in ascending light slot order, before effect
// lights are appended. Check the game's current owner as well as the slot.
template<class Frame>
bool MuteLinkedStock(Frame &frame, uint32_t slot, uint32_t entity, uint32_t replacement) {
  const auto it = std::lower_bound(frame.rows.begin(),frame.rows.end(),slot,
      [](const NativeSphereLight &row, uint32_t key) { return row.identity.slot < key; });
  return it != frame.rows.end() && it->identity.slot == slot && it->entityNumber == entity &&
      MutePreviewPartner(frame,uint32_t(it-frame.rows.begin()),replacement);
}

template<class Frame>
void RestoreUnmatched(Frame &frame, const std::vector<Pair> &matches) {
  // The muzzle is addressed in the active suffix. A rejected preview
  // with intensity zero can restore a formerly inactive analytic row.
  uint32_t restoredBeforeMuzzle = 0;
  for (size_t i=0; i<frame.fixturePanels.size(); ++i) {
    if (i < matches.size() && matches[i] != Unmatched) continue;
    const auto &request = frame.fixturePanels[i];
    if (request.material) continue; // No rollback of an independent preset grid or disc.
    auto &candidate = frame.rows.at(request.row);
    if (!SphereActive(candidate) && SphereActive(request.stock)) {
      if (SphereCurrentEligible(request.stock)) ++frame.eligible;
      if (frame.muzzleDense != UINT32_MAX) {
        uint32_t dense = 0;
        for (size_t j=0; j<request.row; ++j) dense += SphereActive(frame.rows[j]);
        if (dense <= frame.muzzleDense + restoredBeforeMuzzle) ++restoredBeforeMuzzle;
      }
    }
    candidate = request.stock;
  }
  if (frame.muzzleDense != UINT32_MAX) frame.muzzleDense += restoredBeforeMuzzle;
}
}
