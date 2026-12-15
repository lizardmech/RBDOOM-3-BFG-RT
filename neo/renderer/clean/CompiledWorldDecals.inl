// SPDX-License-Identifier: GPL-3.0-or-later
// Cold native cards. Projected model decals have a separate register owner.
namespace {
using decal_geometry::Chart;
using decal_geometry::Point;
using decal_geometry::Polygon;
using decal_geometry::Triangle;
constexpr double kMaxCardSeparation = 2.0;
constexpr double kThinCardSeparation = 0.25;
using decal_geometry::MaxCardBackings;
constexpr uint32_t kMaxCardOverlaps = 16;
constexpr uint32_t kMaxCardClipEdges = 16;
constexpr double kCardAreaEpsilon = 1.e-7;
constexpr uint32_t kMaxDecalCharts = gpu::WorldScreenFirstChart - 1u;
constexpr uint32_t kDecalLayersPerBlock = 16;
// Cold input is not a GPU chart ID. A tessellated source can consume hundreds
// of triangles but share receivers with many other layers. Allocate on demand.
constexpr uint32_t kMaxCardSourceTriangles = 16384;
constexpr size_t kMaxLooseReceiverTriangles = 4096;
static idCVar r_PTliquidpools("r_PTliquidpools","0",CVAR_RENDERER | CVAR_ARCHIVE | CVAR_BOOL,
    "Publish supported wet decal inputs on existing PT receivers at map load");
static_assert(kMaxDecalCharts < (1u << 12));

enum class CardOperation : uint32_t { LitDiffuse, Filter, InverseFilter, Add, AlphaOver, AlphaAdd };

bool CardUsesSourceAlpha(CardOperation op) {
  return op==CardOperation::AlphaOver || op==CardOperation::AlphaAdd;
}

bool CardAddsRadiance(CardOperation op) {
  return op==CardOperation::Add || CardUsesSourceAlpha(op);
}

struct LiquidPoolRecipe {
  const shaderStage_t *pigment = nullptr;
  const shaderStage_t *mask = nullptr;
  const shaderStage_t *reflection = nullptr;
  explicit operator bool() const { return pigment && mask && reflection; }
};

struct CardStage {
  const idImage *image = nullptr;
  CardOperation operation = CardOperation::LitDiffuse;
  bool thin = false;
  bool wetReflectionOmitted = false;
  const idImage *wetMask = nullptr;
  bool wetOnly = false;
  float sort = 0;
  std::array<float,4> literal{0,0,0,1};
  std::array<int,4> parms{-1,-1,-1,-1};
};

bool ReadCardLiteral(const idMaterial &material,int reg,float &value) {
  if (reg < 0 || reg >= material.GetNumRegisters()) return false;
  if (const auto *regs=material.ConstantRegisters()) value=regs[reg];
  else if (!material.ReadLiteralRegister(reg,value)) return false;
  return std::isfinite(value);
}

// Keep the stock dry parser independent. The optional film can use a
// separately authored mask or decal sort without changing baseline dry cards.
LiquidPoolRecipe ReadLiquidPoolRecipe(const idMaterial &material) {
  if (!material.CleanMutationComplete() || material.GetState()!=DS_PARSED ||
      material.TestMaterialFlag(MF_DEFAULTED) || !material.IsDrawn() ||
      !material.TestMaterialFlag(MF_UNLIT) || material.Coverage()!=MC_TRANSLUCENT ||
      material.GetSort()<SS_DECAL || material.GetSort()>=SS_FAR ||
      material.SurfaceCastsShadow() || material.HasSubview() || material.HasGui() ||
      material.GetEntityGui() || material.Deform()!=DFRM_NONE || material.Spectrum() ||
      material.GetCullType()==CT_BACK_SIDED)
    return {};

  std::array<const shaderStage_t *,3> ambient{};
  size_t count=0;
  bool bump=false,diffuse=false;
  for (int i=0;i<material.GetNumStages();++i) {
    const auto &stage=*material.GetStage(i);
    const auto &texture=stage.texture;
    if (!texture.image || texture.cinematic || texture.videoMap || texture.dynamic!=DI_STATIC ||
        stage.hasAlphaTest || stage.newStage || stage.stencilStage || stage.privatePolygonOffset)
      return {};
    if (stage.lighting==SL_AMBIENT && count<ambient.size()) {
      ambient[count++]=&stage;
    } else if (stage.drawStateBits==GLS_DEPTHMASK && texture.texgen==TG_EXPLICIT &&
               texture.image->GetCubeFiles()==CF_2D && !texture.hasMatrix &&
               stage.vertexColor==SVC_IGNORE) {
      if (stage.lighting==SL_BUMP && !bump) bump=true;
      else if (stage.lighting==SL_DIFFUSE && !diffuse) diffuse=true;
      else return {};
    } else {
      return {};
    }
  }
  if (count!=ambient.size() || !bump) return {};
  const auto [pigment,mask,reflection]=ambient;
  constexpr uint64_t inverse=GLS_DEPTHMASK|GLS_SRCBLEND_ZERO|GLS_DSTBLEND_ONE_MINUS_SRC_COLOR;
  constexpr uint64_t multiply=GLS_DEPTHMASK|GLS_SRCBLEND_DST_COLOR|GLS_DSTBLEND_ZERO;
  constexpr uint64_t alphaWrite=GLS_DEPTHMASK|GLS_COLORMASK;
  constexpr uint64_t wetAdd=GLS_DEPTHMASK|GLS_SRCBLEND_DST_ALPHA|GLS_DSTBLEND_ONE;
  if ((pigment->drawStateBits!=inverse && pigment->drawStateBits!=multiply) ||
      pigment->texture.texgen!=TG_EXPLICIT || pigment->texture.image->GetCubeFiles()!=CF_2D ||
      mask->drawStateBits!=alphaWrite || mask->texture.texgen!=TG_EXPLICIT ||
      mask->texture.image->GetCubeFiles()!=CF_2D || mask->texture.hasMatrix ||
      mask->vertexColor!=SVC_IGNORE ||
      (reflection->drawStateBits & ~GLS_ALPHAMASK)!=wetAdd ||
      reflection->texture.texgen!=TG_REFLECT_CUBE2 ||
      reflection->texture.image->GetCubeFiles()!=CF_NATIVE ||
      reflection->texture.hasMatrix || reflection->vertexColor!=SVC_IGNORE ||
      idStr::Icmpn(mask->texture.image->GetName(),"makealpha( ",11)!=0)
    return {};

  // The mask draw writes this texture's alpha. The supported reflection
  // suffix uses white stage modulation and the traced environment.
  for (const auto *stage : {mask,reflection}) for (const int reg : stage->color.registers) {
    float value=0;
    if (!ReadCardLiteral(material,reg,value) || value!=1.f) return {};
  }
  return {pigment,mask,reflection};
}

bool ConstantLiquidPoolConditions(const idMaterial &material,const LiquidPoolRecipe &recipe) {
  for (const auto *stage : {recipe.pigment,recipe.mask,recipe.reflection}) {
    float value=0;
    if (!ReadCardLiteral(material,stage->conditionRegister,value) || value==0.f) return false;
  }
  return true;
}

ResidentTextureInfo ResolveLiquidPoolMask(const idImage &mask,UnifiedShadingCache &cache,
    UnifiedShadingAppend &shading) {
  const auto repeat=mask.GetDeclaredRepeat();
  if (repeat!=TR_REPEAT && repeat!=TR_CLAMP) return {};
  using Image=native_frontend::Image;
  const auto image=cache.ResolveImage(&mask,Image::Usage::Emission,Image::Encoding::Rgba,shading);
  return image.packedFormat==Image::PackedFormat::BC3 ? image : ResidentTextureInfo{};
}

// The first ambient draw is independent of the alpha used by the two-stage
// reflection suffix. Certify the complete ordered recipe before isolating it.
const shaderStage_t *ReadDryReflectionPrefix(const idMaterial &material) {
  if (material.Coverage()!=MC_TRANSLUCENT || material.GetNumStages()<4 ||
      material.GetNumStages()>5) return nullptr;

  std::array<const shaderStage_t *,3> ambient{};
  size_t ambientCount=0;
  bool hasBump=false, hasDiffuse=false;
  for (int i=0;i<material.GetNumStages();++i) {
    const auto &stage=*material.GetStage(i);
    float condition=0;
    if (!ReadCardLiteral(material,stage.conditionRegister,condition) || !condition ||
        !stage.texture.image || stage.texture.cinematic || stage.texture.videoMap ||
        stage.texture.dynamic!=DI_STATIC ||
        stage.texture.hasMatrix || stage.hasAlphaTest || stage.newStage || stage.stencilStage ||
        stage.privatePolygonOffset || stage.vertexColor!=SVC_IGNORE)
      return nullptr;

    if (stage.lighting==SL_AMBIENT && ambientCount<ambient.size()) {
      ambient[ambientCount++]=&stage;
    } else if (stage.drawStateBits==GLS_DEPTHMASK && stage.texture.texgen==TG_EXPLICIT &&
               stage.texture.image->GetCubeFiles()==CF_2D) {
      // A legacy reflect stage suppresses the implicit white diffuse. The
      // unlit reflect2 variant can still contain that non-drawing interaction.
      if (stage.lighting==SL_BUMP && !hasBump) hasBump=true;
      else if (stage.lighting==SL_DIFFUSE && !hasDiffuse) hasDiffuse=true;
      else return nullptr;
    } else {
      return nullptr;
    }
  }
  if (ambientCount!=ambient.size() || !hasBump) return nullptr;

  const auto &[dry,mask,reflection]=ambient;
  constexpr uint64_t inverseFilter=GLS_DEPTHMASK|GLS_SRCBLEND_ZERO|GLS_DSTBLEND_ONE_MINUS_SRC_COLOR;
  constexpr uint64_t multiply=GLS_DEPTHMASK|GLS_SRCBLEND_DST_COLOR|GLS_DSTBLEND_ZERO;
  constexpr uint64_t alphaWrite=GLS_DEPTHMASK|GLS_COLORMASK;
  constexpr uint64_t reflectionAdd=GLS_DEPTHMASK|GLS_SRCBLEND_DST_ALPHA|GLS_DSTBLEND_ONE;
  if (dry->texture.texgen!=TG_EXPLICIT || dry->texture.image->GetCubeFiles()!=CF_2D ||
      mask->drawStateBits!=alphaWrite || mask->texture.texgen!=TG_EXPLICIT ||
      mask->texture.image->GetCubeFiles()!=CF_2D || reflection->texture.image->GetCubeFiles()!=CF_NATIVE)
    return nullptr;

  // Match the normalized image program to this exact pigment. The image
  // manager removes file extensions, including inside an image program.
  const auto *pigment=dry->texture.image->GetName();
  const auto *alpha=mask->texture.image->GetName();
  if (dry->drawStateBits==inverseFilter && material.TestMaterialFlag(MF_UNLIT) &&
      reflection->texture.texgen==TG_REFLECT_CUBE2 &&
      (reflection->drawStateBits & ~GLS_ALPHAMASK)==reflectionAdd) {
    return idStr::Icmp(alpha,va("makealpha( %s)",pigment))==0 ? dry : nullptr;
  }
  if (dry->drawStateBits==multiply && !hasDiffuse &&
      reflection->texture.texgen==TG_REFLECT_CUBE &&
      reflection->drawStateBits==(reflectionAdd|GLS_ALPHAMASK)) {
    return idStr::Icmp(alpha,va("makealpha( invertColor( %s))",pigment))==0 ? dry : nullptr;
  }
  return nullptr;
}

bool ReadCardStage(const idMaterial &material,CardStage &result,
    const shaderStage_t *wetPigment=nullptr) {
  const bool polygonOffset=material.TestMaterialFlag(MF_POLYGONOFFSET);
  const float sort=material.GetSort();
  if (!material.CleanMutationComplete() || material.GetState()!=DS_PARSED ||
      material.TestMaterialFlag(MF_DEFAULTED) || !material.IsDrawn() ||
      material.SurfaceCastsShadow() ||
      material.HasSubview() || material.HasGui() || material.GetEntityGui() ||
      material.Deform()!=DFRM_NONE || material.Spectrum()!=0 ||
      material.GetCullType()==CT_BACK_SIDED)
    return false;
  const bool explicitDecal=sort==SS_DECAL && !(material.GetContentFlags() & CONTENTS_SOLID);
  const auto *dry=wetPigment ? wetPigment :
      (polygonOffset || explicitDecal) ? ReadDryReflectionPrefix(material) : nullptr;
  // Explicit sort qualifies only with the certified prefix. It does not admit
  // generic translucent surfaces as depth-offset decals.
  const bool receiverDecal=polygonOffset || dry;
  if (receiverDecal ? (sort<SS_DECAL || sort>=SS_FAR) :
      (sort!=SS_MEDIUM || (material.GetContentFlags() & CONTENTS_SOLID))) return false;
  unsigned selected=0;
  for (int i=0;i<material.GetNumStages();++i) {
    const auto &stage=*material.GetStage(i);
    if (dry && &stage!=dry) continue;
    float condition=0;
    if (!ReadCardLiteral(material,stage.conditionRegister,condition)) return false;
    if (condition==0) continue;
    // Doom adds the implicit flat bump to a diffuse-only interaction.
    if (stage.lighting==SL_BUMP && stage.texture.image==globalImages->flatNormalMap &&
        !stage.texture.hasMatrix && stage.texture.texgen==TG_EXPLICIT)
      continue;
    const uint64 blend=stage.drawStateBits & (GLS_SRCBLEND_BITS|GLS_DSTBLEND_BITS);
    CardOperation op=CardOperation::LitDiffuse;
    if (stage.lighting==SL_AMBIENT && material.Coverage()==MC_TRANSLUCENT) {
      switch (blend) {
      case GLS_SRCBLEND_DST_COLOR|GLS_DSTBLEND_ZERO: op=CardOperation::Filter; break;
      case GLS_SRCBLEND_ZERO|GLS_DSTBLEND_ONE_MINUS_SRC_COLOR: op=CardOperation::InverseFilter; break;
      case GLS_SRCBLEND_ONE|GLS_DSTBLEND_ONE: op=CardOperation::Add; break;
      case GLS_SRCBLEND_SRC_ALPHA|GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA: op=CardOperation::AlphaOver; break;
      case GLS_SRCBLEND_SRC_ALPHA|GLS_DSTBLEND_ONE: op=CardOperation::AlphaAdd; break;
      default: return false;
      }
    } else if (stage.lighting!=SL_DIFFUSE || material.Coverage()!=MC_TRANSLUCENT) {
      return false;
    }
    if (++selected!=1 || (stage.drawStateBits & GLS_COLORMASK) ||
        (!receiverDecal && (op!=CardOperation::LitDiffuse || !(stage.drawStateBits & GLS_DEPTHMASK))) ||
        !stage.texture.image || stage.texture.cinematic ||
        stage.texture.hasMatrix || stage.texture.texgen!=TG_EXPLICIT || stage.hasAlphaTest ||
        stage.newStage || stage.stencilStage || stage.privatePolygonOffset ||
        stage.vertexColor!=SVC_IGNORE)
      return false;
    const int colourCount=CardUsesSourceAlpha(op) ? 4 : 3;
    for (int c=0;c<colourCount;++c) {
      const int reg=stage.color.registers[c];
      if (!ReadCardLiteral(material,reg,result.literal[c])) {
        if (reg<EXP_REG_PARM0 || reg>=EXP_REG_PARM0+colourCount) return false;
        result.parms[c]=reg-EXP_REG_PARM0;
      }
    }
    result.image=stage.texture.image;
    result.operation=op;
    result.thin=!receiverDecal;
    result.wetReflectionOmitted=dry!=nullptr;
    result.sort=sort;
  }
  return selected==1;
}

idVec3 CardWorldPoint(const idVec3 &xyz,const renderEntity_t *owner) {
  return owner ? owner->origin + xyz*owner->axis : xyz;
}

Point CardPoint(const idVec3 &xyz) { return {xyz.x,xyz.y,xyz.z}; }

struct CardTriangle {
  Triangle world;
  std::array<idVec2,3> uv;
  uint32_t source, triangle;
  Point flatAreaNormal{};
};

struct AreaCardFace {
  const Point &artNormal;
  const native_frontend::Geometry &geometry;
  uint32_t firstIndex;

