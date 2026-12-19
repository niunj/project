#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace vsgraysim::voxel {
inline constexpr std::size_t maxCells=4'000'000;

// Logical order remains (z * ny + y) * nx + x. A CPU page is a linear
// payload, independent of GPU brick size, mesh tiles and collision margins.
// One writer per value. Copy before editing to keep published readers pinned.
template<class T>
class Pages {
    static constexpr bool bits=std::is_same_v<T,bool>;
    static_assert(bits || std::is_same_v<T,uint16_t>);
    using Word=std::conditional_t<bits,uint64_t,uint16_t>;
    static constexpr size_t lanes=bits?64:1;
public:
    static constexpr size_t payloadBytes=512;
    static constexpr size_t pageCells=payloadBytes/sizeof(Word)*lanes;

    explicit Pages(size_t count=0) {
        if(count>maxCells)throw std::length_error("voxel field exceeds cell budget");
        if(count)data_=std::make_shared<Directory>(count);
    }
    size_t size() const noexcept {return data_?data_->size:0;}
    size_t count() const noexcept {return data_?data_->nonzero:0;}
    size_t pageCount() const noexcept {return data_?(size()+pageCells-1)/pageCells:0;}
    size_t residentPages() const noexcept {return data_?data_->resident:0;}
    bool sharesPage(const Pages& other,size_t page) const {
        if(page>=pageCount()||page>=other.pageCount())throw std::out_of_range("voxel page");
        return data_->read(page)==other.data_->read(page);
    }

    // Hot path for callers with a validated grid. at() checks external indices.
    T operator[](size_t i) const noexcept {
        const auto* page=data_->read(i/pageCells);
        return page?page->get(i%pageCells):T{};
    }
    T at(size_t i) const {
        if(i>=size())throw std::out_of_range("voxel cell");
        return (*this)[i];
    }
    bool set(size_t i,T value) {
        const T old=at(i);
        if(old==value)return false;
        detach();
        auto& ptr=writable(i/pageCells);
        ptr->put(i%pageCells,value);
        if(!old){++ptr->nonzero;++data_->nonzero;}
        if(!value){--ptr->nonzero;--data_->nonzero;}
        if(!ptr->nonzero){ptr.reset();--data_->resident;}
        return true;
    }
    void fill(size_t first,size_t length,T value) {
        if(first>size()||length>size()-first)throw std::out_of_range("voxel run");
        const auto end=first+length;
        for(size_t i=first;i<end;) {
            if(i%pageCells||end-i<pageCells){set(i++,value);continue;}
            const size_t index=i/pageCells;
            i+=pageCells;
            const auto* page=data_->read(index);
            const auto before=page?page->nonzero:0;
            if(!value&&!before)continue;
            const Word word=bits?Word(~Word{}):Word(value);
            if(value&&before==pageCells&&(bits||std::all_of(page->words.begin(),page->words.end(),
                [word](Word w){return w==word;})))continue;
            detach();
            if(!value) {
                data_->write(index).reset();
                --data_->resident;
                data_->nonzero-=before;
                continue;
            }
            auto& dst=*writable(index);
            dst.words.fill(word);
            dst.nonzero=pageCells;
            data_->nonzero+=pageCells-before;
        }
    }

