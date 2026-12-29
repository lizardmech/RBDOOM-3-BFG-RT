// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef UPT_LIQUID_POOL_PRIMARY
import upt04_initial_bindings;
import upt04_initial_control;
#endif
import upt05_material_openpbr;

public struct UptReceiverDecal {
    public float3 diffuse;
    public float3 multiplier;
    public float3 additive;
    public float3 physicalAdditive;
    public float3 irisEmission;
    public float3 decalTransmission;
    public float3 screenEmission;
    public uint screenLightGeneration;
    public bool marked;
};

#ifdef UPT_COMPILED_DECALS
import upt_projected_decal_address;
import upt04_material_texture_decode;
import upt_material_response;
#ifdef UPT_LIQUID_POOL_PRIMARY
import upt_primary_texture;
// Use the primary pipeline's own set-1 binding in its wet material reader.
#define gUpt04MaterialTextures gUptPrimaryTextures
#endif

float3 DecalDecode(float4 texel, bool ycocg, float3 encodedTint)
{
    const float3 rgb = ycocg ? Upt04MaterialYCoCgToRgb(texel) : saturate(texel.rgb);
    const float3 encoded = rgb * encodedTint;
    return select(encoded<=0.04045,encoded/12.92,pow((encoded+0.055)/1.055,2.4));
}

float2 UptWorldScreenAtlasUv(uint tile, float2 uv)
{
    const float2 size = float2(640.0, 480.0);
    const float2 local = clamp(uv * size, float2(0.5), size - 0.5);
    return (local + float2(tile % 4u, tile / 4u) * size) /
        (size * float2(4.0, 2u * (kUptScreenTileCount / 4u)) + float2(0.0, 1.0));
}

public float3 UptWorldScreenLightMean(uint slot, uint generation)
{
    const int2 address = int2(slot * 2u, 3840);
    const float3 tag = gUpt04MaterialTextures[kUptScreenAtlasTexture].Load(
        int3(address + int2(1, 0), 0)).rgb;
    const float3 expected = float3(float(generation & 2047u),
        float((generation >> 11u) & 2047u), float(generation >> 22u));
    if (generation == 0u || any(tag != expected)) return 0.0;
    return gUpt04MaterialTextures[kUptScreenAtlasTexture].Load(int3(address, 0)).rgb;
}

void UptSampleWorldScreen(uint tile, float2 uv, SamplerState sampler,
    out float3 emission, out float3 transmission)
{
    const float2 atlasUv = UptWorldScreenAtlasUv(tile, uv);
    const float4 packed = gUpt04MaterialTextures[kUptScreenAtlasTexture].SampleLevel(sampler, atlasUv, 0.0);
    emission = max(packed.rgb, 0.0);
    transmission = float3(saturate(packed.a));
    if (packed.a < 0.0)
        transmission = gUpt04MaterialTextures[kUptScreenAtlasTexture].SampleLevel(
            sampler, atlasUv + float2(0.0, 1920.0 / 3841.0), 0.0).rgb;
}

public float UptWorldScreenGain(uint4 header, uint tile, uint physicalGain, bool cameraView)
{
    const bool weapon = (header.w & (1u << tile)) != 0u;
    return asfloat(cameraView && !weapon ? header.z : physicalGain);
}

public bool UptFreeScreenLayers(float3 origin, float3 direction, float nearT, float farT,
    SamplerState sampler, out float3 contribution, out float3 transmission, bool weapon=false, bool cameraView=false)
{
    contribution = 0.0;
    transmission = 1.0;
    const uint base = gUptDecalRows[0].w;
    if (base == 0u) return false;
    uint remaining = weapon ? gUptDecalRows[base].w : gUptDecalRows[base].y;
    bool layered = false;
    // Order intersecting layers front-to-back. Ordinarily a ray hits at most
    // one, so disjoint rectangles are considered only once.
    while (remaining != 0u && any(transmission > 0.0)) {
        uint tile = kUptScreenTileCount;
        float2 selectedUv = 0.0;
        float closest = farT;
        uint candidates = remaining;
        while (candidates != 0u) {
            const uint candidate = firstbitlow(candidates);
            const uint bit = 1u << candidate;
            candidates &= ~bit;
            const uint row = base + 1u + candidate * kUptScreenRowsPerTile;
            const float4 plane = asfloat(gUptDecalRows[row + 3u]);
            const float facing = -dot(plane.xyz, direction);
            if (facing > 1e-6) {
                const float distance = dot(plane, float4(origin, 1.0)) / facing;
                if (distance >= nearT && distance < farT) {
                    const float2 uv = UptWorldScreenUv(gUptDecalRows, row, origin + distance * direction);
                    const float4 bounds = asfloat(gUptDecalRows[row + 4u]);
                    if (all(uv >= bounds.xy) && all(uv <= bounds.zw)) {
                        if (distance < closest) {
                            closest = distance;
                            selectedUv = uv;
                            tile = candidate;
                        }
                        continue;
                    }
                }
            }
            remaining &= ~bit;
        }
        if (tile == kUptScreenTileCount) break;
        remaining &= ~(1u << tile);
        const uint physicalGain = gUptDecalRows[base + 1u + tile * kUptScreenRowsPerTile].w;
        const float brightness = UptWorldScreenGain(gUptDecalRows[base], tile, physicalGain, cameraView);
        float3 emission, layerTransmission;
        UptSampleWorldScreen(tile, selectedUv, sampler, emission, layerTransmission);
        contribution += transmission * brightness * emission;
        transmission *= layerTransmission;
        layered = true;
    }
    return layered;
}

