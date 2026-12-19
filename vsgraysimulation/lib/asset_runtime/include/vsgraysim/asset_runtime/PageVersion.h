#pragma once
#include <vsgraysim/asset_runtime/Cache.h>
#include <cstddef>
#include <cstring>
#include <tuple>
#if __cplusplus >= 202002L
#include <compare>
#endif

// The same decoded bytes can be shared across files and scene revisions.
// A source generation is useful before decode. Do not hash a pointer, a
// timestamp alone or an object pose to identify a physical GPU page.
namespace vsgraysim::asset {
struct PageVersion {
    uint64_t digest=14695981039346656037ULL;
    uint64_t second=0x9e3779b97f4a7c15ULL;
    bool operator==(const PageVersion& o) const noexcept {return digest==o.digest&&second==o.second;}
    bool operator<(const PageVersion& o)const noexcept{return std::tie(digest,second)<std::tie(o.digest,o.second);}
    bool operator!=(const PageVersion& o)const noexcept{return !(*this==o);}
    void appendBytes(const void* data,size_t n) noexcept {
        auto p=static_cast<const unsigned char*>(data);
        while(n>=8) {
            uint64_t w;
            std::memcpy(&w,p,8);
            digest=(digest^w)*1099511628211ULL;
            second=(second^((w<<15)|(w>>49)))*0x94d049bb133111ebULL;
            second^=second>>31;
            p+=8;n-=8;
        }
        while(n--) {
            const auto w=*p++;
            digest=(digest^w)*1099511628211ULL;
            second=(second+w)*0x94d049bb133111ebULL;
        }
    }
    template<class Bytes> void add(const Bytes& bytes) noexcept {
        static_assert(sizeof(*bytes.data())==1);
        appendBytes(bytes.data(),bytes.size());
    }
    static PageVersion fromKey(const Key& key) {
        if(key.source.empty()||key.version.empty())throw std::invalid_argument("unversioned GPU page");
        PageVersion result;
        result.appendBytes(&key.kind,sizeof(key.kind));
        for(const auto* s:{&key.source,&key.version,&key.variant}) {
            const uint64_t length=s->size();
            result.appendBytes(&length,sizeof(length));
            result.add(*s);
        }
        result.appendBytes(&key.chunk,sizeof(key.chunk));
        return result;
    }
};
// Keep the class definition identical for C++17 asset producers and
// C++20 render consumers. Only the latter have a three-way comparator.
#if __cplusplus >= 202002L
inline auto operator<=>(const PageVersion& a,const PageVersion& b) noexcept {
    return std::tie(a.digest,a.second)<=>std::tie(b.digest,b.second);
}
#endif
struct PageHash {
    size_t operator()(PageVersion v) const noexcept {return size_t(v.digest);}
};
}
