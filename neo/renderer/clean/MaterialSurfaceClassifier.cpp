// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../idlib/precompiled.h"
#pragma hdrstop

#include "MaterialSurfaceClassifier.h"
#include "../RenderCommon.h"
#include "../GLState.h"
#include "../../framework/DeclTable.h"
#include <algorithm>
#include <cmath>

namespace renderer_clean {

float NativeAdditiveStageRgb(uint64_t drawStateBits, float value) noexcept {
  // GL_Color clamps a native ONE,ONE draw's register before the texture multiply.
  // Leave the legacy source-alpha representation's RGB and alpha fold as-is.
  constexpr uint64 blendMask = GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS;
  if ((drawStateBits & blendMask) == (GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE))
    return std::clamp(value, 0.0f, 1.0f);
  return std::max(0.0f, value);
}

namespace {

bool IsAdditiveBlendBits(uint64 drawStateBits) noexcept {
  const uint64 src = drawStateBits & GLS_SRCBLEND_BITS;
  const uint64 dst = drawStateBits & GLS_DSTBLEND_BITS;
  return (src == GLS_SRCBLEND_ONE || src == GLS_SRCBLEND_SRC_ALPHA) && dst == GLS_DSTBLEND_ONE;
}

bool IsRenderMapDynamic(const shaderStage_t &stage) noexcept {
  switch (stage.texture.dynamic) {
    case DI_GUI_RENDER:
    case DI_RENDER_TARGET:
    case DI_MIRROR_RENDER:
    case DI_REMOTE_RENDER:
    case DI_XRAY_RENDER:
      return true;
    default:
      return false;
  }
}

bool IsScreenOrWarpTexgen(const shaderStage_t &stage) noexcept {
  return stage.texture.texgen == TG_SCREEN ||
         stage.texture.texgen == TG_SCREEN2 ||
         stage.texture.texgen == TG_GLASSWARP ||
         IsRenderMapDynamic(stage);
}

bool IsSkyTexgen(const shaderStage_t &stage) noexcept {
  return stage.texture.texgen == TG_SKYBOX_CUBE ||
         stage.texture.texgen == TG_WOBBLESKY_CUBE;
}

bool IsCubeTexgen(const shaderStage_t &stage) noexcept {
  return stage.texture.texgen == TG_DIFFUSE_CUBE ||
         stage.texture.texgen == TG_REFLECT_CUBE ||
         stage.texture.texgen == TG_REFLECT_CUBE2 ||
         IsSkyTexgen(stage);
}

bool IsAnimatedOrViewDependentTexture(const shaderStage_t &stage) noexcept {
  return stage.texture.cinematic != nullptr ||
         stage.texture.dynamic != DI_STATIC ||
         stage.texture.dynamicFrameCount > 0 ||
         IsScreenOrWarpTexgen(stage);
}

bool IsFramebufferImage(const idImage *image) noexcept {
  if (!image || !globalImages) return false;
  return image == globalImages->currentRenderImage ||
         image == globalImages->originalCurrentRenderImage;
}

struct RegisterReader {
  const idMaterial *material = nullptr;
  const float *constant = nullptr;
  int count = 0;
  bool evaluatedAttempted = false;
  bool evaluatedValid = false;
  std::array<float, MAX_EXPRESSION_REGISTERS> evaluated{};

  explicit RegisterReader(const idMaterial *m)
      : material(m),
        constant(m ? m->ConstantRegisters() : nullptr),
        count(m ? m->GetNumRegisters() : 0) {}

  bool ReadLiteralOrConstant(int index, float &out) const noexcept {
    if (!material || index < 0 || index >= count) return false;
    if (constant) {
      out = constant[index];
      return std::isfinite(out);
    }
    float value = 0.0f;
    if (material->ReadLiteralRegister(index, value) && std::isfinite(value)) {
      out = value;
      return true;
    }
    return false;
  }

  bool ReadEvaluatedOrLiteral(int index, float &out) {
    if (ReadLiteralOrConstant(index, out)) return true;
    if (!material || index < 0 || index >= count || count > MAX_EXPRESSION_REGISTERS)
      return false;
    if (!evaluatedAttempted) {
      evaluatedAttempted = true;
      float localParms[MAX_ENTITY_SHADER_PARMS]{};
      float globalParms[MAX_GLOBAL_SHADER_PARMS]{};
      localParms[0] = localParms[1] = localParms[2] = localParms[3] = 1.0f;
      const auto status = material->CleanEvaluateRegisters(
          evaluated.data(), localParms, globalParms, 0.0f, nullptr, 1024);
      evaluatedValid = (status == CleanMaterialEvalStatus::Complete);
    }
    if (!evaluatedValid) return false;
    const float value = evaluated[index];
    if (!std::isfinite(value)) return false;
    out = value;
    return true;
  }

  bool ReadEmissiveColor(const shaderStage_t &stage, std::array<float, 3> &color, bool &isDynamic) {
    color = {1.0f, 1.0f, 1.0f};
    isDynamic = false;
    float condLiteral = 1.0f;
    const bool literalCondition = ReadLiteralOrConstant(stage.conditionRegister, condLiteral);
    if (literalCondition && condLiteral == 0.0f) {
      return false;
    }
    bool allLiteralColor = true;
    for (int c = 0; c < 3; ++c) {
      float v = 1.0f;
      if (ReadLiteralOrConstant(stage.color.registers[c], v)) {
        color[c] = NativeAdditiveStageRgb(stage.drawStateBits, v);
      } else {
        allLiteralColor = false;
      }
    }
    float alphaLiteral = 1.0f;
    const bool usesSrcAlpha = (stage.drawStateBits & GLS_SRCBLEND_BITS) == GLS_SRCBLEND_SRC_ALPHA;
    const bool literalAlpha = !usesSrcAlpha || ReadLiteralOrConstant(stage.color.registers[3], alphaLiteral);
    if (usesSrcAlpha && literalAlpha) {
      const float a = std::clamp(alphaLiteral, 0.0f, 1.0f);
      for (int c = 0; c < 3; ++c) color[c] *= a;
    }

    isDynamic = !literalCondition || !allLiteralColor || !literalAlpha;
    if (!isDynamic) {
      return std::max({color[0], color[1], color[2]}) > 1e-4f;
    }

    // Dynamic stage (parm0..7, time, table[], global0..7, sound, or dynamic condition):
    // probe with unit local+global parms so static fallback emission is reasonable even
    // when global0..7 or table[0] happen to be zero, while live per-frame evaluation
    // supplies the exact entity/view RGB (including turning off to {0,0,0}).
    if (!material || count <= 0 || count > MAX_EXPRESSION_REGISTERS) {
      return false;
    }
    float localParms[MAX_ENTITY_SHADER_PARMS]{};
    float globalParms[MAX_GLOBAL_SHADER_PARMS]{};
    for (int i = 0; i < 4; ++i) localParms[i] = 1.0f;
    for (int i = 0; i < MAX_GLOBAL_SHADER_PARMS; ++i) globalParms[i] = 1.0f;
    std::array<float, MAX_EXPRESSION_REGISTERS> probe{};
    bool evalOk = false;
    std::array<float, 3> bestColor{0.0f, 0.0f, 0.0f};
    for (float t : {0.0f, 0.25f, 0.5f, 0.75f, 1.37f}) {
      if (material->CleanEvaluateRegisters(probe.data(), localParms, globalParms, t, nullptr, 1024) !=
          CleanMaterialEvalStatus::Complete) {
        continue;
      }
      evalOk = true;
      std::array<float, 3> cand{0.0f, 0.0f, 0.0f};
      bool ok = true;
      for (int c = 0; c < 3; ++c) {
        const int reg = stage.color.registers[c];
        if (reg < 0 || reg >= count || !std::isfinite(probe[reg])) { ok = false; break; }
        cand[c] = NativeAdditiveStageRgb(stage.drawStateBits, probe[reg]);
      }
      if (ok && usesSrcAlpha) {
        const int areg = stage.color.registers[3];
        if (areg >= 0 && areg < count && std::isfinite(probe[areg])) {
          const float a = std::clamp(probe[areg], 0.0f, 1.0f);
          for (int c = 0; c < 3; ++c) cand[c] *= a;
        }
      }
      if (ok && std::max({cand[0], cand[1], cand[2]}) > 1e-4f) {
        bestColor = cand;
        break;
      }
    }
    if (!evalOk) {
      return false;
    }
    color = bestColor;
    return true;
  }

  // Returns false only when the condition is statically known to be zero.
  bool StageCanBeActive(const shaderStage_t &stage) const noexcept {
    float value = 1.0f;
    if (ReadLiteralOrConstant(stage.conditionRegister, value)) {
      return value != 0.0f;
    }
    return true;
  }

  // Returns false when the condition evaluates to zero at default entity parms
  // (e.g., dormant `if (parm7)` monster/character burn-away dissolve stages).
  bool StageActiveAtDefaultParms(const shaderStage_t &stage) {
    if (stage.conditionRegister == EXP_REG_PARM7) {
      return false;
    }
    float value = 1.0f;
    if (ReadEvaluatedOrLiteral(stage.conditionRegister, value)) {
      return value != 0.0f;
    }
    return true;
  }

  bool ReadStaticMatrix(const shaderStage_t &stage, std::array<float, 6> &matrix) const noexcept {
    matrix = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    if (!stage.texture.hasMatrix) return true;
    for (int r = 0; r < 2; ++r) {
      for (int c = 0; c < 3; ++c) {
        float v = 0.0f;
        if (!ReadLiteralOrConstant(stage.texture.matrix[r][c], v)) {
          matrix = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
          return false;
        }
        matrix[r * 3 + c] = v;
      }
    }
    return true;
  }