float2 DecalUv(uint bits) { return f16tof32(uint2(bits & 65535u,bits >> 16u)); }

bool DecalBackingExcluded(StructuredBuffer<uint4> rows, uint clipRow, float2 uv)
{
    if (clipRow==0u) return false;
    const uint end=rows[0].x;
    if (clipRow>=end) return true;
    const uint polygons=rows[clipRow++].x;
    if (polygons>16u) return true;
    for (uint polygon=0u;polygon<polygons;++polygon) {
        if (clipRow>=end) return true;
        const uint edges=rows[clipRow++].x;
        if (edges<3u || edges>min(16u,end-clipRow)) return true;
        bool inside=true;
        for (uint edge=0u;edge<edges;++edge) {
            const float3 halfPlane=asfloat(rows[clipRow+edge].xyz);
            inside=inside && dot(float3(uv,1.0),halfPlane)>=0.0;
        }
        if (inside) return true;
        clipRow+=edges;
    }
    return false;
}

// The original receiver triangle clips one side. The projected original
// card barycentrics clip the other and retain its independent texture UVs.
public UptReceiverDecal UptLoadReceiverDecal(uint chart, float3 position,
    StructuredBuffer<uint4> rows, SamplerState materialSampler, uint textureCount, float3 towardViewer, bool cameraView=false,
    bool coverageOnly=false)
{
    UptReceiverDecal decal=(UptReceiverDecal)0;
    decal.multiplier=float3(1.0);
    decal.decalTransmission=float3(1.0);
    if (chart==0u) return decal;
    if (chart>=kUptScreenFirstChart && chart-kUptScreenFirstChart<kUptScreenTileCount) {
        const uint tile=chart-kUptScreenFirstChart;
        const uint base=rows[0].w;
        const uint row=base+1u+tile*kUptScreenRowsPerTile;
        float2 uv;
        if (!UptProjectWorldScreen(rows,row,position,towardViewer,uv))
            return decal;
        float3 emission;
        UptSampleWorldScreen(tile,uv,materialSampler,emission,decal.multiplier);
        decal.screenEmission=emission*UptWorldScreenGain(rows[base],tile,rows[row].w,cameraView);
        decal.screenLightGeneration=rows[row+5u].w;
        decal.marked=true;
        return decal;
    }
    uint count,stride;
    rows.GetDimensions(count,stride);
    if (chart>=count) return decal;
    uint4 span=rows[chart];
    const uint transform=(span.w&0x3fffffffu)>>1u;
    if (transform!=0u) {
        if (transform>=count || count-transform<3u) return decal;
        const float4 point=float4(position,1.0);
        position=float3(dot(point,asfloat(rows[transform])),
                        dot(point,asfloat(rows[transform+1u])),
                        dot(point,asfloat(rows[transform+2u])));
    }
    // The common single block is stored directly in the chart header.
    const bool bounded=span.y==0u;
    uint block=bounded ? span.z : chart;
    while (block!=0u && block<count) {
        span=rows[block];
        if (span.x>=count || span.y>min(16u,(count-span.x)/4u)) return decal;
        const uint next=span.z;
        if (bounded) {
            if (count-block<3u || span.x!=block+3u) return decal;
            const float3 lo=asfloat(rows[block+1u].xyz);
            const float3 hi=asfloat(rows[block+2u].xyz);
            if (any(position<lo) || any(position>hi)) {
                block=next>block ? next : 0u;
                continue;
            }
        }
        for (uint i=0u;i<span.y;++i) {
            const uint first=span.x+i*4u;
            const uint4 layer=rows[first];
            // Wet-only records have no dry counterpart. Their film is
            // evaluated by the receiver material, independently of dry blends.
            const uint wetOnly=1u<<9;
            if ((layer.z&wetOnly)!=0u || layer.x>=textureCount || layer.y>=count) continue;
            const uint4 owner=rows[layer.y];
            if (owner.w==0u) continue;
            const float4 point=float4(position,1.0);
            const float u=dot(point,asfloat(rows[first+1u]));
            const float v=dot(point,asfloat(rows[first+2u]));
            const float w=1.0-u-v;
            // Orient shared edges oppositely so only one native triangle owns the seam.
            const float e=1.0e-5;
            if (min(u,min(v,w)) < -e ||
                (abs(u)<=e && (layer.z&8u)==0u) ||
                (abs(v)<=e && (layer.z&16u)==0u) ||
                (abs(w)<=e && (layer.z&32u)==0u))
                continue;
            if (DecalBackingExcluded(rows,layer.w,float2(u,v))) continue;
            const uint4 uvRow=rows[first+3u];
            // Chart film replaces this dry tint on the substrate. Keep the
            // other operators in their original ordered stream.
            if ((uvRow.w&0x80000000u)!=0u) continue;
            // The screen selector needs the same marked predicate as the
            // endpoint reader, without fetching pigment or walking later layers.
            if (coverageOnly) {
                decal.marked=true;
                return decal;
            }
            const uint3 texcoords=uvRow.xyz;
            const float2 uv=DecalUv(texcoords.x)*(1.0-u-v)
                + DecalUv(texcoords.y)*u + DecalUv(texcoords.z)*v;
            const uint index=NonUniformResourceIndex(layer.x);
            float2 sampleUv=frac(uv);
            if ((layer.z&4u)==0u) {
                uint width,height;
                gUpt04MaterialTextures[index].GetDimensions(width,height);
                const float2 halfTexel=0.5/float2(width,height);
                sampleUv=clamp(uv,halfTexel,1.0-halfTexel);
            }
            const float4 texel=gUpt04MaterialTextures[index]
                .SampleLevel(materialSampler,sampleUv,0.0);
            const float3 tint=asfloat(owner.xyz);
            const uint operation=(layer.z>>6u)&7u;
            const bool litDiffuse=operation==0u;
            const float3 value=DecalDecode(texel,(layer.z&2u)!=0u,litDiffuse ? float3(1.0) : tint);
            if (litDiffuse) {
                decal.diffuse+=value*tint;
            } else {
                // Compose this ambient draw after all earlier receiver/card contributions.
                const float alpha=saturate(texel.a*asfloat(owner.w&0x7fffffffu));
                float3 multiplier=float3(1.0);
                float3 additive=float3(0.0);
                switch (operation) {
                case 1u: multiplier=saturate(value); break;
                case 2u: multiplier=1.0-saturate(value); break;
                case 3u: additive=value; break;
                case 4u: multiplier=float3(1.0-alpha); additive=alpha*value; break;
                case 5u: additive=alpha*value; break;
                }
                decal.multiplier*=multiplier;
                decal.decalTransmission*=multiplier;
                decal.additive=decal.additive*multiplier+additive;
                decal.physicalAdditive=decal.physicalAdditive*multiplier+
                    ((operation==3u || operation==5u) ? additive : float3(0.0));
            }
            decal.marked=true;
        }
        block=next>block ? next : 0u;
    }
    return decal;
}