  bool Matches(const Chart &art,const Chart &face,double lo,double hi,double separation) const {
    if (artNormal==Point{}) return false;
    Triangle normals;
    for (unsigned i=0;i<3;++i) {
      const auto &n=geometry.vertices[geometry.indices[firstIndex+i]].normal;
      normals[i]={n[0],n[1],n[2]};
    }
    return decal_geometry::MatchingFlatCardPlanes(artNormal,normals,art.normal,face.normal,lo,hi,separation);
  }
};

uint32_t CardEdgeOwnership(const Triangle &triangle) {
  return (uint32_t(triangle[2]<triangle[0])<<3) |
      (uint32_t(triangle[0]<triangle[1])<<4) |
      (uint32_t(triangle[1]<triangle[2])<<5);
}

struct CardSource {
  CardStage stage;
  int slot;
  uint32_t ordinal;
  const idMaterial *material;
  uint32_t valueIndex;
  bool areaTint;
  uint32_t backedTriangles=0, partialTriangles=0;
  int masterSlot=-1, spawn=-1;
  bool looseRigid=false, looseRigidCandidate=false, compiledArea=false;
};

struct CardBacking {
  int receiverSlot;
  uint32_t ordinal, primitive;
  Polygon footprint;
  std::vector<Polygon> exclusions;
};

struct CardBackingCandidate {
  int receiverSlot;
  uint32_t ordinal, primitive;
  Polygon footprint;
  Point depth;
  bool eligible;
  decal_geometry::CardFacet facet;
};

void CertifySurfaceSheet(std::vector<CardBackingCandidate> &candidates,size_t first,const Chart &chart) {
  const size_t count=candidates.size()-first;
  if (count>=3 && decal_geometry::ContinuousCardSheet(candidates.data()+first,count,chart.normal))
    for (size_t i=first;i<candidates.size();++i) candidates[i].eligible=true;
}

bool AppendCardBacking(const Triangle &art,const Triangle &backing, const Chart &chart, const idBounds &bounds,
    double separation, uint32_t ordinal, uint32_t primitive, bool eligible,bool thin,bool wetOnly,
    std::vector<CardBackingCandidate> &candidates, int receiverSlot=-1,
    const AreaCardFace *areaFace=nullptr) {
  idBounds backingBounds;
  backingBounds.Clear();
  for (const auto &p : backing) backingBounds.AddPoint(idVec3(float(p[0]),float(p[1]),float(p[2])));
  if (!bounds.IntersectsBounds(backingBounds)) return true;
  auto footprint=decal_geometry::Intersection(chart,backing);
  if (std::abs(decal_geometry::TwiceArea(footprint))<=kCardAreaEpsilon) return true;
  double lo=separation+1.0,hi=-separation;
  for (const auto &p : footprint) {
    lo=std::min(lo,p[2]);
    hi=std::max(hi,p[2]);
  }
  if (lo>separation || hi<=(wetOnly ? -decal_geometry::LiquidPoolCoplanarTolerance : decal_geometry::CardMinSeparation))
    return true;
  Chart backingChart{};
  const double normalDot=Chart::FromTriangle(backing,backingChart)
      ? decal_geometry::Dot(backingChart.normal,chart.normal) : -1.0;
  const bool supports=eligible &&
      (decal_geometry::CardBackingSupported(lo,hi,normalDot,separation,thin,wetOnly) ||
       (!thin && decal_geometry::MatchingCardFacet(art,backing,lo,hi,normalDot,separation,
           std::abs(decal_geometry::TwiceArea(footprint)))) ||
       (!thin && areaFace && areaFace->Matches(chart,backingChart,lo,hi,separation)));
  const double minimum=wetOnly ? -decal_geometry::LiquidPoolCoplanarTolerance : 0.0;
  decal_geometry::Clip(footprint,[&](const Point &p) { return p[2]-minimum; });
  decal_geometry::Clip(footprint,[&](const Point &p) { return separation-p[2]; });
  if (std::abs(decal_geometry::TwiceArea(footprint))<=kCardAreaEpsilon) return true;
  if (candidates.size()==MaxCardBackings) return false;
  const auto depth=decal_geometry::ProjectedDepthPlane(
      {chart.Project(backing[0]),chart.Project(backing[1]),chart.Project(backing[2])});
  if (!std::all_of(depth.begin(),depth.end(),[](double v) { return std::isfinite(v); }))
    return false;
  candidates.push_back({receiverSlot,ordinal,primitive,std::move(footprint),depth,supports,
      {backing,backingChart.normal,eligible && !thin && lo>decal_geometry::CardMinSeparation && hi<=separation}});
  return true;
}

const idMaterial *EffectiveCardReceiverMaterial(const renderEntity_t &receiver, int ordinal) {
  const auto *source=NativeSurface(receiver.hModel,ordinal).Shader();
  return source ? R_RemapShaderBySkin(source,receiver.customSkin,receiver.customShader) : nullptr;
}

bool CardReceiverAvailable(const renderEntity_t &owner);
const idEntity *CardGameOwner(const idRenderWorldLocal &world, int slot, const renderEntity_t &parms);

idVec3 CardAffinePoint(const idVec3 &p,const gpu::Affine &affine) {
  const auto component=[&](const float *row) { return row[0]*p.x+row[1]*p.y+row[2]*p.z+row[3]; };
  return idVec3(component(affine.row0),component(affine.row1),component(affine.row2));
}

bool AppendRigidCardBackings(const renderEntity_t &receiver,const Triangle &art,const Chart &chart,
    const idBounds &bounds,double separation,bool thin,bool wetOnly,
    std::vector<CardBackingCandidate> &candidates,
    int slot=-1,const gpu::Affine *affine=nullptr,size_t *triangleBudget=nullptr) {
  idBounds localBounds=bounds;
  if (affine) {
    localBounds.Clear();
    for (unsigned corner=0;corner<8;++corner) {
      const Point p{bounds[(corner>>0)&1][0],bounds[(corner>>1)&1][1],bounds[(corner>>2)&1][2]};
      const auto local=decal_geometry::RigidLocalPoint(p,*affine);
      localBounds.AddPoint(idVec3(float(local[0]),float(local[1]),float(local[2])));
    }
    localBounds.ExpandSelf(float(decal_geometry::CardPlaneTolerance));
  }
  for (int ordinal=0;ordinal<NativeSurfaceCount(receiver.hModel);++ordinal) {
    const auto surface=NativeSurface(receiver.hModel,ordinal);
    const auto *material=EffectiveCardReceiverMaterial(receiver,ordinal);
    const auto geo=surface.Geometry();
    if (!material || !geo || !geo.Indices() || !geo.Vertices() || geo.NumIndexes()%3 ||
        !geo.IntersectsBounds(localBounds)) continue;
    const auto &classified=GlobalMaterialSurfaceClassifier().Classify(material);
    if (!classified.IsDrawableSolid()) continue;
    if (triangleBudget) {
      const auto triangles=size_t(geo.NumIndexes()/3);
      if (triangles>*triangleBudget) return false;
      *triangleBudget-=triangles;
    }
    const bool eligible=classified.surfaceClass==SurfaceClass::Opaque &&
        material->Coverage()==MC_OPAQUE && !classified.emissiveEnabled;
    const auto first=candidates.size();
    for (int i=0;i<geo.NumIndexes();i+=3) {
      Triangle backing;
      for (unsigned corner=0;corner<3;++corner) {
        const auto vertex=geo.Indices()[i+corner];
        if (vertex>=geo.NumVerts()) return false;
        const auto &p=geo.Vertices()[vertex].xyz;
        backing[corner]=CardPoint(affine ? CardAffinePoint(p,*affine) : p);
      }
      if (!AppendCardBacking(art,backing,chart,bounds,separation,uint32_t(ordinal),uint32_t(i/3),
                             eligible,thin,wetOnly,candidates,slot)) return false;
    }
    CertifySurfaceSheet(candidates,first,chart);
  }
  return true;
}

bool AppendLooseRigidBackings(const idRenderWorldLocal &world,const int *areas,int count,
    const Triangle &art,const Chart &chart,const idBounds &bounds,double separation,bool wetOnly,
    std::vector<CardBackingCandidate> &candidates) {
  constexpr size_t maxOverlappingOwners=32;
  std::set<int> visited;
  size_t overlapping=0, triangleBudget=kMaxLooseReceiverTriangles;
  for (int i=0;i<count;++i) {
    if (areas[i]<0 || areas[i]>=world.numPortalAreas) return false;
    const auto &head=world.portalAreas[areas[i]].entityRefs;
    for (const auto *ref=head.areaNext;ref!=&head;ref=ref->areaNext) {
      const auto *def=ref->entity;
      if (!def || !visited.insert(def->index).second) continue;
      const auto &parms=def->ReadCleanParms();
      gpu::Affine affine{};
      if (!CardReceiverAvailable(parms) || !SparseRigidEntityTable::IsRigidCandidate(parms) ||
          !CardGameOwner(world,def->index,parms) || !ExtractRigidAffine(parms,affine)) continue;
      idBounds worldBounds;
      idMat3 axis;
      for (unsigned c=0;c<3;++c)
        axis[c].Set(affine.row0[c],affine.row1[c],affine.row2[c]);
      worldBounds.FromTransformedBounds(parms.hModel->Bounds(&parms),parms.origin,axis);
      if (!bounds.IntersectsBounds(worldBounds)) continue;
      if (++overlapping>maxOverlappingOwners ||
          !AppendRigidCardBackings(parms,art,chart,bounds,separation,false,wetOnly,candidates,
                                  def->index,&affine,&triangleBudget))
        return false;
    }
  }
  return true;
}

bool ResolveCardBackings(const std::vector<CardBackingCandidate> &candidates,
    std::vector<CardBacking> &result,bool thin,bool wetOnly,bool rigidSupplement=false) {
  double covered=0.0;
  for (const auto &candidate : candidates) {
    if (!candidate.eligible || (rigidSupplement && candidate.receiverSlot<0)) continue;
    CardBacking copy{candidate.receiverSlot,candidate.ordinal,candidate.primitive,candidate.footprint,{}};
    const double area=std::abs(decal_geometry::TwiceArea(candidate.footprint));
    bool obscured=false;
    for (const auto &other : candidates) {
      if (&other==&candidate) continue;
      // Equal-depth hits on different owners cannot certify one receiver.
      // Coplanar wet additions require the same proof within a single owner.
      const bool otherWinsTie=decal_geometry::BackingWinsDepthTie(wetOnly,candidate.receiverSlot,
          other.receiverSlot,other.eligible,candidate.ordinal,candidate.primitive,other.ordinal,other.primitive);
      // Preserve the sealed area assignment. Rigid pieces can only supplement it.
      auto exclusion=rigidSupplement && other.receiverSlot<0 && other.eligible
          ? decal_geometry::IntersectConvex(candidate.footprint,other.footprint)
          : decal_geometry::NearerOverlap(candidate.footprint,candidate.depth,
              other.footprint,other.depth,otherWinsTie);
      const double overlap=std::abs(decal_geometry::TwiceArea(exclusion));
      if (overlap<=kCardAreaEpsilon) continue;
      if (overlap>=area-kCardAreaEpsilon || copy.exclusions.size()==kMaxCardOverlaps ||
          exclusion.size()>kMaxCardClipEdges) {
        obscured=true;
        break;
      }
      copy.exclusions.push_back(std::move(exclusion));
    }
    if (obscured) continue;
    // A thin card may only lose coverage at its own edge.
    if (thin && !copy.exclusions.empty()) return false;
    covered+=area;
    result.push_back(std::move(copy));
  }
  if (!thin || result.empty()) return !result.empty();
  if (std::abs(covered-1.0)<=kCardAreaEpsilon) return true;
  if (covered<1.0-decal_geometry::ThinCardEdgeBand || covered>1.0) return false;
  // Footprints are disjoint after the overlap check above. Only the backed
  // primitives get charts, leaving the uncovered sliver unpainted.
  double interiorCovered=0.0;
  for (const auto &backing : result)
    interiorCovered+=decal_geometry::Overlap(backing.footprint,decal_geometry::ThinCardInterior());
  return decal_geometry::ThinCardInteriorCovered(interiorCovered);
}

bool FindCardBacking(const CardTriangle &card,const Chart &chart,idRenderWorldLocal &world,
    const OwnedNativeRoot &root,const std::vector<uint32_t> &areaBases,
    const std::vector<uint8_t> &receiverMaterials,bool thin,const renderEntity_t *receiver,
    std::vector<CardBacking> &result,bool wetOnly=false,bool looseRigid=false,
    std::vector<CardBacking> *rigidSupplement=nullptr) {
  const double separation=thin ? kThinCardSeparation : kMaxCardSeparation;
  idBounds bounds;
  bounds.Clear();
  for (const auto &p : card.world) {
    bounds.AddPoint(idVec3(float(p[0]),float(p[1]),float(p[2])));
    bounds.AddPoint(idVec3(float(p[0]+separation*chart.normal[0]),
                           float(p[1]+separation*chart.normal[1]),
                           float(p[2]+separation*chart.normal[2])));
  }
  bounds.ExpandSelf(0.002f);

  std::vector<CardBackingCandidate> candidates;
  int areaList[16];
  int count=0;
  if (receiver) {
    if (!AppendRigidCardBackings(*receiver,card.world,chart,bounds,separation,thin,wetOnly,candidates)) return false;
  } else {
    count=world.BoundsInAreas(bounds,areaList,16);
    if (count==16) return false;
    if (looseRigid && !AppendLooseRigidBackings(world,areaList,count,card.world,chart,bounds,separation,wetOnly,candidates))
      return false;
    for (int a=0;a<count;++a) {
      const int index=areaList[a];
      if (index<0 || size_t(index)>=areaBases.size())
        continue;
      const auto &product=*root.products[index];
      if (product.completedEmptyStaticArea) continue;
      const auto &geometry=product.GeometryData();
      uint32_t primitive=areaBases[index];
      for (const auto &range : geometry.surfaces) {
        if (product.surfaceMaterials[range.ordinal].diagnosticOmitted) continue;
        const auto material=product.surfaceMaterials[range.ordinal].preResolvedMaterial;
        const bool eligible=material<receiverMaterials.size() && receiverMaterials[material]!=0;
        const auto first=candidates.size();
        for (uint32_t t=0;t<range.indexCount;t+=3,++primitive) {
          Triangle backing;
          for (unsigned corner=0;corner<3;++corner) {
            const auto &v=geometry.vertices[geometry.indices[range.firstIndex+t+corner]];
            backing[corner]={v.position[0],v.position[1],v.position[2]};
          }
          const AreaCardFace face{card.flatAreaNormal,geometry,range.firstIndex+t};
          if (!AppendCardBacking(card.world,backing,chart,bounds,separation,0,primitive,eligible,thin,wetOnly,
                                 candidates,-1,&face))
            return false;
        }
        CertifySurfaceSheet(candidates,first,chart);
      }
    }
  }

  const bool backed=ResolveCardBackings(candidates,result,thin,wetOnly);
  if (rigidSupplement) {
    // Full, unmasked area coverage leaves no space for supplemental ownership.
    double areaCoverage=0.0;
    for (const auto &piece : result) {
      if (piece.exclusions.empty()) areaCoverage+=std::abs(decal_geometry::TwiceArea(piece.footprint));
    }
    if (areaCoverage<1.0-kCardAreaEpsilon &&
        AppendLooseRigidBackings(world,areaList,count,card.world,chart,bounds,separation,wetOnly,candidates))
      ResolveCardBackings(candidates,*rigidSupplement,false,wetOnly,true);
  }
  return backed;
}

uint32_t DecalFloat(float value) {
  uint32_t bits;
  std::memcpy(&bits,&value,sizeof(bits));
  return bits;
}

gpu::Uint4 DecalAffineRow(const Point &axis,const Point &origin) {
  return {DecalFloat(float(axis[0])),DecalFloat(float(axis[1])),DecalFloat(float(axis[2])),
          DecalFloat(float(-decal_geometry::Dot(axis,origin)))};
}

bool CardReceiverAvailable(const renderEntity_t &owner) {
  return owner.hModel && owner.hModel->IsLoaded() && owner.hModel->IsDynamicModel()==DM_STATIC &&
      !owner.callback && !owner.callbackData && !owner.customShader &&
      !owner.referenceShader && !owner.remoteRenderView &&
      !owner.allowSurfaceInViewID && !owner.suppressSurfaceInViewID;
}

bool CardOwnerAvailable(const renderEntity_t &owner) {
  return !owner.customSkin && CardReceiverAvailable(owner);
}

gpu::Uint4 CardStageValue(const CardStage &stage,const renderEntity_t *owner) {
  float colour[4];
  for (int i=0;i<4;++i) {
    const float value=stage.parms[i]<0 ? stage.literal[i] : owner->shaderParms[stage.parms[i]];
    if (!std::isfinite(value)) return {};
    colour[i]=std::clamp(value,0.0f,1.0f);
  }
  // The sign bit is the presence marker, including for a fully transparent stage.
  return {DecalFloat(colour[0]),DecalFloat(colour[1]),DecalFloat(colour[2]),DecalFloat(colour[3])|0x80000000u};
}

// Game entity numbers and renderer definition handles are independent namespaces.
const idEntity *CardGameOwner(const idRenderWorldLocal &world, int slot, const renderEntity_t &parms) {
  const int n=parms.entityNum;
  if (gameRenderWorld!=&world || n<0 || n>=MAX_GENTITIES || gameLocal.spawnIds[n]<0) return nullptr;
  auto *entity=gameLocal.entities[n];
  return entity && entity->GetModelDefHandle()==slot && entity->GetRenderEntity()->hModel==parms.hModel &&
      !entity->IsHidden() ? entity : nullptr;
}

bool ExactCardBind(const idEntity &entity, const idEntity *master) {
  return master && entity.GetBindMaster()==master && entity.GetBindJoint()==INVALID_JOINT &&
      entity.GetBindBody()<0 && entity.fl.bindOrientated;
}

idVec3 CardLocalPoint(const idVec3 &point, const renderEntity_t &master) {
  const auto delta=point-master.origin;
  return idVec3(delta*master.axis[0],delta*master.axis[1],delta*master.axis[2]);
}

idMat3 CardLocalAxis(const renderEntity_t &card, const renderEntity_t &master) {
  return card.axis*master.axis.Transpose();
}


idVec3 LooseCardLocalPoint(const idVec3 &point,const gpu::Affine &receiver) {
  const auto local=decal_geometry::RigidLocalPoint(CardPoint(point),receiver);
  return idVec3(float(local[0]),float(local[1]),float(local[2]));
}

idMat3 LooseCardLocalAxis(const idMat3 &axis,const gpu::Affine &receiver) {
  idMat3 local;
  for (unsigned i=0;i<3;++i) for (unsigned j=0;j<3;++j)
    local[i][j]=axis[i][0]*receiver.row0[j]+axis[i][1]*receiver.row1[j]+axis[i][2]*receiver.row2[j];
  return local;
}

bool IsAnimatedCardFilter(const idMaterial &material) {
  if (!material.CleanMutationComplete() || material.GetState()!=DS_PARSED ||
      !material.IsDrawn() || material.Coverage()!=MC_TRANSLUCENT ||
      material.TestMaterialFlag(MF_DEFAULTED) || !material.TestMaterialFlag(MF_POLYGONOFFSET) ||
      material.GetSort()<SS_DECAL || material.GetSort()>=SS_FAR || material.SurfaceCastsShadow() ||
      material.HasSubview() || material.HasGui() || material.GetEntityGui() ||
      material.GetCullType()==CT_BACK_SIDED || material.Deform()!=DFRM_NONE || material.Spectrum())
    return false;
  bool animated=false;
  for (int i=0;i<material.GetNumStages();++i) {
    const auto &stage=*material.GetStage(i);
    float condition=0.f;
    const bool literal=ReadCardLiteral(material,stage.conditionRegister,condition);
    if (literal && condition==0.f) continue;
    const auto blend=stage.drawStateBits & (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS);
    if (blend==(GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE)) continue;
    if (stage.lighting!=SL_AMBIENT ||
        (blend!=(GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO) &&
         blend!=(GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE_MINUS_SRC_COLOR) &&
         blend!=(GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA))) return false;
    animated |= !literal || stage.texture.hasMatrix;
  }
  return animated;
}

std::set<int> animatedDecalDirty;

void PrepareCompiledDecals(idRenderWorldLocal &world,OwnedNativeRoot &root,CompiledWorldPublication &plan,
    UnifiedShadingCache &cache,UnifiedShadingAppend &shading,uint32_t rigidSlots) {
  plan.liquidPools=r_PTliquidpools.GetBool();
  uint32_t primitive=0;
  for (const auto &product : root.products) {
    plan.decalAreaBases.push_back(primitive);
    for (const auto &range : product->GeometryData().surfaces)
      if (!product->surfaceMaterials[range.ordinal].diagnosticOmitted)
        primitive+=range.indexCount/3;
  }
  for (size_t base=0;base+27<shading.responses.size();base+=28) {
    const uint32_t flags=shading.responses[base+14];
    plan.decalReceiverMaterials.push_back((flags & (1u|4u|8u|0x40000u))==0 &&
        shading.responses[base+9]==gpu::Absent &&
        !(shading.responses[base+4] || shading.responses[base+5] || shading.responses[base+6]));
  }
  std::vector<CardSource> offers;
  std::unordered_set<int> areas;
  for (const auto &area : world.CleanCompiledAreas()) areas.insert(area.slot);
  for (int slot=0;slot<world.CleanEntityDefCount();++slot) {
    const auto *def=world.ReadCleanEntityDef(slot);
    if (!def || !CardOwnerAvailable(def->ReadCleanParms())) continue;
    const auto &parms=def->ReadCleanParms();
    const bool worldArea=areas.count(slot)!=0;
    // The card and backing geometry are independently validated below. Only
    // reading shader parms can use narrower authority than compiledArea.
    const bool areaTintOwned=worldArea && world.CleanAreaDirectoryOwned() && def->CleanOwnedAreaDecalTint();
    const auto *entity=worldArea ? nullptr : CardGameOwner(world,slot,parms);
    int masterSlot=-1;
    if (entity && entity->GetBindMaster()) {
      auto *master=entity->GetBindMaster();
      masterSlot=master->GetModelDefHandle();
      const auto *receiver=masterSlot>=0 ? world.ReadCleanEntityDef(masterSlot) : nullptr;
      if (!ExactCardBind(*entity,master) || !receiver ||
          !CardReceiverAvailable(receiver->ReadCleanParms()) ||
          CardGameOwner(world,masterSlot,receiver->ReadCleanParms())!=master ||
          areas.count(masterSlot)!=0) continue;
    }
    for (int ordinal=0;ordinal<NativeSurfaceCount(parms.hModel);++ordinal) {
      const auto surface=NativeSurface(parms.hModel,ordinal);
      CardStage stage;
      if (!surface.Shader()) continue;
      if (entity && masterSlot<0 && IsAnimatedCardFilter(*surface.Shader())) animatedDecalDirty.insert(slot);
      const auto &material=*surface.Shader();
      const auto recipe=(plan.liquidPools || (entity && masterSlot<0))
          ? ReadLiquidPoolRecipe(material) : LiquidPoolRecipe{};
      const auto wet=plan.liquidPools ? recipe : LiquidPoolRecipe{};
      float wetAlpha=1.0f;
      int wetAlphaParm=-1;
      bool wetReady=wet && ConstantLiquidPoolConditions(material,wet);
      if (wetReady) {
        const int reg=wet.pigment->color.registers[3];
        if (!ReadCardLiteral(material,reg,wetAlpha)) {
          wetReady=reg>=EXP_REG_PARM0 && reg<EXP_REG_PARM0+MAX_ENTITY_SHADER_PARMS;
          if (wetReady) wetAlphaParm=reg-EXP_REG_PARM0;
        }
        if (wetAlphaParm>=0 && worldArea && !areaTintOwned)
          wetReady=false;
      }
      if (wet && entity && masterSlot<0 && !wetReady) animatedDecalDirty.insert(slot);
      if (!ReadCardStage(material,stage)) {
        if (!wetReady || !ReadCardStage(material,stage,wet.pigment)) continue;
        stage.wetOnly=true;
      }
      if (wetReady) {
        stage.wetMask=wet.mask->texture.image;
        stage.literal[3]=wetAlpha;
        stage.parms[3]=wetAlphaParm;
      }
      const bool areaTint=worldArea && std::any_of(stage.parms.begin(),stage.parms.end(),
          [](int parm) { return parm>=0; });
      if (areaTint && !areaTintOwned) continue;
      auto &offer=offers.emplace_back(CardSource{stage,slot,uint32_t(ordinal),surface.Shader(),0,areaTint});
      offer.masterSlot=masterSlot;
      offer.compiledArea=worldArea && world.CleanAreaDirectoryOwned() && def->CleanOwnedAreaInputs();
      // Only restore the certified liquid artwork family while pools are off.
      // All other dry material admission remains with the existing paths.
      offer.looseRigidCandidate=entity && masterSlot<0 && recipe && !stage.thin;
      if (masterSlot>=0 || offer.looseRigidCandidate) offer.spawn=gameLocal.spawnIds[parms.entityNum];
    }
  }

  // Retain the previous cohort if new card classes approach the existing caps.
  const auto wetOnlyBegin=plan.liquidPools ?
      std::stable_partition(offers.begin(),offers.end(),[](const CardSource &source) {
        return !source.stage.wetOnly;
      }) : offers.end();
  const auto oldOffersEnd=std::stable_partition(offers.begin(),wetOnlyBegin,[](const CardSource &source) {
    return !source.stage.wetReflectionOmitted;
  });
  const auto staticOffersEnd=std::stable_partition(offers.begin(),oldOffersEnd,[](const CardSource &source) {
    return source.masterSlot<0;
  });
  const auto previousOffersEnd=std::stable_partition(offers.begin(),staticOffersEnd,[](const CardSource &source) {
    return source.stage.operation<=CardOperation::Filter;
  });
  std::stable_partition(offers.begin(),previousOffersEnd,[](const CardSource &source) {
    return !source.areaTint && !source.stage.thin;
  });
  std::vector<CardSource> sources;
  std::vector<CardTriangle> triangles;
  uint32_t triangleCapacityRefused=0;
  for (const auto &offer : offers) {
    const auto &stage=offer.stage;
    const auto &parms=world.ReadCleanEntityDef(offer.slot)->ReadCleanParms();
    const bool worldArea=areas.count(offer.slot)!=0;
    const auto *master=offer.masterSlot>=0 ? &world.ReadCleanEntityDef(offer.masterSlot)->ReadCleanParms() : nullptr;
    const auto geo=NativeSurface(parms.hModel,offer.ordinal).Geometry();
    if (!geo || !geo.NumIndexes() || geo.NumIndexes()%3 || !geo.Indices() || !geo.Vertices())
      continue;
    if (size_t(geo.NumIndexes()/3)>kMaxCardSourceTriangles-triangles.size()) {
      triangleCapacityRefused+=uint32_t(geo.NumIndexes()/3);
      continue;
    }
    const auto first=triangles.size();
    Chart thinPlane;
    for (int tri=0;tri<geo.NumIndexes();tri+=3) {
      CardTriangle card{{},{},uint32_t(sources.size()),uint32_t(tri/3)};
      bool valid=true;
      for (int i=0;i<3;++i) {
        const int vertex=geo.Indices()[tri+i];
        if (vertex<0 || vertex>=geo.NumVerts()) { valid=false; break; }
        const auto &v=geo.Vertices()[vertex];
        const auto position=CardWorldPoint(v.xyz,worldArea ? nullptr : &parms);
        card.world[i]=CardPoint(master ? CardLocalPoint(position,*master) : position);
        card.uv[i]=v.GetTexCoord();
        if (offer.compiledArea && !stage.thin) {
          const Point normal=CardPoint(v.GetNormal());
          if (i==0) card.flatAreaNormal=normal;
          else if (card.flatAreaNormal!=normal) card.flatAreaNormal={};
        }
        for (auto value : card.world[i]) valid=valid && std::isfinite(value);
        valid=valid && std::isfinite(card.uv[i].x) && std::isfinite(card.uv[i].y);
      }
      if (valid && stage.thin) {
        Chart face;
        valid=Chart::FromTriangle(card.world,face);
        if (valid && triangles.size()==first) thinPlane=face;
        valid=valid && decal_geometry::Dot(face.normal,thinPlane.normal)>=decal_geometry::CardMinFacing &&
            std::all_of(card.world.begin(),card.world.end(),[&](const Point &p) {
              return std::abs(thinPlane.Project(p)[2])<=decal_geometry::CardPlaneTolerance;
            });
      }
      if (!valid) { triangles.resize(first); break; }
      triangles.push_back(card);
    }
    if (triangles.size()!=first)
      sources.push_back(offer);
  }
  if (triangles.empty()) return;
  // Each chart refers to one original receiver primitive. The hit itself
  // supplies the receiver side of the clip; the card barycentrics supply the other.
  struct Layer {
    uint32_t source, triangle, edgeOwnership;
    Chart chart;
    std::array<idVec2,3> uv;
    idBounds bounds;
    std::vector<Polygon> exclusions;
    uint32_t exclusionRow=0;
    bool wetOnly=false;
  };
  struct PreparedCard {
    const CardTriangle *card;
    Chart chart;
    std::vector<CardBacking> backing;
    bool wetOnly;
    int looseReceiver=-1;
    Triangle localPoints{};
  };
  std::vector<PreparedCard> prepared;
  const auto addLocalPieces=[&](const CardTriangle &card,int slot,std::vector<CardBacking> pieces,bool wetOnly) {
    const auto *def=world.ReadCleanEntityDef(slot);
    gpu::Affine affine{};
    if (!def || !ExtractRigidAffine(def->ReadCleanParms(),affine)) return;
    Triangle points=card.world;
    for (auto &point : points) point=decal_geometry::RigidLocalPoint(point,affine);
    Chart local;
    if (Chart::FromTriangle(points,local))
      prepared.push_back({&card,local,std::move(pieces),wetOnly,slot,points});
  };
  const size_t establishedSourceCount=sources.size();
  std::vector<bool> incomplete(establishedSourceCount);
  for (const auto &card : triangles) {
    Chart chart;
    std::vector<CardBacking> backing;
    const auto &source=sources[card.source];
    const bool thin=source.stage.thin;
    const auto *receiver=source.masterSlot>=0 ? &world.ReadCleanEntityDef(source.masterSlot)->ReadCleanParms() : nullptr;
    if (!Chart::FromTriangle(card.world,chart)) {
      if (thin) incomplete[card.source]=true;
      continue;
    }
    bool wetOnly=source.stage.wetOnly;
    bool rigidWetOnly=wetOnly;
    std::vector<CardBacking> rigidPieces;
    auto *supplement=source.compiledArea && !thin ? &rigidPieces : nullptr;
    bool backed=FindCardBacking(card,chart,world,root,plan.decalAreaBases,plan.decalReceiverMaterials,
                               thin,receiver,backing,wetOnly,false,supplement);
    if (!backed) {
      if (thin) incomplete[card.source]=true;
      if (!wetOnly && source.stage.wetMask) {
        std::vector<CardBacking> wetPieces;
        backed=FindCardBacking(card,chart,world,root,plan.decalAreaBases,plan.decalReceiverMaterials,
                               thin,receiver,backing,true,false,supplement ? &wetPieces : nullptr);
        wetOnly=backed;
        if (backed || rigidPieces.empty()) {
          rigidPieces=std::move(wetPieces);
          rigidWetOnly=true;
        }
      }
    }
    if (backed) prepared.push_back({&card,chart,std::move(backing),wetOnly});
    if (supplement) {
      std::map<int,std::vector<CardBacking>> byReceiver;
      for (auto &piece : rigidPieces) byReceiver[piece.receiverSlot].push_back(std::move(piece));
      for (auto &[slot,pieces] : byReceiver)
        addLocalPieces(card,slot,std::move(pieces),rigidWetOnly);
    }
    if (backed || !source.looseRigidCandidate) continue;

    backing.clear();
    wetOnly=source.stage.wetOnly;
    backed=FindCardBacking(card,chart,world,root,plan.decalAreaBases,plan.decalReceiverMaterials,
                           false,nullptr,backing,wetOnly,true);
    if (!backed && !wetOnly && source.stage.wetMask) {
      backing.clear();
      backed=FindCardBacking(card,chart,world,root,plan.decalAreaBases,plan.decalReceiverMaterials,
                             false,nullptr,backing,true,true);
      wetOnly=backed;
    }
    if (!backed) continue;

    // Select one local frame for this occurrence. The common-space search
    // already treated nearer area and rigid geometry as footprint blockers.
    const int slot=backing.front().receiverSlot;
    if (slot<0 || std::any_of(backing.begin(),backing.end(),[&](const auto &entry) {
          return entry.receiverSlot!=slot;
        })) continue;
    addLocalPieces(card,slot,std::move(backing),wetOnly);
  }
  const auto priority=[](const CardSource &source,bool loose) {
    return !loose ? 0 : source.compiledArea ? 2 : 1;
  };
  std::stable_sort(prepared.begin(),prepared.end(),[&](const PreparedCard &a,const PreparedCard &b) {
    return std::tuple{priority(sources[a.card->source],a.looseReceiver>=0),a.wetOnly,a.card->source,a.looseReceiver} <
        std::tuple{priority(sources[b.card->source],b.looseReceiver>=0),b.wetOnly,b.card->source,b.looseReceiver};
  });
  using ReceiverKey=std::tuple<int,uint32_t,uint32_t>;
  std::map<ReceiverKey,std::vector<Layer>> charts;
  std::map<std::pair<uint32_t,int>,uint32_t> looseSources;
  uint32_t admittedCards=0, capacityRefused=0;
  for (size_t begin=0;begin<prepared.size();) {
    size_t end=begin+1;
    const auto source=prepared[begin].card->source;
    while (end<prepared.size() && prepared[end].card->source==source &&
           prepared[end].wetOnly==prepared[begin].wetOnly &&
           prepared[end].looseReceiver==prepared[begin].looseReceiver) ++end;
    if (!incomplete[source]) {
      // Reserve all charts for a source together. Running out of chart keys
      // cannot publish one half of a thin card.
      const int looseReceiver=prepared[begin].looseReceiver;
      const int master=looseReceiver>=0 ? looseReceiver : sources[source].masterSlot;
      std::set<ReceiverKey> newCharts;
      for (size_t i=begin;i<end;++i)
        for (const auto &entry : prepared[i].backing)
          if (const ReceiverKey key{master,entry.ordinal,entry.primitive}; charts.find(key)==charts.end())
            newCharts.insert(key);
      if (newCharts.size()>kMaxDecalCharts-charts.size()) {
        capacityRefused+=uint32_t(end-begin);
      } else {
        uint32_t routedSource=source;
        if (looseReceiver>=0) {
          const auto [route,inserted]=looseSources.try_emplace({source,looseReceiver},uint32_t(sources.size()));
          if (inserted) {
            CardSource copy=sources[source];
            copy.masterSlot=looseReceiver;
            copy.looseRigid=true;
            sources.push_back(copy);
          }
          routedSource=route->second;
        }
        for (size_t i=begin;i<end;++i) {
          auto &item=prepared[i];
          const auto &card=*item.card;
          const auto &chart=item.chart;
          double covered=0.0;
          bool masked=false;
          const auto &points=item.looseReceiver>=0 ? item.localPoints : card.world;
          for (auto &entry : item.backing) {
            covered+=std::abs(decal_geometry::TwiceArea(entry.footprint));
            masked=masked || !entry.exclusions.empty();
            idBounds bounds;
            bounds.Clear();
            for (const auto &point : entry.footprint) {
              idVec3 local;
              for (unsigned axis=0;axis<3;++axis)
                local[axis]=float(points[0][axis]*(1.0-point[0]-point[1]) +
                    points[1][axis]*point[0] + points[2][axis]*point[1] +
                    chart.normal[axis]*point[2]);
              bounds.AddPoint(local);
            }
            charts[{master,entry.ordinal,entry.primitive}].push_back({routedSource,card.triangle,
                CardEdgeOwnership(card.world),chart,card.uv,bounds,std::move(entry.exclusions),0,item.wetOnly});
          }
          ++admittedCards;
          auto &counts=sources[routedSource];
          ++counts.backedTriangles;
          counts.partialTriangles+=uint32_t(masked || covered<1.0-kCardAreaEpsilon);
        }
      }
    }
    begin=end;
  }
  if (charts.empty()) {
    common->Printf("Compiled decal cards: sources=%u candidates=%u backing=0\n",
        unsigned(sources.size()),unsigned(triangles.size()));
    return;
  }
  const auto fits=[&](size_t sourceCount) {
    uint64_t rowBound=1+charts.size()+sourceCount;
    size_t boundCount=0;
    int previousSlot=-1;
    for (const auto &[receiver,layers] : charts) {
      const int slot=std::get<0>(receiver);
      if (slot>=0 && slot!=previousSlot) ++boundCount;
      previousSlot=slot;
      const size_t blocks=(layers.size()+kDecalLayersPerBlock-1)/kDecalLayersPerBlock;
      rowBound+=layers.size()*4 + (blocks>1 ? blocks*3 : 0);
      for (const auto &layer : layers) {
        if (!layer.exclusions.empty()) ++rowBound;
        for (const auto &polygon : layer.exclusions) rowBound+=1+polygon.size();
      }
    }
    if (charts.rbegin()->first >= ReceiverKey{0,0,0})
      rowBound+=rigidSlots+4*charts.size();
    const uint64_t bytes=rowBound*sizeof(gpu::Uint4)
        +sourceCount*sizeof(CompiledWorldPublication::DecalOwner)
        +charts.size()*sizeof(CompiledWorldPublication::BoundDecalReceiver::Primitive)
        +boundCount*sizeof(CompiledWorldPublication::BoundDecalReceiver);
    const auto limit=config.assets.admission.ownedPayloadLimitBytes;
    return root.ownedPayloadBytes<=limit && bytes<=limit-root.ownedPayloadBytes;
  };
  const auto dropSourcesFrom=[&](size_t first) {
    for (auto chart=charts.begin();chart!=charts.end();) {
      auto &layers=chart->second;
      layers.erase(std::remove_if(layers.begin(),layers.end(),
          [&](const Layer &layer){return layer.source>=first;}),layers.end());
      if (layers.empty()) chart=charts.erase(chart);
      else ++chart;
    }
    sources.resize(first);
  };
  if (!fits(sources.size()) && !looseSources.empty()) {
    const auto fixed=std::find_if(sources.begin()+establishedSourceCount,sources.end(),
        [](const CardSource &source) { return source.compiledArea; });
    if (fixed!=sources.end()) dropSourcesFrom(size_t(fixed-sources.begin()));
    if (charts.empty()) return;
    if (!fits(sources.size())) dropSourcesFrom(establishedSourceCount);
    if (charts.empty()) return;
  }
  if (!fits(sources.size())) {
    if (!plan.liquidPools) return;
    for (auto chart=charts.begin();chart!=charts.end();) {
      auto &layers=chart->second;
      layers.erase(std::remove_if(layers.begin(),layers.end(),
          [](const Layer &layer){return layer.wetOnly;}),layers.end());
      if (layers.empty()) chart=charts.erase(chart);
      else ++chart;
    }
    const auto drySources=size_t(std::count_if(sources.begin(),sources.end(),
        [](const CardSource &source){return !source.stage.wetOnly;}));
    if (charts.empty() || !fits(drySources)) return;
  }

  // Row zero is inactive. Charts are followed by owner values and layer records.
  plan.decalRows.resize(1+charts.size());
  std::vector<ResidentTextureInfo> textures(sources.size());
  std::vector<bool> tried(sources.size());
  std::vector<uint32_t> wetMasks;
  const auto resolvePigment=[&](uint32_t index) {
    const auto &stage=sources[index].stage;
    using Image=native_frontend::Image;
    auto &image=textures[index];
    if (!CardUsesSourceAlpha(stage.operation))
      image=cache.ResolveImage(stage.image,Image::Usage::Diffuse,Image::Encoding::YCoCg,shading);
    if (!image.valid) image=cache.ResolveImage(stage.image,Image::Usage::Diffuse,Image::Encoding::Rgba,shading);
    if (!image.valid) image=cache.ResolveImage(stage.image,Image::Usage::Emission,Image::Encoding::Rgba,shading);
    tried[index]=true;
  };
  // Reserve textures in the same order as charts, with fixed area supplements last.
  for (const int tier : {0,1,2})
    for (const auto &[key,layers] : charts)
      for (const auto &layer : layers) {
        const auto &source=sources[layer.source];
        if (priority(source,source.looseRigid)==tier && !layer.wetOnly && !tried[layer.source])
          resolvePigment(layer.source);
      }
  if (plan.liquidPools) {
    wetMasks.resize(sources.size());
    for (const int tier : {0,1,2}) {
      for (const auto &[key,layers] : charts) for (const auto &layer : layers) {
        const auto &source=sources[layer.source];
        if (priority(source,source.looseRigid)!=tier) continue;
        const auto *mask=source.stage.wetMask;
        auto &word=wetMasks[layer.source];
        if (!mask || word) continue;
        const auto image=ResolveLiquidPoolMask(*mask,cache,shading);
        if (!image.valid) continue;
        if (!tried[layer.source]) resolvePigment(layer.source);
        if (textures[layer.source].valid)
          word=gpu::EncodeDecalWetMask(image.bindlessIndex,image.repeat);
      }
    }
  }
  std::vector<bool> published(sources.size());
  uint32_t chartId=0, multiBlockCharts=0, maxLayers=0;
  std::array<uint32_t,6> operationCounts{};
  uint32_t areaTintSources=0, thinSources=0, maskedLayers=0, dryReflectionSources=0;
  for (auto &[receiver,layers] : charts) {
    std::sort(layers.begin(),layers.end(),[&](const Layer &a,const Layer &b) {
      const auto &x=sources[a.source], &y=sources[b.source];
      return std::tuple{x.stage.operation!=CardOperation::LitDiffuse,x.stage.sort,x.slot,x.ordinal,a.triangle}<
          std::tuple{y.stage.operation!=CardOperation::LitDiffuse,y.stage.sort,y.slot,y.ordinal,b.triangle};
    });
    for (const auto &layer : layers) {
      auto &source=sources[layer.source];
      if (published[layer.source] || (layer.wetOnly &&
          (wetMasks.empty() || !wetMasks[layer.source]))) continue;
      if (!tried[layer.source]) resolvePigment(layer.source);
      published[layer.source]=true;
      if (!textures[layer.source].valid) continue;
      const auto *def=world.ReadCleanEntityDef(source.slot);
      const auto &owner=def->ReadCleanParms();
      source.valueIndex=uint32_t(plan.decalRows.size());
      const auto value=CardStageValue(source.stage,&owner);
      plan.decalRows.push_back(value);
      ++operationCounts[size_t(source.stage.operation)];
      areaTintSources+=uint32_t(source.areaTint);
      thinSources+=uint32_t(source.stage.thin);
      dryReflectionSources+=uint32_t(source.stage.wetReflectionOmitted);
      native_coverage::Emit("decal_card",[&](auto &row) {
        row.Key("definition_slot"); row.Int(source.slot);
        row.Key("entity"); row.Int(owner.entityNum);
        row.Key("ordinal"); row.Uint(source.ordinal);
        native_coverage::Text(row,"material",source.material->GetName());
        constexpr const char *operations[]={"lit_diffuse","filter","inverse_filter","add","alpha_over","alpha_add"};
        native_coverage::Text(row,"operation",operations[size_t(source.stage.operation)]);
        row.Key("area_tint"); row.Bool(source.areaTint);
        row.Key("thin_backed"); row.Bool(source.stage.thin);
        row.Key("wet_reflection_omitted"); row.Bool(source.stage.wetReflectionOmitted);
        if (source.looseRigid) {
          row.Key("rigid_receiver"); row.Int(source.masterSlot);
          row.Key("loose_rigid"); row.Bool(true);
          row.Key("fixed_area"); row.Bool(source.compiledArea);
        }
        if (plan.liquidPools) {
          row.Key("wet_mask_bound"); row.Bool(wetMasks[layer.source]!=0u);
        }
        row.Key("backed_triangles"); row.Uint(source.backedTriangles);
        row.Key("partial_triangles"); row.Uint(source.partialTriangles);
      });
      plan.decalOwners.push_back({source.slot,def,owner.hModel,source.material,
          source.material->CleanMutationVersion(),source.ordinal,source.valueIndex,
          source.stage.literal,source.stage.parms,owner.origin,owner.axis,source.areaTint,
          source.masterSlot,owner.entityNum,source.spawn,owner.hModel->Timestamp(),source.looseRigid,
          source.compiledArea && source.looseRigid});
      if (source.masterSlot>=0 && !plan.decalOwners.back().fixedArea) {
        auto &row=plan.decalOwners.back();
        const auto &master=world.ReadCleanEntityDef(source.masterSlot)->ReadCleanParms();
        if (source.looseRigid) {
          gpu::Affine affine{};
          if (ExtractRigidAffine(master,affine)) {
            row.origin=LooseCardLocalPoint(owner.origin,affine);
            row.axis=LooseCardLocalAxis(owner.axis,affine);
          }
        } else {
          row.origin=CardLocalPoint(owner.origin,master);
          row.axis=CardLocalAxis(owner,master);
        }
      }
    }
    layers.erase(std::remove_if(layers.begin(),layers.end(),
        [&](const Layer &layer) {
          return !sources[layer.source].valueIndex ||
              (layer.wetOnly && (wetMasks.empty() || !wetMasks[layer.source]));
        }),layers.end());
    if (layers.empty()) continue;

    const uint32_t header=++chartId;
    const auto [masterSlot,ordinal,triangle]=receiver;
    uint32_t transformRow=0;
    if (masterSlot<0) {
      plan.decalCharts.emplace_back(triangle,header);
    } else {
      auto &bound=plan.boundDecalReceivers[masterSlot];
      const auto &master=world.ReadCleanEntityDef(masterSlot)->ReadCleanParms();
      if (!bound.model) {
        bound.model=master.hModel;
        bound.modelTime=bound.model->Timestamp();
        bound.entity=master.entityNum;
        bound.spawn=gameLocal.spawnIds[bound.entity];
        ExtractRigidAffine(master,bound.sealedTransform);
        bound.transformRow=uint32_t(plan.decalRows.size());
        plan.decalRows.resize(plan.decalRows.size()+3);
      }
      const auto *material=EffectiveCardReceiverMaterial(master,ordinal);
      bound.primitives.push_back({ordinal,triangle,header,material->CleanMutationVersion(),material});
      transformRow=bound.transformRow;
    }
    maxLayers=std::max(maxLayers,uint32_t(layers.size()));
    const bool bounded=layers.size()>kDecalLayersPerBlock;
    multiBlockCharts+=uint32_t(bounded);
    uint32_t previousBlock=header;

    // The receiver's triangle already clips disjoint backing. Only near
    // overlaps require extra planes, and never enlarge the common layer row.
    for (auto &layer : layers) {
      if (layer.exclusions.empty()) continue;
      ++maskedLayers;
      layer.exclusionRow=uint32_t(plan.decalRows.size());
      plan.decalRows.push_back({uint32_t(layer.exclusions.size()),0,0,0});
      for (const auto &polygon : layer.exclusions) {
        const size_t header=plan.decalRows.size();
        plan.decalRows.push_back({});
        const double sign=decal_geometry::TwiceArea(polygon)>0.0 ? 1.0 : -1.0;
        for (size_t i=0;i<polygon.size();++i) {
          const auto &a=polygon[i], &b=polygon[(i+1)%polygon.size()];
          const double u=b[0]-a[0], v=b[1]-a[1];
          const double length=std::hypot(u,v);
          if (length<1.e-12) continue;
          plan.decalRows.push_back({DecalFloat(float(-sign*v/length)),DecalFloat(float(sign*u/length)),
              DecalFloat(float(sign*(v*a[0]-u*a[1])/length)),0});
        }
        plan.decalRows[header].x=uint32_t(plan.decalRows.size()-header-1);
      }
    }

    auto appendLayer=[&](const Layer &layer) {
      const auto &source=sources[layer.source];
      const auto &image=textures[layer.source];
      const uint32_t flags=(uint32_t(source.stage.operation)<<6u) |
          (image.encoding==native_frontend::Image::Encoding::YCoCg ? 2u:0u) |
          (image.repeat ? 4u:0u) | layer.edgeOwnership |
          (layer.wetOnly ? gpu::CompiledDecalWetOnly : 0u);
      plan.decalRows.push_back({image.bindlessIndex,source.valueIndex,flags,layer.exclusionRow});
      plan.decalRows.push_back(DecalAffineRow(layer.chart.u,layer.chart.origin));
      plan.decalRows.push_back(DecalAffineRow(layer.chart.v,layer.chart.origin));
      // Native UVs are packed as the original half texcoords.
      plan.decalRows.push_back({F32toF16(layer.uv[0].x)|(uint32_t(F32toF16(layer.uv[0].y))<<16),
          F32toF16(layer.uv[1].x)|(uint32_t(F32toF16(layer.uv[1].y))<<16),
          F32toF16(layer.uv[2].x)|(uint32_t(F32toF16(layer.uv[2].y))<<16),
          !wetMasks.empty() && wetMasks[layer.source] ? wetMasks[layer.source] : layer.triangle});
    };

    const bool addsRadiance=std::any_of(layers.begin(),layers.end(),[&](const Layer &layer) {
      return CardAddsRadiance(sources[layer.source].stage.operation);
    });
    if (masterSlot<0 && addsRadiance) plan.decalRadiancePrimitives.insert(triangle);
    idBounds spill;
    spill.Clear();
    for (const auto &layer : layers) {
      const auto op=sources[layer.source].stage.operation;
      if (op==CardOperation::Add || op==CardOperation::AlphaAdd) spill.AddBounds(layer.bounds);
    }
    if (!spill.IsCleared()) {
      plan.decalSpillBounds.emplace(header,spill);
      if (masterSlot<0) plan.areaDecalSpill.emplace_back(triangle,header);
    }
    for (size_t begin=0;begin<layers.size();begin+=kDecalLayersPerBlock) {
      const size_t end=std::min(begin+kDecalLayersPerBlock,layers.size());
      uint32_t block=header;
      if (bounded) {
        block=uint32_t(plan.decalRows.size());
        plan.decalRows[previousBlock].z=block;
        plan.decalRows.resize(plan.decalRows.size()+3);

        idBounds bounds;
        bounds.Clear();
        for (size_t i=begin;i<end;++i) bounds.AddBounds(layers[i].bounds);
        // Allow for the floating-point hit and affine footprint evaluation.
        const float magnitude=std::max(bounds[0].LengthFast(),bounds[1].LengthFast());
        bounds.ExpandSelf(0.02f+magnitude*1.e-5f);
        const auto &lo=bounds[0], &hi=bounds[1];
        plan.decalRows[block+1]={DecalFloat(lo.x),DecalFloat(lo.y),DecalFloat(lo.z),0};
        plan.decalRows[block+2]={DecalFloat(hi.x),DecalFloat(hi.y),DecalFloat(hi.z),0};
      }
      const uint32_t first=uint32_t(plan.decalRows.size());
      plan.decalRows[block]={first,uint32_t(end-begin),0,0};
      for (size_t i=begin;i<end;++i) appendLayer(layers[i]);
      previousBlock=block;
    }
    const bool hasWet=!wetMasks.empty() && std::any_of(layers.begin(),layers.end(),[&](const Layer &layer) {
      return wetMasks[layer.source]!=0u;
    });
    const bool onlyWet=hasWet && std::all_of(layers.begin(),layers.end(),[](const Layer &layer) {
      return layer.wetOnly;
    });
    plan.decalRows[header].w=(transformRow<<1)|uint32_t(addsRadiance) |
        (hasWet ? gpu::CompiledDecalChartHasWet : 0u) |
        (onlyWet ? gpu::CompiledDecalChartHasOnlyWet : 0u);
  }
  if (!plan.boundDecalReceivers.empty()) {
    plan.decalRows[0].y=uint32_t(plan.decalRows.size());
    plan.decalRows[0].z=rigidSlots;
    plan.decalRows.resize(plan.decalRows.size()+rigidSlots);
    for (auto &[slot,bound] : plan.boundDecalReceivers) {
      bound.primitiveRow=uint32_t(plan.decalRows.size());
      plan.decalRows.resize(plan.decalRows.size()+bound.primitives.size());
      root.ownedPayloadBytes+=sizeof(bound)+bound.primitives.size()*sizeof(bound.primitives.front());
    }
  }
  root.ownedPayloadBytes+=plan.decalRows.size()*sizeof(gpu::Uint4)
      +plan.decalOwners.size()*sizeof(CompiledWorldPublication::DecalOwner)
      +plan.decalCharts.size()*sizeof(plan.decalCharts.front());
  common->Printf("Compiled decal cards: sources=%u candidates=%u backed=%u charts=%u diffuse=%u filter=%u capacity_refused=%u bytes=%u multi_block=%u max_layers=%u area_tint=%u thin=%u masked_layers=%u triangle_cap_refused=%u inverse_filter=%u add=%u alpha_over=%u alpha_add=%u wet_reflection_omitted=%u\n",
      unsigned(sources.size()),unsigned(triangles.size()),admittedCards,chartId,
      operationCounts[0],operationCounts[1],capacityRefused,unsigned(plan.decalRows.size()*sizeof(gpu::Uint4)),
      multiBlockCharts,maxLayers,areaTintSources,thinSources,maskedLayers,triangleCapacityRefused,
      operationCounts[2],operationCounts[3],operationCounts[4],operationCounts[5],dryReflectionSources);
}
// Only observed card/receiver pairs are revisited. The row offsets are sealed,
// and each seed owns its primitive range even if the rigid slot is recycled.
const idRenderEntityLocal *ReadBoundCardDef(const idRenderWorldLocal &world, int entity, int spawn) {
  if (entity<0 || entity>=MAX_GENTITIES || gameLocal.spawnIds[entity]!=spawn) return nullptr;
  auto *owner=gameLocal.entities[entity];
  const auto *def=owner ? world.ReadCleanEntityDef(owner->GetModelDefHandle()) : nullptr;
  return def && def->ReadCleanParms().entityNum==entity ? def : nullptr;
}

void PrepareBoundDecals(const idRenderWorldLocal &world, const CompiledWorldPublication &plan,
    const UnifiedRigidRuntime &rigid, const UnifiedRigidFrameUpdate &update) {
  const auto epoch=NativeDeclEpoch121::Ready();
  if (epoch!=boundDecalDeclEpoch) {
    for (const auto &[slot,bound] : plan.boundDecalReceivers) boundDecalDirty.insert(slot);
    boundDecalDeclEpoch=epoch;
  }
  for (const auto &delta : update.slotDeltas) {
    if (const auto *def=world.ReadCleanEntityDef(int(delta.entityHandle))) {
      const auto found=boundDecalEntities.find(def->ReadCleanParms().entityNum);
      if (found!=boundDecalEntities.end())
        boundDecalDirty.insert(found->second.begin(),found->second.end());
    }
  }
  if (boundDecalDirty.empty()) return;

  auto rows=boundDecalRows ? std::make_shared<std::map<uint32_t,gpu::Uint4>>(*boundDecalRows)
                           : std::make_shared<std::map<uint32_t,gpu::Uint4>>();
  const auto directory=plan.decalRows[0].y;
  // Remove old routes first, since the same rigid slot may have been reassigned
  // to another marked owner in this publication.
  for (int slot : boundDecalDirty) {
    const auto old=boundDecalInstances.find(slot);
    if (old!=boundDecalInstances.end()) rows->erase(directory+old->second-2);
  }
  for (int slot : boundDecalDirty) {
    const auto &bound=plan.boundDecalReceivers.at(slot);
    const auto *def=ReadBoundCardDef(world,bound.entity,bound.spawn);
    const auto *master=def ? &def->ReadCleanParms() : nullptr;
    const auto *masterEntity=master ? CardGameOwner(world,def->index,*master) : nullptr;
    uint32_t instance=0;
    gpu::Affine transform{};
    const auto *model=epoch && masterEntity &&
        CardReceiverAvailable(*master) && master->hModel==bound.model && bound.model->Timestamp()==bound.modelTime
        ? rigid.table.FindDecalReceiver(def->index,bound.model,rigid.cache,instance,&transform) : nullptr;
    const bool atAnchor=model && decal_geometry::SameRigidDecalAnchor(bound.sealedTransform,transform);
    bool visible=false;
    for (const size_t i : boundDecalSources.at(slot)) {
      const auto &source=plan.decalOwners[i];
      const auto *sourceDef=source.fixedArea ? world.ReadCleanEntityDef(source.slot) :
          ReadBoundCardDef(world,source.entity,source.spawn);
      const auto *owner=sourceDef ? &sourceDef->ReadCleanParms() : nullptr;
      bool attached=false;
      if (model && owner) {
        if (source.fixedArea) {
          attached=atAnchor && sourceDef==source.identity && world.CleanAreaDirectoryOwned() &&
              sourceDef->CleanOwnedAreaInputs() && owner->origin==source.origin && owner->axis==source.axis;
        } else if (const auto *entity=CardGameOwner(world,sourceDef->index,*owner)) {
          attached=(source.looseRigid ? !entity->GetBindMaster() : ExactCardBind(*entity,masterEntity)) &&
              (source.looseRigid ? LooseCardLocalPoint(owner->origin,transform) :
                  CardLocalPoint(owner->origin,*master)).Compare(source.origin,0.002f) &&
              (source.looseRigid ? LooseCardLocalAxis(owner->axis,transform) :
                  CardLocalAxis(*owner,*master)).Compare(source.axis,0.0001f);
        }
      }
      gpu::Uint4 value{};
      if (attached && CardOwnerAvailable(*owner) &&
          owner->hModel==source.model && source.model->Timestamp()==source.modelTime &&
          NativeSurface(owner->hModel,source.ordinal).Shader()==source.material &&
          source.material->CleanMutationVersion()==source.revision) {
        CardStage stage;
        stage.literal=source.literal;
        stage.parms=source.parms;
        value=CardStageValue(stage,owner);
      }
      const auto &previous=decalOwnerValues ? (*decalOwnerValues)[i] : plan.decalRows[source.row];
      if (std::memcmp(&previous,&value,sizeof(value))!=0) decalOwnerPending[i]=value;
      visible|=value.w!=0;
    }

    const auto oldRoute=boundDecalInstances.find(slot);
    const auto oldInstance=oldRoute!=boundDecalInstances.end() ? oldRoute->second : 0u;
    uint32_t count=0;
    if (visible && instance>=2 && instance-2<plan.decalRows[0].z) {
      for (const auto &primitive : bound.primitives) {
        const auto range=std::lower_bound(model->decalReceiverRanges.begin(),model->decalReceiverRanges.end(),
            primitive.ordinal,[](const auto &a,uint32_t ordinal) { return a.ordinal<ordinal; });
        const auto *material=EffectiveCardReceiverMaterial(*master,primitive.ordinal);
        if (range==model->decalReceiverRanges.end() || range->ordinal!=primitive.ordinal ||
            primitive.triangle>=range->count || !material || material!=primitive.material ||
            !range->MatchesPermanentMaterial(material,primitive.materialRevision) ||
            material->CleanMutationVersion()!=primitive.materialRevision) continue;
        (*rows)[bound.primitiveRow+count++]={range->first+primitive.triangle,primitive.chart,0,0};
      }
      if (count) {
        boundDecalInstances[slot]=instance;
        (*rows)[directory+instance-2]={bound.primitiveRow,count,0,0};
        const float *basis[]={transform.row0,transform.row1,transform.row2};
        const Point origin{basis[0][3],basis[1][3],basis[2][3]};
        for (unsigned i=0;i<3;++i)
          (*rows)[bound.transformRow+i]=DecalAffineRow({basis[0][i],basis[1][i],basis[2][i]},origin);
      }
    }
    for (size_t i=count;i<bound.primitives.size();++i) rows->erase(bound.primitiveRow+uint32_t(i));
    if (!count) {
      boundDecalInstances.erase(slot);
      for (unsigned i=0;i<3;++i) rows->erase(bound.transformRow+i);
    }

    if (count && oldInstance!=instance && cvarSystem->GetCVarBool("r_cleanNativeCoverage"))
      common->Printf("Compiled bound decals: source_entity=%d receiver_entity=%d instance=%u charts=%u origin=(%.3f %.3f %.3f)\n",
          plan.decalOwners[boundDecalSources.at(slot).front()].entity,bound.entity,instance,count,
          transform.row0[3],transform.row1[3],transform.row2[3]);
  }
  boundDecalDirty.clear();
  const auto same=[](const auto &a,const auto &b) {
    return a.first==b.first && std::memcmp(&a.second,&b.second,sizeof(gpu::Uint4))==0;
  };
  if (boundDecalRows ? !std::equal(rows->begin(),rows->end(),boundDecalRows->begin(),boundDecalRows->end(),same)
                    : !rows->empty())
    boundDecalRows=std::move(rows);
}
} // namespace
