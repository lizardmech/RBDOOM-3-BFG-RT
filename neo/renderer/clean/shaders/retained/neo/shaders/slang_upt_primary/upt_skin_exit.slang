// SPDX-License-Identifier: GPL-3.0-or-later
// Current primary only. In the reduced receiver an opaque zero cutoff can
// carry an exact frame-local key. Never truncate, persist or reuse this key.
public uint UptSkinExitKey(uint instance, uint primitive, uint flags, uint cutoff)
{
    if (cutoff != 0u || (flags & 1u) != 0u || instance >= 32768u || primitive >= 65536u)
        return cutoff;
    return 0x80000000u | (instance << 16u) | primitive;
}

// A programmable shadow traversal can present the triangles in any order.
// Permit only one opaque-section exit. The same primitive can be reported
// again by the traversal, but a second distinct caster always blocks.
public struct UptSkinCrossing {
    public uint ordinal, primitive;
    public float distance;
};

public bool UptSkinCollectExit(inout UptSkinCrossing crossing, uint sourceOwner,
    uint owner, uint ordinal, uint section, uint primitive, bool front, float distance)
{
    if (owner!=sourceOwner || section!=0u || !front || !(distance>0.0)) return false;
    if (crossing.distance>0.0)
        return crossing.ordinal==ordinal && crossing.primitive==primitive;
    crossing.ordinal=ordinal;
    crossing.primitive=primitive;
    crossing.distance=distance;
    return true;
}

// Two ends of the actual finite shadow segment, in the current posed mesh.
// Only certified indexed corners have support. Each barycentric basis function
// is continuous across the triangles in its fan and zero on its boundary.
public struct UptSkinFace {
    public uint3 ids;
    public uint mask;
    public float3 p0,p1,p2,n0,n1,n2;
};

bool UptSkinCoordinates(UptSkinFace f,float3 p,out float3 w,out float3 g,out float3 n)
{
    float3 x=f.p1-f.p0, y=f.p2-f.p0, s=p-f.p0;
    g=cross(y,x);
    float area2=dot(g,g);
    w=n=0.0;
    if (!(area2>0.0)) return false;
    float b=dot(cross(y,s),g)/area2, c=dot(cross(s,x),g)/area2;
    w=float3(1.0-b-c,b,c);
    if (!all(w>=-0.001)) return false;
    g*=rsqrt(area2);
    n=f.n0*w.x+f.n1*w.y+f.n2*w.z;
    return dot(n,g)>0.0;
}

// The two triangles can share only a vertex across a quad diagonal. Use
// the barycentric mass on the certified fan so that support varies across
// the diagonal. Traversal still has to rule out every independent blocker.
public float UptSkinExitWeight(float3 p,float3 light,float distance,UptSkinFace a,UptSkinFace b)
{
    float3 wa,wb,g,h,ns,nt;
    if (!(distance>0.0) ||
        !UptSkinCoordinates(a,p,wa,g,ns) ||
        !UptSkinCoordinates(b,p+light*distance,wb,h,nt)) return 0.0;
    // A convex local exit, never a folded-back sheet or a normal-map-only lobe.
    if (!(dot(g,light)<0.0 && dot(h,light)>0.0 && dot(g,h)>0.0 &&
          dot(ns,light)>0.0 && dot(nt,light)>0.0)) return 0.0;
    float support=0.0;
    [unroll] for(uint i=0;i<3;++i) {
        float3 normal=i==0?a.n0:(i==1?a.n1:a.n2);
        if ((a.mask&(1u<<i))==0u || !(dot(normal,g)>0 && dot(normal,h)>0)) continue;
        [unroll] for(uint j=0;j<3;++j)
            if ((b.mask&(1u<<j))!=0u && a.ids[i]==b.ids[j])
                support+=max(0.0,min(wa[i],wb[j]));
    }
    // The overlap bounds the excursion to a single vertex star. An exit
    // approaching an unshared edge loses all support without a distance step.
    return smoothstep(0.0,1.0,support);
}