public bool UptPermanentDecalAddsRadiance(uint chart)
{
    return chart>=kUptScreenFirstChart || (chart!=0u && (gUptDecalRows[chart].w&1u)!=0u);
}

#ifndef UPT_LIQUID_POOL_PRIMARY
public UptReceiverDecal UptLoadReceiverDecal(uint chart, float3 position, float3 towardViewer=float3(0.0), bool cameraView=false)
{
    return UptLoadReceiverDecal(chart,position,gUptDecalRows,gUpt04MaterialSampler,
        gUpt04Control.logicalTextureCount,towardViewer,cameraView);
}
#endif

// Matches ProjectedBlend and ProjectedStageFlags in CompiledProjectedDecals.inl.
static const uint kProjectedFilter=0u;
static const uint kProjectedInverseRgb=1u;
static const uint kProjectedAdd=2u;
static const uint kProjectedInverseAlpha=3u;
static const uint kProjectedAlphaAdd=5u;
static const uint kProjectedIrisFilter=6u;
static const uint kProjectedIrisAdd=7u;
static const uint kProjectedOperationMask=7u;
static const uint kProjectedVertexColor=1u<<3u;
static const uint kProjectedInverseVertex=1u<<4u;
static const uint kProjectedYCoCg=1u<<5u;
static const uint kProjectedRepeat=1u<<6u;
static const uint kProjectedBlackBorder=1u<<7u;
static const uint kProjectedStageHasParameters=1u<<8u;
static const uint kProjectedImageShift=9u;

