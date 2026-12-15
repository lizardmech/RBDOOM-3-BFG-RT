import upt04_geometry_contract;
public struct Upt04HotVertex48 {
    public float3 position;
    public float3 normal;
    public float2 uv;
    public float4 color;
};
public Upt04SmokeVertex Upt04Hot48Vertex(Upt04HotVertex48 h) {
    Upt04SmokeVertex v=(Upt04SmokeVertex)0;
    v.position=float4(h.position,1);v.normal=float4(h.normal,0);
    v.texCoord=float4(h.uv,0,0);v.color=h.color;return v;
}
