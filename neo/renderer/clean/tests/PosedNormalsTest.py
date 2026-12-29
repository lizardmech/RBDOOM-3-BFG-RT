# SPDX-License-Identifier: GPL-3.0-or-later
"""Use Slang's CPU target to exercise the actual posed-frame and shading helpers."""
import ctypes
from _ctypes import FreeLibrary
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile

PROBE = r"""
import upt_primary_surface;
import upt_skin_exit;
import upt04_hit_contract;
import upt_primary_material;
import upt_primary_geometry;
import upt_scene_contract;
RWStructuredBuffer<uint> failures;

UptSkinFace makeFace(uint3 ids,uint mask,float3 p,float3 q,float3 r,float3 n,float3 m,float3 l)
{
    UptSkinFace f;
    f.ids=ids; f.mask=mask;
    f.p0=p; f.p1=q; f.p2=r;
    f.n0=n; f.n1=m; f.n2=l;
    return f;
}

float across(float3 p,float3 l,float t,float3 u,float3 v,float3 a,float3 b,
             float3 nu,float3 nv,float3 na,float3 nb)
{
    return UptSkinExitWeight(p,l,t,makeFace(uint3(0,1,2),7,u,v,a,nu,nv,na),
        makeFace(uint3(1,0,3),7,v,u,b,nv,nu,nb));
}

uint checkFan()
{
    // H1 neck, idle frame zero. Both sides of diagonal 369-363
    // have the same exit 652. Only 659 shares an edge with it.
    float3 u=float3(.762754,2.342195,6.533823),v=float3(1.007364,2.822304,5.473551);
    float3 w=float3(.391755,2.663412,6.096619);
    float3 nu=float3(-.039,.835,.543),nv=float3(.307,.866,.386),nw=float3(.008,.803,.591);
    UptSkinFace a=makeFace(uint3(369,368,363),4,v,float3(1.372020,2.515655,5.870028),u,
        nv,float3(.142,.953,.260),nu);
    UptSkinFace b=makeFace(uint3(363,364,369),3,u,w,v,nu,nw,nv);
    UptSkinFace dst=makeFace(uint3(363,365,364),7,u,float3(-.153278,2.049812,6.521868),w,
        nu,float3(-.323,.638,.701),nw);
    float3 l=normalize(float3(-.905,-.025,.425)),p=lerp(v,u,.77);
    float x=UptSkinExitWeight(lerp(p,a.p1,.001),l,.2215,a,dst);
    float y=UptSkinExitWeight(lerp(p,b.p1,.001),l,.2205,b,dst);
    if (!(x>.69 && x<.72 && abs(x-y)<.005)) return 1;
    // The same positions without topology proof have zero weight.
    a.mask=0;
    if (UptSkinExitWeight(p,l,.221,a,dst)!=0) return 1;
    a.mask=4; a.ids.z+=1000;
    if (UptSkinExitWeight(p,l,.221,a,dst)!=0) return 1;
    // Mirrored winding and folded-back geometry must still block.
    dst.p1=2*dst.p0-dst.p1;
    if (UptSkinExitWeight(p,l,.221,b,dst)!=0) return 1;
    Upt04VisibilityIgnore skip=Upt04MakeVisibilityIgnore(2063,104);
    if (!Upt04VisibilityIgnoresCandidate(skip,2063,104) ||
        Upt04VisibilityIgnoresCandidate(skip,2063,204) ||
        Upt04VisibilityIgnoresCandidate(skip,2064,104)) return 1;
    return 0;
}

// Refit the two pairs from the Hangar lighting trace using the recorded
// positions, barycentrics, smooth normals and unshifted center-ray distances.
// Neighbor found is necessary but never sufficient for visibility.
uint checkCrossing(uint src, uint dst, float3 p, float3 light, float t,
    float3 u, float3 v, float3 a, float3 b, float3 nu, float3 nv, float3 na, float3 nb)
{
    uint errors=0;
    uint owner=2063u;
    uint key=UptSkinExitKey(owner,src,0,0);
    if (key!=(0x80000000u | (owner<<16u) | src)) ++errors;
    float w=across(p,light,t,u,v,a,b,nu,nv,na,nb);
    if (!(w>0.96 && w<=1.0)) ++errors;
    // Reverse illumination, a flipped endpoint normal, a distant hit and
    // a degenerate triangle must not create new support.
    if (across(p,-light,t,u,v,a,b,nu,nv,na,nb)!=0.0 ||
        across(p,light,t,u,v,a,b,-nu,nv,na,nb)!=0.0 ||
        across(p,light,11.0,u,v,a,b,nu,nv,na,nb)!=0.0 ||
        across(p,light,t,u,v,u,b,nu,nv,na,nb)!=0.0) ++errors;
    // Repose the same patch with a rigid rotation and translation.
    float3 d=float3(-4,2,1);
    float moved=across(p.yzx+d,light.yzx,t,u.yzx+d,v.yzx+d,a.yzx+d,b.yzx+d,
                                 nu.yzx,nv.yzx,na.yzx,nb.yzx);
    if (abs(moved-w)>0.0001) ++errors;
    UptSkinCrossing clear=(UptSkinCrossing)0;
    if (!UptSkinCollectExit(clear,owner,owner,12,0,dst,true,t) ||
        !UptSkinCollectExit(clear,owner,owner,12,0,dst,true,t)) ++errors;
    // Put a thin disk on the original ray before and just beyond the exit.
    // The old face bias for an ordinary lit face misses both disks.
    float3 g=normalize(cross(a-u,v-u));
    float3 offset=0.75*g+0.25*light;
    const float radius=0.005;
    if (length(offset-light*dot(offset,light))<=radius) ++errors;
    for (int j=0;j<3;++j) {
        float hitDistance=j==0 ? t*0.5 : (j==1 ? t+0.01 : 11.0);
        float3 center=p+hitDistance*light;
        float s=dot(center-p,light);
        if (!(s>0 && length(p+s*light-center)<radius)) ++errors;
        // Same-draw and different-draw blockers, in either traversal order.
        UptSkinCrossing before=(UptSkinCrossing)0, after=clear;
        if (UptSkinCollectExit(before,owner,owner,12,0,99,true,s) &&
            UptSkinCollectExit(before,owner,owner,12,0,dst,true,t)) ++errors;
        if (UptSkinCollectExit(after,owner,owner,12,0,99,true,s) ||
            UptSkinCollectExit(after,owner,owner+1,13,0,dst,true,s)) ++errors;
    }
    UptSkinCrossing invalid=(UptSkinCrossing)0;
    if (UptSkinCollectExit(invalid,owner,owner+1,13,0,dst,true,t) ||
        UptSkinCollectExit(invalid,owner,owner,12,1,dst,true,t) ||
        UptSkinCollectExit(invalid,owner,owner,12,0,dst,false,t)) ++errors;
    return errors;
}

uint checkSkinEdges()
{
    uint errors=0;
    errors+=checkFan();
    if (UptSkinExitKey(32768,0,0,0)!=0 || UptSkinExitKey(1,65536,0,0)!=0 ||
        UptSkinExitKey(2063,419,1,0)!=0 || UptSkinExitKey(2063,419,1,asuint(0.5))!=asuint(0.5))
        ++errors;
    // Frame 1941, (1177,480).
    errors+=checkCrossing(419,608,float3(512.788818,-1673.986816,177.925400),
        float3(-0.478973,0.273239,0.834221),0.0209333,
        float3(512.61377,-1674.26196,178.35837),float3(513.68053,-1672.46338,175.69059),
        float3(514.57780,-1674.86130,174.39557),float3(510.45640,-1673.22327,178.75537),
        float3(0.64948,0.16674,0.78630),float3(0.71876,0.73080,0.40777),
        float3(0.77916,0.22174,0.20154),float3(0.20526,0.56132,0.86709));
    // Frame 1917, (982,420).
    errors+=checkCrossing(610,611,float3(512.397034,-1676.430786,178.051361),
        float3(-0.471332,0.303423,0.828119),0.21541974,
        float3(511.58136,-1676.46241,179.11356),float3(514.19201,-1676.22582,175.85585),
        float3(511.46261,-1678.20166,177.44987),float3(512.71277,-1673.23499,178.41228),
        float3(0.41248,-0.37848,0.88393),float3(0.81924,-0.42633,0.53051),
        float3(0.37839,-0.83944,0.47630),float3(0.66306,0.21367,0.78778));
    return errors;
}

[shader("compute")]
[numthreads(1,1,1)]
void checkNormals()
{
    uint errors = 0;
    UptPrimarySurfaceInput input = (UptPrimarySurfaceInput)0;
    input.hitT = 1.0;
    UptPrimaryMaterialControls controls = (UptPrimaryMaterialControls)0;
    controls.textureInfo.w = 8192;
    UptSceneResponse response = (UptSceneResponse)0;
    response.normalTextureIndex = 0xffffffffu;
    // Two front-facing faces share a bent vertex normal which lies just below
    // the second face. Turning it inside out would break the shared edge.
    float3 n = normalize(float3(1,0,1));
    input.frame.normal = n;
    input.frame.posedFrame = true;
    input.frame.geometricNormal = float3(0,0,-1);
    UptPrimarySurface first = UptPrimaryBuildSurface(controls,response,input,float3(0),float3(0,0,-1),float3(0));
    input.frame.geometricNormal = normalize(float3(1,0,-0.8));
    UptPrimarySurface hit = UptPrimaryBuildSurface(controls,response,input,float3(0),float3(0,0,-1),float3(0));
    if (!(dot(hit.shadingNormal,n)>0.98 && dot(hit.shadingNormal,hit.geometryNormal)>0.019)) ++errors;
    if (!(dot(first.shadingNormal,hit.shadingNormal)>0.98)) ++errors;

    // The posed bitangent is independently skinned and already signed. The
    // interpolated sign may cancel, but the captured B is still well-defined.
    for (int side=-1; side<=1; side+=2) {
        UptPrimaryVertex a = (UptPrimaryVertex)0;
        a.normal = float4(0,0,1,0);
        a.tangent = float4(1,0,0,1);
        a.bitangent = float4(0.6,0.8,0,0)*float(side);
        UptPrimaryVertex b=a, c=a;
        b.position.y=1;
        c.position.x=1;
        b.normal.xyz=float3(0.6,0,0.8);
        b.tangent=float4(0.8,0,-0.6,-1);
        b.bitangent.xyz=float3(0,side,0);
        const float2 uv=float2(0.5,0);
        UptPrimaryFrame frame = UptPrimaryInterpolateFrame(a,b,c,3u,0u,(UptSceneTransform)0,uv,float3(0,0,-1));
        const float3 N=float3(0.3,0,0.9), T=float3(0.9,0,-0.3), B=float3(0.3,0.9,0)*float(side);
        if (!frame.posedFrame || dot(frame.normal,normalize(N))<0.99999) ++errors;
        // Packed MD5TBN1 handedness already includes the UV convention.
        // Both normal-map encodings must preserve +Y on either chart.
        for (uint mode=1; mode<=2; ++mode) {
            UptSceneResponse mat=(UptSceneResponse)0;
            mat.classification1=mode<<18;
            for (uint step=0; step<=1; ++step) {
                float y=0.6*float(step);
                float4 bump=mode==1 ? float4(0,y,1,1) : float4(1,y,1,0);
                float2 decoded=UptPrimaryMatClassNormalXY(mat,bump,0);
                float3 mapped=UptPrimaryMapNormal(decoded,float3(0,0,1),float3(1,0,0),float3(0,side,0),true);
                if (length(mapped-float3(0,y*side,step==0 ? 1.0 : 0.8))>1e-5) ++errors;
            }
        }
        for (uint i=0; i<3; i++) {
            const float2 xy=i==0 ? float2(0) : i==1 ? float2(0.2,0.6) : float2(0.82,0.75);
            const float3 expected=normalize(T*xy.x+B*xy.y+N*sqrt(abs(1-dot(xy,xy))));
            const float3 actual=UptPrimaryMapNormal(xy,frame.normal,frame.tangent,frame.bitangent,frame.posedFrame);
            if (!(dot(expected,actual)>0.99999)) ++errors;
        }
        if (UptPrimaryInterpolateFrame(a,b,c,0u,0u,(UptSceneTransform)0,uv,float3(0,0,-1)).posedFrame) ++errors;
        a.bitangent=b.bitangent=c.bitangent=float4(0);
        if (UptPrimaryInterpolateFrame(a,b,c,3u,0u,(UptSceneTransform)0,uv,float3(0,0,-1)).posedFrame) ++errors;
    }
    failures[0]=errors+checkSkinEdges();
}
"""