float4 ProjectedDecalColor(uint packed)
{
    return float4((uint4(packed)>>uint4(0u,8u,16u,24u))&255u)*(1.0/255.0);
}

float4 SampleProjectedDecal(uint image,uint flags,float2 uv,SamplerState materialSampler)
{
    const uint index=NonUniformResourceIndex(image);
    if ((flags&kProjectedRepeat)!=0u)
        return gUpt04MaterialTextures[index].SampleLevel(materialSampler,frac(uv),0.0);
    uint width,height;
    gUpt04MaterialTextures[index].GetDimensions(width,height);
    const float2 size=float2(width,height);
    const float2 halfTexel=0.5/size;
    float4 texel=gUpt04MaterialTextures[index]
        .SampleLevel(materialSampler,clamp(uv,halfTexel,1.0-halfTexel),0.0);
    if ((flags&kProjectedBlackBorder)!=0u) {
        // Fade the clamped sample over the half-texel border to native black.
        const float2 edge=saturate(min(uv,1.0-uv)*size+0.5);
        const float coverage=edge.x*edge.y;
        if ((flags&kProjectedYCoCg)==0u) {
            // TR_CLAMP_TO_ZERO uses opaque black, including for source-alpha blends.
            texel=lerp(float4(0.0,0.0,0.0,1.0),texel,coverage);
        } else {
            texel.xy=lerp(float2(0.50196078),texel.xy,coverage);
            texel.w*=coverage;
        }
    }
    return texel;
}

public UptReceiverDecal UptApplyProjectedDecal(UptReceiverDecal decal,uint chart,float3 position,
    StructuredBuffer<uint4> decalRows,SamplerState materialSampler,uint textureCount,
    float3 towardViewer, bool cameraView)
{
    if (chart==0u) return decal;
    const uint base=decalRows[0].x;
    if (base==0u || chart>decalRows[base].x) return decal;
    const uint4 receiver=decalRows[base+chart];
    const float4 point=float4(position,1.0);
    for (uint batch=0u;batch<(receiver.w&0x7fffffffu);++batch) {
        const uint4 rows=decalRows[base+receiver.z+batch];
        uint cursor=base+rows.x;
        for (uint stage=0u;stage<rows.y;++stage) {
            const uint4 state=decalRows[cursor++];
            const uint image=state.x>>kProjectedImageShift;
            const uint flags=state.x&((1u<<kProjectedImageShift)-1u);
            float4 s=float4(1.0,0.0,0.0,1.0);
            float3 t=float3(0.0,1.0,0.0);
            if ((flags&kProjectedStageHasParameters)!=0u) {
                s=asfloat(decalRows[cursor++]);
                const uint4 second=decalRows[cursor++];
                // The wet recipe carries a separate alpha texture. There is
                // no dry stage for these projected records in the baseline.
                if (second.w!=0u) continue;
                t=asfloat(second.xyz);
            }
            if (image>=textureCount) continue;
            const uint operation=flags&kProjectedOperationMask;
            const float3 tint=asfloat(state.yzw);
            if (operation==kProjectedIrisFilter || operation==kProjectedIrisAdd) {
                // The head owns the actual hit, motion, material and depth.
                // Only an aperture in front of that hit on this ray can
                // affect it. Select once even along a shared triangle edge.
                float nearest=0.125;
                float2 pupil=0.0;
                uint gains=0u;
                bool found=false;
                for (uint face=0u;face<rows.w;++face) {
                    const uint first=base+rows.z+face*4u;
                    const float4 plane=asfloat(decalRows[first+3u]);
                    const float facing=-dot(plane.xyz,towardViewer);
                    if (!(facing>1.e-5)) continue;
                    const float distance=dot(plane,point)/facing;
                    if (!(distance>0.0 && distance<=nearest)) continue;
                    const float4 at=float4(position+distance*towardViewer,1.0);
                    const float u=dot(at,asfloat(decalRows[first]));
                    const float v=dot(at,asfloat(decalRows[first+1u]));
                    const float w=1.0-u-v;
                    if (min(u,min(v,w)) < -1.e-5) continue;
                    const uint4 coords=decalRows[first+2u];
                    pupil=DecalUv(coords.x)*w+DecalUv(coords.y)*u+DecalUv(coords.z)*v;
                    gains=coords.w;
                    found=true;
                    nearest=distance;
                }
                if (found) {
                    const float4 sample=SampleProjectedDecal(image,flags,pupil,materialSampler);
                    const float3 rgb=DecalDecode(sample,(flags&kProjectedYCoCg)!=0u,tint);
                    if (operation==kProjectedIrisFilter) {
                        decal.multiplier*=rgb;
                        decal.decalTransmission*=rgb;
                        decal.additive*=rgb;
                        decal.physicalAdditive*=rgb;
                        decal.irisEmission*=rgb;
                    } else {
                        decal.irisEmission+=rgb*f16tof32(cameraView ? (gains&65535u) : (gains>>16u));
                    }
                    decal.marked=true;
                }
                continue;
            }
            for (uint footprint=0u;footprint<rows.w;++footprint) {
                const uint first=base+rows.z+footprint*4u;
                const float u=dot(point,asfloat(decalRows[first]));
                const float v=dot(point,asfloat(decalRows[first+1u]));
                const float w=1.0-u-v;
                const uint4 coords=decalRows[first+2u];
                const float e=1.0e-5;
                if (min(u,min(v,w)) < -e ||
                    (abs(u)<=e && (coords.w&8u)==0u) ||
                    (abs(v)<=e && (coords.w&16u)==0u) ||
                    (abs(w)<=e && (coords.w&32u)==0u))
                    continue;
                const float3 uv=float3(DecalUv(coords.x)*w+DecalUv(coords.y)*u+DecalUv(coords.z)*v,1.0);
                float4 vertexColor=float4(1.0);
                if ((flags&kProjectedVertexColor)!=0u) {
                    const uint3 colors=decalRows[first+3u].xyz;
                    vertexColor=ProjectedDecalColor(colors.x)*w+ProjectedDecalColor(colors.y)*u+
                        ProjectedDecalColor(colors.z)*v;
                    if ((flags&kProjectedInverseVertex)!=0u) vertexColor=1.0-vertexColor;
                    vertexColor=saturate(vertexColor);
                }
                const float2 sampleUv=float2(dot(uv,s.xyz),dot(uv,t));
                const float4 texel=SampleProjectedDecal(image,flags,sampleUv,materialSampler);
                const float3 value=DecalDecode(texel,(flags&kProjectedYCoCg)!=0u,tint*vertexColor.rgb);
                // The native world shader converts alpha before blending, too.
                float3 multiplier=float3(1.0);
                float3 additive=float3(0.0);
                switch (operation) {
                case kProjectedFilter: multiplier=saturate(value); break;
                case kProjectedInverseRgb: multiplier=1.0-saturate(value); break;
                case kProjectedAdd: additive=value; break;
                default: {
                    const float encodedAlpha=saturate(texel.a*s.w*vertexColor.a);
                    const float alpha=encodedAlpha<=0.04045 ? encodedAlpha/12.92 :
                        pow((encodedAlpha+0.055)/1.055,2.4);
                    if (operation!=kProjectedAlphaAdd) multiplier=float3(1.0-alpha);
                    if (operation!=kProjectedInverseAlpha) additive=alpha*value;
                    break;
                }
                }
                decal.multiplier*=multiplier;
                decal.decalTransmission*=multiplier;
                decal.additive=decal.additive*multiplier+additive;
                decal.physicalAdditive=decal.physicalAdditive*multiplier+
                    ((operation==kProjectedAdd || operation==kProjectedAlphaAdd) ? additive : float3(0.0));
                decal.screenEmission*=multiplier;
                decal.marked=true;
            }
        }
    }
    return decal;
}

