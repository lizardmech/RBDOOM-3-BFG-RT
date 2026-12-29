# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the production screen endpoint and projection helpers with Slang's CPU backend."""
import ctypes
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from _ctypes import FreeLibrary


PROBE = r"""
import replica_scene;
import replica_types;
import replica_path;
import replica_material;
import upt04_material_contract;
import upt04_material_primary_live;
import upt_secondary_candidate;
import upt_scene_bindings;
import upt04_geometry_bindings;
import upt04_geometry_contract;
import upt04_geometry_decode;
import upt04_hit_contract;
import upt_projected_decal_address;
import upt04_receiver_decals;
import upt04_initial_bindings;

RWStructuredBuffer<uint4> result;

[shader("compute")]
[numthreads(1,1,1)]
void checkScreenEndpoint()
{
    // The last case replaces the synthetic first face with a projected directory.
    if (gUptDecalRows[0].x==37u) {
        result[0]=uint4(UptFindProjectedDecal(0x800064u,7u),
            UptFindProjectedDecal(30u,55u), UptFindProjectedDecal(61u,55u),
            UptFindProjectedDecal(29u,55u));
        return;
    }
    const float3 receiver = float3(0, 3, 0);
    for (uint face = 0; face < 2; ++face) {
        const uint row = face * kUptScreenRowsPerTile;
        const uint4 screen = gUptDecalRows[row];
        Upt04HitFacts hit = (Upt04HitFacts)0;
        hit.status = kUpt04HitTriangle;
        hit.instanceId = screen.x;
        hit.primitiveId = screen.y;
        Upt04ResolvedTriangle triangle;
        const bool legacy = Upt04ResolveTriangle(hit, triangle);
        const bool accepted = RcpResolveTransportTriangle(screen.x, screen.y, triangle);
        const float3 point = (triangle.vertex0.position.xyz + triangle.vertex1.position.xyz
            + triangle.vertex2.position.xyz) / 3.0;
        float2 uv;
        const bool projects = accepted && UptProjectWorldScreen(
            gUptDecalRows, row, point, normalize(receiver - point), uv);
        result[face] = uint4(uint(legacy), uint(accepted), triangle.materialIndex,
            triangle.triangleClassAndFlags);
        result[2u + face] = uint4(uint(projects), 0u, 0u, 0u);
        hit.barycentrics=float2(0.25f,0.25f);
        Upt04GeometryHitSurface g=RcpDecodeScatter(hit);
        float4 color;
        bool live=g.valid!=0u && UptCandidateBodyColor(0u,hit.instanceId,g.materialIndex,false,color);
        float4 unused;
        bool reverse=UptCandidateBodyColor(0u,hit.instanceId,g.materialIndex,true,unused);
        result[6u+face]=uint4(g.valid,g.materialIndex,uint(live),uint(reverse));
        result[8u+face]=asuint(float4(live ? color.rgb * float3(0.5,0.25,1) : float3(0),g.position.y));
    }
    result[4] = uint4(UptWeaponScreenOwnerTag(uint2(17, 4)),
        UptWeaponScreenOwnerTag(uint2(17, 3)), UptWeaponScreenOwnerTag(uint2(18, 2)),
        UptWeaponScreenOwnerTag(uint2(22, 1)));

    // Delta 5 airlock, F10 14637. Native triangle 366 carries both
    // the GUI backing and a separate area decal below the display.
    const float3 center=float3(2288,85.865,-639.35);
    const float3 viewer=normalize(float3(2227.10,91.72,-635.93)-center);
    result[5]=uint4(
        UptPrimaryReceiverChart(28u,2u,366u,center,viewer,gUpt04MaterialSampler,1u),
        UptPrimaryReceiverChart(28u,2u,366u,float3(2288,85.865,-656),viewer,gUpt04MaterialSampler,1u),
        UptPrimaryReceiverChart(28u,2u,366u,center,-viewer,gUpt04MaterialSampler,1u),
        UptPrimaryReceiverChart(0u,2u,366u,center,viewer,gUpt04MaterialSampler,1u));

    // Singular specular has a deterministic endpoint, and no continuous
    // specular PDF. The diffuse component still participates in direct light.
    RcpSurface r=(RcpSurface)0;
    r.ns=r.wo=r.ng=float3(0,0,1);
    r.F0=float3(0.04);
    r.albedo=float3(0.5);
    r.roughness=0.02;
    r.deltaPrimary=RcpMirrorEligible(0,0u,r.F0);
    result[10]=uint4(uint(r.deltaPrimary),uint(RcpMirrorEligible(0.001,0u,r.F0)),
        uint(RcpMirrorEligible(0.00101,0u,r.F0)),uint(RcpMirrorEligible(0,1u,r.F0)));
    float3 ray;
    float dielectric=RcpMirrorWeight(r,ray).r;
    float3 reflected=ray;
    float diffuse=RcpEvalAll(r,ray).r;
    Upt04PreparedDirectMaterial m=(Upt04PreparedDirectMaterial)0;
    m.valid=m.deltaPrimary=1u;
    m.normal=m.viewDirection=r.ns;
    m.roughness=r.roughness;
    m.baseColor=r.albedo;
    m.specularF0=r.F0;
    float direct=Upt04EvaluatePreparedDirectProbe(m,ray,float3(1)).weightedContribution.r;
    result[11]=asuint(float4(dielectric,ray.z,diffuse,direct));
    r.F0=float3(0.85);
    float metal=RcpMirrorWeight(r,ray).r;
    float mirrorPdf=RcpPdfJoint(r,ray,RcpSpecular);
    r.ng=-r.ng;
    float back=RcpMirrorWeight(r,ray).r;
    r.ng=r.ns;
    r.roughness=0.1;
    r.pSpec=0.5;
    r.deltaPrimary=RcpMirrorEligible(r.roughness,0u,r.F0);
    result[12]=asuint(float4(metal,mirrorPdf,back,RcpPdfJoint(r,reflected,RcpSpecular)));
    const uint glossyLimit=RcpPathVertexLimit(r);
    r.F0=float3(0.04);
    result[14]=uint4(glossyLimit,RcpPathVertexLimit(r),uint(r.deltaPrimary),
        uint(RcpMirrorEligible(0,0u,r.F0)));
    // Offset camera and origin. Hit distance is strictly the reflected segment.
    r.prim=~0u;
    float miss=RcpSpecularDistance(r,3.0);
    r.valid=true;
    float3 origin=float3(10,11,12);
    float close=RcpSpecularDistance(r,length(float3(10,11,15)-origin));
    float farHit=RcpSpecularDistance(r,length(float3(10,16,24)-origin));
    r.nativeTerminal=true;
    result[13]=asuint(float4(miss,close,farHit,RcpSpecularDistance(r,20.0)));

    // Inverse-filter blood on the same diffuse backing and a coloured
    // conductor. Both should show the same air/liquid reflection at full coat.
    for (uint i=0;i<4;++i) {
        float3 base=i==0 ? float3(0.5) : float3(0.0);
        float3 f0=i==0 ? float3(0.04) : float3(0.8,0.4,0.2);
        float rough=0.6;
        float coverage=i<2 ? 1.0 : i==2 ? 0.175 : 0.0;
        float coat=UptLiquidPoolResponse(float4(161.0/255.0,1,1,1),false,float3(1),true,
            coverage,base,f0,rough);
        result[15+i*2]=asuint(float4(f0,rough));
        result[16+i*2]=asuint(float4(base,coat));
        if (i==1) {
            RcpSurface wet=(RcpSurface)0;
            wet.ng=wet.ns=wet.wo=float3(0,0,1);
            wet.F0=f0;
            wet.albedo=base;
            wet.roughness=max(rough,0.02);
            wet.deltaPrimary=RcpMirrorEligible(rough,0u,f0);
            float3 wi;
            wet.wo=float3(sqrt(0.75),0,0.5);
            result[23]=asuint(float4(RcpMirrorWeight(wet,wi),float(wet.deltaPrimary)));
            wet.wo=wet.ns;
            m.baseColor=base;
            m.specularF0=f0;
            m.deltaPrimary=uint(wet.deltaPrimary);
            result[24]=asuint(float4(RcpEvalAll(wet,wet.ns),
                Upt04EvaluatePreparedDirectProbe(m,wet.ns,float3(1)).weightedContribution.r));
        }
    }
    // A compressed inverse splat, a near-neutral block, a neutral mask,
    // ordinary multiply, and an inverse with a scripted tint.
    for (uint j=0; j<5; ++j) {
        float3 base=float3(.08);
        float3 f0=float3(.04);
        float rough=.7;
        float3 rgb=j==0 ? float3(197,215,222)/255.0 :
                   j==1 ? float3(206,207,207)/255.0 :
                   j==2 ? float3(.8) : float3(.5,1,1);
        float3 tint=j==4 ? float3(.5,1,1) : float3(1);
        float coat=UptLiquidPoolResponse(float4(rgb,1),false,tint,j!=3,1.0,base,f0,rough);
        result[25+j]=asuint(float4(base,coat));
    }
    // A partial blue-on-black splat on a rough conductor must retain
    // substrate reflection until the pigment actually reaches the core.
    for (uint k=0; k<6; ++k) {
        const float coverage=k==0 ? .10 : k==1 ? .35 : k==2 ? .50 :
                             k==3 ? .80 : k==4 ? 1.0 : .35;
        float3 base=float3(0);
        float3 f0=float3(.8);
        float rough=.6;
        float coat=UptLiquidPoolResponse(float4(.6,1,1,1)*coverage,false,
            float3(1),k!=5,coverage,base,f0,rough);
        result[30+k]=asuint(float4(f0.r,rough,coat,
            float(RcpMirrorEligible(rough,0u,f0))));
    }
}
"""


