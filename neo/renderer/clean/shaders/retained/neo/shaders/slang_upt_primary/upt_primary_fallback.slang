import upt_primary_surface;
import upt_primary_geometry;
// Explicit invalid-metadata correction; never reads scene/material resources.
public UptPrimarySurface UptPrimaryInvalidMetadataSurface(float hitT,float3 origin,float3 direction)
{
    UptPrimarySurface s=(UptPrimarySurface)0;s.valid=1u;s.worldPos=origin+direction*hitT;s.linearDepth=hitT;
    s.viewDir=UptPrimarySafeNormalize(origin-s.worldPos,-direction);
    s.geometryNormal=s.shadingNormal=s.viewDir;s.materialId=s.materialIndex=s.instanceId=s.primitiveIndex=0xffffffffu;
    s.surfaceClass=0xffffffffu;s.material.materialId=s.material.materialIndex=s.material.emissiveTextureIndex=0xffffffffu;
    s.material.diffuseAlbedo=float3(1,0,1);s.material.roughness=s.material.opacity=1.0;return s;
}