#ifndef UPT_LIQUID_POOL_PRIMARY
public UptReceiverDecal UptApplyProjectedDecal(UptReceiverDecal decal,uint chart,float3 position,
    float3 towardViewer=float3(0.0),bool cameraView=false)
{
    return UptApplyProjectedDecal(decal,chart,position,gUptDecalRows,gUpt04MaterialSampler,
        gUpt04Control.logicalTextureCount,towardViewer,cameraView);
}
#endif

// Chart lookup yields a single film on the underlying receiver. All accepted
// artwork has unit film depth. A tie keeps the first record in packed chart
// order (permanent layers, then native projected batches).
struct UptLiquidPoolWinner {
    float coverage;
    float opacity;
    uint mask;
    uint pigment;
    uint pigmentFlags;
    bool inversePigment;
    float2 maskUv;
    float2 pigmentUv;
    float3 tint;
    float3 gradientU;
    float3 gradientV;
};

public bool UptPermanentHasLiquidFilm(uint chart)
{
    return chart!=0u && chart<kUptScreenFirstChart && (gUptDecalRows[chart].w&0x80000000u)!=0u;
}

public bool UptPermanentIsOnlyFilm(uint chart)
{
    return chart!=0u && chart<kUptScreenFirstChart && (gUptDecalRows[chart].w&0x40000000u)!=0u;
}

