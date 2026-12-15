// Primary-only stochastic coverage from the accepted local producer.
// Exact hash constants, salts and pixel identity; no secondary policy imported.
import upt_primary_material;
import upt_scene_contract;
import upt_scene_geometry;
import upt_scene_bindings;
public struct UptPrimaryCoverageControls {
    public UptPrimaryMaterialControls material;
    public float4 lightInfo,portalWindowInfo;
    public uint2 pixel;
    public uint safetyMask;
};

// Receiver/emitter identities remain separate from the accepted primary
// stochastic key. Resident static buckets use lookup (0, global triangle).
public uint2 UptPrimaryCoverageKey(UptSceneTriangleAddress triangle)
{
    return triangle.instance.instanceKind==0u?uint2(0u,triangle.fact.legacyCanonicalPrimitive):
        uint2(triangle.instance.legacyCustomInstanceId,triangle.legacyPrimitive);
}
public UptSceneResponse UptPrimaryCoverageResponse(UptSceneCoverage coverage)
{
    UptSceneResponse response=(UptSceneResponse)0;
    response.flags=coverage.materialFlags;response.alphaTextureIndex=coverage.alphaTextureIndex;
    response.diffuseTextureIndex=coverage.diffuseTextureIndex;response.alphaCutoff=coverage.alphaCutoff;
    response.alphaTextureWidth=coverage.alphaWidth;response.alphaTextureHeight=coverage.alphaHeight;
    response.textureWidth=coverage.diffuseWidth;response.textureHeight=coverage.diffuseHeight;
    response.debugAlbedo=coverage.debugAlbedo;return response;
}
public bool UptPrimaryCoverageNeedsUv(UptPrimaryCoverageControls controls,uint flags,uint triangleFlags)
{
    uint surfaceClass=triangleFlags&kUptTriangleSurfaceClassMask,subtype=(triangleFlags>>24u)&15u;
    bool particle=((uint)controls.lightInfo.w&1u)!=0u&&surfaceClass==3u&&subtype==2u;
    bool glass=controls.portalWindowInfo.x>0.0&&surfaceClass==3u&&
        (subtype==4u||(subtype==1u&&(flags&0x400u)!=0u));
#if UPT_DIAGNOSTIC_SKIP_ALPHA_CLIP
    return particle||glass||(flags&(4u|16u))!=0u;
#else
    return particle||glass||(flags&(1u|4u|16u))!=0u;
#endif
}
public bool UptPrimaryCoverageNeedsVertexAlpha(uint triangleFlags)
{
    return (triangleFlags&kUptTriangleSurfaceClassMask)==3u&&((triangleFlags>>24u)&15u)==5u;
}

// Pure policy after required attributes are available. Used separately by the
// differential fixture so its oracle does not share new prepared resolution.
public bool UptPrimaryCoverageRejects(UptPrimaryCoverageControls controls,UptSceneCoverage coverage,
    uint triangleFlags,uint2 key,float2 barycentrics,float2 uv,float vertexAlpha,uint rayMode)
{
    if((controls.safetyMask&1u)!=0u)return false;
    if(UptPrimaryCoverageNeedsVertexAlpha(triangleFlags)&&vertexAlpha<=0.03)return true;
    if(!UptPrimaryCoverageNeedsUv(controls,coverage.materialFlags,triangleFlags))return false;
    bool shadow=rayMode!=0u&&rayMode!=3u&&rayMode!=4u;
    UptSceneResponse response=UptPrimaryCoverageResponse(coverage);
    if(UptPrimaryParticleDitherRejectsHit(controls,response,uv,barycentrics,key.x,key.y,triangleFlags,shadow))return true;
    if(UptPrimaryGlassFallbackRejectsHit(controls,response,uv,barycentrics,key.x,key.y,triangleFlags,shadow))return true;
    if(UptPrimaryAdditiveDecalRejectsHit(controls,response,uv,barycentrics,key.x,key.y,triangleFlags,shadow))return true;
    if(UptPrimaryFilterDecalRejectsHit(controls,response,uv,barycentrics,key.x,key.y,shadow,rayMode))return true;
    if((response.flags&1u)==0u)return false;
#if UPT_DIAGNOSTIC_SKIP_ALPHA_CLIP
    return false;
#else
    return UptPrimaryAlphaCoverage(controls.material,response,uv)<response.alphaCutoff;
#endif
}