def main():
    retained = Path(__file__).resolve().parents[1] / "shaders/retained/neo/shaders"
    compiler = Path(os.environ["VULKAN_SDK"]) / "Bin/slangc.exe"
    with tempfile.TemporaryDirectory(prefix="pt-normals-") as directory:
        source = Path(directory) / "test.slang"
        output = source.with_suffix(".dll")
        reflection = source.with_suffix(".json")
        source.write_text(PROBE, encoding="utf-8")
        subprocess.run([str(compiler), str(source), "-target", "shader-sharedlib",
                        "-entry", "checkNormals", "-warnings-disable", "15205,30081", "-reflection-json", str(reflection),
                        "-I", str(retained / "slang_upt_primary"), "-I", str(retained / "slang_upt04"), "-o", str(output)], check=True)
        params = json.loads(reflection.read_bytes())["parameters"]
        globals_ = ctypes.create_string_buffer(max(p["binding"]["offset"] + p["binding"]["size"]
                                                  for p in params))
        offset = next(p["binding"]["offset"] for p in params if p["name"] == "failures")
        errors = ctypes.c_uint32(0xffffffff)
        struct.pack_into("PP", globals_, offset, ctypes.addressof(errors), 1)
        library = ctypes.CDLL(str(output))
        try:
            library.checkNormals_Thread((ctypes.c_uint32 * 6)(), None, ctypes.byref(globals_))
        finally:
            FreeLibrary(library._handle)
        if errors.value:
            raise AssertionError(f"{errors.value} posed normal checks failed")
        print("Posed normal and skinned shadow crossing checks passed.")


if __name__ == "__main__":
    main()