// A single housing triangle can carry the screen and separate artwork.
// Only test the dry layer footprint where the actual ray projects onto
// a resident screen. Film has already been applied to the substrate.
public uint UptPrimaryReceiverChart(uint permanent,uint instance,uint primitive,
    float3 position,float3 towardViewer,SamplerState materialSampler,uint textureCount)
{
    const uint screen=UptFindWorldScreen(instance,primitive,position,towardViewer);
    if (permanent==0u || UptPermanentIsOnlyFilm(permanent)) return screen;
    if (screen==0u) return permanent;
    const UptReceiverDecal coverage=UptLoadReceiverDecal(permanent,position,gUptDecalRows,
        materialSampler,textureCount,towardViewer,false,true);
    return coverage.marked ? permanent : screen;
}

float WetMaskAt(uint mask,float2 uv,SamplerState sampler)
{
    return saturate(SampleProjectedDecal(mask&0x3fffffffu,
        (mask&0x40000000u)!=0u ? kProjectedRepeat : 0u,uv,sampler).a);
}

void PickLiquidPool(inout UptLiquidPoolWinner winner,uint mask,uint pigment,uint pigmentFlags,
    bool inversePigment,float2 maskUv,float2 pigmentUv,float3 tint,float opacity,
    float3 gradientU,float3 gradientV,SamplerState sampler)
{
    if (opacity<=0.0) return;
    const float coverage=WetMaskAt(mask,maskUv,sampler)*opacity;
    if (coverage<=winner.coverage) return;
    winner.coverage=coverage;
    winner.opacity=opacity;
    winner.mask=mask;
    winner.pigment=pigment;
    winner.pigmentFlags=pigmentFlags;
    winner.inversePigment=inversePigment;
    winner.maskUv=maskUv;
    winner.pigmentUv=pigmentUv;
    winner.tint=tint;
    winner.gradientU=gradientU;
    winner.gradientV=gradientV;
}

bool LiquidPoolInside(float3 bary,uint edgeOwnership)
{
    const float e=1.0e-5;
    return min(bary.x,min(bary.y,bary.z))>=-e &&
        (abs(bary.y)>e || (edgeOwnership&8u)!=0u) &&
        (abs(bary.z)>e || (edgeOwnership&16u)!=0u) &&
        (abs(bary.x)>e || (edgeOwnership&32u)!=0u);
}

void PickPermanentLiquidPool(uint chart,float3 position,uint textureCount,SamplerState sampler,
    inout UptLiquidPoolWinner winner)
{
    if (!UptPermanentHasLiquidFilm(chart)) return;
    uint4 header=gUptDecalRows[chart];
    const uint transform=(header.w&0x3fffffffu)>>1u;
    float4 rowX=float4(1,0,0,0),rowY=float4(0,1,0,0),rowZ=float4(0,0,1,0);
    if (transform!=0u) {
        rowX=asfloat(gUptDecalRows[transform]);
        rowY=asfloat(gUptDecalRows[transform+1u]);
        rowZ=asfloat(gUptDecalRows[transform+2u]);
        const float4 p=float4(position,1.0);
        position=float3(dot(p,rowX),dot(p,rowY),dot(p,rowZ));
    }
    const float4 p=float4(position,1.0);
    const bool bounded=header.y==0u;
    uint block=bounded ? header.z : chart;
    const uint limit=gUptDecalRows[0].x;
    while (block!=0u && block<limit) {
        const uint4 span=gUptDecalRows[block];
        const uint next=span.z>block ? span.z : 0u;
        if (span.x>=limit || span.y>min(16u,(limit-span.x)/4u)) return;
        if (bounded && (any(position<asfloat(gUptDecalRows[block+1u].xyz)) ||
            any(position>asfloat(gUptDecalRows[block+2u].xyz)))) {
            block=next;
            continue;
        }
        for (uint i=0u;i<span.y;++i) {
            const uint first=span.x+4u*i;
            const uint4 coords=gUptDecalRows[first+3u];
            if ((coords.w&0x80000000u)==0u || (coords.w&0x3fffffffu)>=textureCount) continue;
            const uint4 layer=gUptDecalRows[first];
            if (layer.x>=textureCount || layer.y>=limit) continue;
            const uint4 owner=gUptDecalRows[layer.y];
            if (owner.w==0u) continue;
            const float4 chartU=asfloat(gUptDecalRows[first+1u]);
            const float4 chartV=asfloat(gUptDecalRows[first+2u]);
            const float u=dot(p,chartU),v=dot(p,chartV);
            if (!LiquidPoolInside(float3(1.0-u-v,u,v),layer.z) ||
                DecalBackingExcluded(gUptDecalRows,layer.w,float2(u,v))) continue;
            const float2 uv0=DecalUv(coords.x), uv1=DecalUv(coords.y)-uv0, uv2=DecalUv(coords.z)-uv0;
            const float2 uv=uv0+uv1*u+uv2*v;
            const float3 uWorld=chartU.x*rowX.xyz+chartU.y*rowY.xyz+chartU.z*rowZ.xyz;
            const float3 vWorld=chartV.x*rowX.xyz+chartV.y*rowY.xyz+chartV.z*rowZ.xyz;
            const uint flags=((layer.z&2u)!=0u ? kProjectedYCoCg : 0u) |
                ((layer.z&4u)!=0u ? kProjectedRepeat : 0u);
            PickLiquidPool(winner,coords.w,layer.x,flags,((layer.z>>6u)&7u)==2u,
                uv,uv,asfloat(owner.xyz),saturate(asfloat(owner.w&0x7fffffffu)),
                uv1.x*uWorld+uv2.x*vWorld,uv1.y*uWorld+uv2.y*vWorld,sampler);
        }
        block=next;
    }
}

