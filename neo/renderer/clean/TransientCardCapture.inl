// SPDX-License-Identifier: GPL-3.0-or-later
// Included in the joined main-view producer next to PrepareWorldScreens.

static const TransientCardViewPolicy &LoadCardViewPolicy(uint64_t worldId) {
  static uint64_t policyWorld = 0;
  static TransientCardViewPolicy policy;
  if (policyWorld == worldId) return policy;
  policyWorld = worldId;
  policy = {};
  idFileLocal file = fileSystem->OpenFileRead(TransientCardViewPolicy::Path, false);
  const int size = file ? file->Length() : 0;
  if (size > 0 && size <= 65536) {
    std::string bytes(size_t(size), '\0');
    if (file->Read(bytes.data(), size) == size) {
      std::istringstream input(bytes);
      if (policy.Read(input)) return policy;
    }
  }
  common->Warning("PT card view policy unavailable at %s. Using native card brightness.",
      TransientCardViewPolicy::Path);
  return policy;
}

// A .prt snapshot's native surface ID is the original stage even when earlier stages were skipped.
static CardParticleStage CardSourceStage(const idDeclParticle *decl, int ordinal,
    const idMaterial *sourceMaterial) {
  if (!decl || ordinal < 0 || ordinal >= decl->stages.Num() ||
      !decl->stages[ordinal] || decl->stages[ordinal]->material != sourceMaterial) return {};
  return {decl->GetName(), ordinal};
}

// Conservative main-view rejection before spending the shared card budget.
struct TransientCardFrustum {
  const NativeCameraSnapshot &camera;
  float tanX = 1.02f * std::tan(camera.fovX * idMath::PI / 360.f);
  float tanY = 1.02f * std::tan(camera.fovY * idMath::PI / 360.f);

  template<class Point>
  bool Intersects(int count, Point point) const {
    unsigned outside = 31;
    for (int i = 0; i < count && outside; ++i) {
      const idVec3 p = point(i) - idVec3(camera.origin[0], camera.origin[1], camera.origin[2]);
      const float z = p * idVec3(camera.axes[0][0], camera.axes[0][1], camera.axes[0][2]);
      const float x = p * idVec3(camera.axes[1][0], camera.axes[1][1], camera.axes[1][2]);
      const float y = p * idVec3(camera.axes[2][0], camera.axes[2][1], camera.axes[2][2]);
      outside &= unsigned(z <= .1f) | (unsigned(x > z*tanX) << 1) |
          (unsigned(-x > z*tanX) << 2) | (unsigned(y > z*tanY) << 3) |
          (unsigned(-y > z*tanY) << 4);
    }
    return outside == 0;
  }
};

static gpu::Affine CardAffine(const renderEntity_t &parms) {
  gpu::Affine affine{};
  float *rows[] = {affine.row0,affine.row1,affine.row2};
  for (int row=0; row<3; ++row) {
    for (int col=0; col<3; ++col) rows[row][col] = parms.axis[col][row];
    rows[row][3] = parms.origin[row];
  }
  return affine;
}

static idVec3 CardTransform(const gpu::Affine &a,const idVec3 &p) {
  return idVec3(a.row0[0]*p.x+a.row0[1]*p.y+a.row0[2]*p.z+a.row0[3],
      a.row1[0]*p.x+a.row1[1]*p.y+a.row1[2]*p.z+a.row1[3],
      a.row2[0]*p.x+a.row2[1]*p.y+a.row2[2]*p.z+a.row2[3]);
}

// Native raster deforms model snapshots (including .prt and smoke) after
// generation. Surface births are already the result of a deform, and native
// beam/sprite models supply their own facing.
enum class CardInput { Mesh, ParticleSnapshot, GeneratedQuad };

// Shared only within the synchronous capture. Draws own copies of all vertex
// and stage data before the next surface can reuse these buffers.
struct CardCaptureScratch {
  struct EvaluatedStage {
    std::array<float,4> color;
    float uv[2][3];
    uint32_t image, flags;
    stageVertexColor_t vertexColor;
    float alphaTest, stageAlpha;
    uint32_t bumpImage = UINT32_MAX, bumpAddress = 0;
    std::array<float,4> bumpS{1,0,0,0}, bumpT{0,1,0,0};
  };
  std::vector<EvaluatedStage> active;
  struct Quad {
    std::array<idDrawVert,4> verts;
    std::array<triIndex_t,6> order;
  };
  std::vector<Quad> visible;
  std::vector<idDrawVert> vertices;
};