def verify(library, layout):
    params = {param["name"]: param for param in layout["parameters"]}
    size = max(p["binding"]["offset"] + p["binding"]["size"] for p in params.values())
    globals_ = ctypes.create_string_buffer(size)
    keep_alive = []

    def bind(name, data, count=None):
        block = ctypes.create_string_buffer(data)
        keep_alive.append(block)
        offset = params[name]["binding"]["offset"]
        values = (ctypes.addressof(block),) if count is None else (ctypes.addressof(block), count)
        struct.pack_into("P" * len(values), globals_, offset, *values)
        return block

    def constant(name, fields):
        reflected = params[name]["type"]
        data = bytearray(reflected["elementVarLayout"]["binding"]["size"])
        for field in reflected["elementType"]["fields"]:
            value = fields.get(field["name"])
            if value is not None:
                struct.pack_into("I" * len(value), data, field["binding"]["offset"], *value)
        bind(name, bytes(data))

    absent = 0xFFFFFFFF
    # Two triangle materials live at policy base 1. The one-entry legacy
    # static material array cannot address either merged rigid primitive.
    bind("gUpt04StaticTriangleMaterialIndices", struct.pack("I", 2), 1)
    route = bind("gUptCandidateRoutes", struct.pack("8I", 2, 2, 2, 1, 1, absent, 1, 0), 2)
    policies = bind("gUptCandidateStatic", struct.pack("12I",
        77, 0, 0, 0, 4, 17, 0, 0, 5, 19, 0, 1), 3)
    constant("gUptCandidate", {"version": (1,), "routeCount": (1,),
                             "materialCount": (6,), "policyCount": (3, 0, 0, 0)})
    constant("gUpt04Control", {"materialCount": (6,), "rigidInstanceCount": (1,),
                             "rigidTriangleCount": (3,), "rigidIndexCount": (6,),
                             "rigidVertexCount": (6,), "staticVertexCount": (3,),
                             "staticIndexCount": (3,), "staticTriangleCount": (1,)})
    rigid = bind("gUpt04RigidInstanceWords", struct.pack("12I", 0, 0, 1, 0,
        absent, 6, 6, 2, 0, 0, 0, 1) + struct.pack("12f",
        1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0) + bytes(48), 9)
    bind("gUpt04RigidIndices", struct.pack("6I", 0, 1, 2, 3, 4, 5), 6)
    vertices = [(x, y, z) for y in (-0.75, 0.75) for x, z in ((-0.5, -0.5), (0.5, -0.5), (0, 0.5))]
    vertex_data = b"".join(struct.pack("4f", *point, 1) + bytes(96) for point in vertices)
    bind("gUpt04RigidVertices", vertex_data, len(vertices))
    bind("gUpt04StaticVertices", vertex_data[:3 * 112], 3)
    bind("gUpt04StaticIndices", struct.pack("3I", 0, 1, 2), 3)
    bind("gUpt04StaticTriangleClasses", struct.pack("I", 7), 1)
    weapon_base = 44
    faces = bytearray((weapon_base + 1 + 16 * 22) * 16)
    for face, sign in enumerate((1, -1)):
        base = face * 22 * 16
        struct.pack_into("4I", faces, base, 2, face, 1, 0)
        struct.pack_into("18f", faces, base + 16,
                         1, 0, 0, 0.5, 0, 0, 1, 0.5, 0, sign, 0, 0.5, 0, 0, 1, 1, 0, 0.5)
    # The joined backend publishes a separate completion bit per weapon tile.
    struct.pack_into("I", faces, 12, weapon_base)
    struct.pack_into("I", faces, weapon_base * 16 + 12, 0x8001)
    for tile, owner, generation in ((0, 17, 4), (15, 18, 2)):
        first_row = weapon_base + 1 + tile * 22
        struct.pack_into("2I", faces, first_row * 16, owner, generation)
        struct.pack_into("I", faces, (first_row + 5) * 16 + 12, 1)
    # Reuse unused rows between the second face's plane and the screen directory.
    struct.pack_into("I", faces, weapon_base * 16, 2)
    panel = (weapon_base + 1 + 22) * 16
    struct.pack_into("4I", faces, panel, 2, 366, 1, 0)
    struct.pack_into("16f", faces, panel + 16,
                     0, -1/13.5, 0, 89.5/13.5, 0, 0, -1/19, -627/19,
                     -1, 0, 0, 2287.5, 0, 0, 1, 1)
    struct.pack_into("IfII", faces, panel + 80, 0, 0.54, 0, 5)
    # Inverse frame transform, then area 26 splat17 triangle 23.
    struct.pack_into("4I", faces, 28*16, 32, 1, 0, 29 << 1)
    struct.pack_into("12f", faces, 29*16, 0, 1, 0, -160, -1, 0, 0, 2304, 0, 0, 1, 704)
    struct.pack_into("4I", faces, 32*16, 0, 36, 2 << 6, 0)
    slope = 12.1875/32.125
    struct.pack_into("8f", faces, 33*16, slope/16, 0, 1/16, (63.875*slope-40)/16,
                     -1/32.125, 0, 0, -63.875/32.125)
    struct.pack_into("4f", faces, 36*16, 1, 1, 1, 1)
    screen_rows = bind("gUptDecalRows", bytes(faces), len(faces) // 16)
    constant("gUptScene", {"instanceCount": (1,), "currentTransformCount": (1,)})
    owner = bind("gUptSceneInstances",struct.pack("16I",0,1,0,0,2,2,0,0,0,0,0,0,0x80000001,0,0,0),1)
    stages = bind("gUptSceneDynamicStages", struct.pack("4f32x4I",0.25,0.5,0.75,1,5,0,0,0),1)
    result = bind("result", bytes(36*16), 36)

    def run():
        library.checkScreenEndpoint_Thread((ctypes.c_uint32 * 6)(), None, ctypes.byref(globals_))
        return list(struct.iter_unpack("4I", result.raw[:96]))

    expected = [(0, 1, 4, 17), (0, 1, 5, 19), (1, 0, 0, 0), (0, 0, 0, 0), (1, 0, 16, 0)]
    expected.append((4081, 28, 28, 4081))
    def quality(simplified):
        options = 16384 | 512 | (0x00800000 if simplified else 0)
        constant("gRcpSettings", {"depth": (2,), "options": (options,)})
        run()
        # Complement and tint in artwork space, then return linear light even
        # over a substrate with no diffuse component.
        def linear(c):
            return c/12.92 if c <= .04045 else ((c+.055)/1.055)**2.4
        film = list(struct.iter_unpack("4f", result.raw[240:576]))
        def close(row, target):
            assert all(abs(a-b) < 1e-6 for a,b in zip(film[row], target)), film[row]
        close(0, (.04,.04,.04,0))
        close(2, (.04,.04,.04,0))
        scatter = linear(.30*(1-1/1024))
        floor = linear(1/1024)
        close(1, (.5*linear(1-161/255)+scatter,.5*floor,.5*floor,1))
        close(3, (scatter,0,0,1))
        t = .175/.8
        rim = t*t*(3-2*t)
        close(4, tuple(v+(.04-v)*rim for v in (.8,.4,.2)) + (.6*(1-rim),))
        close(5, (.175*scatter,0,0,rim))
        close(6, (.8,.4,.2,.6))
        close(7, (0,0,0,0))
        close(8, (.07,.07,.07,float(not simplified)))
        # A representative splat16 texel with a small green component.
        peak = .30*222/255
        close(10, (.08*linear(58/255)+linear(peak),
                   .08*linear(40/255)+linear(peak*7/25), .08*linear(33/255), 1))
        assert film[10][0] > film[10][1] > film[10][2] > 0
        assert max(film[11][:3])-min(film[11][:3]) < .002
        close(12, (.08*linear(.2),)*3+(1,))
        # The multiply path already decoded its inputs and retains its
        # original green/blue pigment contribution on this cyan sample.
        cyan = .08 + .30*(1-linear(.5))
        close(13, (.08*linear(.5),cyan,cyan,1))
        close(14, (.08*linear(.75)+scatter,.08*floor,.08*floor,1))
        # Thin edge, old full-coat threshold and half coverage. A
        # conductor should retain more of its own lobe toward the edge.
        assert .8 > film[15][0] > film[16][0] > film[17][0] > .04
        assert .6 > film[15][1] > film[16][1] > film[17][1] > .001
        assert all(film[i][3] == 0 for i in (15, 16, 17))
        assert film[16][2] < .5 and film[16][0] > .4
        # Upper fifth, full coverage, and original non-inverse threshold.
        for i in (18, 19, 20):
            close(i, (.04,0,1,float(not simplified)))
        red, green, blue, direct = film[9]
        assert 0 < red < 1e7 and abs(red-direct) < 1e-5*red, film[9]
        assert (red < 1 and green == blue == 0) if not simplified else (green > 0 and blue > 0)
        return struct.unpack_from("4I", result.raw, 224)

    assert quality(False) == (4, 2, 0, 1)
    actual = run()
    assert struct.unpack_from("4I", result.raw, 160) == (1, 1, 0, 0)
    dielectric, z, diffuse, direct = struct.unpack_from("4f", result.raw, 176)
    assert abs(dielectric - 0.04) < 1e-6 and z == 1 and diffuse > 0 and abs(diffuse - direct) < 1e-6
    metal, singular_pdf, rejected, glossy_pdf = struct.unpack_from("4f", result.raw, 192)
    assert abs(metal - 0.85) < 1e-6 and singular_pdf == rejected == 0 and glossy_pdf > 0
    assert struct.unpack_from("4f", result.raw, 208) == (0, 3, 13, 0)
    # Exercise the ordinary scatter decoder, not just the screen lookup.
    def scatter():
        run()
        return list(struct.iter_unpack("4I", result.raw[96:128])), struct.unpack_from("4f", result.raw, 144)
    assert scatter() == ([(1,4,0,0),(1,5,1,0)], (0.125,0.125,0.75,0.75)), scatter()
    # Toggle both ways. Simplified retains the scatter material, live
    # terminal colour and the ordinary ray's physical hit distance.
    assert quality(True) == (2, 2, 0, 0)
    assert struct.unpack_from("4I", result.raw, 160) == (0, 0, 0, 0)
    assert struct.unpack_from("4f", result.raw, 208) == (0, 3, 13, 0)
    assert scatter() == ([(1,4,0,0),(1,5,1,0)], (0.125,0.125,0.75,0.75))
    struct.pack_into("4f",stages,0,0,1,0,1)
    assert scatter()[1] == (0,0.25,0,0.75)
    assert quality(False) == (4, 2, 0, 1)
    assert scatter()[1] == (0,0.25,0,0.75)
    struct.pack_into("f",stages,12,0.99)
    assert scatter()[0][1][2] == 0
    struct.pack_into("f",stages,12,1)
    struct.pack_into("I",owner,16,3)
    assert scatter()[0][1][2] == 0
    struct.pack_into("I",owner,16,2)
    if actual != expected:
        raise AssertionError(f"expected {expected}, got {actual}")
    # Translate the same decal over the panel. A live pigment wins,
    # deactivated owners and film-replaced pigment leave the screen visible.
    struct.pack_into("f", screen_rows, 31*16+12, 704-16)
    assert run()[5] == (28, 28, 28, 4081)
    # A nearer trim exclusion clips the hit even while its owner is live.
    struct.pack_into("I", screen_rows, 0, 44)
    struct.pack_into("I", screen_rows, 32*16+12, 37)
    struct.pack_into("I", screen_rows, 37*16, 1)
    struct.pack_into("I", screen_rows, 38*16, 3)
    struct.pack_into("12f", screen_rows, 39*16, 1, 0, 0, 0, 0, 1, 0, 0, -1, -1, 1, 0)
    assert run()[5][0] == 4081
    struct.pack_into("I", screen_rows, 32*16+12, 0)
    # Row 0 doubles as the first separate endpoint probe's instance.
    struct.pack_into("I", screen_rows, 0, 2)
    struct.pack_into("I", screen_rows, 36*16+12, 0)
    assert run()[5][0] == 4081
    struct.pack_into("f", screen_rows, 36*16+12, 1)
    struct.pack_into("I", screen_rows, 35*16+12, 0x80000001)
    assert run()[5][0] == 4081
    struct.pack_into("I", screen_rows, weapon_base*16, 0)
    assert run()[5] == (28, 28, 28, 0)
    # Wrong owner and out-of-range material each fail before returning an endpoint.
    struct.pack_into("I", route, 0, 3)
    assert all(row[1] == 0 for row in run()[:2])
    struct.pack_into("I", route, 0, 2)
    struct.pack_into("I", policies, 16, 6)
    assert [row[1] for row in run()[:2]] == [0, 1]
    # The legacy uniform-material route still produces the endpoint.
    struct.pack_into("I", rigid, 16, 3)
    assert [row[:3] for row in run()[:2]] == [(1, 1, 3), (1, 1, 3)]
    struct.pack_into("I", screen_rows, 0, 0)
    assert run()[0] == (1, 1, 2, 7)
    # Rejected/reassigned draw can leave the native picture admitted but no light.
    struct.pack_into("I", screen_rows, (weapon_base + 1 + 5) * 16 + 12, 0)
    assert run()[4] == (0, 0, 16, 0)
    # Holstered/absent view has no current weapon tiles even with old rows.
    struct.pack_into("I", screen_rows, weapon_base * 16 + 12, 0)
    assert run()[4] == (0, 0, 0, 0)

    # Bucket 100 maps to canonical owner 0. Owner 30 uses the top bit.
    # Its hash collision with 61 must still fail the exact directory lookup.
    struct.pack_into("I", screen_rows, 0, 37)
    struct.pack_into("4I", screen_rows, 38*16, 0, 107, 0, 0)
    struct.pack_into("4I", screen_rows, 39*16, 30, 55, 0, 0)
    for flags in (0, 1, 0x80000002, 0x80000003):
        struct.pack_into("4I", screen_rows, 37*16, 2, 0, 0, flags)
        assert run()[0] == (1, 2, 0, 0)


def main():
    retained = Path(__file__).resolve().parents[1] / "shaders/retained/neo/shaders"
    slang = Path(os.environ["VULKAN_SDK"]) / "Bin/slangc.exe"
    include_dirs = ("", "slang_upt_cached_replica", "slang_upt04", "slang_upt_primary",
                    "slang_upt03", "slang_upt05")
    with tempfile.TemporaryDirectory(prefix="pt-screen-endpoint-") as directory:
        source, output, reflection = (Path(directory) / name for name in
                                      ("probe.slang", "probe.dll", "reflection.json"))
        source.write_text(PROBE, encoding="utf-8")
        args = [str(slang), str(source), "-target", "shader-sharedlib",
                "-entry", "checkScreenEndpoint", "-DUPT_COMPILED_DECALS=1",
                "-DUPT_COMPILED_MERGED_RIGID=1", "-DRCP_CACHED_SKY=1",
                "-warnings-disable", "15205,30081", "-reflection-json", str(reflection),
                "-o", str(output)]
        for subdir in include_dirs:
            args.extend(("-I", str(retained / subdir)))
        # Slang's C++ prelude omits this unused GPU resource type. Supply its
        # opaque host slot for the test only. Neither helper issues ray queries.
        compiler_opts = os.environ.get("CL", "") + " /DRaytracingAccelerationStructure=void*"
        subprocess.run(args, check=True, env=dict(os.environ, CL=compiler_opts))
        library = ctypes.CDLL(str(output))
        try:
            verify(library, json.loads(reflection.read_text(encoding="utf-8")))
        finally:
            FreeLibrary(library._handle)
    print("Wet film, reflection modes and screen endpoints passed: merged material/class, opposite face, invalid routes, uniform/static, shared decal coverage and weapon ownership controls.")


if __name__ == "__main__":
    main()
