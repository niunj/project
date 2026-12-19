#pragma once
#include <vsgraysim/core/ObjectId.h>
#include <cstdint>
#include <type_traits>

namespace vsgraysim::core {

// Explicit construction at storage and wire boundaries. Different clocks
// and IDs cannot compare or convert implicitly, even at equal bit widths.
template<class Tag,class UInt=std::uint64_t>
struct Identifier {
    static_assert(std::is_unsigned_v<UInt>);
    UInt value{};
    constexpr Identifier() noexcept=default;
    constexpr explicit Identifier(UInt v) noexcept:value(v) {}
    constexpr bool operator==(Identifier b) const noexcept {return value==b.value;}
    constexpr bool operator!=(Identifier b) const noexcept {return value!=b.value;}
    constexpr bool operator<(Identifier b) const noexcept {return value<b.value;}
};

using ObjectId=Identifier<struct ObjectTag,std::uint32_t>;
using AssetId=Identifier<struct AssetTag>;
using Revision=Identifier<struct RevisionTag>;
using Generation=Identifier<struct GenerationTag>;
using FrameSerial=Identifier<struct FrameTag>;
using Tick=Identifier<struct TickTag>;
inline constexpr ObjectId namedObject(std::string_view name) noexcept {return ObjectId(objectId(name));}
struct Version {
    Generation generation;
    Revision revision;
    constexpr bool operator==(const Version& v) const noexcept {
        return generation==v.generation&&revision==v.revision;
    }
};
}