static void CaptureTransientSurface(CardCaptureScratch &scratch,TransientCardFrame &frame, const idMaterial &material,
    const renderEntity_t &parms, const renderView_t &view, const TransientCardFrustum &frustum,
    const idDrawVert *verts, const triIndex_t *indices, int numVerts, int numIndices,
    const gpu::Affine *affine, const gpu::Affine *joints, uint32_t jointCount, bool weapon,
    CardInput input, float depthHack, const TransientCardViewPolicy &viewPolicy,
    CardParticleStage source, UnifiedShadingCache &shading, UnifiedShadingAppend &append) {
  const auto &camera = frustum.camera;
  const auto deform = material.Deform();
  const bool nativeParticles = input != CardInput::Mesh;
  const bool posed = joints && deform == DFRM_NONE;
  // Registered undeformed rigid effects use authored indices, including
  // shared vertices. Particle batches still require independent native quads.
  const bool rigidMesh = affine && !joints && !nativeParticles && deform == DFRM_NONE;
  const bool indexedMesh = posed || rigidMesh;
  const bool lit = HasTransientInteraction(material) && (nativeParticles || indexedMesh);
  if (!verts || !indices || numVerts <= 0 || numIndices <= 0 ||
      (indexedMesh ? numIndices%3 != 0 : numVerts%4 != 0 || numIndices != numVerts/4*6) ||
      !material.IsDrawn() || material.HasGui() || material.GetEntityGui() || material.HasSubview() ||
      material.GetSort() <= SS_GUI || material.GetSort() >= SS_POST_PROCESS ||
      material.TestMaterialFlag(MF_DEFAULTED | MF_POLYGONOFFSET) || material.Spectrum() ||
      material.GetNumRegisters() > MAX_EXPRESSION_REGISTERS ||
      parms.timeGroup < 0 || parms.timeGroup >= 2) return;
  const bool snapshot = input == CardInput::ParticleSnapshot;
  const size_t available = snapshot ? TransientCardFrame::ParticleVertexLimit - frame.particleVertices
      : TransientCardFrame::MeshVertexLimit - (frame.vertices.size() - frame.particleVertices);
  if (!available || (rigidMesh && (size_t(numVerts) > TransientCardFrame::MeshVertexLimit ||
      size_t(numIndices) > available))) return;
  if (nativeParticles) {
    if (deform != DFRM_NONE && !(input == CardInput::ParticleSnapshot &&
        deform == DFRM_SPRITE && !r_skipDeforms.GetBool())) return;
  } else if (!indexedMesh && (r_skipDeforms.GetBool() ||
      (deform != DFRM_SPRITE && deform != DFRM_TUBE && deform != DFRM_FLARE))) return;
  if (deform==DFRM_FLARE && (joints || numVerts!=4)) return;

  using Card = TransientCardFrame;
  const idVec3 origin(camera.origin[0],camera.origin[1],camera.origin[2]);
  const idVec3 forward(camera.axes[0][0],camera.axes[0][1],camera.axes[0][2]);
  const idVec3 left(camera.axes[1][0],camera.axes[1][1],camera.axes[1][2]);
  const idVec3 up(camera.axes[2][0],camera.axes[2][1],camera.axes[2][2]);
  const float time = view.time[parms.timeGroup]*.001f;
  float inputs[MAX_ENTITY_SHADER_PARMS];
  std::copy_n(parms.shaderParms, MAX_ENTITY_SHADER_PARMS, inputs);
  if (parms.referenceShader && !EvaluateReferenceShaderRgb(*parms.referenceShader, inputs,
      view.shaderParms, time, parms.referenceSound)) return;
  std::array<float, MAX_EXPRESSION_REGISTERS> regs{};
  if (material.CleanEvaluateRegisters(regs.data(),inputs,view.shaderParms,
      time,parms.referenceSound,1024) != CleanMaterialEvalStatus::Complete) return;

  using EvaluatedStage = CardCaptureScratch::EvaluatedStage;
  auto &active=scratch.active;
  active.clear();
  const auto stageMatrix = [&](const textureStage_t &texture, float (&matrix)[2][3]) {
    if (!texture.hasMatrix) return true;
    for (int row=0;row<2;++row) {
      for (int col=0;col<3;++col) {
        matrix[row][col] = regs[texture.matrix[row][col]];
        if (!std::isfinite(matrix[row][col])) return false;
      }
      if (std::abs(matrix[row][2])>40.f) matrix[row][2] -= std::trunc(matrix[row][2]);
    }
    return true;
  };
  const uint32_t cull = material.GetCullType()==CT_BACK_SIDED ? Card::Back :
      (material.GetCullType()==CT_FRONT_SIDED || material.ShouldCreateBackSides() ? Card::Front : 0u);
  if (lit && !r_skipTranslucent.GetBool()) {
    using Image = native_frontend::Image;
    EvaluatedStage bump{};
    bool haveBump = false;
    bool haveLobeVertexMode = false;
    stageVertexColor_t vertexMode = SVC_IGNORE;
    for (int i=0; i<material.GetNumStages(); ++i) {
      const auto &stage = *material.GetStage(i);
      if (stage.lighting == SL_AMBIENT || stage.lighting == SL_COVERAGE ||
          regs[stage.conditionRegister] == 0.f) continue;
      const bool normal = stage.lighting == SL_BUMP;
      const bool diffuse = stage.lighting == SL_DIFFUSE;
      if (!normal && !diffuse && stage.lighting != SL_SPECULAR) return;
      auto *image = stage.texture.image;
      if (!image || stage.newStage || stage.stencilStage || stage.privatePolygonOffset ||
          stage.hasAlphaTest || stage.texture.texgen != TG_EXPLICIT ||
          stage.texture.dynamic != DI_STATIC || stage.texture.cinematic || stage.texture.videoMap) return;
      // A black interaction contributes nothing. In particular, a zeroed
      // built-in white diffuse must not require a resident image just to
      // draw the following specular stage.
      if (!normal && regs[stage.color.registers[0]] == 0.f &&
          regs[stage.color.registers[1]] == 0.f && regs[stage.color.registers[2]] == 0.f) continue;
      const auto repeat = image->GetDeclaredRepeat();
      if (repeat != TR_REPEAT && repeat != TR_CLAMP && repeat != TR_CLAMP_TO_ZERO) return;
      float matrix[2][3] = {{1,0,0},{0,1,0}};
      if (!stageMatrix(stage.texture,matrix)) return;
      if (normal) {
        bump.bumpAddress = repeat == TR_REPEAT ? Card::Repeat : repeat == TR_CLAMP_TO_ZERO ? Card::BlackBorder : 0;
        bump.bumpS = {matrix[0][0], matrix[0][1], matrix[0][2], 0.f};
        bump.bumpT = {matrix[1][0], matrix[1][1], matrix[1][2], 0.f};
        bump.bumpImage = UINT32_MAX;
        if (image != globalImages->flatNormalMap) {
          const auto tex = shading.ResolveImage(image,Image::Usage::Normal,Image::Encoding::NormalWY,
              append,repeat == TR_CLAMP_TO_ZERO);
          if (!tex.valid) return;
          bump.bumpImage = tex.bindlessIndex;
        }
        haveBump = true;
        haveLobeVertexMode = false;
        continue;
      }
      // A lobe uses the immediately preceding active native bump stage. The
      // stock interaction sum is additive, so splitting its lobes preserves order.
      if (!haveBump || (haveLobeVertexMode && vertexMode != stage.vertexColor)) return;
      vertexMode = stage.vertexColor;
      haveLobeVertexMode = true;
      const auto usage = diffuse ? Image::Usage::Diffuse : Image::Usage::Specular;
      auto tex = shading.ResolveImage(image,usage,diffuse ? Image::Encoding::YCoCg : Image::Encoding::Rgba,
          append,repeat == TR_CLAMP_TO_ZERO);
      if (!tex.valid && diffuse)
        tex = shading.ResolveImage(image,usage,Image::Encoding::Rgba,append,repeat == TR_CLAMP_TO_ZERO);
      if (!tex.valid) return;
      EvaluatedStage lobe = bump;
      lobe.image = tex.bindlessIndex;
      lobe.flags = diffuse ? Card::LitDiffuse : Card::LitSpecular;
      if (tex.encoding == Image::Encoding::YCoCg) lobe.flags |= Card::DiffuseYCoCg;
      if (repeat == TR_REPEAT) lobe.flags |= Card::Repeat;
      if (repeat == TR_CLAMP_TO_ZERO) lobe.flags |= Card::BlackBorder;
      // Generated particles have no separate native backside mesh.
      lobe.flags |= (weapon ? Card::Weapon : 0u) |
          (nativeParticles && material.ShouldCreateBackSides() ? 0u : cull);
      lobe.vertexColor = stage.vertexColor;
      lobe.alphaTest = -1.f;
      lobe.stageAlpha = 1.f;
      for (int channel=0;channel<3;++channel) {
        const float value = regs[stage.color.registers[channel]];
        if (!std::isfinite(value)) return;
        lobe.color[channel] = std::clamp(value,0.f,1.f);
      }
      lobe.color[3] = 1.f;
      for (int row=0;row<2;++row) std::copy_n(matrix[row],3,lobe.uv[row]);
      active.push_back(lobe);
    }
  }
  const bool calibratedEmission = viewPolicy.Calibrate(material.GetName(), source);
  bool localAlphaMask = false;
  for (int i=0; i<material.GetNumStages(); ++i) {
    const auto &stage = *material.GetStage(i);
    if (lit && stage.lighting != SL_AMBIENT) continue;
    if (regs[stage.conditionRegister] == 0.f || !std::isfinite(regs[stage.conditionRegister]))
      continue;
    const uint64_t blend = stage.drawStateBits & (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS);
    const bool add = blend == (GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE);
    const bool alphaAdd = blend == (GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE);
    const bool alpha = blend == (GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA);
    const uint64_t mask = stage.drawStateBits & (GLS_COLORMASK | GLS_ALPHAMASK);
    const bool inverse = blend == (GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE_MINUS_SRC_COLOR);
    const bool writeMask = blend == (GLS_SRCBLEND_ONE | GLS_DSTBLEND_ZERO) && mask == GLS_COLORMASK;
    const bool dstAlphaAdd = blend == (GLS_SRCBLEND_DST_ALPHA | GLS_DSTBLEND_ONE);
    constexpr uint64_t unsupported = GLS_BLENDOP_BITS | GLS_OVERRIDE | GLS_POLYMODE_LINE |
        GLS_STENCIL_FUNC_BITS | GLS_STENCIL_OP_BITS | GLS_POLYGON_OFFSET;
    if (blend == (GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE) &&
        !mask && !(stage.drawStateBits & unsupported) && !stage.newStage && !stage.stencilStage) continue;
    if ((!add && !alphaAdd && !alpha && !inverse && !writeMask && !dstAlphaAdd) ||
        (mask && !writeMask && !(dstAlphaAdd && mask == GLS_ALPHAMASK)) ||
        (stage.drawStateBits & unsupported) ||
        stage.lighting != SL_AMBIENT || stage.texture.texgen != TG_EXPLICIT ||
        stage.texture.dynamic != DI_STATIC || stage.texture.cinematic || stage.texture.videoMap ||
        !stage.texture.image || stage.newStage || stage.stencilStage ||
        stage.privatePolygonOffset != 0.f) return;
    // All quads run the mask stage before any reader. Require identical
    // geometry/depth coverage, including on a texel whose mask value is zero.
    if (writeMask && (!active.empty() || material.Coverage()!=MC_TRANSLUCENT || stage.hasAlphaTest ||
        (stage.drawStateBits & GLS_DEPTHFUNC_BITS)!=GLS_DEPTHFUNC_LESS)) return;
    if (dstAlphaAdd && (!localAlphaMask || stage.hasAlphaTest ||
        (stage.drawStateBits & GLS_DEPTHFUNC_BITS)!=GLS_DEPTHFUNC_LESS)) return;
    // ParseBlend replaces earlier blend factors and masks. A lone alpha
    // writer followed only by ONE,ONE has no local reader and no RGB effect.
    // Discard that write before texture binding, never a DST_ALPHA chain.
    if (writeMask && i == 0 && material.GetNumStages() == 2) {
      const auto &next = *material.GetStage(1);
      constexpr uint64_t state = GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS | GLS_COLORMASK | GLS_ALPHAMASK;
      if ((next.drawStateBits & state) == (GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE)) continue;
    }
    if (localAlphaMask && !dstAlphaAdd) return;
    localAlphaMask |= writeMask;
    float alphaTest = -1.f;
    if (stage.hasAlphaTest) {
      alphaTest = regs[stage.alphaTestRegister];
      if (!std::isfinite(alphaTest)) return;
    }
    std::array<float,4> stageColor;
    for (int c=0;c<4;++c) stageColor[c] = regs[stage.color.registers[c]];
    if (!std::all_of(stageColor.begin(),stageColor.end(),[](float value){return std::isfinite(value);}))
      return;
    for (auto &value : stageColor) value = std::clamp(value,0.f,1.f);
    if ((add || alphaAdd || inverse) && stageColor[0]==0.f && stageColor[1]==0.f && stageColor[2]==0.f)
      continue;
    if ((alpha || alphaAdd || stage.hasAlphaTest) && stageColor[3]==0.f) continue;

    using Image = native_frontend::Image;
    const auto repeat = stage.texture.image->GetDeclaredRepeat();
    const auto tex = shading.ResolveImage(stage.texture.image,Image::Usage::Emission,Image::Encoding::Rgba,
        append,repeat == TR_CLAMP_TO_ZERO);
    if (!tex.valid) return;
    float matrix[2][3] = {{1,0,0},{0,1,0}};
    if (!stageMatrix(stage.texture,matrix)) return;

    uint32_t flags = alpha ? uint32_t(Card::Alpha) : (alphaAdd ? uint32_t(Card::AlphaAdd) : 0u);
    if (inverse) flags |= Card::InverseRgb;
    if (writeMask) flags |= Card::WriteMaskAlpha;
    if (dstAlphaAdd) flags |= Card::DstAlphaAdd;
    if (calibratedEmission && (add || alphaAdd || dstAlphaAdd)) flags |= Card::CalibratedEmission;
    if (mask == GLS_ALPHAMASK) flags |= Card::PreserveAlpha;
    if (stage.hasAlphaTest) flags |= Card::AlphaTest;
    if (repeat == TR_REPEAT) flags |= Card::Repeat;
    if (repeat == TR_CLAMP_TO_ZERO) flags |= Card::BlackBorder;
    if (weapon) flags |= Card::Weapon;
    flags |= cull;
    active.push_back({stageColor,{{matrix[0][0],matrix[0][1],matrix[0][2]},
        {matrix[1][0],matrix[1][1],matrix[1][2]}},tex.bindlessIndex,flags,stage.vertexColor,alphaTest,stageColor[3]});
  }
  if (active.empty() || (localAlphaMask && active.size()==1)) return;
  if (std::any_of(active.begin(),active.end(),[](const EvaluatedStage &stage) {
        return (stage.flags & (Card::InverseRgb | Card::WriteMaskAlpha | Card::DstAlphaAdd))!=0;
      }))
    for (auto &stage : active) stage.flags |= Card::Extended;

  const auto appendDraw = [&](const EvaluatedStage &stage,const idDrawVert *vertices,
      const triIndex_t *order,int count,float batchDepth) {
    frame.draws.push_back({uint32_t(frame.vertices.size()),uint32_t(count),stage.image,stage.flags,
        material.GetSort(),batchDepth,depthHack,stage.alphaTest,stage.stageAlpha,
        stage.bumpImage,stage.bumpAddress,stage.bumpS,stage.bumpT});
    const bool lobe = (stage.flags & (Card::LitDiffuse | Card::LitSpecular)) != 0;
    for (int i=0;i<count;++i) {
      const auto &v=vertices[order[i]];
      auto &target=frame.vertices.emplace_back();
      target.position={v.xyz.x,v.xyz.y,v.xyz.z};
      const auto uv=v.GetTexCoord();
      for (int row=0;row<2;++row) target.uv[row]=stage.uv[row][0]*uv.x+stage.uv[row][1]*uv.y+stage.uv[row][2];
      for (int c=0;c<4;++c) {
        const float color=posed ? 1.f : v.color[c]/255.f; // MD5 stores joint indices in color.
        target.color[c]=stage.color[c]*(stage.vertexColor==SVC_IGNORE ? 1.f :
            (stage.vertexColor==SVC_INVERSE_MODULATE ? 1.f-color : color));
      }
      if (lobe) {
        const auto n = v.GetNormal();
        const auto t = v.GetTangent();
        target.normal = {n.x,n.y,n.z};
        target.tangent = {t.x,t.y,t.z};
        target.handedness = v.GetBiTangentSign();
        target.bumpUv = {uv.x,uv.y};
        for (int axis=0;axis<3;++axis) {
          frame.litMins[axis] = frame.hasLitGeometry ?
              std::min(frame.litMins[axis],v.xyz[axis]) : v.xyz[axis];
          frame.litMaxs[axis] = frame.hasLitGeometry ?
              std::max(frame.litMaxs[axis],v.xyz[axis]) : v.xyz[axis];
        }
        frame.hasLitGeometry = true;
      }
    }
  };
  if (indexedMesh) {
    if (parms.modelDepthHack != 0.f && !weapon) return;
    if (size_t(numIndices) * active.size() > available ||
        active.size() > Card::DrawLimit-frame.draws.size() ||
        !std::all_of(indices,indices+numIndices,[&](triIndex_t i) { return i<numVerts; })) return;
    auto &vertices=scratch.vertices;
    vertices.assign(verts,verts+numVerts);
    float depth = 0.f;
    for (auto &v : vertices) {
      idVec3 position = v.xyz, normal, tangent;
      const auto rotate = [](const gpu::Affine &transform, const idVec3 &direction) {
        return idVec3(idVec3(transform.row0[0],transform.row0[1],transform.row0[2])*direction,
            idVec3(transform.row1[0],transform.row1[1],transform.row1[2])*direction,
            idVec3(transform.row2[0],transform.row2[1],transform.row2[2])*direction);
      };
      if (posed) {
        const idVec3 n = v.GetNormal(), t = v.GetTangent();
        position.Zero();
        normal.Zero();
        tangent.Zero();
        for (int k=0;k<4;++k) {
          if (!v.color2[k]) continue;
          const uint32_t joint = v.color[k];
          if (joint >= jointCount) return;
          const float weight = v.color2[k]/255.f;
          position += weight * CardTransform(joints[joint],v.xyz);
          if (lit) {
            normal += weight * rotate(joints[joint],n);
            tangent += weight * rotate(joints[joint],t);
          }
        }
      } else if (lit) {
        normal = v.GetNormal();
        tangent = v.GetTangent();
      }
      v.xyz = CardTransform(*affine,position);
      if (lit) {
        normal = rotate(*affine,normal);
        tangent = rotate(*affine,tangent);
        normal.Normalize();
        tangent.Normalize();
        v.SetNormal(normal);
        const float sign = v.GetBiTangentSign();
        v.SetTangent(tangent);
        v.SetBiTangentSign(sign);
      }
      depth += (v.xyz-origin)*forward;
    }
    if (!std::isfinite(depth) || !frustum.Intersects(numVerts,[&](int i) { return vertices[i].xyz; })) return;
    for (const auto &stage : active) appendDraw(stage,vertices.data(),indices,numIndices,depth/numVerts);
    return;
  }
  if (deform==DFRM_FLARE) {
    if (active.size()>Card::DrawLimit-frame.draws.size() ||
        active.size()*NativeFlareIndexCount>available ||
        !std::all_of(indices,indices+6,[](triIndex_t i) { return i<4; })) return;
    std::array<idDrawVert,4> quad;
    std::copy_n(verts,quad.size(),quad.begin());
    if (affine) for (auto &v : quad) v.xyz=CardTransform(*affine,v.xyz);
    alignas(16) idDrawVert flare[NativeFlareVertexCount];
    const float spread=regs[material.GetDeformRegister(0)]*r_flareSize.GetFloat();
    if (!std::isfinite(spread)) return;
    const auto *order=R_DeformFlareQuad(quad.data(),indices,origin,spread,flare);
    if (!order || !frustum.Intersects(NativeFlareVertexCount,[&](int i) { return flare[i].xyz; })) return;
    float depth=0.f;
    for (const auto &v : quad) depth+=((v.xyz-origin)*forward)*.25f;
    if (!std::isfinite(depth)) return;
    for (const auto &stage : active) appendDraw(stage,flare,order,NativeFlareIndexCount,depth);
    return;
  }

  using Quad = CardCaptureScratch::Quad;
  // Pure additive quads in a native surface share texture, sort depth and
  // stage constants. Keep individual draws for local lighting and alpha masks.
  const bool batch = snapshot && !lit && std::all_of(active.begin(),active.end(),[](const EvaluatedStage &s) {
    return !(s.flags & (Card::Alpha | Card::AlphaAdd | Card::Extended));
  });
  const size_t stagesLeft = (Card::DrawLimit-frame.draws.size())/active.size();
  if (!stagesLeft) return;
  const size_t uploadLimit = available/6/active.size();
  const size_t quadLimit = batch ? uploadLimit : std::min(stagesLeft,uploadLimit);
  if (!quadLimit) return;
  auto &visible=scratch.visible;
  visible.clear();
  float batchDepth = 0.f;
  for (int first=0; first<numVerts; first+=4) {
    Quad pending{};
    auto &quad = pending.verts;
    auto &order = pending.order;
    std::copy_n(verts+first,quad.size(),quad.begin());
    const auto *source = indices + (first/4)*6;
    if (!std::all_of(source,source+6,[&](triIndex_t index) {
        return index >= unsigned(first) && index < unsigned(first+4);
      })) continue;
    for (size_t i=0; i<order.size(); ++i) order[i] = source[i]-first;
    if (affine) {
      bool valid = true;
      for (auto &v : quad) {
        const auto bind = v.xyz;
        if (joints) {
          v.xyz.Zero();
          for (size_t k=0; k<4; ++k) {
            if (!v.color2[k]) continue;
            if (v.color[k]>=jointCount) { valid=false; break; }
            v.xyz += CardTransform(joints[v.color[k]], bind) * (v.color2[k]/255.f);
          }
        }
        v.xyz = CardTransform(*affine,v.xyz);
      }
      if (!valid) continue;
    }
    if (deform == DFRM_SPRITE) {
      R_DeformSpriteQuad(quad.data(),left,up);
      order = {0,1,2,0,2,3};
    } else if (deform == DFRM_TUBE) {
      R_DeformTubeQuad(quad.data(),order.data(),origin);
    }

    if (!frustum.Intersects(4,[&](int i) { return quad[i].xyz; })) continue;
    float depth = 0.f;
    for (const auto &vertex : quad) depth += ((vertex.xyz-origin)*forward) * .25f;
    if (!std::isfinite(depth)) continue;
    if (visible.size() == quadLimit) break;
    if (lit) {
      // Use the native indexed geometry and UVs to reproduce particle tangent
      // frames. This scratch surface never aliases live smoke/model storage.
      srfTriangles_t temporary;
      memset(&temporary,0,sizeof(temporary)); // The descriptor has an empty constructor.
      temporary.verts = quad.data();
      temporary.indexes = order.data();
      temporary.numVerts = int(quad.size());
      temporary.numIndexes = int(order.size());
      R_DeriveTangents(&temporary);
    }
    batchDepth += depth;
    visible.push_back(pending);
  }
  if (visible.empty()) return;
  batchDepth /= float(visible.size());

  // Raster submits all triangles of a surface for each material stage.
  // Give the entire surface one sort key so the sort cannot interleave its stages.
  const size_t firstVertex = frame.vertices.size();
  for (const auto &stage : active) {
    const size_t first = frame.draws.size();
    for (const auto &quad : visible) {
      appendDraw(stage,quad.verts.data(),quad.order.data(),6,batchDepth);
      if (batch && frame.draws.size() > first+1) {
        frame.draws[first].vertexCount += 6;
        frame.draws.pop_back();
      }
    }
  }
  if (snapshot) frame.particleVertices += frame.vertices.size()-firstVertex;
}

