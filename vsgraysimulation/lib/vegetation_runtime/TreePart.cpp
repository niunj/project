#include <vsgraysim/vegetation_runtime/TreePart.h>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace vsgraysim::vegetation {
namespace {
template<class T> void read(std::istream& in,T* p,size_t count) {
    if(!in.read(reinterpret_cast<char*>(p),sizeof(T)*count))
        throw std::invalid_argument("truncated tree part");
    if constexpr(std::endian::native==std::endian::big) {
        auto* bytes=reinterpret_cast<unsigned char*>(p);
        for(size_t i=0;i<count;i++,bytes+=sizeof(T))
            for(size_t j=0;j<sizeof(T)/2;++j)std::swap(bytes[j],bytes[sizeof(T)-1-j]);
    }
}
}
TreePart readTreePart(std::istream& input) {
    uint32_t header[3];
    read(input,header,3);
    if(header[0]!=0x31305254u||!header[1]||header[1]>2500000||
       !header[2]||header[2]>6000000||header[2]%3)
        throw std::invalid_argument("invalid TR01 page");
    TreePart part;
    part.vertices.resize(header[1]);
    part.indices.resize(header[2]);
    static_assert(sizeof(TreePart::Vertex)==16);
    if(!input.read(reinterpret_cast<char*>(part.vertices.data()),16*header[1]))
        throw std::invalid_argument("truncated tree vertices");
    for(auto& v:part.vertices) {
        if constexpr(std::endian::native==std::endian::big)
            for(auto& q:v)q=int16_t((uint16_t(q)>>8)|(uint16_t(q)<<8));
        float n=float(v[3])*v[3]+float(v[4])*v[4]+float(v[5])*v[5];
        if(n<14990.f*14990.f||n>30010.f*30010.f||v[1]<-3000||v[1]>30010)
            throw std::invalid_argument("invalid tree envelope or optical depth");
    }
    read(input,part.indices.data(),part.indices.size());
    for(auto index:part.indices)if(index>=header[1])throw std::invalid_argument("invalid tree index");
    if(input.peek()!=std::char_traits<char>::eof())throw std::invalid_argument("trailing tree data");
    return part;
}
}