void PickProjectedLiquidPool(uint chart,float3 position,uint textureCount,SamplerState sampler,
    inout UptLiquidPoolWinner winner)
{
    if (chart==0u) return;
    const uint base=gUptDecalRows[0].x;
    if (base==0u || chart>gUptDecalRows[base].x) return;
    const uint4 receiver=gUptDecalRows[base+chart];
    if ((receiver.w&0x80000000u)==0u) return;
    const float4 p=float4(position,1.0);
    for (uint batch=0u;batch<(receiver.w&0x7fffffffu);++batch) {
        const uint4 rows=gUptDecalRows[base+receiver.z+batch];
        // A wet recipe publishes exactly one pigment with two parameter rows.
        if (rows.y!=1u) continue;
        const uint stage=base+rows.x;
        const uint4 state=gUptDecalRows[stage];
        const uint flags=state.x&((1u<<kProjectedImageShift)-1u);
        if ((flags&kProjectedStageHasParameters)==0u) continue;
        const uint4 second=gUptDecalRows[stage+2u];
        const uint mask=second.w;
        const uint pigment=state.x>>kProjectedImageShift;
        if ((mask&0x80000000u)==0u || (mask&0x3fffffffu)>=textureCount || pigment>=textureCount) continue;
        const float4 s=asfloat(gUptDecalRows[stage+1u]);
        const float3 t=asfloat(second.xyz);
        for (uint i=0u;i<rows.w;++i) {
            const uint first=base+rows.z+4u*i;
            const float4 chartU=asfloat(gUptDecalRows[first]);
            const float4 chartV=asfloat(gUptDecalRows[first+1u]);
            const float u=dot(p,chartU),v=dot(p,chartV);
            const float3 bary=float3(1.0-u-v,u,v);
            const uint4 coords=gUptDecalRows[first+2u];
            if (!LiquidPoolInside(bary,coords.w)) continue;
            const uint3 colors=gUptDecalRows[first+3u].xyz;
            const float4 vertex=ProjectedDecalColor(colors.x)*bary.x+
                ProjectedDecalColor(colors.y)*u+ProjectedDecalColor(colors.z)*v;
            const float3 tint=asfloat(state.yzw)*((flags&kProjectedVertexColor)==0u ? float3(1.0) :
                (flags&kProjectedInverseVertex)!=0u ? 1.0-saturate(vertex.rgb) : saturate(vertex.rgb));
            const float2 uv0=DecalUv(coords.x), uv1=DecalUv(coords.y)-uv0, uv2=DecalUv(coords.z)-uv0;
            const float2 uv=uv0+uv1*u+uv2*v;
            const float3 sampleUv=float3(uv,1.0);
            PickLiquidPool(winner,mask,pigment,flags,(flags&kProjectedOperationMask)==kProjectedInverseRgb,
                uv,float2(dot(s.xyz,sampleUv),dot(t,sampleUv)),tint,saturate(s.w*vertex.a),
                uv1.x*chartU.xyz+uv2.x*chartV.xyz,uv1.y*chartU.xyz+uv2.y*chartV.xyz,sampler);
        }
    }
}