static void CaptureSurfaceParticles(CardCaptureScratch &scratch,TransientCardFrame &frame,const idMaterial &material,
    const renderEntity_t &parms,const renderView_t &view,const TransientCardFrustum &frustum,
    const idDrawVert *verts,const triIndex_t *indices,int numVerts,int numIndices,
    const gpu::Affine &affine,const gpu::Affine *joints,uint32_t jointCount,bool weapon,
    idBounds bounds,unsigned &particleBudget,unsigned &sourceBudget,
    const TransientCardViewPolicy &viewPolicy, UnifiedShadingCache &shading,UnifiedShadingAppend &append) {
  if (r_skipParticles.GetBool() || r_skipDeforms.GetBool() || !particleBudget ||
      !verts || !indices || numVerts<=0 || numIndices<=0 || numIndices%3 ||
      unsigned(numIndices/3)>sourceBudget || unsigned(numVerts)>sourceBudget*3 ||
      parms.timeGroup<0 || parms.timeGroup>=2) return;
  const auto *decl=static_cast<const idDeclParticle*>(material.GetDeformDecl());
  if (!material.IsDrawn() || !decl) return;

  if (!bounds.IsCleared() && !decl->bounds.IsCleared()) {
    // Source and particle bounds are both owner-local. Expand on all axes
    // by the largest particle displacement to allow for the triangle basis.
    idVec3 extent;
    for (int axis=0;axis<3;++axis)
      extent[axis]=std::max(std::abs(decl->bounds[0][axis]),std::abs(decl->bounds[1][axis]));
    bounds.ExpandSelf(extent.Length());
    if (!frustum.Intersects(8,[&](int i) {
          return CardTransform(affine,idVec3(bounds[i&1].x,bounds[(i>>1)&1].y,bounds[(i>>2)&1].z));
        })) return;
  }
  sourceBudget-=unsigned(numIndices/3);
  if (!std::all_of(indices,indices+numIndices,[&](triIndex_t i) { return i<numVerts; })) return;
  alignas(16) idJointMat posedJoints[256];
  if (joints) {
    jointCount=std::min(jointCount,256u);
    for (uint32_t i=0;i<jointCount;++i) {
      std::copy_n(joints[i].row0,4,posedJoints[i].ToFloatPtr());
      std::copy_n(joints[i].row1,4,posedJoints[i].ToFloatPtr()+4);
      std::copy_n(joints[i].row2,4,posedJoints[i].ToFloatPtr()+8);
    }
    for (int i=0;i<numVerts;++i)
      for (unsigned k=0;k<4;++k) if (verts[i].color[k]>=jointCount) return;
  }
  srfTriangles_t source{};
  source.numVerts=numVerts;
  source.numIndexes=numIndices;
  source.verts=const_cast<idDrawVert*>(verts);
  source.indexes=const_cast<triIndex_t*>(indices);
  struct State {
    CardCaptureScratch &scratch;
    TransientCardFrame &frame;
    const renderEntity_t &parms;
    const renderView_t &view;
    const TransientCardFrustum &frustum;
    const gpu::Affine &affine;
    bool weapon;
    const TransientCardViewPolicy &viewPolicy;
    const idDeclParticle &particle;
    UnifiedShadingCache &shading;
    UnifiedShadingAppend &append;
  } state{scratch,frame,parms,view,frustum,affine,weapon,viewPolicy,*decl,shading,append};
  R_EmitSurfaceParticles(source,joints ? posedJoints : nullptr,parms,view,*decl,
      material.Deform()==DFRM_PARTICLE,&particleBudget,&state,
      [](void *ctx,const idParticleStage &stage,const idDrawVert *v,int nv,const triIndex_t *ix,int ni) {
        auto &state=*static_cast<State*>(ctx);
        int ordinal = 0;
        for (; ordinal < state.particle.stages.Num(); ++ordinal)
          if (state.particle.stages[ordinal] == &stage) break;
        const auto source = CardSourceStage(&state.particle, ordinal, stage.material);
        CaptureTransientSurface(state.scratch,state.frame,*stage.material,state.parms,state.view,state.frustum,
            v,ix,nv,ni,&state.affine,nullptr,0,state.weapon,CardInput::GeneratedQuad,0.f,state.viewPolicy,source,
            state.shading,state.append);
      });
}

