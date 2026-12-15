// Temporary stage-2 boundary. The caller supplies its existing record type;
// this module imports no old scene, material or traversal implementation.
#ifndef UPT_LEGACY_RECORD
#error UPT_LEGACY_RECORD must name the caller's complete 176-byte record
#endif
#ifndef UPT_ADAPTER_PUBLIC
#define UPT_ADAPTER_PUBLIC
#endif
UPT_ADAPTER_PUBLIC UptLegacyReceiverWords UptReceiverWords(UPT_LEGACY_RECORD r)
{
    UptLegacyReceiverWords w;
    w.header=r.header;
    w.position=asuint(r.worldPositionAndViewDepth);
    w.geometry=asuint(r.geometricNormalAndRoughness);
    w.shading=asuint(r.shadingNormalAndOpacity);
    w.view=asuint(r.viewDirectionAndReserved);
    w.diffuse=asuint(r.albedoAndAlphaCutoff);
    w.specular=asuint(r.specularF0AndReserved);
    w.emission=asuint(r.emissiveAndHeight);
    w.motion=asuint(r.previousPositionOrMotion);
    w.material=r.materialAndSurface;
    w.instance=r.instancePrimitiveObject;
    return w;
}
UPT_ADAPTER_PUBLIC UPT_LEGACY_RECORD UptReceiverLegacy(UptLegacyReceiverWords w)
{
    UPT_LEGACY_RECORD r;
    r.header=w.header;
    r.worldPositionAndViewDepth=asfloat(w.position);
    r.geometricNormalAndRoughness=asfloat(w.geometry);
    r.shadingNormalAndOpacity=asfloat(w.shading);
    r.viewDirectionAndReserved=asfloat(w.view);
    r.albedoAndAlphaCutoff=asfloat(w.diffuse);
    r.specularF0AndReserved=asfloat(w.specular);
    r.emissiveAndHeight=asfloat(w.emission);
    r.previousPositionOrMotion=asfloat(w.motion);
    r.materialAndSurface=w.material;
    r.instancePrimitiveObject=w.instance;
    return r;
}
#undef UPT_LEGACY_RECORD
#undef UPT_ADAPTER_PUBLIC