// The inverse stage stores a destination multiplier's complement in the
// authored texture domain. Linearizing it before inversion would transmit
// more background light. Ordinary dry decals retain their own decode.
public float UptLiquidPoolResponse(float4 texel,bool ycocg,float3 tint,bool inversePigment,
    float coverage,inout float3 base,inout float3 f0,inout float roughness)
{
    const float3 encoded=ycocg ? Upt04MaterialYCoCgToRgb(texel) : saturate(texel.rgb);
    float3 transmission=clamp(inversePigment ? 1.0-saturate(encoded*tint) :
        DecalDecode(texel,ycocg,tint),1.0/1024.0,1.0);
    const float low=min(transmission.x,min(transmission.y,transmission.z));
    const float high=max(transmission.x,max(transmission.y,transmission.z));
    // Avoid stretching a near-neutral BC colour block to a fully saturated
    // pigment. Allow one 5-bit step of error at each end of the channel range.
    const float minRange=inversePigment ? 2.0/31.0 : 1.0e-5;
    const float3 selective=(transmission-low)/max(high-low,minRange);
    float3 pigment=0.30*(1.0-low)*selective;
    if (inversePigment) {
        // Both the complement and its 0.30 pigment return are artwork values.
        // Decode separately before mixing with the linear receiver. Multiply
        // stages already used DecalDecode above.
        transmission=UptArtworkLinear3(transmission);
        pigment=UptArtworkLinear3(pigment);
    }
    base=lerp(base,saturate(base*transmission+pigment),coverage);

    // The one available specular lobe belongs to the air/liquid interface
    // in the interior (IOR 1.5). Only the rim retains substrate specular.
    // Publish authored zero before the primary mirror vs GGX choice.
    // On inverse splats the mask also follows the fading pigment. Replacing
    // all substrate specular at 35% leaves a dark mirror rim, especially on
    // metal. Keep the dense core (upper fifth of the mask) fully coated.
    const float coat=smoothstep(0.0,inversePigment ? 0.80 : 0.35,coverage);
    f0=lerp(f0,float3(0.04),coat);
    roughness*=1.0-coat;
    return coat;
}

public bool UptApplyLiquidPool(uint permanent,uint projected,float3 position,float3 ng,float3 wo,
    uint textureCount,SamplerState sampler,inout float3 base,inout float3 f0,inout float roughness,
    inout float3 ns)
{
    UptLiquidPoolWinner winner=(UptLiquidPoolWinner)0;
    PickPermanentLiquidPool(permanent,position,textureCount,sampler,winner);
    PickProjectedLiquidPool(projected,position,textureCount,sampler,winner);
    if (winner.coverage<=0.0) return false;

    const float4 texel=SampleProjectedDecal(winner.pigment,winner.pigmentFlags,winner.pigmentUv,sampler);
    const float coat=UptLiquidPoolResponse(texel,(winner.pigmentFlags&kProjectedYCoCg)!=0u,
        winner.tint,winner.inversePigment,winner.coverage,base,f0,roughness);

    const uint index=NonUniformResourceIndex(winner.mask&0x3fffffffu);
    uint width,height;
    gUpt04MaterialTextures[index].GetDimensions(width,height);
    const float2 texelSize=1.0/float2(width,height);
    const float2 dx=float2(texelSize.x,0),dy=float2(0,texelSize.y);
    float2 uv0=winner.maskUv-dx,uv1=winner.maskUv+dx,uv2=winner.maskUv-dy,uv3=winner.maskUv+dy;
    if ((winner.mask&0x40000000u)!=0u) {
        uv0=frac(uv0); uv1=frac(uv1); uv2=frac(uv2); uv3=frac(uv3);
    } else {
        const float2 lo=0.5*texelSize,hi=1.0-lo;
        uv0=clamp(uv0,lo,hi); uv1=clamp(uv1,lo,hi);
        uv2=clamp(uv2,lo,hi); uv3=clamp(uv3,lo,hi);
    }
    const float a0=gUpt04MaterialTextures[index].SampleLevel(sampler,uv0,0.0).a;
    const float a1=gUpt04MaterialTextures[index].SampleLevel(sampler,uv1,0.0).a;
    const float a2=gUpt04MaterialTextures[index].SampleLevel(sampler,uv2,0.0).a;
    const float a3=gUpt04MaterialTextures[index].SampleLevel(sampler,uv3,0.0).a;
    const float2 slope=0.625*winner.opacity*float2(a1-a0,a3-a2);
    float3 tangent=Upt05OpenPbrSafeNormalize(cross(winner.gradientV,ng),float3(0.0));
    if (dot(tangent,winner.gradientU)<0.0) tangent=-tangent;
    float3 bitangent=cross(ng,tangent);
    if (dot(bitangent,winner.gradientV)<0.0) bitangent=-bitangent;
    const float3 film=Upt05OpenPbrSafeNormalize(ng-tangent*slope.x-bitangent*slope.y,ng);
    const float3 blended=Upt05OpenPbrSafeNormalize(lerp(ns,film,coat),ng);
    if (dot(blended,ng)>0.05 && dot(blended,wo)>0.0) ns=blended;
    return true;
}

public float UptDecalDiffuseCosine(float3 normal, float3 wi, float3 wo)
{
    return dot(normal,wo)>0.0 ? saturate(dot(normal,wi)) : 0.0;
}

public float3 UptDecalDiffuseResponse(UptReceiverDecal decal,
    float3 normal,float3 wi,float3 wo)
{
    return decal.diffuse*(UptDecalDiffuseCosine(normal,wi,wo)*kUpt05PbrInvPi);
}
#endif
