#pragma once

#include <cstdint>

namespace vsgraysim::view_runtime {
// At most one outstanding state per slot. Interactive work wins over
// refinements. Rotate ties and periodically give an older view a chance.
template<unsigned Slots>
class ViewArbiter {
    static_assert(Slots>0 && Slots<=32);
    static constexpr unsigned valid=~0u>>(32-Slots);
public:
    int next(unsigned ready,unsigned interactive) {
        ready&=valid;
        const auto candidates=interactive&ready;
        const auto background=ready&~interactive;
        const bool yield=background&&candidates&&burst_>=Slots*2;
        const auto mask=yield?background:(candidates?candidates:ready);
        auto& cursor=yield?backgroundCursor_:cursor_;
        for(unsigned n=0;n<Slots;++n) {
            const unsigned slot=(cursor+n)%Slots;
            if(mask&(1u<<slot)){
                cursor=(slot+1)%Slots;
                burst_=(!yield&&candidates&&background)?burst_+1:0;
                return int(slot);
            }
        }
        return -1;
    }
private:
    unsigned cursor_=0,backgroundCursor_=0,burst_=0;
};

// The host owns IPC and event timers. This object owns scheduling state only.
// A matching pair is a candidate until the renderer checks snapshot identity.
template<unsigned Slots>
class ViewScheduler {
    static_assert(Slots>0 && Slots<=32);
    static constexpr unsigned valid=~0u>>(32-Slots);
    ViewArbiter<Slots> arbiter_;
    unsigned pending_=0;
    bool paired_=false;
    static unsigned first(unsigned mask) {
        unsigned index=0;
        while(!(mask&1u)){mask>>=1;++index;}
        return index;
    }
public:
    struct Decision { unsigned available; bool pair; unsigned deferMs; };
    void request(unsigned slot) { if(slot<Slots)pending_|=1u<<slot; }
    void consumed(unsigned slot) { if(slot<Slots)pending_&=~(1u<<slot); }
    void close(unsigned slot) { consumed(slot); paired_=false; }

    template<class Equivalent>
    Decision begin(unsigned active,unsigned busy,bool drained,Equivalent equivalent) {
        const auto ready=active&valid&~busy;
        const auto rest=ready&(ready-1);
        const bool two=rest&&!(rest&(rest-1));
        const bool wasPaired=paired_;
        paired_=two&&drained&&equivalent(first(ready),first(rest));
        const unsigned changed=pending_&ready;
        // At most one grace turn for a mirror pair arriving in two messages.
        const bool wait=wasPaired&&!paired_&&two&&changed&&!(changed&(changed-1));
        return {ready,paired_,wait?2u:0u};
    }
    int next(unsigned ready) {
        ready&=valid;
        return paired_&&ready?int(first(ready)):arbiter_.next(ready,pending_);
    }
};
}
