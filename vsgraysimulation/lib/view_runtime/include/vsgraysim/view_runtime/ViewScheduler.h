#pragma once

#include <cstdint>

namespace vsgraysim::view_runtime {
// A single late input can supersede an inexpensive in-progress preview.
// Never discard consecutive moving poses or starve a slow preparation.
class PreviewAdmission {
    bool retried_=false;
public:
    bool defer(bool motion,double preparedMs,bool newer) {
        const bool retry=motion&&newer&&!retried_&&preparedMs<=8.;
        retried_=retry;
        return retry;
    }
};

// Per transport subscription. Revisions describe absolute poses, not tick
// numbers. A static camera must continue to deliver animation and refinement.
class CameraDelivery {
    int64_t sent_=-1;
public:
    bool accept(int64_t revision,int64_t requested) {
        if(revision<0)return true;
        if(revision<sent_||(revision==sent_&&revision<requested))return false;
        sent_=revision;
        return true;
    }
};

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
    unsigned pending_=0, interactiveInFlight_=0;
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
    void submitted(unsigned slot) {
        if(slot>=Slots)return;
        interactiveInFlight_|=pending_&(1u<<slot);
        consumed(slot);
    }
    void close(unsigned slot) {
        if(slot<Slots)interactiveInFlight_&=~(1u<<slot);
        consumed(slot);
        paired_=false;
    }
    // Avoid putting a speculative refinement in front of the next camera.
    // Both changed cameras and a shared mirror can still run together.
    // Keep the full set in contention when another camera is ready, so
    // the arbiter still ages a third live view even if the FIFO never drains.
    unsigned eligible(unsigned ready) const {
        return !paired_&&interactiveInFlight_&&!(ready&pending_)?0u:ready;
    }

    template<class Equivalent>
    Decision begin(unsigned active,unsigned busy,bool drained,Equivalent equivalent) {
        interactiveInFlight_&=busy;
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