public bool UptPrimaryPreparedCoverageRejects(UptPrimaryCoverageControls controls,
    UptSceneTriangleAddress facts,uint primitive,float2 barycentrics,uint rayMode,bool frontFace,out bool invalidMetadata)
{
    invalidMetadata=false;
    // Explicit new fail-closed correction: no invalid descriptor can cause an
    // IgnoreHit, and no fallback path dereferences its absent attributes.
    if(facts.fact.materialIndex>=gUptScene.coverageCount) {invalidMetadata=true;return false;}
    if((controls.safetyMask&1u)!=0u)return false;
    UptSceneCoverage coverage=gUptSceneCoverage[facts.fact.materialIndex];
#if UPT_COMPILED_MERGED_RIGID
    UptDissolve burn;
    if ((coverage.materialFlags & kUptMaterialSkinnedDissolve) != 0u &&
        UptSkinnedDissolveState(facts.instance, facts.fact.materialIndex, burn)) {
        // Like the ordinary MD5 cutout, the native front is a hardware back face.
        if (frontFace) return true;
#if UPT_DIAGNOSTIC_SKIP_ALPHA_CLIP
        return false;
#else
        if (!UptSceneResolveVertices(primitive,facts)) {invalidMetadata=true;return false;}
        const float3 w = float3(1.0f-barycentrics.x-barycentrics.y,barycentrics);
        const float2 uv = UptSceneUv(facts,0u).xy*w.x + UptSceneUv(facts,1u).xy*w.y + UptSceneUv(facts,2u).xy*w.z;
        const float4 texel = UptPrimaryDissolveTexel(controls.material, burn.image, UptDissolveUv(uv, burn));
        return texel.w < 0.0f || UptSkinnedDissolvePart(texel.w, burn.cutoffs) == 0u;
#endif
    }
#endif
    bool vertexAlpha=UptPrimaryCoverageNeedsVertexAlpha(facts.fact.triangleClassAndFlags);
    bool uvNeeded=UptPrimaryCoverageNeedsUv(controls,coverage.materialFlags,facts.fact.triangleClassAndFlags);
    if(!vertexAlpha&&!uvNeeded)return false;
    if(!UptSceneResolveVertices(primitive,facts)) {invalidMetadata=true;return false;}
    float3 weights=float3(1.0-barycentrics.x-barycentrics.y,barycentrics.x,barycentrics.y);
    float alpha=1.0;
    if(vertexAlpha)alpha=saturate(UptSceneColor(facts,0u)*weights.x+UptSceneColor(facts,1u)*weights.y+UptSceneColor(facts,2u)*weights.z).a;
    // Preserve GUI rejection before any UV/texture work.
    if(vertexAlpha&&alpha<=0.03)return true;
    float2 uv=float2(0,0);
    if(uvNeeded)uv=UptSceneUv(facts,0u).xy*weights.x+UptSceneUv(facts,1u).xy*weights.y+UptSceneUv(facts,2u).xy*weights.z;
#if UPT_COMPILED_MERGED_RIGID
    if ((coverage.materialFlags & kUptMaterialAnimatedUv) != 0u) {
        float2 transformed;
        if (!UptAnimatedAreaUv(facts.fact.materialIndex, 0u, uv,
            uint2(coverage.alphaWidth, coverage.alphaHeight), transformed)) return true;
        uv = transformed;
    }
#endif
    return UptPrimaryCoverageRejects(controls,coverage,facts.fact.triangleClassAndFlags,UptPrimaryCoverageKey(facts),barycentrics,uv,alpha,rayMode);
}
static const uint RT_SMOKE_MATERIAL_ADDITIVE_DECAL = 0x00000004u;
static const uint RT_SMOKE_MATERIAL_ADDITIVE_DECAL_WHITE_KEY = 0x00000800u;
static const uint RT_SMOKE_MATERIAL_FILTER_DECAL = 0x00000010u;
static const uint RT_SMOKE_MATERIAL_FILTER_DECAL_BLACK_KEY = 0x00000020u;
static const uint RT_SMOKE_MATERIAL_OBJECT_GLASS_FALLBACK = 0x00000400u;
static const uint RT_SMOKE_MATERIAL_PORTAL_WINDOW_FALLBACK = 0x00000200u;
static const uint RT_SMOKE_RAY_MODE_PRIMARY_ADDITIVE_EMISSIVE_COLLECT = 4u;
static const uint RT_SMOKE_RAY_MODE_PRIMARY_FILTER_DECAL_COMPOSITE = 3u;
static const uint RT_SMOKE_SURFACE_CLASS_TRANSLUCENT = 3u;
static const uint RT_SMOKE_TRANSLUCENT_SUBTYPE_MASK = 0x0f000000u;
static const uint RT_SMOKE_TRANSLUCENT_SUBTYPE_OBJECT_GLASS = 1u;
static const uint RT_SMOKE_TRANSLUCENT_SUBTYPE_PORTAL_WINDOW = 4u;
static const uint RT_SMOKE_TRANSLUCENT_SUBTYPE_SHIFT = 24u;
static const uint RT_SMOKE_TRANSLUCENT_SUBTYPE_SMOKE_PARTICLE = 2u;
static const uint RT_SMOKE_TRIANGLE_EMISSIVE_STAGE_OFF = 0x00040000u;
public float UptPrimaryHashToUnitFloat(uint hash)
{
    hash ^= hash >> 16;
    hash *= 2246822519u;
    hash ^= hash >> 13;
    hash *= 3266489917u;
    hash ^= hash >> 16;
    return ((hash >> 8) & 0x00ffffffu) * (1.0 / 16777215.0);
}
public uint UptPrimaryAlphaStochasticHash(UptPrimaryCoverageControls controls, uint stableHash, uint salt)
{
    const uint2 pixel = controls.pixel;
    return stableHash ^
        pixel.x * 1597334677u ^
        pixel.y * 3812015801u ^
        salt * 3266489917u;
}
public float UptPrimaryAdditiveDecalMaterialOpacity(UptSceneResponse material, float3 albedo)
{
    if ((material.flags & RT_SMOKE_MATERIAL_ADDITIVE_DECAL_WHITE_KEY) != 0u)
    {
        return 1.0 - min(min(albedo.r, albedo.g), albedo.b);
    }
    return max(max(albedo.r, albedo.g), albedo.b);
}
public bool UptPrimaryAdditiveDecalRejectsHit(UptPrimaryCoverageControls controls, UptSceneResponse material, float2 texCoord, float2 barycentrics, uint instanceId, uint primitiveIndex, uint triangleClassAndFlags, bool shadowRay)
{
    if ((material.flags & RT_SMOKE_MATERIAL_ADDITIVE_DECAL) == 0u)
    {
        return false;
    }
    if (!shadowRay && (triangleClassAndFlags & RT_SMOKE_TRIANGLE_EMISSIVE_STAGE_OFF) != 0u)
    {
        return false;
    }
    if (shadowRay)
    {
        return true;
    }
    const float opacity = saturate(UptPrimaryAdditiveDecalMaterialOpacity(material, UptPrimarySampleDiffuseTexture(controls.material, material, texCoord).rgb) * 0.5);
    const uint2 ditherCell = uint2(floor(frac(abs(texCoord)) * 128.0));
    const uint2 baryCell = uint2(saturate(barycentrics) * 255.0);
    const uint hash =
        primitiveIndex * 2246822519u ^
        instanceId * 3266489917u ^
        ditherCell.x * 668265263u ^
        ditherCell.y * 747796405u ^
        baryCell.x * 2891336453u ^
        baryCell.y * 277803737u;
    return opacity < UptPrimaryHashToUnitFloat(UptPrimaryAlphaStochasticHash(controls, hash, 7u));
}
public bool UptPrimaryFilterDecalRejectsHit(UptPrimaryCoverageControls controls, UptSceneResponse material, float2 texCoord, float2 barycentrics, uint instanceId, uint primitiveIndex, bool shadowRay, uint rayMode)
{
    if ((material.flags & RT_SMOKE_MATERIAL_FILTER_DECAL) == 0u)
    {
        return false;
    }
    if (shadowRay)
    {
        return true;
    }
    if (rayMode == RT_SMOKE_RAY_MODE_PRIMARY_FILTER_DECAL_COMPOSITE ||
        rayMode == RT_SMOKE_RAY_MODE_PRIMARY_ADDITIVE_EMISSIVE_COLLECT)
    {
        return false;
    }
    const float3 albedo = UptPrimarySampleDiffuseTexture(controls.material, material, texCoord).rgb;
    const bool blackKey = (material.flags & RT_SMOKE_MATERIAL_FILTER_DECAL_BLACK_KEY) != 0u;
    const float key = (blackKey ? max(max(albedo.r, albedo.g), albedo.b) : 1.0 - min(min(albedo.r, albedo.g), albedo.b)) * 0.5;
    const uint2 ditherCell = uint2(floor(frac(abs(texCoord)) * 128.0));
    const uint2 baryCell = uint2(saturate(barycentrics) * 255.0);
    const uint hash =
        primitiveIndex * 668265263u ^
        instanceId * 2246822519u ^
        ditherCell.x * 3266489917u ^
        ditherCell.y * 668265263u ^
        baryCell.x * 747796405u ^
        baryCell.y * 2891336453u;
    return saturate(key) < UptPrimaryHashToUnitFloat(UptPrimaryAlphaStochasticHash(controls, hash, 11u));
}
public bool UptPrimaryParticleDitherRejectsHit(UptPrimaryCoverageControls controls, UptSceneResponse material, float2 texCoord, float2 barycentrics, uint instanceId, uint primitiveIndex, uint triangleClassAndFlags, bool shadowRay)
{
    const uint smokeParticleFlags = (uint)controls.lightInfo.w;
    if ((smokeParticleFlags & 1u) == 0u)
    {
        return false;
    }
    const uint surfaceClass = triangleClassAndFlags & kUptTriangleSurfaceClassMask;
    const uint translucentSubtype = (triangleClassAndFlags & RT_SMOKE_TRANSLUCENT_SUBTYPE_MASK) >> RT_SMOKE_TRANSLUCENT_SUBTYPE_SHIFT;
    if (surfaceClass != RT_SMOKE_SURFACE_CLASS_TRANSLUCENT || translucentSubtype != RT_SMOKE_TRANSLUCENT_SUBTYPE_SMOKE_PARTICLE)
    {
        return false;
    }
    if (shadowRay)
    {
        return true;
    }
    const float textureMask = UptPrimaryAlphaCoverage(controls.material, material, texCoord);
    const float2 wrappedTexCoord = frac(abs(texCoord));
    const float2 edgeDistance = min(wrappedTexCoord, 1.0 - wrappedTexCoord);
    const float edgeFade = (smokeParticleFlags & 2u) != 0u
        ? saturate(min(edgeDistance.x, edgeDistance.y) * 8.0)
        : 1.0;
    const float alpha = saturate(textureMask * edgeFade * saturate(controls.lightInfo.z));
    const uint2 ditherCell = uint2(floor(wrappedTexCoord * 128.0));
    const uint2 baryCell = uint2(saturate(barycentrics) * 255.0);
    const uint hash =
        primitiveIndex * 747796405u ^
        instanceId * 2891336453u ^
        ditherCell.x * 277803737u ^
        ditherCell.y * 3266489917u ^
        baryCell.x * 668265263u ^
        baryCell.y * 2246822519u;
    return alpha < UptPrimaryHashToUnitFloat(UptPrimaryAlphaStochasticHash(controls, hash, 23u));
}
public bool UptPrimaryGlassFallbackRejectsHit(UptPrimaryCoverageControls controls, UptSceneResponse material, float2 texCoord, float2 barycentrics, uint instanceId, uint primitiveIndex, uint triangleClassAndFlags, bool shadowRay)
{
    if (controls.portalWindowInfo.x <= 0.0)
    {
        return false;
    }
    const uint surfaceClass = triangleClassAndFlags & kUptTriangleSurfaceClassMask;
    const uint translucentSubtype = (triangleClassAndFlags & RT_SMOKE_TRANSLUCENT_SUBTYPE_MASK) >> RT_SMOKE_TRANSLUCENT_SUBTYPE_SHIFT;
    if (surfaceClass != RT_SMOKE_SURFACE_CLASS_TRANSLUCENT)
    {
        return false;
    }
    const bool portalWindow = translucentSubtype == RT_SMOKE_TRANSLUCENT_SUBTYPE_PORTAL_WINDOW;
    const bool objectGlass =
        translucentSubtype == RT_SMOKE_TRANSLUCENT_SUBTYPE_OBJECT_GLASS &&
        (material.flags & RT_SMOKE_MATERIAL_OBJECT_GLASS_FALLBACK) != 0u;
    if (!portalWindow && !objectGlass)
    {
        return false;
    }
    const float4 alphaTexel = UptPrimarySampleAlphaTexture(controls.material, material, texCoord);
    const float textureMask = saturate(max(alphaTexel.a, max(max(alphaTexel.r, alphaTexel.g), alphaTexel.b)));
    float opacity = max(saturate(textureMask * controls.portalWindowInfo.y), saturate(controls.portalWindowInfo.z));
    if ((material.flags & RT_SMOKE_MATERIAL_PORTAL_WINDOW_FALLBACK) != 0u)
    {
        opacity = max(opacity, 0.18);
    }
    if (objectGlass)
    {
        opacity = max(saturate(textureMask * 0.22), 0.12);
    }
    if (shadowRay)
    {
        opacity *= saturate(controls.portalWindowInfo.w);
    }
    const float2 wrappedTexCoord = frac(abs(texCoord));
    const uint2 ditherCell = uint2(floor(wrappedTexCoord * 192.0));
    const uint2 baryCell = uint2(saturate(barycentrics) * 255.0);
    const uint hash =
        primitiveIndex * 1597334677u ^
        instanceId * 3812015801u ^
        ditherCell.x * 747796405u ^
        ditherCell.y * 2891336453u ^
        baryCell.x * 277803737u ^
        baryCell.y * 3266489917u;
    return opacity < UptPrimaryHashToUnitFloat(UptPrimaryAlphaStochasticHash(controls, hash, 37u));
}
