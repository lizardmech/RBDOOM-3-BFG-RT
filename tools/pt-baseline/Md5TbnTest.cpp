#include "../../neo/renderer/Md5Tbn.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>
using namespace md5tbn;
using Bytes=std::vector<Byte>;
Bytes Load(const char *path) {
    std::ifstream f(path,std::ios::binary);
    assert(f.good());
    return Bytes(std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>());
}
int main(int argc, char **argv) {
    assert(argc==3);
    Bytes mesh=Load(argv[1]), tbn=Load(argv[2]);
    assert(tbn.size()>=24);
    U32 crc=Crc32(mesh.data(),mesh.size()), count=Read32(tbn.data()+12);
    assert(count && count<1000);
    std::vector<Surface> views;
    std::vector<Bytes> vertex(count);
    std::vector<std::size_t> payload(count);
    std::size_t offset=24, last=0;
    int mirror=1;
    for (U32 i=0;i<count;++i) {
        assert(offset<=tbn.size() && tbn.size()-offset>=12);
        auto nv=Read32(tbn.data()+offset), nt=Read32(tbn.data()+offset+4), mode=Read32(tbn.data()+offset+8);
        offset+=12;
        assert(nv>1 && nv<65536 && mode<=1 && nt>0 && nt<=0xffffffffu/3);
        vertex[i].assign(32*(nv+1),0x5a);
        views.push_back({nv,nv+1,nt*3,1,&mirror,vertex[i].data()});
        if (mode) {payload[i]=offset;last=offset;offset+=8*nv;}
    }
    assert(offset==tbn.size() && last);
    auto original=vertex;
    auto reject=[&](const Bytes &data, std::size_t size, U32 id) {
        assert(!Apply(data.data(),size,id,views.data(),count) && vertex==original);
    };
    reject(tbn,tbn.size(),crc^1);
    reject(tbn,tbn.size()-1,crc);
    reject(tbn,0,crc);
    mirror=-1;reject(tbn,tbn.size(),crc);mirror=1;
    views.back().indexCount+=3;reject(tbn,tbn.size(),crc);views.back().indexCount-=3;
    auto patch32=[](Bytes &data, std::size_t at, U32 value) {
        for (int j=0;j<4;++j) data[at+j]=Byte(value>>(8*j));
    };
    auto rejectPayload=[&](Bytes data) {
        patch32(data,16,U32(data.size()-24));
        patch32(data,20,Crc32(data.data()+24,data.size()-24));
        reject(data,data.size(),crc);
    };
    Bytes bad=tbn;
    bad.push_back(0);rejectPayload(bad);
    bad=tbn;patch32(bad,last-4,2);rejectPayload(bad);
    bad=tbn;bad[last]=bad[last+1]=bad[last+2]=128;rejectPayload(bad);
    bad=tbn;bad[last+7]=123;
    reject(bad,bad.size(),crc);
    rejectPayload(bad);
    assert(Apply(tbn.data(),tbn.size(),crc,views.data(),count));
    for (U32 i=0;i<count;++i) {
        auto &v=views[i];
        for (U32 j=0;j<v.outputCount;++j) {
            U32 src=j<v.sourceCount?j:1;
            for (int b=0;b<32;++b) {
                Byte expected=payload[i] && b>=16 && b<24?tbn[payload[i]+8*src+b-16]:0x5a;
                assert(v.verts[j*32+b]==expected);
            }
        }
    }
    std::cout<<"OK "<<count<<" surfaces, mirror mapping, byte preservation, invalid-input fallback\n";
}