  static bool IsPositiveAxisScale(const std::array<float, 6> &m) noexcept {
    return m[0] > 0.0f && m[4] > 0.0f &&
           m[1] == 0.0f && m[2] == 0.0f && m[3] == 0.0f && m[5] == 0.0f;
  }
};

bool UsableStaticStageImage(const shaderStage_t &stage) noexcept {
  return stage.texture.image != nullptr &&
         !stage.texture.image->IsDefaulted() &&
         !IsFramebufferImage(stage.texture.image) &&
         !IsAnimatedOrViewDependentTexture(stage);
}

int FindStageIndexForImage(const idMaterial &material, const idImage *image,
                           stageLighting_t preferredLighting) noexcept {
  if (!image) return -1;
  const int numStages = material.GetNumStages();
  for (int i = 0; i < numStages; ++i) {
    const shaderStage_t *stage = material.GetStage(i);
    if (stage && stage->texture.image == image && stage->lighting == preferredLighting)
      return i;
  }
  for (int i = 0; i < numStages; ++i) {
    const shaderStage_t *stage = material.GetStage(i);
    if (stage && stage->texture.image == image)
      return i;
  }
  return -1;
}

void FindAdditiveArtwork(const idMaterial &material, const RegisterReader &regs,
                         ClassifiedSurfaceMaterial &out) {
  if (material.TestMaterialFlag(MF_AUTHORED_DIFFUSE | MF_UNLIT)) return;

  // Several conditional colours can drive the same artwork without changing
  // its pigment. Different images or destination blends give no unique base.
  const idImage *artwork = nullptr;
  unsigned stages = 0;
  bool allConstant = true;
  bool powered = false;
  for (int i = 0; i < material.GetNumStages(); ++i) {
    const shaderStage_t &stage = *material.GetStage(i);
    if (stage.lighting != SL_AMBIENT || !regs.StageCanBeActive(stage)) continue;
    if ((stage.drawStateBits & (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS | GLS_COLORMASK)) !=
          (GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE) ||
        !UsableStaticStageImage(stage) || stage.texture.texgen != TG_EXPLICIT ||
        stage.texture.hasMatrix || stage.vertexColor != SVC_IGNORE ||
        stage.privatePolygonOffset || stage.newStage || stage.stencilStage || stage.hasAlphaTest)
      return;
    const idImage *image = stage.texture.image;
    const auto filter = image->GetDeclaredFilter();
    if (image->GetDeclaredRepeat() != TR_REPEAT ||
        (filter != TF_DEFAULT && filter != TF_LINEAR) || (artwork && artwork != image))
      return;
    artwork = image;
    ++stages;
    float condition = 0.0f;
    allConstant &= regs.ReadLiteralOrConstant(stage.conditionRegister, condition);
    for (int channel = 0; channel < 3; ++channel) {
      float value = 0.0f;
      allConstant &= regs.ReadLiteralOrConstant(stage.color.registers[channel], value);
      powered |= condition != 0.0f && value > 0.0f;
    }
  }
  out.additiveArtwork = artwork;
  out.additiveArtworkStages = stages;
  if (allConstant && powered) out.artworkPower = gpu::ArtworkConstantPower;
}

} // namespace

bool CertifyMaterialMapInputs(const idMaterial &material, ClassifiedSurfaceMaterial &surface) {
  surface = MaterialSurfaceClassifier::ClassifyUncached(&material);
  if (!surface.IsDrawableSolid() || surface.pureAdditiveEmitter || !surface.diffuse ||
      surface.hasPrimaryUv || surface.specularUsesSecondaryUv || material.GetState() == DS_DEFAULTED)
    return false;

  // Only bake fixed interaction inputs. Independently evaluated ambient
  // emission and coverage do not supply either exported channel.
  const RegisterReader regs(&material);
  for (int i = 0; i < material.GetNumStages(); ++i) {
    const auto &stage = *material.GetStage(i);
    if (stage.lighting != SL_DIFFUSE && stage.lighting != SL_SPECULAR) continue;
    float condition = 0.0f;
    if (!regs.ReadLiteralOrConstant(stage.conditionRegister, condition)) return false;
    if (condition == 0.0f) continue;
    const int selected = stage.lighting == SL_DIFFUSE ? surface.diffuseStage : surface.specularStage;
    if (i != selected || stage.texture.hasMatrix || stage.texture.texgen != TG_EXPLICIT ||
        stage.vertexColor != SVC_IGNORE || !UsableStaticStageImage(stage) ||
        stage.texture.image->GetDeclaredRepeat() != TR_REPEAT)
      return false;
    for (int reg : stage.color.registers) {
      float value = 0.0f;
      if (!regs.ReadLiteralOrConstant(reg, value) || value != 1.0f) return false;
    }
  }
  return surface.diffuseStage >= 0 && (surface.specularStage >= 0 ||
      !surface.specular || (globalImages && surface.specular == globalImages->blackImage));
}

// Fixed scales are baked into the vertex and emitter UV streams. Store the
// colour chart's translation plus relative bump and gloss offsets in one row.
// A no-diffuse interaction uses its additive stage as the colour chart.
bool EvaluateFlow(const idMaterial &m, const float *globals, float time, gpu::RigidConditionalEmission &row) {
  float regs[MAX_EXPRESSION_REGISTERS], local[MAX_ENTITY_SHADER_PARMS]{};
  if (m.CleanEvaluateRegisters(regs, local, globals, time, nullptr, 1024) != CleanMaterialEvalStatus::Complete)
    return false;
  float offset[2]{};
  bool hasColor=false;
  for (int i=0; i<m.GetNumStages(); ++i) {
    const auto &st = *m.GetStage(i);
    for (int r=0; r<2; ++r) {
      const float t = regs[st.texture.matrix[r][2]];
      if (!std::isfinite(t)) return false;
      if (st.lighting == SL_BUMP) row.extraColors[0][r] = t;
      else if (st.lighting == SL_SPECULAR) row.extraColors[0][2+r] = t;
      else {
        if (hasColor && offset[r]!=t) return false;
        offset[r] = t;
      }
    }
    hasColor |= st.lighting==SL_DIFFUSE || st.lighting==SL_AMBIENT;
  }
  for (int i=0; i<4; ++i) {
    const float delta = row.extraColors[0][i] - offset[i%2];
    row.extraColors[0][i] = delta - std::round(delta);
  }
  const bool wave = m.Deform()==DFRM_TURB;
  const float range = wave ? regs[m.GetDeformRegister(0)] : 0.f;
  const float phase = wave ? 2.f * regs[m.GetDeformRegister(1)] : 0.f;
  if (!std::isfinite(phase)) return false;
  // sin(a+b) = sin(a)cos(b) + cos(a)sin(b). The T lookup is half a cycle later.
  float s, c;
  gpu::FlowBasis(phase - std::floor(phase), s, c);
  row.color[0] = offset[0] - std::floor(offset[0]);
  row.color[1] = offset[1] - std::floor(offset[1]);
  row.color[2] = range * c;
  row.color[3] = range * s;
  return true;
}

bool FindOpaqueFlow(const idMaterial &m, ClassifiedSurfaceMaterial &out) {
  const bool wave = m.Deform()==DFRM_TURB;
  if (wave ? (out.surfaceClass!=SurfaceClass::DeferredEffect || !m.GetDeformDecl() || m.GetNumStages()!=4)
           : (out.surfaceClass!=SurfaceClass::Opaque || m.Deform()!=DFRM_NONE ||
              m.GetNumStages()!=3 || !m.CleanReadsTime())) return false;
  if (m.GetState()!=DS_PARSED || m.TestMaterialFlag(MF_DEFAULTED) ||
      m.Coverage()!=MC_OPAQUE || !m.CleanMutationComplete() || !m.IsDrawn() ||
      m.HasGui() || m.GetEntityGui() || m.HasSubview() || m.Spectrum() ||
      m.GetSort()<=SS_GUI || m.GetSort()>=SS_POST_PROCESS || m.TestMaterialFlag(MF_POLYGONOFFSET) ||
      m.GetNumRegisters()>MAX_EXPRESSION_REGISTERS || m.CleanReadsLocalParms() ||
      !m.CleanHasArithmeticOrTableExpressions() || !m.CleanTablesReady(1024)) return false;
  RegisterReader regs(&m);
  ClassifiedSurfaceMaterial cls;
  cls.editorMaterialKey = out.editorMaterialKey;
  cls.cullType = out.cullType;
  cls.twoSided = out.twoSided;
  cls.castsShadow = out.castsShadow;
  cls.noSelfShadow = out.noSelfShadow;
  float v;
  if (wave && (!regs.ReadLiteralOrConstant(m.GetDeformRegister(0),v) || v<=0 || v>1 ||
      !regs.ReadLiteralOrConstant(m.GetDeformRegister(2),cls.flowDomain) || cls.flowDomain==0))
    return false;
  for (int i=0;i<m.GetNumStages();++i) {
    const auto &st=*m.GetStage(i);
    if (st.hasAlphaTest || st.newStage || st.stencilStage || st.privatePolygonOffset ||
        st.vertexColor!=SVC_IGNORE || st.texture.texgen!=TG_EXPLICIT || !st.texture.hasMatrix ||
        !UsableStaticStageImage(st) || st.texture.image->GetDeclaredRepeat()!=TR_REPEAT ||
        !regs.ReadLiteralOrConstant(st.conditionRegister,v) || !v) return false;
    for (int r=0;r<2;++r) {
      if (!regs.ReadLiteralOrConstant(st.texture.matrix[r][1-r],v) || v!=0.f ||
          !regs.ReadLiteralOrConstant(st.texture.matrix[r][r],v) || v==0.f ||
          (wave && v!=1.f) || (i && v!=cls.primaryUvMatrix[4*r])) return false;
      cls.primaryUvMatrix[4*r]=v;
      cls.hasPrimaryUv |= v!=1.f;
      const int reg=st.texture.matrix[r][2];
      if (reg<0 || reg>=m.GetNumRegisters() || (reg>=EXP_REG_PARM0 && reg<EXP_REG_GLOBAL0)) return false;
    }
    if (st.lighting==SL_AMBIENT) {
      if (cls.emissive || !IsAdditiveBlendBits(st.drawStateBits) ||
          (st.drawStateBits & GLS_SRCBLEND_BITS)!=GLS_SRCBLEND_ONE ||
          !regs.ReadEmissiveColor(st,cls.emissiveColor,cls.emissiveDynamic)) return false;
      cls.emissiveStage=i; cls.emissive=st.texture.image;
    } else {
      for (int j=0;j<3;++j) {
        if (!regs.ReadLiteralOrConstant(st.color.registers[j],v)) return false;
        if (st.lighting==SL_DIFFUSE) cls.diffuseTint[j]=std::clamp(v,0.f,1.f);
        else if (v!=1.f) return false;
      }
      switch(st.lighting) {
        case SL_BUMP: cls.normalStage=i; cls.normal=st.texture.image; break;
        case SL_SPECULAR: cls.specularStage=i; cls.specular=st.texture.image; break;
        case SL_DIFFUSE: cls.diffuseStage=i; cls.diffuse=st.texture.image; break;
        default: return false;
      }
    }
  }
  if (!cls.normal || !cls.specular || (!cls.diffuse && !cls.emissive)) return false;
  if (!cls.diffuse) cls.diffuseTint = {0,0,0,1};
  if (wave) {
    if (!cls.diffuse || !cls.emissive) return false;
    // The shared turbulent chart requires matching diffuse and emission UVs.
    // Certify the periodic wave including interpolation and wrap.
    const auto *table=static_cast<const idDeclTable *>(m.GetDeformDecl());
    for (int i=0;i<=512;++i) {
      const float f=i/512.f;
      if (!table->CleanTableLookup(f,1024,v) || !std::isfinite(v) ||
          std::abs(v-std::sin(6.28318530718f*f))>0.00009f) return false;
    }
  }
  float globals[MAX_GLOBAL_SHADER_PARMS]{};
  gpu::RigidConditionalEmission row;
  if (!EvaluateFlow(m,globals,0,row) || !EvaluateFlow(m,globals,1,row)) return false;
  cls.emissiveEnabled=cls.emissiveLightCandidate=cls.emissive!=nullptr;
  cls.hasNormalUv=wave;
  cls.surfaceClass=SurfaceClass::Opaque;
  out=cls;
  return true;
}

bool HasSurfaceParticleDeform(const idMaterial &material) {
  return material.Deform()==DFRM_PARTICLE || material.Deform()==DFRM_PARTICLE2;
}

bool HasTransientInteraction(const idMaterial &material) {
  return material.IsDrawn() && material.ReceivesLighting() && material.Coverage() == MC_TRANSLUCENT &&
      !material.SurfaceCastsShadow() && !material.Spectrum() && material.Deform() == DFRM_NONE &&
      !material.HasGui() && !material.GetEntityGui() && !material.HasSubview() &&
      !material.TestMaterialFlag(MF_DEFAULTED | MF_POLYGONOFFSET) &&
      material.GetSort() > SS_GUI && material.GetSort() < SS_POST_PROCESS;
}

// Called only for deferred surfaces after optical panes and solid emitters
// have first refusal. A scrolling additive mesh or a lit shell with its own
// specular response cannot be a single diffuse receiver-bound mark.
bool IsRigidTransientMesh(const idMaterial &material) {
  const bool medium = material.GetSort() == SS_MEDIUM;
  if (material.GetSort() < SS_MEDIUM || material.GetSort() >= SS_POST_PROCESS ||
      material.Deform() != DFRM_NONE || material.Coverage() != MC_TRANSLUCENT ||
      (medium ? material.GetCullType() != CT_FRONT_SIDED : material.GetCullType() != CT_TWO_SIDED) ||
      material.SurfaceCastsShadow() ||
      material.Spectrum() || material.HasGui() || material.GetEntityGui() || material.HasSubview() ||
      material.TestMaterialFlag(MF_DEFAULTED | MF_POLYGONOFFSET) || !material.IsDrawn() ||
      material.GetState() != DS_PARSED || !material.CleanMutationComplete() ||
      !material.GetNumStages()) return false;
  bool matrix = false, additive = false, bump = false, diffuse = false, specular = false;
  for (int i = 0; i < material.GetNumStages(); ++i) {
    const auto &stage = *material.GetStage(i);
    if (stage.texture.texgen != TG_EXPLICIT || !UsableStaticStageImage(stage) ||
        stage.newStage || stage.stencilStage || stage.privatePolygonOffset ||
        stage.texture.videoMap || stage.hasAlphaTest) return false;
    matrix |= stage.texture.hasMatrix;
    switch (stage.lighting) {
    case SL_AMBIENT:
      if (!IsAdditiveBlendBits(stage.drawStateBits)) return false;
      additive = true;
      break;
    case SL_BUMP: bump = true; break;
    case SL_DIFFUSE: diffuse = true; break;
    case SL_SPECULAR: specular = true; break;
    default: return false;
    }
  }
  if (!bump && !diffuse && !specular) return additive && (!medium || matrix);
  return medium && bump && diffuse && specular && (matrix || additive) &&
      !material.ShouldCreateBackSides() && HasTransientInteraction(material);
}

bool HasTransientCardDeform(const idMaterial &material) {
  return HasSurfaceParticleDeform(material) || material.Deform()==DFRM_SPRITE ||
      material.Deform()==DFRM_TUBE || material.Deform()==DFRM_FLARE;
}

ClassifiedSurfaceMaterial MaterialSurfaceClassifier::ClassifyUncached(const idMaterial *material) {
  ClassifiedSurfaceMaterial out;
  if (!material || material->GetState() != DS_PARSED || material->TestMaterialFlag(MF_DEFAULTED)) {
    out.surfaceClass = SurfaceClass::NonDrawn;
    return out;
  }

  const int editorIndex = material->Index();
  if (DeclManagerOwnsMaterialAtIndex(material, editorIndex))
    out.editorMaterialKey = gpu::MaterialEditorKey(editorIndex);
  out.cullType = static_cast<uint8_t>(material->GetCullType());
  out.twoSided = material->ShouldCreateBackSides() || material->GetCullType() == CT_TWO_SIDED;
  out.castsShadow = material->SurfaceCastsShadow() && !material->TestMaterialFlag(MF_NOSHADOWS);
  out.noSelfShadow = material->TestMaterialFlag(MF_NOSELFSHADOW);

  const int numStages = material->GetNumStages();
  RegisterReader regs(material);

  // 1. Sky surfaces (structural skybox/wobblesky texgen or portalSky flag).
  for (int i = 0; i < numStages; ++i) {
    const shaderStage_t *stage = material->GetStage(i);
    if (!stage || !IsSkyTexgen(*stage) || !stage->texture.image) continue;
    out.surfaceClass = SurfaceClass::Sky;
    out.sky = stage->texture.image;
    out.skyStage = i;
    for (int c = 0; c < 4; ++c) {
      float v = 1.0f;
      if (regs.ReadLiteralOrConstant(stage->color.registers[c], v)) {
        out.skyColor[c] = (c < 3) ? std::max(0.0f, v) : std::clamp(v, 0.0f, 1.0f);
      }
    }
    return out;
  }
  if (material->IsPortalSky()) {
    out.surfaceClass = SurfaceClass::Sky;
    return out;
  }

  // 2. Non-drawn materials (nodraw, clip, caulk, trigger, shadow-only).
  if (!material->IsDrawn()) {
    out.surfaceClass = SurfaceClass::NonDrawn;
    return out;
  }

  // 3. Structural DeferredEffect: GUI, entityGui markers, subviews, deforms, post-process/GUI sort.
  const float sort = material->GetSort();
  if (material->HasGui() || material->GetEntityGui() != 0 || material->HasSubview() ||
      (material->Deform() != DFRM_NONE && !HasSurfaceParticleDeform(*material)) ||
      sort <= SS_GUI || sort >= SS_POST_PROCESS) {
    out.surfaceClass = SurfaceClass::DeferredEffect;
    return out;
  }

  // Scan stages for structural screen/render-map effects, alpha-test, and images.
  bool anyScreenTexgen = false;
  bool hasAlphaTest = false;
  bool anyDormantAlphaTest = false;
  float alphaCutoff = 0.0f;

  for (int i = 0; i < numStages; ++i) {
    const shaderStage_t *stage = material->GetStage(i);
    if (!stage) continue;
    const bool stageActive = regs.StageActiveAtDefaultParms(*stage);
    if (stageActive && IsScreenOrWarpTexgen(*stage)) anyScreenTexgen = true;
    if (stageActive && stage->lighting == SL_BUMP && stage->texture.hasMatrix && out.normalMatrixStage < 0) {
      out.normalMatrixStage = i;
    }
    if (stage->hasAlphaTest && !stage->ignoreAlphaTest) {
      if (!stageActive) {
        anyDormantAlphaTest = true;
      } else if (!hasAlphaTest) {
        hasAlphaTest = true;
        out.alphaTestStage = i;
        float cutoff = 0.5f;
        if (regs.ReadEvaluatedOrLiteral(stage->alphaTestRegister, cutoff)) {
          alphaCutoff = std::clamp(cutoff, 0.0f, 1.0f);
        } else {
          alphaCutoff = 0.5f;
        }
      }
    }
  }

  if (anyScreenTexgen) {
    out.surfaceClass = SurfaceClass::DeferredEffect;
    return out;
  }

  const materialCoverage_t coverage = material->Coverage();
  if (coverage == MC_PERFORATED && !hasAlphaTest && !anyDormantAlphaTest) {
    hasAlphaTest = true;
    alphaCutoff = 0.5f;
  }

  // Purely translucent surfaces (no alpha test) belong to DeferredEffect, EXCEPT
  // single-sided static pure-additive emissive meshes (e.g. pickup LED/glow indicators
  // such as armor_shard_fx, medlight, dispenser_light, commando eyes) which have no
  // twoSided/deform/decal/vertexColor/matrix flags and no non-additive stages.
  const bool isDecal = (sort >= SS_DECAL && sort < SS_FAR) || material->TestMaterialFlag(MF_POLYGONOFFSET);
  if (!isDecal) FindAdditiveArtwork(*material, regs, out);
  if (coverage == MC_TRANSLUCENT && !hasAlphaTest) {
    bool pureStaticEmissive = (!out.twoSided && !isDecal && numStages >= 1);
    int pureStageIdx = -1;
    const idImage *pureImage = nullptr;
    std::array<float, 3> pureColor{0.0f, 0.0f, 0.0f};
    bool pureDynamic = false;
    if (pureStaticEmissive) {
      for (int i = 0; i < numStages; ++i) {
        const shaderStage_t *stage = material->GetStage(i);
        if (!stage) continue;
        if (!regs.StageActiveAtDefaultParms(*stage)) continue;
        if (stage->lighting != SL_AMBIENT || !IsAdditiveBlendBits(stage->drawStateBits) ||
            IsCubeTexgen(*stage) || IsAnimatedOrViewDependentTexture(*stage) ||
            stage->texture.texgen != TG_EXPLICIT || !stage->texture.image ||
            stage->texture.image->IsDefaulted() || IsFramebufferImage(stage->texture.image) ||
            stage->texture.hasMatrix || stage->vertexColor != SVC_IGNORE ||
            stage->newStage || stage->stencilStage || stage->hasAlphaTest) {
          pureStaticEmissive = false;
          break;
        }
        std::array<float, 3> color{1.0f, 1.0f, 1.0f};
        bool stageDynamic = false;
        if (!regs.ReadEmissiveColor(*stage, color, stageDynamic)) {
          pureStaticEmissive = false;
          break;
        }
        if (pureStageIdx < 0) {
          pureStageIdx = i;
          pureImage = stage->texture.image;
          pureColor = color;
          pureDynamic = stageDynamic;
        }
      }
    }
    if (pureStaticEmissive && pureImage) {
      out.surfaceClass = SurfaceClass::Opaque;
      out.castsShadow = false;
      out.diffuseTint = {0.0f, 0.0f, 0.0f, 1.0f};
      out.emissive = pureImage;
      out.emissiveStage = pureStageIdx;
      out.emissiveColor = pureColor;
      out.emissiveEnabled = true;
      out.pureAdditiveEmitter = true;
      out.emissiveDynamic = pureDynamic;
      out.emissiveLightCandidate = true;
      return out;
    }
    out.surfaceClass = SurfaceClass::DeferredEffect;
    return out;
  }

  // 4. Structural image extraction (zero filename/material-name substring heuristics).
  // Diffuse image
  if (const idImage *fast = material->GetFastPathDiffuseImage()) {
    if (!fast->IsDefaulted() && !IsFramebufferImage(fast)) {
      out.diffuse = fast;
    }
  }
  if (!out.diffuse) {
    for (int i = 0; i < numStages; ++i) {
      const shaderStage_t *stage = material->GetStage(i);
      if (!stage || !regs.StageCanBeActive(*stage) || stage->lighting != SL_DIFFUSE ||
          !UsableStaticStageImage(*stage)) continue;
      const idImage *img = stage->texture.image;
      if (img->GetUsage() == TD_DIFFUSE || img->GetOpts().colorFormat == CFM_YCOCG_DXT5) {
        out.diffuse = img;
        out.diffuseStage = i;
        break;
      }
    }
  }
  if (!out.diffuse) {
    for (int i = 0; i < numStages; ++i) {
      const shaderStage_t *stage = material->GetStage(i);
      if (!stage || !regs.StageCanBeActive(*stage) || stage->lighting != SL_DIFFUSE ||
          !UsableStaticStageImage(*stage)) continue;
      out.diffuse = stage->texture.image;
      out.diffuseStage = i;
      break;
    }
  }
  if (!out.diffuse) {
    // Unblended opaque ambient stage (e.g., constant/unlit solid surface).
    for (int i = 0; i < numStages; ++i) {
      const shaderStage_t *stage = material->GetStage(i);
      if (!stage || !regs.StageCanBeActive(*stage) || stage->lighting != SL_AMBIENT ||
          !UsableStaticStageImage(*stage) || IsCubeTexgen(*stage)) continue;
      const uint64 dstBlend = stage->drawStateBits & GLS_DSTBLEND_BITS;
      const uint64 srcBlend = stage->drawStateBits & GLS_SRCBLEND_BITS;
      if (dstBlend == GLS_DSTBLEND_ZERO && srcBlend == GLS_SRCBLEND_ONE &&
          !(stage->drawStateBits & GLS_COLORMASK)) {
        out.diffuse = stage->texture.image;
        out.diffuseStage = i;
        break;
      }
    }
  }
  if (out.diffuse && out.diffuseStage < 0) {
    out.diffuseStage = FindStageIndexForImage(*material, out.diffuse, SL_DIFFUSE);
  }

  // Normal (bump) image
  if (const idImage *fast = material->GetFastPathBumpImage()) {
    if (!fast->IsDefaulted() && !IsFramebufferImage(fast)) {
      out.normal = fast;
    }
  }
  if (!out.normal) {
    for (int i = 0; i < numStages; ++i) {
      const shaderStage_t *stage = material->GetStage(i);
      if (!stage || !regs.StageCanBeActive(*stage) || stage->lighting != SL_BUMP ||
          !UsableStaticStageImage(*stage)) continue;
      const idImage *img = stage->texture.image;
      if (img->GetUsage() == TD_BUMP || img->GetOpts().colorFormat == CFM_NORMAL_DXT5) {
        out.normal = img;
        out.normalStage = i;
        break;
      }
    }
  }
  if (!out.normal) {
    for (int i = 0; i < numStages; ++i) {
      const shaderStage_t *stage = material->GetStage(i);
      if (!stage || !regs.StageCanBeActive(*stage) || stage->lighting != SL_BUMP ||
          !UsableStaticStageImage(*stage)) continue;
      out.normal = stage->texture.image;
      out.normalStage = i;
      break;
    }
  }
  if (out.normal && out.normalStage < 0) {
    out.normalStage = FindStageIndexForImage(*material, out.normal, SL_BUMP);
  }
  // Elide the intrinsic flat normal map by pointer identity (no string check).
  if (out.normal && globalImages && out.normal == globalImages->flatNormalMap) {
    out.normal = nullptr;
  }

  // Specular image
  if (const idImage *fast = material->GetFastPathSpecularImage()) {
    if (!fast->IsDefaulted() && !IsFramebufferImage(fast)) {
      out.specular = fast;
    }
  }
  if (!out.specular) {
    for (int i = 0; i < numStages; ++i) {
      const shaderStage_t *stage = material->GetStage(i);
      if (!stage || !regs.StageCanBeActive(*stage) || stage->lighting != SL_SPECULAR ||
          !UsableStaticStageImage(*stage)) continue;
      const idImage *img = stage->texture.image;
      if (img->GetUsage() == TD_SPECULAR) {
        out.specular = img;
        out.specularStage = i;
        break;
      }
    }
  }
  if (!out.specular) {
    for (int i = 0; i < numStages; ++i) {
      const shaderStage_t *stage = material->GetStage(i);
      if (!stage || !regs.StageCanBeActive(*stage) || stage->lighting != SL_SPECULAR ||
          !UsableStaticStageImage(*stage)) continue;
      out.specular = stage->texture.image;
      out.specularStage = i;
      break;
    }
  }
  if (out.specular && out.specularStage < 0) {
    out.specularStage = FindStageIndexForImage(*material, out.specular, SL_SPECULAR);
  }
  out.implicitSpecular = (out.specular != nullptr && out.specularStage < 0);

  // Coverage / alpha-test image
  if (hasAlphaTest) {
    for (int i = 0; i < numStages; ++i) {
      const shaderStage_t *stage = material->GetStage(i);
      if (!stage || !regs.StageActiveAtDefaultParms(*stage) ||
          !stage->hasAlphaTest || stage->ignoreAlphaTest ||
          !UsableStaticStageImage(*stage)) continue;
      if (stage->texture.image->GetOpts().colorFormat != CFM_YCOCG_DXT5) {
        out.coverage = stage->texture.image;
        out.coverageStage = i;
        break;
      }
    }
    if (!out.coverage) {
      for (int i = 0; i < numStages; ++i) {
        const shaderStage_t *stage = material->GetStage(i);
        if (!stage || !regs.StageActiveAtDefaultParms(*stage) || stage->ignoreAlphaTest ||
            !UsableStaticStageImage(*stage)) continue;
        const idImage *img = stage->texture.image;
        if (stage->lighting == SL_COVERAGE &&
            (img->GetUsage() == TD_COVERAGE || img->GetOpts().colorFormat == CFM_GREEN_ALPHA)) {
          out.coverage = img;
          out.coverageStage = i;
          break;
        }
      }
    }
    if (!out.coverage) {
      for (int i = 0; i < numStages; ++i) {
        const shaderStage_t *stage = material->GetStage(i);
        if (!stage || !regs.StageActiveAtDefaultParms(*stage) || stage->ignoreAlphaTest ||
            !UsableStaticStageImage(*stage)) continue;
        if (stage->lighting == SL_COVERAGE) {
          out.coverage = stage->texture.image;
          out.coverageStage = i;
          break;
        }
      }
    }
    if (out.coverage && out.coverageStage >= 0) {
      const shaderStage_t &alphaStage = *material->GetStage(out.coverageStage);
      out.standaloneAlphaMask =
          (out.alphaTestStage == out.coverageStage &&
           alphaStage.lighting == SL_AMBIENT &&
           (alphaStage.drawStateBits == (GLS_COLORMASK | GLS_DEPTHFUNC_EQUAL | GLS_DEPTHMASK)) &&
           alphaStage.texture.image &&
           alphaStage.texture.image->GetUsage() == TD_DEFAULT);
    }
  }

  // Emissive additive SL_AMBIENT stage (structural: additive blend + static explicit texture).
  {
    int firstEmissiveStage = -1;
    const idImage *firstEmissiveImage = nullptr;
    std::array<float, 3> firstEmissiveColor{0.0f, 0.0f, 0.0f};
    bool firstEmissiveDynamic = false;
    for (int i = 0; i < numStages; ++i) {
      const shaderStage_t *stage = material->GetStage(i);
      if (!stage || stage->lighting != SL_AMBIENT) continue;
      if (!regs.StageActiveAtDefaultParms(*stage)) continue;
      if (!IsAdditiveBlendBits(stage->drawStateBits)) continue;
      if (IsCubeTexgen(*stage) || IsAnimatedOrViewDependentTexture(*stage)) continue;
      if (stage->texture.texgen != TG_EXPLICIT || !stage->texture.image ||
          stage->texture.image->IsDefaulted() || IsFramebufferImage(stage->texture.image)) continue;
      if (stage->texture.hasMatrix || stage->vertexColor != SVC_IGNORE ||
          stage->newStage || stage->stencilStage || stage->hasAlphaTest) {
        continue;
      }
      std::array<float, 3> color{1.0f, 1.0f, 1.0f};
      bool stageDynamic = false;
      if (!regs.ReadEmissiveColor(*stage, color, stageDynamic)) {
        continue;
      }
      firstEmissiveStage = i;
      firstEmissiveImage = stage->texture.image;
      firstEmissiveColor = color;
      firstEmissiveDynamic = stageDynamic;
      break;
    }
    if (firstEmissiveImage) {
      out.emissive = firstEmissiveImage;
      out.emissiveStage = firstEmissiveStage;
      out.emissiveColor = firstEmissiveColor;
      out.emissiveEnabled = true;
      out.pureAdditiveEmitter = false;
      out.emissiveDynamic = firstEmissiveDynamic;
      out.emissiveLightCandidate = !isDecal;
    }
  }

  // Diffuse scalar tint fallback (evaluated/literal, neutral {1,1,1,1} fallback).
  if (out.diffuseStage >= 0 && out.diffuseStage < numStages) {
    const shaderStage_t &diffStage = *material->GetStage(out.diffuseStage);
    for (int c = 0; c < 4; ++c) {
      float v = 1.0f;
      if (regs.ReadEvaluatedOrLiteral(diffStage.color.registers[c], v)) {
        out.diffuseTint[c] = std::clamp(v, 0.0f, 1.0f);
      } else {
        out.diffuseTint[c] = 1.0f;
      }
    }
    if (out.diffuseTint[3] <= 0.0f) {
      out.diffuseTint[3] = 1.0f;
    }
  }

  // Static UV matrices (identity fallback for dynamic/non-literal matrices).
  const std::array<float, 6> identityUv{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
  if (out.diffuseStage >= 0 && out.diffuseStage < numStages) {
    const shaderStage_t &diffStage = *material->GetStage(out.diffuseStage);
    if (diffStage.texture.hasMatrix && regs.ReadStaticMatrix(diffStage, out.primaryUvMatrix)) {
      out.hasPrimaryUv = (out.primaryUvMatrix != identityUv);
      if (!out.hasPrimaryUv) out.primaryUvMatrix = identityUv;
    }
  }
  if (out.normalMatrixStage >= 0 && out.normalMatrixStage < numStages) {
    const shaderStage_t &bumpStage = *material->GetStage(out.normalMatrixStage);
    if (bumpStage.texture.hasMatrix && regs.ReadStaticMatrix(bumpStage, out.normalUvMatrix)) {
      out.hasNormalUv = (out.normalUvMatrix != identityUv);
      if (!out.hasNormalUv) out.normalUvMatrix = identityUv;
    }
  }

  // Paired cutout secondary specular UV check (diffuse == coverage == bump != specular).
  if (hasAlphaTest && out.diffuseStage >= 0 && out.coverageStage >= 0 &&
      out.normalStage >= 0 && out.specularStage >= 0) {
    std::array<float, 6> dMat, cMat, bMat, sMat;
    const bool ok =
        regs.ReadStaticMatrix(*material->GetStage(out.diffuseStage), dMat) &&
        regs.ReadStaticMatrix(*material->GetStage(out.coverageStage), cMat) &&
        regs.ReadStaticMatrix(*material->GetStage(out.normalStage), bMat) &&
        regs.ReadStaticMatrix(*material->GetStage(out.specularStage), sMat) &&
        RegisterReader::IsPositiveAxisScale(dMat) &&
        RegisterReader::IsPositiveAxisScale(cMat) &&
        RegisterReader::IsPositiveAxisScale(bMat) &&
        RegisterReader::IsPositiveAxisScale(sMat) &&
        cMat == dMat && bMat == dMat && sMat != dMat;
    if (ok) {
      out.primaryUvMatrix = dMat;
      out.hasPrimaryUv = true;
      out.normalUvMatrix = sMat;
      out.hasNormalUv = true;
      out.specularUsesSecondaryUv = true;
    }
  }

  // 5. Final surface class assignment.
  if (hasAlphaTest) {
    if (out.coverage && out.diffuse) {
      out.surfaceClass = SurfaceClass::Cutout;
      out.alphaCutoff = alphaCutoff;
      // Perforated interaction surfaces, including nonsolid grilles. Never
      // promote translucent cards, particle deforms, decals or inferred masks.
      out.structuralCutout = coverage == MC_PERFORATED && sort == SS_OPAQUE &&
          !isDecal && material->Deform() == DFRM_NONE && out.alphaTestStage >= 0 &&
          out.alphaTestStage == out.coverageStage && out.diffuseStage >= 0;
      out.frontCutout = (!material->ShouldCreateBackSides() &&
                         material->GetCullType() == CT_FRONT_SIDED);
      return out;
    }
    // Perforated surface without usable coverage/diffuse cannot safely be an opaque blocker.
    out.surfaceClass = SurfaceClass::DeferredEffect;
    return out;
  }

  if (coverage == MC_OPAQUE || (coverage == MC_PERFORATED && anyDormantAlphaTest)) {
    out.surfaceClass = SurfaceClass::Opaque;
    return out;
  }

  out.surfaceClass = SurfaceClass::DeferredEffect;
  return out;
}

const ClassifiedSurfaceMaterial &MaterialSurfaceClassifier::Classify(const idMaterial *material) {
  static const ClassifiedSurfaceMaterial empty{};
  if (!material) return empty;
  const CacheKey key{
      material,
      material->CleanLifetimeIdentity(),
      material->CleanMutationVersion(),
  };
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    return it->second;
  }
  auto [inserted, _] = cache_.emplace(key, ClassifyUncached(material));
  return inserted->second;
}

void MaterialSurfaceClassifier::Clear() {
  cache_.clear();
}

MaterialSurfaceClassifier &GlobalMaterialSurfaceClassifier() {
  static MaterialSurfaceClassifier instance;
  return instance;
}

OrdinaryGlassStages FindOrdinaryGlassStages(const idMaterial &material) {
  const bool tagged = material.GetSurfaceType() == SURFTYPE_GLASS;
  const bool perforated = material.Coverage() == MC_PERFORATED;
  const bool twoSided = material.ShouldCreateBackSides() || material.GetCullType() == CT_TWO_SIDED;
  const bool solid = (material.GetContentFlags() & CONTENTS_SOLID) != 0;
  if (!material.CleanMutationComplete() || material.GetState() != DS_PARSED ||
      material.TestMaterialFlag(MF_DEFAULTED) ||
      (material.Coverage() != MC_TRANSLUCENT && !(perforated && tagged && solid && twoSided)) ||
      !material.IsDrawn() || material.SurfaceCastsShadow() ||
      material.TestMaterialFlag(MF_POLYGONOFFSET) || material.GetSort() <= SS_GUI ||
      material.IsPortalSky() || material.HasGui() || material.GetEntityGui() ||
      material.HasSubview() || material.Deform() != DFRM_NONE)
    return {};

  RegisterReader regs(&material);
  const auto bindImage = [&](const shaderStage_t &stage, OrdinaryGlassImage &image) {
    if (stage.newStage || stage.texture.texgen != TG_EXPLICIT || !UsableStaticStageImage(stage) ||
        !regs.ReadStaticMatrix(stage, image.uv))
      return false;
    // Match RB_GetShaderTextureMatrix's large scroll reduction.
    for (const int i : {2, 5})
      if (std::abs(image.uv[i]) > 40.f)
        image.uv[i] -= std::trunc(image.uv[i]);
    image.image = stage.texture.image;
    return true;
  };

  OrdinaryGlassStages result;
  result.frontOnly = material.ShouldCreateBackSides() || material.GetCullType() == CT_FRONT_SIDED;
  result.backOnly = material.GetCullType() == CT_BACK_SIDED;
  bool bump = false, diffuse = false, specular = false, fixedInteraction = true;
  bool explicitDiffuse = false;
  for (int i = 0; i < material.GetNumStages(); ++i) {
    const auto &stage = *material.GetStage(i);
    float enabled = 0;
    const bool fixed = regs.ReadLiteralOrConstant(stage.conditionRegister, enabled);
    if (fixed && enabled == 0) continue;
    if (stage.stencilStage || stage.privatePolygonOffset ||
        (stage.drawStateBits & (GLS_POLYMODE_LINE | GLS_POLYGON_OFFSET | GLS_BLENDOP_BITS)))
      return {};

    constexpr uint64 blendMask = GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS | GLS_COLORMASK | GLS_ALPHAMASK;
    const uint64 blend = stage.drawStateBits & blendMask;
    if (stage.hasAlphaTest || stage.lighting == SL_COVERAGE) {
      if (!tagged || !stage.hasAlphaTest || stage.ignoreAlphaTest || !fixed ||
          result.coverage.image || stage.vertexColor != SVC_IGNORE ||
          (stage.lighting != SL_COVERAGE &&
           (stage.lighting != SL_AMBIENT || blend != GLS_COLORMASK)) ||
          !regs.ReadLiteralOrConstant(stage.alphaTestRegister, result.alphaCutoff) ||
          !regs.ReadLiteralOrConstant(stage.color.registers[3], result.alphaScale) ||
          result.alphaScale <= 0.f || !bindImage(stage, result.coverage))
        return {};
      continue;
    }
    if (stage.lighting != SL_AMBIENT) {
      if (stage.newStage || stage.texture.texgen != TG_EXPLICIT || IsFramebufferImage(stage.texture.image) ||
          (blend != 0 && blend != GLS_ALPHAMASK))
        return {};
      if (stage.lighting == SL_BUMP) {
        OrdinaryGlassImage image;
        if (!bump && fixed && stage.vertexColor == SVC_IGNORE && bindImage(stage, image)) {
          if (image.image != globalImages->flatNormalMap) result.normal = image;
        } else {
          result.normal = {};
          fixedInteraction = false;
        }
        bump = true;
      } else if (stage.lighting == SL_DIFFUSE || stage.lighting == SL_SPECULAR) {
        const bool isDiffuse = stage.lighting == SL_DIFFUSE;
        bool &seen = isDiffuse ? diffuse : specular;
        bool &lit = isDiffuse ? result.litDiffuse : result.litSpecular;
        fixedInteraction &= !seen && fixed && stage.vertexColor == SVC_IGNORE &&
                            UsableStaticStageImage(stage);
        lit |= stage.texture.image && stage.texture.image != globalImages->blackImage;
        if (isDiffuse && lit && stage.texture.image != globalImages->whiteImage) explicitDiffuse = true;
        seen = true;
      } else {
        return {};
      }
      continue;
    }

    // Raster reflection images do not define an optical material or its coverage.
    if (!stage.newStage && (stage.texture.texgen == TG_REFLECT_CUBE ||
        stage.texture.texgen == TG_REFLECT_CUBE2))
      continue;
    if (perforated) return {};
    if (const auto *program = stage.newStage) {
      // A tagged pane can carry native screen warp. Its warp texture is not a lighting normal.
      if (!tagged || !fixed || stage.vertexColor != SVC_IGNORE || blend != 0 ||
          !renderProgManager.ShaderIsNamed(program->vertexProgram, SHADER_STAGE_VERTEX, "heatHaze") ||
          !renderProgManager.ShaderIsNamed(program->fragmentProgram, SHADER_STAGE_FRAGMENT, "heatHaze") ||
          program->numFragmentProgramImages < 2 || !IsFramebufferImage(program->fragmentProgramImages[0]))
        return {};
    } else {
      const uint64 rgbBlend = blend & ~GLS_ALPHAMASK;
      if (!tagged || stage.texture.texgen != TG_EXPLICIT ||
          IsAnimatedOrViewDependentTexture(stage) || IsFramebufferImage(stage.texture.image) ||
          (rgbBlend != GLS_COLORMASK && rgbBlend != (GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE) &&
           rgbBlend != (GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO)))
        return {};
    }
  }
  // The untagged fallback is for solid sheets with a fixed native interaction.
  // A nonsolid thin diffuse card goes to the receiver-bound decal compiler.
  const bool litSheet = solid && twoSided && explicitDiffuse && fixedInteraction &&
      material.GetSort() == SS_MEDIUM && !material.TestMaterialFlag(MF_UNLIT);
  // Match the two-sided windowpane stage shape without reinterpreting opaque
  // impact-surface tags, emissive cutout fixtures or unproven alpha programs.
  const bool opticalCutout = result.coverage.image && result.normal.image &&
      result.litDiffuse && result.litSpecular && fixedInteraction;
  result.valid = perforated ? opticalCutout : (tagged || litSheet);
  return result;
}

OrdinaryGlassStages FindSkinnedOpticalFilter(const idMaterial &material) {
  OrdinaryGlassStages result;
  if (!material.CleanMutationComplete() || material.GetState() != DS_PARSED ||
      material.TestMaterialFlag(MF_DEFAULTED) || !material.IsDrawn() ||
      material.Coverage() != MC_TRANSLUCENT || material.GetSort() != SS_MEDIUM ||
      material.SurfaceCastsShadow() || material.TestMaterialFlag(MF_FORCESHADOWS) ||
      material.TestMaterialFlag(MF_POLYGONOFFSET) || material.HasGui() || material.GetEntityGui() ||
      material.HasSubview() || material.Deform() != DFRM_NONE || !material.ShouldCreateBackSides() ||
      (material.GetContentFlags() & CONTENTS_SOLID))
    return {};

  RegisterReader regs(&material);
  for (int i = 0; i < material.GetNumStages(); ++i) {
    const auto &stage = *material.GetStage(i);
    if (stage.hasAlphaTest || stage.newStage || stage.stencilStage || stage.privatePolygonOffset)
      return {};
    if (stage.lighting == SL_AMBIENT && stage.texture.texgen == TG_REFLECT_CUBE &&
        (stage.drawStateBits & (GLS_DEPTHMASK | GLS_DEPTHFUNC_BITS)) == GLS_DEPTHMASK)
      continue;
    float enabled;
    if (!regs.ReadLiteralOrConstant(stage.conditionRegister, enabled) || enabled != 1.f ||
        stage.vertexColor != SVC_IGNORE || stage.texture.texgen != TG_EXPLICIT)
      return {};
    if (stage.lighting == SL_BUMP || stage.lighting == SL_DIFFUSE || stage.lighting == SL_SPECULAR)
      continue;
    const auto blend = stage.drawStateBits & ~GLS_ALPHAMASK;
    if (stage.lighting != SL_AMBIENT || result.filter.image || !UsableStaticStageImage(stage) ||
        blend != (GLS_DEPTHMASK | GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO) ||
        !regs.ReadStaticMatrix(stage, result.filter.uv))
      return {};
    for (int reg : stage.color.registers) {
      float value;
      if (!regs.ReadLiteralOrConstant(reg, value) || value != 1.f) return {};
    }
    result.filter.image = stage.texture.image;
  }
  result.valid = result.filter.image != nullptr;
  result.filterOnly = true;
  result.frontOnly = material.GetCullType() == CT_FRONT_SIDED;
  result.backOnly = material.GetCullType() == CT_BACK_SIDED;
  return result;
}

// A native mirror subview replaces the opaque surface, then a static
// destination-colour stage tints the reflected scene. A remote camera,
// translucent mirrorRenderMap or arbitrary subview is a different contract.
OrdinaryGlassStages FindOpaqueMirror(const idMaterial &material) {
  if (!material.IsMirrorSubView() || !material.HasSubview() || material.GetSort() != SS_SUBVIEW ||
      !material.CleanMutationComplete() || material.GetState() != DS_PARSED ||
      material.TestMaterialFlag(MF_DEFAULTED) || !material.IsDrawn() ||
      material.Coverage() != MC_OPAQUE || material.GetNumStages() != 1 ||
      material.TestMaterialFlag(MF_POLYGONOFFSET) || material.HasGui() ||
      material.GetEntityGui() || material.Deform() != DFRM_NONE) return {};
  const auto &stage = *material.GetStage(0);
  constexpr uint64 state = GLS_DEPTHMASK | GLS_DEPTHFUNC_EQUAL | GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO;
  RegisterReader regs(&material);
  OrdinaryGlassStages result;
  float value;
  if (stage.lighting != SL_AMBIENT || stage.drawStateBits != state ||
      stage.hasAlphaTest || stage.newStage || stage.stencilStage || stage.privatePolygonOffset ||
      stage.vertexColor != SVC_IGNORE || stage.texture.texgen != TG_EXPLICIT ||
      !UsableStaticStageImage(stage) || !regs.ReadStaticMatrix(stage, result.filter.uv) ||
      !regs.ReadLiteralOrConstant(stage.conditionRegister, value) || value == 0.f) return {};
  for (int reg : stage.color.registers)
    if (!regs.ReadLiteralOrConstant(reg, value) || value != 1.f) return {};
  result.filter.image = stage.texture.image;
  result.valid = true;
  result.frontOnly = material.ShouldCreateBackSides() || material.GetCullType() == CT_FRONT_SIDED;
  result.backOnly = material.GetCullType() == CT_BACK_SIDED;
  return result;
}

OrdinaryGlassStages FindOpaqueReceiverArtwork(const idMaterial &material) {
  OrdinaryGlassStages result;
  if (!material.CleanMutationComplete() || material.GetState() != DS_PARSED ||
      material.TestMaterialFlag(MF_DEFAULTED) || !material.IsDrawn() ||
      material.Coverage() != MC_OPAQUE || material.GetSort() != SS_OPAQUE ||
      material.TestMaterialFlag(MF_POLYGONOFFSET) || material.HasGui() ||
      material.GetEntityGui() || material.HasSubview() || material.Deform() != DFRM_NONE)
    return {};
  RegisterReader regs(&material);
  bool specular = false;
  constexpr uint64 baseState = GLS_DEPTHMASK | GLS_DEPTHFUNC_EQUAL;
  for (int i = 0; i < material.GetNumStages(); ++i) {
    const auto &stage = *material.GetStage(i);
    float enabled;
    if (!regs.ReadLiteralOrConstant(stage.conditionRegister, enabled) || enabled != 1.f ||
        stage.hasAlphaTest || stage.newStage || stage.stencilStage || stage.privatePolygonOffset ||
        stage.vertexColor != SVC_IGNORE || stage.texture.texgen != TG_EXPLICIT ||
        !UsableStaticStageImage(stage))
      return {};

    if ((stage.lighting == SL_BUMP && stage.texture.image == globalImages->flatNormalMap) ||
        (stage.lighting == SL_DIFFUSE && stage.texture.image == globalImages->blackImage))
      continue;
    if (stage.lighting == SL_SPECULAR && !specular) {
      specular = true;
      continue;
    }
    if (stage.lighting != SL_AMBIENT || result.artwork.image ||
        stage.drawStateBits != (baseState | GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA) ||
        !regs.ReadStaticMatrix(stage, result.artwork.uv))
      return {};
    for (int reg : stage.color.registers) {
      float value;
      if (!regs.ReadLiteralOrConstant(reg, value) || value != 1.f) return {};
    }
    result.artwork.image = stage.texture.image;
  }
  result.valid = specular && result.artwork.image;
  result.frontOnly = material.GetCullType() == CT_FRONT_SIDED;
  result.backOnly = material.GetCullType() == CT_BACK_SIDED;
  return result;
}

ConditionalAdditiveStages FindConditionalAdditiveStages(const idMaterial &material) {
  if (material.GetState() != DS_PARSED || material.TestMaterialFlag(MF_DEFAULTED) ||
      !material.IsDrawn() || material.Coverage() != MC_TRANSLUCENT ||
      material.HasGui() || material.GetEntityGui() || material.HasSubview() ||
      material.Deform() != DFRM_NONE || material.GetSort() <= SS_GUI ||
      material.GetSort() >= SS_POST_PROCESS || material.ShouldCreateBackSides() ||
      material.GetCullType() != CT_FRONT_SIDED || material.TestMaterialFlag(MF_POLYGONOFFSET) ||
      material.TestMaterialFlag(MF_FORCESHADOWS) ||
      (material.GetSort() >= SS_DECAL && material.GetSort() < SS_FAR) ||
      !material.CleanHasOnlyUnmodifiedEntityParmExpressions()) return {};
  RegisterReader reader(&material);
  bool conditional = false;
  ConditionalAdditiveStages result;
  const auto registerSupported = [&](int reg) {
    return reg >= 0 && reg < reader.count &&
      ((reg >= EXP_REG_PARM3 && reg < EXP_REG_GLOBAL0) || reg >= EXP_REG_NUM_PREDEFINED);
  };
  for (int i = 0; i < material.GetNumStages(); ++i) {
    const auto &stage = *material.GetStage(i);
    float cond = 0.0f;
    if (!registerSupported(stage.conditionRegister)) return {};
    const bool literalCondition = reader.ReadLiteralOrConstant(stage.conditionRegister, cond);
    if (literalCondition && cond == 0.0f) continue;
    conditional |= !literalCondition;
    if (stage.lighting != SL_AMBIENT || !UsableStaticStageImage(stage) ||
        stage.texture.texgen != TG_EXPLICIT || IsCubeTexgen(stage) || stage.texture.hasMatrix ||
        stage.vertexColor != SVC_IGNORE || stage.newStage || stage.stencilStage ||
        stage.hasAlphaTest || stage.privatePolygonOffset || (stage.drawStateBits & GLS_COLORMASK) ||
        (stage.drawStateBits & (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS)) !=
            (GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE) ||
        (stage.drawStateBits & GLS_DEPTHMASK) == 0 ||
        (result.image && result.image != stage.texture.image)) return {};
    for (int c = 0; c < 3; ++c) {
      float value = 0.0f;
      if (!reader.ReadLiteralOrConstant(stage.color.registers[c], value) || value < 0.0f) return {};
    }
    result.image = stage.texture.image;
    result.stages.push_back(i);
  }
  return conditional ? result : ConditionalAdditiveStages{};
}

AnimatedUvRecipe FindAnimatedUvCutout(const idMaterial &material,
                                               const ClassifiedSurfaceMaterial &classified) {
  AnimatedUvRecipe uv;
  if (classified.surfaceClass != SurfaceClass::Cutout || classified.castsShadow ||
      classified.standaloneAlphaMask || material.Coverage() != MC_PERFORATED ||
      material.GetNumStages() != 4 || classified.alphaTestStage != classified.coverageStage ||
      material.TestMaterialFlag(MF_POLYGONOFFSET) || !material.CleanHasArithmeticOrTableExpressions() ||
      !material.CleanTablesReady(1024)) return uv;

  const std::array<int, 4> stages = {classified.coverageStage, classified.diffuseStage,
                                     classified.normalStage, classified.specularStage};
  const std::array<stageLighting_t, 4> lighting = {SL_COVERAGE, SL_DIFFUSE, SL_BUMP, SL_SPECULAR};
  RegisterReader reader(&material);
  bool varies = false;
  float value = 0.0f;
  for (unsigned i = 0; i < stages.size(); ++i) {
    const auto *stage = stages[i] >= 0 ? material.GetStage(stages[i]) : nullptr;
    if (!stage || stage->lighting != lighting[i] || !UsableStaticStageImage(*stage) ||
        stage->texture.texgen != TG_EXPLICIT || stage->texture.image->GetDeclaredRepeat() != TR_CLAMP ||
        stage->newStage || stage->stencilStage || stage->vertexColor != SVC_IGNORE ||
        stage->privatePolygonOffset || stage->hasAlphaTest != (i == 0) ||
        !reader.ReadLiteralOrConstant(stage->conditionRegister, value) || value == 0.0f)
      return {};
    for (int c = 0; c < 4; ++c)
      if (!reader.ReadLiteralOrConstant(stage->color.registers[c], value) || value != 1.0f)
        return {};
    std::array<float, 6> matrix;
    varies |= !reader.ReadStaticMatrix(*stage, matrix);
  }
  if (!varies || !classified.normal || !classified.specular ||
      !reader.ReadLiteralOrConstant(material.GetStage(stages[0])->alphaTestRegister, value) ||
      value < 0.0f || value > 1.0f) return {};
  uv.stages = stages;
  uv.readsClock = material.CleanReadsTime();
  return uv;
}

bool EvaluateAnimatedUv(const idMaterial &material, const AnimatedUvRecipe &recipe,
                        gpu::AreaAnimatedUv &uv, const float *local, const float *globals, float time) {
  std::array<float, MAX_EXPRESSION_REGISTERS> registers{};
  if (material.CleanEvaluateRegisters(registers.data(), local, globals, time, nullptr, 1024) !=
      CleanMaterialEvalStatus::Complete) return false;
  for (unsigned i = 0; i < recipe.stages.size(); ++i) {
    const auto &stage = *material.GetStage(recipe.stages[i]);
    auto &matrix = (i < 2 ? uv.head : uv.tail).matrix[i % 2];
    for (unsigned j = 0; j < 6; ++j) {
      float value = stage.texture.hasMatrix ? registers[stage.texture.matrix[j / 3][j % 3]]
                                          : (j == 0 || j == 4 ? 1.0f : 0.0f);
      if (!std::isfinite(value)) return false;
      // Native stage/interaction sampling keeps long scroll translations bounded.
      if (j % 3 == 2 && std::abs(value) > 40.0f) value -= std::trunc(value);
      matrix[j] = value;
    }
  }
  uv.head.valid = uv.tail.valid = 1;
  return true;
}

SkinnedDissolveRecipe FindSkinnedDissolve(const idMaterial &material, const ClassifiedSurfaceMaterial &base) {
  const bool livingCutout = base.surfaceClass == SurfaceClass::Cutout;
  if ((!livingCutout && base.surfaceClass != SurfaceClass::Opaque) || material.Coverage() != MC_PERFORATED ||
      material.TestMaterialFlag(MF_POLYGONOFFSET) || material.GetSort() != SS_OPAQUE ||
      material.GetCullType() != CT_FRONT_SIDED || material.ShouldCreateBackSides() ||
      !base.diffuse || !base.normal || !base.specular || base.hasPrimaryUv || base.hasNormalUv ||
      base.emissiveEnabled || !material.CleanHasOnlyArithmeticExpressions()) return {};

  const RegisterReader reader(&material);
  const shaderStage_t *core = nullptr, *band = nullptr;
  unsigned interactionMask = 0;
  int liveDiffuse = -1, deadDiffuse = -1, liveMask = -1;
  for (int i = 0; i < material.GetNumStages(); ++i) {
    const auto &stage = *material.GetStage(i);
    if (!UsableStaticStageImage(stage) || stage.texture.texgen != TG_EXPLICIT ||
        stage.texture.hasMatrix || stage.vertexColor != SVC_IGNORE || stage.newStage ||
        stage.stencilStage || stage.ignoreAlphaTest) return {};
    float literal;
    for (int reg : stage.color.registers)
      if (!reader.ReadLiteralOrConstant(reg, literal) || literal != 1.0f) return {};
    // ParseStage splits an alpha-tested diffuse into a diffuse and an
    // SL_COVERAGE stage. Only replace a living mask for complementary
    // conditions on the same parameter and identical diffuse image.
    if (livingCutout && (stage.lighting == SL_DIFFUSE || stage.lighting == SL_COVERAGE)) {
      if (stage.privatePolygonOffset) return {};
      if (stage.lighting == SL_COVERAGE) {
        if (liveMask >= 0 || !stage.hasAlphaTest || stage.texture.image != base.coverage ||
            !reader.ReadLiteralOrConstant(stage.alphaTestRegister, literal) || literal != base.alphaCutoff)
          return {};
        liveMask = stage.conditionRegister;
      } else {
        if (stage.hasAlphaTest || stage.texture.image != base.diffuse) return {};
        int &target = stage.conditionRegister >= EXP_REG_PARM3 &&
                      stage.conditionRegister < EXP_REG_GLOBAL0 ? deadDiffuse : liveDiffuse;
        if (target >= 0) return {};
        target = stage.conditionRegister;
      }
      continue;
    }
    if (stage.lighting != SL_AMBIENT) {
      const unsigned bit = stage.lighting == SL_DIFFUSE ? 1u :
                           stage.lighting == SL_BUMP ? 2u :
                           stage.lighting == SL_SPECULAR ? 4u : 0u;
      if (!bit || (interactionMask & bit) != 0u || stage.hasAlphaTest ||
          stage.privatePolygonOffset ||
          !reader.ReadLiteralOrConstant(stage.conditionRegister, literal) || literal == 0.0f) return {};
      interactionMask |= bit;
      continue;
    }

    // The closer depth-only branch keeps the lit interaction. The farther
    // depth-equal replacement draws only where the closer branch is clipped.
    if (!stage.hasAlphaTest || stage.conditionRegister < EXP_REG_PARM3 ||
        stage.conditionRegister >= EXP_REG_GLOBAL0) return {};
    constexpr uint64 depth = GLS_DEPTHMASK | GLS_DEPTHFUNC_EQUAL;
    if (!core && stage.privatePolygonOffset == 0.0f &&
        stage.drawStateBits == (depth | GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE)) {
      core = &stage;
    } else if (core && !band && stage.privatePolygonOffset == -1.0f &&
        stage.drawStateBits == (depth | GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO)) {
      band = &stage;
    } else {
      return {};
    }
  }
  if (!core) return {};
  if (livingCutout) {
    int parm;
    float comparison;
    bool equal;
    if (liveMask < 0 || liveMask != liveDiffuse || deadDiffuse != core->conditionRegister ||
        !material.CleanReadEntityParmComparison(liveMask, parm, comparison, equal) ||
        !equal || comparison != 0.f || parm != deadDiffuse - EXP_REG_PARM0) return {};
    interactionMask |= 1u;
  }
  if (interactionMask != 7u) return {};
  const auto repeat = core->texture.image->GetDeclaredRepeat();
  if (repeat != TR_REPEAT && repeat != TR_CLAMP) return {};
  if (band && (core->texture.image != band->texture.image ||
               core->conditionRegister != band->conditionRegister)) return {};
  // A depth-only burn has no luminous fringe. Equal cutoffs leave precisely
  // the surviving lit core, including equality at the native alpha test.
  return {core->texture.image, core->conditionRegister - EXP_REG_PARM0,
          core->alphaTestRegister, band ? band->alphaTestRegister : core->alphaTestRegister};
}

bool EvaluateSkinnedDissolve(const idMaterial &material, const SkinnedDissolveRecipe &recipe,
                            const float *local, const float *globals, float time,
                            const idMaterial *reference, idSoundEmitter *sound,
                            gpu::RigidConditionalEmission &row) {
  if (local[recipe.enableParm] == 0.0f || !std::isfinite(local[recipe.enableParm])) return false;
  std::array<float, MAX_EXPRESSION_REGISTERS> regs{};
  std::array<float, MAX_ENTITY_SHADER_PARMS> parms{};
  if (reference) {
    if (!reference->GetNumStages() || reference->CleanEvaluateRegisters(
        regs.data(), local, globals, time, sound, 1024) != CleanMaterialEvalStatus::Complete) return false;
    std::copy_n(local, parms.size(), parms.data());
    const auto &stage = *reference->GetStage(0);
    for (int c = 0; c < 3; ++c) parms[c] = regs[stage.color.registers[c]];
    local = parms.data();
  }
  if (material.CleanEvaluateRegisters(regs.data(), local, globals, time, sound, 1024) !=
      CleanMaterialEvalStatus::Complete) return false;
  const float core = regs[recipe.coreCutoff], band = regs[recipe.bandCutoff];
  if (!std::isfinite(core) || !std::isfinite(band)) return false;
  // Raster clip(alpha - threshold) admits equality and does not clamp either
  // threshold. In particular, a threshold above one clips even opaque texels.
  row.color[0] = core;
  row.color[1] = band;
  row.color[2] = recipe.inset[0];
  row.color[3] = recipe.inset[1];
  row.textures[0] = recipe.mask;
  return true;
}

const idImage *FindUnitAlphaLightBody(const idMaterial &material, bool &staticArtwork) {
  staticArtwork = false;
  if (material.GetState() != DS_PARSED || material.TestMaterialFlag(MF_DEFAULTED) ||
      !material.IsDrawn() || material.Coverage() != MC_TRANSLUCENT || material.SurfaceCastsShadow() ||
      material.GetSort() != SS_MEDIUM || material.GetNumStages() != 1 || material.HasGui() ||
      material.GetEntityGui() || material.HasSubview() || material.Deform() != DFRM_NONE ||
      material.ShouldCreateBackSides() || material.GetCullType() != CT_FRONT_SIDED ||
      material.TestMaterialFlag(MF_POLYGONOFFSET) || !material.CleanHasOnlyUnmodifiedEntityParmExpressions())
    return nullptr;
  const auto &stage = *material.GetStage(0);
  constexpr uint64 state = GLS_DEPTHFUNC_LESS | GLS_DEPTHMASK |
      GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA;
  const RegisterReader reader(&material);
  float literal = 0.0f;
  if (stage.lighting != SL_AMBIENT || !UsableStaticStageImage(stage) ||
      stage.texture.texgen != TG_EXPLICIT || stage.texture.hasMatrix ||
      stage.vertexColor != SVC_IGNORE || stage.newStage || stage.stencilStage ||
      stage.hasAlphaTest || stage.privatePolygonOffset || stage.drawStateBits != state ||
      !reader.ReadLiteralOrConstant(stage.conditionRegister, literal) || literal == 0.0f)
    return nullptr;
  // A single, unmodulated picture can use the same non-shadowing endpoint
  // without a reference light. The cache still has to prove every mip opaque.
  if (std::all_of(stage.color.registers, stage.color.registers + 4, [&](int reg) {
        return reader.ReadLiteralOrConstant(reg, literal) && literal == 1.0f;
      })) {
    staticArtwork = true;
    return stage.texture.image;
  }
  for (int channel = 0; channel < 3; ++channel)
    if (stage.color.registers[channel] != EXP_REG_PARM0 + channel) return nullptr;
  const int alpha = stage.color.registers[3];
  return alpha == EXP_REG_PARM3 ||
      (reader.ReadLiteralOrConstant(alpha, literal) && literal == 1.0f)
      ? stage.texture.image : nullptr;
}

bool EvaluateUnitAlphaLightBody(const idMaterial &material, const idMaterial *reference,
                               const float *local, const float *globals, std::array<float, 3> &rgb) {
  if (!reference || reference->GetNumStages() == 0 || !reference->CleanMutationComplete()) return false;
  const RegisterReader reader(reference);
  const auto &referenceStage = *reference->GetStage(0);
  // Raster substitutes the reference's RGB but retains the model's own alpha.
  // Direct parms and literals are event-driven. Clock/sound expressions are a different class.
  std::array<float, MAX_ENTITY_SHADER_PARMS> parms{};
  std::copy_n(local, parms.size(), parms.data());
  for (int c = 0; c < 3; ++c) {
    const int reg = referenceStage.color.registers[c];
    if (reg != EXP_REG_PARM0 + c && !reader.ReadLiteralOrConstant(reg, parms[c])) return false;
  }
  std::array<float, MAX_EXPRESSION_REGISTERS> regs{};
  if (material.CleanEvaluateRegisters(regs.data(), parms.data(), globals, 0.0f, nullptr, 0) !=
      CleanMaterialEvalStatus::Complete) return false;
  const auto &stage = *material.GetStage(0);
  if (regs[stage.color.registers[3]] != 1.0f) return false;
  for (int c = 0; c < 3; ++c) {
    const float value = regs[stage.color.registers[c]];
    if (!std::isfinite(value)) return false;
    rgb[c] = std::clamp(value, 0.0f, 1.0f);
  }
  return true;
}

LayeredEmissionRecipe FindLayeredEmission(const idMaterial &material,
                                          const ClassifiedSurfaceMaterial &base,
                                          bool allowFixedCutout) {
  const bool cutout = allowFixedCutout && base.surfaceClass == SurfaceClass::Cutout &&
                      material.Coverage() == MC_PERFORATED;
  const bool opaque = base.surfaceClass == SurfaceClass::Opaque && material.Coverage() == MC_OPAQUE;
  if ((!opaque && !cutout) || base.hasPrimaryUv || !base.diffuse ||
      !material.CleanHasArithmeticOrTableExpressions() || !material.CleanTablesReady(1024)) return {};
  const RegisterReader reader(&material);
  if (cutout && (base.alphaTestStage < 0 || base.alphaTestStage != base.coverageStage ||
                 base.standaloneAlphaMask || !base.coverage || material.TestMaterialFlag(MF_POLYGONOFFSET)))
    return {};
  LayeredEmissionRecipe result;
  for (int i = 0; i < material.GetNumStages(); ++i) {
    const auto &stage = *material.GetStage(i);
    float literal;
    const bool fixedCondition = reader.ReadLiteralOrConstant(stage.conditionRegister, literal);
    if (stage.lighting != SL_AMBIENT) {
      if (!cutout) continue;
      const bool coverageStage = i == base.coverageStage;
      if ((coverageStage && stage.lighting != SL_COVERAGE) ||
          (!coverageStage && i != base.diffuseStage && i != base.normalStage && i != base.specularStage) ||
          !fixedCondition || literal == 0.0f || !UsableStaticStageImage(stage) ||
          stage.texture.texgen != TG_EXPLICIT || stage.texture.hasMatrix ||
          stage.vertexColor != SVC_IGNORE || stage.newStage || stage.stencilStage ||
          stage.privatePolygonOffset || stage.hasAlphaTest != coverageStage)
        return {};
      for (int c = 0; c < 4; ++c)
        if (!reader.ReadLiteralOrConstant(stage.color.registers[c], literal) || literal != 1.0f)
          return {};
      const auto filter = stage.texture.image->GetDeclaredFilter();
      if (coverageStage &&
          (stage.ignoreAlphaTest || stage.texture.image != base.coverage ||
           stage.texture.image->GetDeclaredRepeat() != TR_REPEAT ||
           (filter != TF_DEFAULT && filter != TF_LINEAR) ||
           !reader.ReadLiteralOrConstant(stage.alphaTestRegister, literal) || literal != base.alphaCutoff))
        return {};
      continue;
    }
    if (fixedCondition && literal == 0.0f) continue;
    if (!UsableStaticStageImage(stage) || stage.texture.texgen != TG_EXPLICIT ||
        stage.texture.hasMatrix || stage.vertexColor != SVC_IGNORE || stage.newStage ||
        stage.stencilStage || stage.hasAlphaTest || stage.privatePolygonOffset ||
        (stage.drawStateBits & (GLS_COLORMASK | GLS_DEPTHMASK | GLS_DEPTHFUNC_BITS |
                                GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS)) !=
            (GLS_DEPTHMASK | GLS_DEPTHFUNC_EQUAL | GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE)) return {};
    unsigned layer = 0;
    while (layer < result.images.size() && result.images[layer] && result.images[layer] != stage.texture.image)
      ++layer;
    if (layer == result.images.size()) return {};
    result.images[layer] = stage.texture.image;
    result.stages.push_back(i);
    result.stageLayers.push_back(layer);
    result.dynamic |= !fixedCondition;
    for (int c = 0; c < 3; ++c)
      result.dynamic |= !reader.ReadLiteralOrConstant(stage.color.registers[c], literal);
  }
  if (result.stages.size() <= result.images.size()) {
    // Equal image bindings can share residency, but each stage decodes its own
    // modulated texel before adding. Larger recipes keep the legacy grouped lanes.
    for (size_t i = 0; i < result.stages.size(); ++i) {
      result.images[i] = material.GetStage(result.stages[i])->texture.image;
      result.stageLayers[i] = unsigned(i);
    }
  }
  result.readsClock = result.dynamic && material.CleanReadsTime();
  // Single constant and legacy single-stage paths keep their existing representation.
  return result.images[1] || result.dynamic ? result : LayeredEmissionRecipe{};
}

RigidInteractionRecipe FindRigidInteractionSwitch(const idMaterial &material,
                                                  const ClassifiedSurfaceMaterial &base) {
  if (base.surfaceClass != SurfaceClass::Opaque || material.Coverage() != MC_OPAQUE ||
      base.hasPrimaryUv || base.hasNormalUv || material.TestMaterialFlag(MF_POLYGONOFFSET))
    return {};

  const RegisterReader reader(&material);
  RigidInteractionRecipe result{{base, base}};
  using ImageField = const idImage *ClassifiedSurfaceMaterial::*;
  const std::array<ImageField, 3> fields{
      &ClassifiedSurfaceMaterial::normal, &ClassifiedSurfaceMaterial::diffuse,
      &ClassifiedSurfaceMaterial::specular};
  std::array<std::array<int, 3>, 2> stages{{{-1, -1, -1}, {-1, -1, -1}}};
  int selectorParm = -1;
  float selectorValue = 0.0f;
  bool firstIsEqual = false;
  for (int i = 0; i < material.GetNumStages(); ++i) {
    const auto &stage = *material.GetStage(i);
    if (stage.lighting == SL_AMBIENT) continue; // Certified by FindLayeredEmission.
    const unsigned role = stage.lighting == SL_BUMP ? 0 : stage.lighting == SL_DIFFUSE ? 1 :
                          stage.lighting == SL_SPECULAR ? 2 : 3;
    if (role >= fields.size() || stage.hasAlphaTest || stage.ignoreAlphaTest ||
        stage.newStage || stage.stencilStage || stage.privatePolygonOffset ||
        stage.vertexColor != SVC_IGNORE || stage.texture.texgen != TG_EXPLICIT ||
        stage.texture.hasMatrix || !UsableStaticStageImage(stage))
      return {};
    const auto filter = stage.texture.image->GetDeclaredFilter();
    if (stage.texture.image->GetDeclaredRepeat() != TR_REPEAT ||
        (filter != TF_DEFAULT && filter != TF_LINEAR)) return {};
    for (int c = 0; c < 4; ++c) {
      float color;
      if (!reader.ReadLiteralOrConstant(stage.color.registers[c], color) || color != 1.0f)
        return {};
    }
    int parm;
    float literal;
    bool equal;
    if (!material.CleanReadEntityParmComparison(stage.conditionRegister, parm, literal, equal))
      return {};
    if (selectorParm < 0) {
      selectorParm = parm;
      selectorValue = literal;
      firstIsEqual = equal;
    } else if (selectorParm != parm || selectorValue != literal) {
      return {};
    }
    const unsigned branch = equal == firstIsEqual ? 0 : 1;
    if (stages[branch][role] >= 0) return {};
    stages[branch][role] = i;
    result.branches[branch].*fields[role] = stage.texture.image;
    if (branch == 1) result.alternateCondition = stage.conditionRegister;
  }
  for (const auto &branch : stages) {
    // A bump stage opens the raster interaction packet for its diffuse/specular pair.
    if (branch[0] < 0 || branch[0] >= branch[1] || branch[0] >= branch[2]) return {};
  }
  if (std::all_of(fields.begin(), fields.end(), [&](ImageField field) {
        return result.branches[0].*field == result.branches[1].*field;
      })) return {};
  return result;
}

bool EvaluateReferenceShaderRgb(const idMaterial &reference, float *ownerParms,
                                const float *globals, float time, idSoundEmitter *sound) {
  std::array<float, MAX_EXPRESSION_REGISTERS> regs{};
  if (!reference.GetNumStages() ||
      reference.CleanEvaluateRegisters(regs.data(), ownerParms, globals, time, sound, 1024) !=
          CleanMaterialEvalStatus::Complete)
    return false;
  const auto &stage = *reference.GetStage(0);
  for (int c = 0; c < 3; ++c) {
    const int index = stage.color.registers[c];
    if (index < 0 || index >= reference.GetNumRegisters() || !std::isfinite(regs[index]))
      return false;
  }
  for (int c = 0; c < 3; ++c) ownerParms[c] = regs[stage.color.registers[c]];
  return true;
}

gpu::RigidConditionalEmission EvaluateLayeredEmission(
    const idMaterial &material, const LayeredEmissionRecipe &recipe, gpu::RigidConditionalEmission row,
    const float *local, const float *globals, float time, idSoundEmitter *sound,
    int alternateCondition, uint32_t alternateResponse, bool artworkPower) {
  std::array<float, MAX_EXPRESSION_REGISTERS> regs{};
  if (material.GetNumRegisters() > MAX_EXPRESSION_REGISTERS ||
      material.CleanEvaluateRegisters(regs.data(), local, globals, time, sound, 1024) != CleanMaterialEvalStatus::Complete)
    return row;
  if (alternateCondition >= 0 && alternateCondition < material.GetNumRegisters() &&
      alternateResponse != gpu::Absent && regs[alternateCondition] == 1.0f)
    row.extraColors[1][3] = float(alternateResponse + 1u);
  bool finiteInputs = true;
  for (size_t i = 0; i < recipe.stages.size(); ++i) {
    const auto &stage = *material.GetStage(recipe.stages[i]);
    const float condition = regs[stage.conditionRegister];
    finiteInputs &= std::isfinite(condition);
    if (!std::isfinite(condition) || condition == 0.0f) continue;
    float *rgb = row.Layer(recipe.stageLayers[i]);
    for (int c = 0; c < 3; ++c) {
      const float v = regs[stage.color.registers[c]];
      finiteInputs &= std::isfinite(v);
      if (std::isfinite(v)) rgb[c] += NativeAdditiveStageRgb(stage.drawStateBits, v);
    }
  }
  if (artworkPower) row.SetArtworkPower(finiteInputs && gpu::PositiveEmissionRgb(row.TotalRgb()));
  return row;
}

bool EvaluateConditionalAdditive(const idMaterial &material, const std::vector<int> &stages,
                                 const float *localParms, gpu::RigidConditionalEmission &row,
                                 bool artworkPower) noexcept {
  auto evaluated = row;
  const bool separateStages = row.textures[0] != gpu::Absent;
  const int numRegs = material.GetNumRegisters();
  if (numRegs <= 0 || numRegs > MAX_EXPRESSION_REGISTERS) return false;
  const float globals[MAX_GLOBAL_SHADER_PARMS]{};
  std::array<float, MAX_EXPRESSION_REGISTERS> regs{};
  if (material.CleanEvaluateRegisters(regs.data(), localParms, globals, 0.0f, nullptr, 0) !=
      CleanMaterialEvalStatus::Complete) return false;
  for (size_t i = 0; i < stages.size(); ++i) {
    const int index = stages[i];
    if (index < 0 || index >= material.GetNumStages()) return false;
    const auto &stage = *material.GetStage(index);
    const int cond = stage.conditionRegister;
    if (cond < 0 || cond >= numRegs || !std::isfinite(regs[cond])) return false;
    if (regs[cond] == 0.0f) continue;
    float *rgb = evaluated.Layer(separateStages ? unsigned(i) : 0u);
    for (int c = 0; c < 3; ++c) {
      const int reg = stage.color.registers[c];
      if (reg < 0 || reg >= numRegs || !std::isfinite(regs[reg])) return false;
      rgb[c] += NativeAdditiveStageRgb(stage.drawStateBits, regs[reg]);
    }
  }
  if (artworkPower) evaluated.SetArtworkPower(gpu::PositiveEmissionRgb(evaluated.TotalRgb()));
  row = evaluated;
  return true;
}

bool EvaluateEmissiveStageRgb(const idMaterial *material,
                              int stageIndex,
                              const float *localParms,
                              const float *globalParms,
                              float timeSec,
                              idSoundEmitter *referenceSound,
                              std::array<float, 3> &outRgb) noexcept {
  outRgb = {0.0f, 0.0f, 0.0f};
  if (!material || stageIndex < 0 || stageIndex >= material->GetNumStages()) {
    return false;
  }
  const int numRegs = material->GetNumRegisters();
  if (numRegs <= 0 || numRegs > MAX_EXPRESSION_REGISTERS) {
    return false;
  }
  const shaderStage_t *stage = material->GetStage(stageIndex);
  if (!stage) {
    return false;
  }
  float defaultLocal[MAX_ENTITY_SHADER_PARMS]{};
  float defaultGlobal[MAX_GLOBAL_SHADER_PARMS]{};
  if (!localParms) {
    defaultLocal[0] = defaultLocal[1] = defaultLocal[2] = defaultLocal[3] = 1.0f;
    localParms = defaultLocal;
  }
  if (!globalParms) {
    globalParms = defaultGlobal;
  }
  std::array<float, MAX_EXPRESSION_REGISTERS> regs{};
  if (material->CleanEvaluateRegisters(regs.data(), localParms, globalParms, timeSec,
                                       referenceSound, 1024) != CleanMaterialEvalStatus::Complete) {
    return false;
  }
  const int condReg = stage->conditionRegister;
  if (condReg >= 0 && condReg < numRegs) {
    const float cond = regs[condReg];
    if (!std::isfinite(cond) || cond == 0.0f) {
      outRgb = {0.0f, 0.0f, 0.0f};
      return true;
    }
  }
  float alphaScale = 1.0f;
  if ((stage->drawStateBits & GLS_SRCBLEND_BITS) == GLS_SRCBLEND_SRC_ALPHA) {
    const int areg = stage->color.registers[3];
    if (areg >= 0 && areg < numRegs && std::isfinite(regs[areg])) {
      alphaScale = std::clamp(regs[areg], 0.0f, 1.0f);
    }
  }
  for (int c = 0; c < 3; ++c) {
    const int reg = stage->color.registers[c];
    if (reg < 0 || reg >= numRegs) return false;
    const float v = regs[reg];
    outRgb[c] = std::isfinite(v) ? NativeAdditiveStageRgb(stage->drawStateBits, v) * alphaScale : 0.0f;
  }
  return true;
}

} // namespace renderer_clean
