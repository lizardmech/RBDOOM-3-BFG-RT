// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

class idBounds;
class idDrawVert;
class idMaterial;
class idRenderModel;
class idRenderModelMD5;
class idRenderModelStatic;
class idVec3;
struct localTrace_t;
struct modelSurface_t;
struct srfTriangles_t;

namespace renderer_clean {
class NativeSurfaceView;
NativeSurfaceView NativeSurface(const idRenderModel *, int ordinal);

// Borrowed serial-lease reads only. No shallow native triangle pointer escapes.
class NativeTriangleView {
  friend class NativeSurfaceView;
  const srfTriangles_t *value_ = nullptr;
  explicit constexpr NativeTriangleView(const srfTriangles_t *value) noexcept : value_(value) {}
public:
  constexpr NativeTriangleView() noexcept = default;
  constexpr NativeTriangleView(std::nullptr_t) noexcept {}
  explicit constexpr operator bool() const noexcept { return value_ != nullptr; }
  int NumVerts() const noexcept;
  int NumIndexes() const noexcept;
  const idDrawVert *Vertices() const noexcept;
  const uint16_t *Indices() const noexcept;
  bool IntersectsBounds(const idBounds &bounds) const noexcept;
  idBounds Bounds() const noexcept;
  bool HasJoints() const noexcept;
  bool IsProvenEmptyBinaryRecord() const noexcept;
  // The synchronous kernel returns a hit by value and borrows a non-empty view.
  localTrace_t Trace(const idVec3 &start, const idVec3 &end, float radius) const;
  friend constexpr bool operator==(NativeTriangleView a, NativeTriangleView b) noexcept { return a.value_ == b.value_; }
  friend constexpr bool operator!=(NativeTriangleView a, NativeTriangleView b) noexcept { return !(a == b); }
};

// Identity comparisons do not expose the mutable modelSurface_t representation.
class NativeSurfaceView {
  friend class ::idRenderModelStatic;
  friend class ::idRenderModelMD5;
  friend NativeSurfaceView NativeSurface(const idRenderModel *, int ordinal);
  const modelSurface_t *value_ = nullptr;
  explicit constexpr NativeSurfaceView(const modelSurface_t *value) noexcept : value_(value) {}
public:
  constexpr NativeSurfaceView() noexcept = default;
  constexpr NativeSurfaceView(std::nullptr_t) noexcept {}
  explicit constexpr operator bool() const noexcept { return value_ != nullptr; }
  int Id() const noexcept;
  const idMaterial *Shader() const noexcept;
  NativeTriangleView Geometry() const noexcept;
  friend constexpr bool operator==(NativeSurfaceView a, NativeSurfaceView b) noexcept { return a.value_ == b.value_; }
  friend constexpr bool operator!=(NativeSurfaceView a, NativeSurfaceView b) noexcept { return !(a == b); }
};

static_assert(sizeof(NativeSurfaceView) == sizeof(const modelSurface_t *), "Surface views stay pointer-sized");
static_assert(sizeof(NativeTriangleView) == sizeof(const srfTriangles_t *), "Triangle views stay pointer-sized");
} // namespace renderer_clean
