// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "PtBeam.h"
#include "PtFlashlightPreset.h"
#include <string>
#include <cmath>
#include <array>
#include <vector>
class idVec3;
class idMat3;
namespace renderer_clean {
enum class PtShape { Stock, Sphere, Rectangle, Disc, Flashlight };
using PtArtworkCorners = std::array<std::array<float,3>,4>;
namespace fixture {
// A translated single repeat still has four distinct corners. Subtract
// one shared integer origin, never wrap individual vertices with frac().
using TileOrigin=std::array<float,2>;
template<class Coordinates>
inline bool PanelTileOrigin(const Coordinates &uv,bool repeat,TileOrigin &origin) {
  origin={};
  for (int axis=0;axis<2;++axis) {
    float lo=uv[0][axis],hi=lo;
    for (const auto &st:uv) {
      if (!std::isfinite(st[axis])) return false;
      if (st[axis]<lo) lo=st[axis];
      if (st[axis]>hi) hi=st[axis];
    }
    if (repeat) origin[axis]=std::round(lo);
    if (!(std::abs(lo-origin[axis])<.00101f && std::abs((hi-origin[axis])-1.f)<.00101f))
      return false;
  }
  return true;
}
}
struct PtFixtureEdit {
  PtShape shape = PtShape::Stock;
  bool disabled = false;
  float sphereRadius = 4, sphereIntensity = 1;
  bool sphereLegacyPower = true;
  dynamic_light::Preset flashlight{dynamic_light::Focused};
  float beamRange = 640;
  bool IsFlashlight() const { return shape == PtShape::Flashlight; }
  bool HasOverride() const { return disabled || shape != PtShape::Stock; }
  bool IsRectangle() const { return shape == PtShape::Rectangle; }
  bool IsPlanar() const { return shape == PtShape::Rectangle || shape == PtShape::Disc; }
  bool Disc() const { return shape == PtShape::Disc; }
  static constexpr int MaxAxis = 8;
  int countX = 1, countY = 1;
  float spacingX = 32, spacingY = 32;
  bool perLight = false;
  int Count() const { return countX*countY; }
  float X(int i) const { return (float(i%countX)-.5f*(countX-1))*spacingX; }
  float Y(int i) const { return (float(i/countX)-.5f*(countY-1))*spacingY; }
  float Height() const { return Disc() ? width : length; }
  bool CanPair() const { return shape == PtShape::Rectangle && Count()==1; }
  float CellIntensity() const { return perLight ? intensity : intensity/Count(); }
  bool Off() const {
    return disabled || (IsFlashlight() && flashlight.intensity==0) || (IsPlanar() && intensity == 0) ||
        (shape == PtShape::Sphere && sphereIntensity == 0);
  }
  bool pairPanel = false;
  // Preset links address the original mesh face, independent of the fitted aperture.
  std::string artworkKey;
  std::vector<PtArtworkCorners> artwork;
  void UnlinkArtwork() { artwork.clear();artworkKey.clear(); }
  bool legacyPower = false;
  std::string muteLinked;
  float offset[3]{}, angles[3]{90, 0, 0};
  // Starting preset for a fresh rectangle or disc. Saved rows use their own values.
  float width = 32, length = 8, intensity = 12, depth = 12;
  float beamDegrees = 37, recoveryPercent = 100, fieldDegrees = 0;
  // Prepared on parse or preview publication, never in the per-frame light loop.
  uint32_t beamWord = 0;
  void PrepareBeam() {
    beamWord = IsPlanar() ? PtBeam::Evaluate(beamDegrees,recoveryPercent,
        width,length,depth,fieldDegrees,Disc()).bits : 0;
  }
};
bool ReadPtFixture(void *light, PtFixtureEdit &, bool newSelection = false);
bool PreviewPtFixture(void *light, const PtFixtureEdit &);
bool SavePtFixture(void *light, const PtFixtureEdit &);
enum class PtPreviewState { Pending, Captured, Unavailable };
struct PtFixtureFeedback {
  PtPreviewState state = PtPreviewState::Pending;
  const char *reason = "No live render light matched this selection.";
  float fixedPeak = 0, legacyPeak = 0, submittedPeak = 0;
  bool submitted = false, muted = false;
  bool soundDriven = false, hasSound = false, inPortal = false;
};
inline bool PtFixtureReadyToSave(const PtFixtureEdit &edit,const PtFixtureFeedback &feedback) {
  return !edit.HasOverride() || (feedback.state == PtPreviewState::Captured &&
      (edit.disabled || !edit.IsPlanar() || edit.muteLinked.empty() ||
       (feedback.submitted && feedback.muted)));
}
PtFixtureFeedback PtFixturePreviewState();
bool PtFixtureBasis(void *light, idVec3 &origin, idMat3 &axis, char *sharedSound, int capacity, bool sphere = false);
void CancelPtFixturePreview();
bool DrawPtFixtureBeam(PtFixtureEdit &);
void DrawPtBeamGuide(void *light, const PtFixtureEdit &);
void DrawPtJointLights(void *light);
bool PtFixtureGuide(void *light, const PtFixtureEdit &, idVec3 points[6], uint64_t &clips);
void DrawPtOrigins(void *light, const idVec3 *aperture, float radius = 0, const float *offset = nullptr);
void DrawPtLightFinder(bool &open);
void ClosePtFixturePresets();
void ResetPtFixtures();
}
