// SPDX-License-Identifier: GPL-3.0-or-later
// Deliberately finite offline inputs, not a live cache or loading policy.
#pragma once
#include "GpuContract.h"
#include "../NativeOwnedProducts.h"
#include <cmath>
#include <cstring>
#include <vector>
#include <array>
#include <string>
namespace cg=renderer_clean::gpu;
struct V3 {float x,y,z;};
static V3 operator+(V3 a,V3 b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
static V3 operator-(V3 a,V3 b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
static V3 operator*(V3 a,float b){return {a.x*b,a.y*b,a.z*b};}
static float Dot(V3 a,V3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
static V3 Cross(V3 a,V3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
static V3 Unit(V3 a){return a*(1/std::sqrt(Dot(a,a)));}
static uint32_t Word(float value){uint32_t result;std::memcpy(&result,&value,4);return result;}
static float Real(uint32_t value){float result;std::memcpy(&result,&value,4);return result;}
using Words=std::vector<uint32_t>;
static void F4(Words& words,size_t byte,float x,float y,float z,float w){words.at(byte/4)=Word(x);words.at(byte/4+1)=Word(y);words.at(byte/4+2)=Word(z);words.at(byte/4+3)=Word(w);}
template<class T> static Words Wire(const T& data){Words out((sizeof(T)+3)/4);std::memcpy(out.data(),&data,sizeof(T));return out;}
template<class T> static Words WireVector(const std::vector<T>& data){Words out((sizeof(T)*data.size()+3)/4);if(!out.empty())std::memcpy(out.data(),data.data(),sizeof(T)*data.size());return out;}
struct SceneInput {
    static constexpr uint32_t Width=64,Height=48,Pixels=Width*Height,Roots=64;
    uint32_t width=Width,height=Height,pixels=Pixels;
    std::vector<V3> positions,normals,tangents;
    std::vector<std::array<float,2>> uvs;
    std::vector<uint32_t> indices,materials,classes;
    std::vector<cg::TriangleFact> facts;
    std::array<cg::CompactPool,4> pools{};
    Words raw;
    cg::SceneInstance instance{};
    cg::SceneGeometry geometry{};
    cg::SceneCounts counts{};
    cg::CandidateCounts candidate{};
    cg::CandidateRoute route{};
    std::vector<cg::CandidatePolicy> policies;
    std::array<Words,2> responses,coverage,lights,replay,emitterGeometry,cdf,lookup;
    std::array<Words,2> remaps;
    uint32_t materialCount=2,lightCount=2,phaseCount=2,textureWidth=0,textureHeight=0;
    bool nativeSource=false,engineSource=false,rmao=false;
    float environmentRadiance=.4f;
    std::vector<V3> bitangents;
    std::vector<float> textureRgba;
    struct NativeTexture {uint32_t width=0,height=0;std::vector<float> rgba;std::shared_ptr<const native_frontend::Image> packedSource;};
    std::vector<NativeTexture> nativeTextures;
    std::vector<uint32_t> skyMaterialFlags;
    native_frontend::Image::Sampler nativeSampler;
    bool explicitNativeSampler=false;
    uint32_t TextureCount() const {return engineSource && nativeTextures.empty() && !textureWidth && !textureHeight?0u:nativeTextures.empty()?(rmao?2u:1u):uint32_t(nativeTextures.size());}
    std::vector<float> tangentSigns;
    std::string sourcePath;
    struct NativeTag {};
    explicit SceneInput(NativeTag):nativeSource(true) {}
    SceneInput() {
        Quad({-2,-1.5f,0},{2,-1.5f,0},{2,1.5f,0},{-2,1.5f,0},0);
        Quad({-2,-1.5f,4},{2,-1.5f,4},{2,-1.5f,0},{-2,-1.5f,0},0);
        Quad({-2,-1.5f,0},{-2,1.5f,0},{-2,1.5f,4},{-2,-1.5f,4},0);
        Quad({2,-1.5f,4},{2,1.5f,4},{2,1.5f,0},{2,-1.5f,0},0);
        Quad({-.6f,.6f,.1f},{.6f,.6f,.1f},{.6f,1.2f,.1f},{-.6f,1.2f,.1f},1);
        SealGeometry();
        for(uint32_t phase=0;phase<phaseCount;++phase)MakeLighting(phase);
    }
    void SealGeometry() {
        const uint32_t vertices=static_cast<uint32_t>(positions.size()),triangles=static_cast<uint32_t>(materials.size());
        for(uint32_t i=0;i<triangles;++i){facts.push_back({materials[i],100+materials[i],0,i});policies.push_back({materials[i],0,materials[i]?8u:0u,i});}
        auto& pool=pools[1];pool.extent=vertices;pool.generationLo=1;
        uint32_t bytes=0;
        for(uint32_t a=0;a<cg::AttributeCount;++a){if(a==cg::PreviousPosition || a==cg::Color || a==cg::NormalUv){pool.streams[a]={UINT32_MAX,cg::Strides[a],0};continue;}bytes=(bytes+15)&~15u;pool.streams[a]={bytes,cg::Strides[a],vertices};bytes+=vertices*cg::Strides[a];}
        pool.bytes=(bytes+15)&~15u;raw.resize(pool.bytes/4);
        auto pack=[](V3 v){return (uint32_t(int(std::round(v.x*127)))&255u)|((uint32_t(int(std::round(v.y*127)))&255u)<<8)|((uint32_t(int(std::round(v.z*127)))&255u)<<16);};
        for(uint32_t i=0;i<vertices;++i){
            std::memcpy(reinterpret_cast<char*>(raw.data())+pool.streams[0].offset+i*12,&positions[i],12);
            std::memcpy(reinterpret_cast<char*>(raw.data())+pool.streams[2].offset+i*8,uvs[i].data(),8);
            raw[(pool.streams[3].offset+i*4)/4]=pack(normals[i]);raw[(pool.streams[4].offset+i*4)/4]=pack(tangents[i])|((tangentSigns.empty() || tangentSigns[i]>0)?0x7f000000u:0x81000000u);raw[(pool.streams[5].offset+i*4)/4]=pack(bitangents.empty()?Cross(normals[i],tangents[i])*(tangentSigns.empty()?1:tangentSigns[i]):bitangents[i]);
        }
        instance.geometryCount=1;instance.instanceKind=1;instance.legacyCustomInstanceId=1;instance.stableInstanceIdLo=101;instance.stableInstanceIdHi=1;instance.previousPositionPool=instance.previousPositionBase=UINT32_MAX;instance.topologyEpoch=1;
        geometry.attributePool=1;geometry.indexCount=static_cast<uint32_t>(indices.size());geometry.vertexCount=vertices;geometry.primitiveCount=triangles;geometry.geometryFlags=1;
        counts.abiVersion=2;counts.instanceCount=counts.geometryCount=1;counts.publicationGeneration=1;counts.responseCount=counts.coverageCount=materialCount;counts.emitterCount=lightCount;counts.pools[1]={vertices,static_cast<uint32_t>(indices.size()),triangles,1};
        candidate={1,1,materialCount,1,{0,triangles,0,0}};route={1,1,triangles,1,0,0,0,0};
    }
    void Quad(V3 a,V3 b,V3 c,V3 d,uint32_t material) {
        const uint32_t first=static_cast<uint32_t>(positions.size());V3 n=Unit(Cross(b-a,c-a)),t=Unit(b-a);
        for(auto p:{a,b,c,d}){positions.push_back(p);normals.push_back(n);tangents.push_back(t);}
        uvs.insert(uvs.end(),{{0,0},{1,0},{1,1},{0,1}});indices.insert(indices.end(),{first,first+1,first+2,first,first+2,first+3});materials.push_back(material);materials.push_back(material);classes.push_back(0);classes.push_back(0);
    }
    static uint32_t LookupHash(uint32_t instanceId,uint32_t primitive){uint32_t value=instanceId^(primitive+0x9e3779b9u+(instanceId<<6)+(instanceId>>2));value^=value>>16;value*=0x7feb352du;value^=value>>15;value*=0x846ca68bu;return value^(value>>16);}
    void MakeLighting(uint32_t phase) {
        auto& response=responses[phase];response.resize(56);
        const float energy=phase?9.0f:3.0f;
        for(uint32_t m=0;m<2;++m){size_t base=m*28;F4(response,m*112,phase?.3f:.65f,.55f,phase?.8f:.4f,1);F4(response,m*112+16,m?energy:0,m?energy*.7f:0,m?energy*.3f:0,1);for(size_t i=8;i<=12;++i)response[base+i]=UINT32_MAX;response[base+14]=m?8u:0u;for(size_t i=15;i<25;++i)response[base+i]=1;}
        coverage[phase].resize(24);for(uint32_t m=0;m<2;++m){size_t base=m*12;coverage[phase][base]=m?8u:0u;coverage[phase][base+1]=coverage[phase][base+2]=UINT32_MAX;for(size_t i=4;i<8;++i)coverage[phase][base+i]=1;F4(coverage[phase],m*48+32,Real(response[m*28]),Real(response[m*28+1]),Real(response[m*28+2]),1);}
        lights[phase].resize(56);replay[phase].resize(72);emitterGeometry[phase].resize(32);cdf[phase].resize(8);lookup[phase].resize(16*5);
        for(uint32_t light=0;light<2;++light){uint32_t primitive=8+light;V3 a=positions[indices[primitive*3]],b=positions[indices[primitive*3+1]],c=positions[indices[primitive*3+2]],center=(a+b+c)*(1.0f/3),n=Unit(Cross(b-a,c-a));float area=.5f*std::sqrt(Dot(Cross(b-a,c-a),Cross(b-a,c-a)));uint32_t hash=0x101+light;
            auto& l=lights[phase];size_t lb=light*28;F4(l,light*112,center.x,center.y,center.z,1);F4(l,light*112+16,n.x,n.y,n.z,area);F4(l,light*112+32,energy,energy*.7f,energy*.3f,energy);l[lb+16]=1;l[lb+17]=light;l[lb+18]=0x03000000;l[lb+19]=1;l[lb+20]=1;l[lb+21]=primitive;l[lb+22]=hash;l[lb+23]=1;l[lb+24]=Word(.5f);l[lb+25]=Word(area*energy);l[lb+26]=light;
            auto& r=replay[phase];size_t rb=light*36;F4(r,light*144,center.x,center.y,center.z,area);F4(r,light*144+16,n.x,n.y,n.z,energy);F4(r,light*144+32,0,0,1,1);F4(r,light*144+48,.5f,.5f,area*energy,0);F4(r,light*144+64,energy,energy*.7f,energy*.3f,energy);F4(r,light*144+80,area*energy,.5f,0,0);r[rb+24]=1;r[rb+25]=1;r[rb+26]=primitive;r[rb+28]=UINT32_MAX;r[rb+29]=r[rb+30]=1;r[rb+31]=101;r[rb+32]=1;r[rb+33]=hash;r[rb+34]=1;
            auto& e=emitterGeometry[phase];size_t eb=light*16;auto u0=uvs[indices[primitive*3]],u1=uvs[indices[primitive*3+1]],u2=uvs[indices[primitive*3+2]];F4(e,light*64,a.x,a.y,a.z,u0[0]);F4(e,light*64+16,b.x,b.y,b.z,u0[1]);F4(e,light*64+32,c.x,c.y,c.z,u1[0]);e[eb+12]=Word(u1[1]);e[eb+13]=hash;e[eb+14]=1;e[eb+15]=0x47505545u;
            // The exact retained canonical helper recovers UV2 from this centroid.
            r[rb+12]=Word((u0[0]+u1[0]+u2[0])/3);r[rb+13]=Word((u0[1]+u1[1]+u2[1])/3);
            cdf[phase][light*4]=light;cdf[phase][light*4+1]=Word((light+1)*.5f);cdf[phase][light*4+2]=Word(area*energy);cdf[phase][light*4+3]=light;
            uint32_t slot=LookupHash(1,primitive)&15;while(lookup[phase][slot*5+3])slot=(slot+1)&15;lookup[phase][slot*5]=1;lookup[phase][slot*5+1]=primitive;lookup[phase][slot*5+2]=light;lookup[phase][slot*5+3]=1;lookup[phase][slot*5+4]=Word(.5f);
        }
    }
};
