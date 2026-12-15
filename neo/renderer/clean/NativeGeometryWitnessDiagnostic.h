// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
namespace renderer_clean {
enum class NativeGeometryWitnessSite : size_t { Guard, Current, Count };
enum class NativeGeometryWitnessFamily : size_t { Static, Md5, Other, Count };
// Domain is canonical geometry at a reached proof, not a census of the level.
// Requested bytes are logical memcmp spans; they are not physical traffic.
struct NativeGeometryWitnessProofStats {
  uint64_t models=0,vertices=0,probes=0,hitModels=0,hitVertices=0,
      requestedBytes=0,fallbackModels=0,fallbackVertices=0,directVertices=0;
};
struct NativeGeometryWitnessCertificateStats {
  uint64_t models=0,projectedVertices=0,certifiedModels=0,certifiedVertices=0;
};
enum class NativeStaticWitnessColdOutcome : uint64_t {
  None, Unavailable, UnsupportedContext, InvalidMandatory, AlreadyPrepared,
  NoSelection, Refused, Abandoned, Published
};
struct NativeStaticWitnessColdStats {
  uint64_t calls=0,limitBytes=0,mandatoryBytes=0,residentBytes=0,oldVertexBytes=0,
      selectedModels=0,selectedVertices=0,copiedStaticVertexBytes=0,copiedMd5VertexBytes=0,
      allocationRequests=0,requestedBytes=0,roundedBytes=0,nativeAllocationAttempts=0,
      allocations=0,published=0,refusedRequests=0,abandonedAllocations=0,elapsedNs=0;
  NativeStaticWitnessColdOutcome outcome=NativeStaticWitnessColdOutcome::None;
};
// Deliberately outside NativeCaptureProfile, every root, retained profile and
// charged implementation. No pointers, native ownership or freshness authority.
struct NativeGeometryWitnessDiagnostic {
  std::array<std::array<NativeGeometryWitnessProofStats,3>,2> proofs{};
  std::array<NativeGeometryWitnessCertificateStats,2> certificates{}; // Static, MD5.
  NativeStaticWitnessColdStats cold;
};
static_assert(sizeof(NativeGeometryWitnessDiagnostic)==648,
    "Bounded uncharged diagnostic scalar extent");
inline thread_local NativeGeometryWitnessDiagnostic *activeNativeGeometryWitnessDiagnostic=nullptr;
class NativeGeometryWitnessDiagnosticScope {
  NativeGeometryWitnessDiagnostic *previous_;
public:
  explicit NativeGeometryWitnessDiagnosticScope(NativeGeometryWitnessDiagnostic *p) noexcept
      :previous_(activeNativeGeometryWitnessDiagnostic) {activeNativeGeometryWitnessDiagnostic=p;}
  ~NativeGeometryWitnessDiagnosticScope() {activeNativeGeometryWitnessDiagnostic=previous_;}
  NativeGeometryWitnessDiagnosticScope(const NativeGeometryWitnessDiagnosticScope &)=delete;
  NativeGeometryWitnessDiagnosticScope &operator=(const NativeGeometryWitnessDiagnosticScope &)=delete;
};
inline void RecordNativeGeometryWitnessProof(NativeGeometryWitnessSite site,
    NativeGeometryWitnessFamily family,uint64_t vertices,bool probe,bool hit,
    uint64_t bytes,uint64_t projected) noexcept {
  if(!activeNativeGeometryWitnessDiagnostic)return;
  auto &p=activeNativeGeometryWitnessDiagnostic->proofs[size_t(site)][size_t(family)];
  ++p.models;p.vertices+=vertices;p.requestedBytes+=bytes;
  if(probe) {
    ++p.probes;
    if(hit){++p.hitModels;p.hitVertices+=vertices;}
    else {++p.fallbackModels;p.fallbackVertices+=projected;}
  } else p.directVertices+=projected;
}
} // namespace renderer_clean