static std::shared_ptr<TransientCardFrame> PrepareTransientCards(idRenderWorldLocal &world,
    const CompiledWorldPublication &compiled,const renderView_t &view, const NativeCameraSnapshot &camera, const UnifiedSkinnedFrameUpdate *skin,
    UnifiedShadingCache &shading, UnifiedShadingAppend &append) {
  TransientCardFrame frame;
  CardCaptureScratch scratch;
  frame.nativeNear = r_znear.GetFloat() * (view.cramZNear ? .25f : 1.f);
  const TransientCardFrustum frustum{camera};
  const auto &viewPolicy = LoadCardViewPolicy(compiled.map->snapshot.stamp.world);
  unsigned particleBudget=TransientCardFrame::ParticleQuadLimit;
  unsigned sourceBudget=4*TransientCardFrame::DrawLimit;
  const auto capture = [&](const idMaterial &material,const renderEntity_t &parms,
      const idDrawVert *verts,const triIndex_t *indices,int nv,int ni,const gpu::Affine &affine,
      const gpu::Affine *joints,uint32_t jointCount,bool weapon,const idBounds &bounds) {
    if (HasSurfaceParticleDeform(material))
      CaptureSurfaceParticles(scratch,frame,material,parms,view,frustum,verts,indices,nv,ni,affine,joints,jointCount,
          weapon,bounds,particleBudget,sourceBudget,viewPolicy,shading,append);
    else
      CaptureTransientSurface(scratch,frame,material,parms,view,frustum,verts,indices,nv,ni,&affine,joints,jointCount,
          weapon,CardInput::Mesh,0.f,viewPolicy,{},shading,append);
  };
  for (const auto handle : unifiedRigid->table.CardOwners()) {
    const auto *def=world.ReadCleanEntityDef(int(handle));
    if (!def) continue;
    const auto &parms=def->ReadCleanParms();
    if ((parms.allowSurfaceInViewID && parms.allowSurfaceInViewID!=view.viewID) ||
        (parms.suppressSurfaceInViewID && parms.suppressSurfaceInViewID==view.viewID) ||
        parms.modelDepthHack!=0.f || parms.weaponDepthHack) continue;
    gpu::Affine affine;
    const auto *model=unifiedRigid->table.FindCardOwner(int(handle),parms.hModel,unifiedRigid->cache,affine);
    const auto *source=dynamic_cast<const idRenderModelStatic*>(parms.hModel);
    if (!model || !source) continue;
    for (const auto &card : model->cardSurfaces) {
      if (card.material->CleanMutationVersion()!=card.revision || int(card.ordinal)>=source->NumSurfaces())
        continue;
      const auto mesh=source->ReadCleanSurface(int(card.ordinal)).Geometry();
      if (mesh && card.material->Deform() == DFRM_NONE) {
        const auto bounds = mesh.Bounds();
        if (!bounds.IsCleared() && !frustum.Intersects(8,[&](int i) {
          return CardTransform(affine,idVec3(bounds[i&1].x,bounds[(i>>1)&1].y,bounds[(i>>2)&1].z));
        })) continue;
      }
      if (mesh) capture(*card.material,parms,mesh.Vertices(),mesh.Indices(),
          mesh.NumVerts(),mesh.NumIndexes(),affine,nullptr,0,false,mesh.Bounds());
    }
  }
  if (skin) for (const auto &slot : skin->cardPoses) {
    const auto *def = world.ReadCleanEntityDef(int(slot.entityHandle));
    if (!def) continue;
    for (const auto &card : slot.variant->cards) {
      if (card.material->CleanMutationVersion()!=card.materialRevision) continue;
      capture(*card.material,def->ReadCleanParms(),card.vertices.data(),card.indices.data(),
          int(card.vertices.size()),int(card.indices.size()),slot.transform,
          skin->cardJoints.data()+slot.jointOffset,slot.jointCount,slot.isViewmodel,def->ReadCleanParms().bounds);
    }
  }
  if (gameLocal.smokeParticles) {
    if (const auto *smoke = gameLocal.smokeParticles->CleanViewSmoke(view)) {
      const auto *model = static_cast<const idRenderModelStatic*>(smoke->hModel);
      for (int i=0;i<model->NumSurfaces();++i) {
        const auto surface = model->ReadCleanSurface(i);
        const auto mesh = surface.Geometry();
        if (surface.Shader() && mesh) CaptureTransientSurface(scratch,frame,*surface.Shader(),*smoke,view,frustum,
            mesh.Vertices(),mesh.Indices(),mesh.NumVerts(),mesh.NumIndexes(),
            nullptr,nullptr,0,false,CardInput::ParticleSnapshot,0.f,viewPolicy,{},shading,append);
      }
    }
  }
  // Continuous generators use private snapshots without invoking entity callbacks.
  for (const auto handle : unifiedRigid->table.ParticleOwners()) {
    if (frame.draws.size()==TransientCardFrame::DrawLimit) break;
    const auto *def = world.ReadCleanEntityDef(int(handle));
    if (!def) continue;
    const auto &parms = def->ReadCleanParms();
    auto *model=parms.hModel;
    const auto *prt=dynamic_cast<const idRenderModelPrt *>(model);
    const bool quadModel=dynamic_cast<const idRenderModelBeam *>(model) ||
        dynamic_cast<const idRenderModelSprite *>(model);
    if ((!prt && !quadModel) || (prt && (!particleBudget || r_skipParticles.GetBool())) ||
        parms.callback || parms.joints || parms.timeGroup < 0 || parms.timeGroup >= 2 ||
        (parms.allowSurfaceInViewID && parms.allowSurfaceInViewID != view.viewID) ||
        (parms.suppressSurfaceInViewID && parms.suppressSurfaceInViewID == view.viewID)) continue;
    const auto affine=CardAffine(parms);
    const auto bounds=quadModel ? model->Bounds(&parms) : parms.bounds;
    if (!bounds.IsCleared() && !frustum.Intersects(8,[&](int corner) {
          const idVec3 p(bounds[corner&1].x,bounds[(corner>>1)&1].y,bounds[(corner>>2)&1].z);
          return parms.origin + p * parms.axis;
        })) continue;

    const auto forward = view.viewaxis[0];
    const float originDepth = (parms.origin-view.vieworg)*forward;
    // Raster subtracts this value from clip Z, before division by W.
    const float depthHack = originDepth > frame.nativeNear ?
        (prt ? prt->DepthHack() : 0.f) * (.001f + frame.nativeNear/originDepth) : 0.f;
    if (!std::isfinite(depthHack)) continue;
    if (quadModel && !particleBudget) continue;
    if (quadModel) --particleBudget;
    viewDef_t nativeView{};
    nativeView.renderView=view;
    const std::unique_ptr<idRenderModel> snapshot(prt ? prt->InstantiateParticles(&parms,&view,nullptr,&particleBudget)
        : model->InstantiateDynamicModel(&parms,&nativeView,nullptr));
    if (!snapshot) continue;
    const auto *particles = static_cast<const idRenderModelStatic *>(snapshot.get());
    const auto *decl = prt ? prt->CleanParticleDecl() : nullptr;
    for (int i=0; i<particles->NumSurfaces(); ++i) {
      const auto surface = particles->ReadCleanSurface(i);
      const auto *authored = surface.Shader();
      const auto *material = authored ? R_RemapShaderBySkin(authored,parms.customSkin,parms.customShader) : nullptr;
      const auto mesh = surface.Geometry();
      if (material && mesh) CaptureTransientSurface(scratch,frame,*material,parms,view,frustum,
          mesh.Vertices(),mesh.Indices(),mesh.NumVerts(),mesh.NumIndexes(),
          &affine,nullptr,0,parms.weaponDepthHack,
          prt ? CardInput::ParticleSnapshot : CardInput::GeneratedQuad,depthHack,viewPolicy,
          CardSourceStage(decl,surface.Id(),authored),shading,append);
    }
  }
  for (const auto &card : compiled.areaCards) {
    if (frame.draws.size()==TransientCardFrame::DrawLimit) break;
    const auto *def=world.ReadCleanEntityDef(card.slot);
    if (def!=card.owner || !def || !def->CleanOwnedAreaInputs()) continue;
    const auto &parms=def->ReadCleanParms();
    if (parms.hModel!=card.model || card.material->CleanMutationVersion()!=card.revision) continue;
    const auto surface=NativeSurface(card.model,card.ordinal);
    const auto mesh=surface.Geometry();
    if (surface.Shader()==card.material && mesh)
      capture(*card.material,parms,mesh.Vertices(),mesh.Indices(),mesh.NumVerts(),mesh.NumIndexes(),
          CardAffine(parms),nullptr,0,false,mesh.Bounds());
  }
  if (frame.draws.empty()) return {};
  std::stable_sort(frame.draws.begin(),frame.draws.end(),[](const auto &a,const auto &b) {
    if (a.sort != b.sort) return a.sort < b.sort;
    return a.depth > b.depth;
  });
  return std::make_shared<TransientCardFrame>(std::move(frame));
}