    static Pages fromDense(const std::vector<T>& cells) {
        Pages result(cells.size());
        for(size_t i=0;i<cells.size();++i)if(cells[i]) {
            auto& page=result.data_->write(i/pageCells);
            if(!page){page=std::make_shared<Page>();++result.data_->resident;}
            page->put(i%pageCells,cells[i]);
            ++page->nonzero;
            ++result.data_->nonzero;
        }
        return result;
    }
    // Page identity rejects unchanged ranges in O(1). Distinct but equal
    // pages (e.g. checkpoint reload or edit followed by undo) appendRun no changes.
    template<class F> void visitChanges(const Pages& old,F&& visit) const {
        if(size()!=old.size())throw std::invalid_argument("different voxel field extents");
        if(data_==old.data_)return;
        for(size_t p=0;p<pageCount();++p) {
            if constexpr(!bits) {
                if(p%groupSize==0&&data_->pages[p/groupSize]==old.data_->pages[p/groupSize]) {
                    p+=groupSize-1;
                    continue;
                }
            }
            const auto* a=old.data_->read(p);
            const auto* b=data_->read(p);
            if(a==b)continue;
            for(size_t w=0;w<payloadBytes/sizeof(Word);++w) {
                const Word delta=(a?a->words[w]:0)^(b?b->words[w]:0);
                if(!delta)continue;
                const size_t first=p*pageCells+w*lanes;
                if constexpr(bits) {
                    for(auto mask=delta;mask;mask&=mask-1)visit(first+firstBit(mask));
                } else visit(first);
            }
        }
    }
    // Canonical nonzero runs, coalesced even across words and page edges.
    // No temporary dense chart is needed by checkpoint or terrain adapters.
    template<class F> void visitRuns(F&& visit) const {
        size_t first=0,end=0;
        T previous{};
        auto appendRun=[&](size_t start,size_t length,T value) {
            if(end!=start||value!=previous) {
                if(previous)visit(first,end-first,previous);
                first=start;
                previous=value;
            }
            end=start+length;
        };
        for(size_t p=0;p<pageCount();++p) {
            const auto* page=data_->read(p);
            if(!page)continue;
            const size_t base=p*pageCells;
            for(size_t w=0;w<page->words.size();++w) {
                const auto word=page->words[w];
                if(!word)continue;
                if constexpr(bits) {
                    auto mask=word;
                    while(mask) {
                        const auto bit=firstBit(mask);
                        const auto remaining=~(mask>>bit);
                        const auto length=remaining?firstBit(remaining):64u;
                        appendRun(base+64*w+bit,length,true);
                        if(bit+length==64)break;
                        mask&=~uint64_t{}<<(bit+length);
                    }
                } else appendRun(base+w,1,word);
            }
        }
        if(previous)visit(first,end-first,previous);
    }
    template<class F> void visitOccupied(F&& visit) const {
        static_assert(bits);
        for(size_t p=0;p<pageCount();++p)if(auto* page=data_->read(p))
            for(size_t w=0;w<page->words.size();++w)
                for(auto mask=page->words[w];mask;mask&=mask-1)
                    visit(p*pageCells+w*lanes+firstBit(mask));
    }
private:
    static unsigned firstBit(uint64_t mask) noexcept {
#if defined(__GNUC__) || defined(__clang__)
        return unsigned(__builtin_ctzll(mask));
#else
        unsigned i=0;
        while(!(mask&1)){mask>>=1;++i;}
        return i;
#endif
    }
    struct Page {
        std::array<Word,payloadBytes/sizeof(Word)> words{};
        unsigned nonzero=0;
        T get(size_t index) const noexcept {
            if constexpr(bits)return (words[index/64]>>(index%64))&1;
            else return words[index];
        }
        void put(size_t index,T value) noexcept {
            if constexpr(bits) {
                const Word bit=Word{1}<<(index%64);
                auto& w=words[index/64];
                w=value?(w|bit):(w&~bit);
            } else words[index]=value;
        }
    };
    // Occupancy reads stay flat on the traversal hot path. Material fields
    // have 16x as many pages, so clone a small directory branch on first edit.
    static constexpr size_t groupSize=128;
    using Handle=std::shared_ptr<Page>;
    using Group=std::array<Handle,groupSize>;
    struct Directory {
        explicit Directory(size_t n):size(n) {
            const auto count=(n+pageCells-1)/pageCells;
            pages.resize(bits?count:(count+groupSize-1)/groupSize);
        }
        const Page* read(size_t p) const noexcept {
            if constexpr(bits)return pages[p].get();
            else {
                const auto& group=pages[p/groupSize];
                return group?(*group)[p%groupSize].get():nullptr;
            }
        }
        Handle& write(size_t p) {
            if constexpr(bits)return pages[p];
            else {
                auto& group=pages[p/groupSize];
                if(!group)group=std::make_shared<Group>();
                else if(group.use_count()!=1)group=std::make_shared<Group>(*group);
                return (*group)[p%groupSize];
            }
        }
        size_t size,nonzero=0,resident=0;
        std::vector<std::conditional_t<bits,Handle,std::shared_ptr<Group>>> pages;
    };
    void detach() {
        if(data_.use_count()!=1)data_=std::make_shared<Directory>(*data_);
    }
    std::shared_ptr<Page>& writable(size_t index) {
        auto& ptr=data_->write(index);
        if(!ptr){ptr=std::make_shared<Page>();++data_->resident;}
        else if(ptr.use_count()!=1)ptr=std::make_shared<Page>(*ptr);
        return ptr;
    }
    std::shared_ptr<Directory> data_;
};

using Occupancy=Pages<bool>;
using MaterialPartition=Pages<uint16_t>;
}
