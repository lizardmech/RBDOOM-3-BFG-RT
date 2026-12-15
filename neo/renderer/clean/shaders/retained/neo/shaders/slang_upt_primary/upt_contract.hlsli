// UPT rebuild wire contracts. Original local implementation; no external code.
// One declaration source is compiled by C++, HLSL and Slang. Scalar layout.
#ifndef RB_UPT_PRIMARY_CONTRACT
#define RB_UPT_PRIMARY_CONTRACT
#ifdef __cplusplus
#include <cstdint>
namespace rb { namespace upt { namespace primary {
struct Uint4 { std::uint32_t x, y, z, w; };
struct Float4 { float x, y, z, w; };
#define UPT_UINT std::uint32_t
#define UPT_UINT4 Uint4
#define UPT_FLOAT4 Float4
#define UPT_PUBLIC
#else
#define UPT_UINT uint
#define UPT_UINT4 uint4
#define UPT_FLOAT4 float4
#ifndef UPT_PUBLIC
#define UPT_PUBLIC
#endif
#endif

UPT_PUBLIC struct UptReceiverCommon
{
    UPT_PUBLIC UPT_UINT4 position;
    UPT_PUBLIC UPT_UINT4 geometry;
    UPT_PUBLIC UPT_UINT4 shading;
    UPT_PUBLIC UPT_UINT4 viewControl;
    UPT_PUBLIC UPT_UINT4 diffuse;
    UPT_PUBLIC UPT_UINT4 specularClass;
};
UPT_PUBLIC struct UptReceiverIdentity
{
    UPT_PUBLIC UPT_UINT4 material;
    UPT_PUBLIC UPT_UINT4 instance;
};
UPT_PUBLIC struct UptSceneInstance
{
    UPT_PUBLIC UPT_UINT firstGeometry, geometryCount, currentTransformIndex, previousTransformIndex;
    UPT_PUBLIC UPT_UINT legacyCustomInstanceId, instanceKind, stableInstanceIdLo, stableInstanceIdHi;
    UPT_PUBLIC UPT_UINT previousPositionPool, previousPositionBase, previousPositionCount, continuityFlags;
    UPT_PUBLIC UPT_UINT topologyEpoch, reserved0, reserved1, reserved2;
};
UPT_PUBLIC struct UptSceneGeometry
{
    UPT_PUBLIC UPT_UINT attributePool, indexBase, indexCount, positionBase;
    UPT_PUBLIC UPT_UINT vertexCount, normalBase, tangentBase, bitangentBase;
    UPT_PUBLIC UPT_UINT uvBase, colorBase, colorAddBase, triangleFactBase;
    UPT_PUBLIC UPT_UINT uniformMaterialIndex, uniformStableMaterialId, uniformTriangleClassFlags, legacyPrimitiveBase;
    UPT_PUBLIC UPT_UINT primitiveCount, geometryFlags, emissiveMapBase, coveragePolicyIndex;
};
UPT_PUBLIC struct UptSceneTransform
{
    UPT_PUBLIC UPT_FLOAT4 row0, row1, row2;
};
UPT_PUBLIC struct UptSceneTriangleFact
{
    UPT_PUBLIC UPT_UINT materialIndex, stableMaterialId, triangleClassAndFlags, legacyCanonicalPrimitive;
};
// The merged dynamic TLAS instance may contain unrelated deformation histories.
// Address this through the existing per-triangle dispatch map, not instance flags.
UPT_PUBLIC struct UptSceneMergedMotion
{
    UPT_PUBLIC UPT_UINT dynamicTriangleOffset, triangleCount, dynamicIndexOffset, dynamicVertexOffset;
    UPT_PUBLIC UPT_UINT vertexCount, previousPositionOffset, flags, reserved;
};
UPT_PUBLIC struct UptSceneCoverage
{
    UPT_PUBLIC UPT_UINT materialFlags, alphaTextureIndex, diffuseTextureIndex;
    UPT_PUBLIC float alphaCutoff;
    UPT_PUBLIC UPT_UINT alphaWidth, alphaHeight, diffuseWidth, diffuseHeight;
    UPT_PUBLIC UPT_FLOAT4 debugAlbedo;
};
UPT_PUBLIC struct UptSceneResponse
{
    UPT_PUBLIC UPT_FLOAT4 debugAlbedo, emissiveColor;
    UPT_PUBLIC UPT_UINT diffuseTextureIndex, alphaTextureIndex, normalTextureIndex, specularTextureIndex, emissiveTextureIndex;
    UPT_PUBLIC float alphaCutoff;
    UPT_PUBLIC UPT_UINT flags;
    UPT_PUBLIC UPT_UINT textureWidth, textureHeight, alphaTextureWidth, alphaTextureHeight;
    UPT_PUBLIC UPT_UINT normalTextureWidth, normalTextureHeight, specularTextureWidth, specularTextureHeight;
    UPT_PUBLIC UPT_UINT emissiveTextureWidth, emissiveTextureHeight;
    UPT_PUBLIC UPT_UINT classification0, classification1, classification2;
};
UPT_PUBLIC struct UptSceneFeature
{
    UPT_PUBLIC UPT_UINT materialKind, materialCaps, lobeCaps, passSupport;
    UPT_PUBLIC UPT_UINT modifierKind, parameterRecordIndex, recordAbiVersion, reserved1;
};
UPT_PUBLIC struct UptSceneParameters
{
    UPT_PUBLIC UPT_FLOAT4 params0, params1;
    UPT_PUBLIC UPT_UINT4 orderedStages0, orderedStages1, orderedStageTextures0, orderedStageTextures1;
};
UPT_PUBLIC struct UptSceneCounts
{
    UPT_PUBLIC UPT_UINT abiVersion, instanceCount, geometryCount, publicationGeneration;
    UPT_PUBLIC UPT_UINT currentTransformCount, previousTransformCount, responseCount, coverageCount;
    UPT_PUBLIC UPT_UINT featureCount, parameterCount, dynamicStageCount, emitterCount;
    UPT_PUBLIC UPT_UINT dynamicPreviousPositionCount, skinnedPreviousPositionCount, mergedMotionCount, mergedMotionIndexCount;
    UPT_PUBLIC UPT_UINT4 pools[4]; // vertex/index/triangle-fact counts, pool generation
    UPT_PUBLIC UPT_UINT previousStaticVertexCount, previousStaticIndexCount, previousStaticTriangleCount, previousStaticMaterialIndexCount;
};
UPT_PUBLIC struct UptPrimaryHitFacts
{
    UPT_PUBLIC UPT_UINT instanceOrdinal, geometryIndex, primitiveIndex;
    UPT_PUBLIC float hitT, barycentricX, barycentricY;
    UPT_PUBLIC UPT_UINT flags, reserved;
};
UPT_PUBLIC struct UptPrimaryTraceState
{
    UPT_PUBLIC UptPrimaryHitFacts hit;
    UPT_PUBLIC UPT_UINT rayMode, ignoreInstanceId, ignorePrimitiveIndex, ignoreMaterialId;
    UPT_PUBLIC UPT_UINT debugFlags;
    UPT_PUBLIC float debugX, debugY, debugZ;
};
UPT_PUBLIC struct UptPrimaryLeanPayload
{
    UPT_PUBLIC UptPrimaryTraceState trace;
    UPT_PUBLIC UPT_UINT signageMaterialIndex, signagePackedUv;
    UPT_PUBLIC float signageHitT;
};
UPT_PUBLIC struct UptPrimaryModifierPayload
{
    UPT_PUBLIC UptPrimaryTraceState trace;
    UPT_PUBLIC UPT_UINT decalCount;
    UPT_PUBLIC UPT_UINT decalMaterialIndex[3], decalPackedUv[3], decalSortKey[3];
    UPT_PUBLIC float decalHitT[3];
    UPT_PUBLIC UPT_UINT liquidRawCount, liquidRetainedCount, liquidStatusMask, liquidRejectionCount;
    UPT_PUBLIC UPT_UINT liquidInstanceId[4], liquidMaterialIndex[4], liquidPrimitiveIndex[4];
    UPT_PUBLIC UPT_UINT liquidBarycentricXBits[4], liquidBarycentricYBits[4];
    UPT_PUBLIC float liquidHitT[4];
};
UPT_PUBLIC struct UptPrimaryShadowPayload
{
    UPT_PUBLIC UPT_UINT hit, rayMode, ignoreInstanceId, ignorePrimitiveIndex, ignoreMaterialId;
};

#undef UPT_UINT
#undef UPT_UINT4
#undef UPT_FLOAT4
#undef UPT_PUBLIC
#ifdef __cplusplus
}}}
#endif
#endif
