#pragma once
#include <charconv>
#include <optional>
#include <string_view>
#include <type_traits>

namespace vsgraysim::core {
// Hosts supply environment, file or UI values. Parse once before publishing
// a typed policy. Never accept partial numbers or silently wrap an overflow.
template<class T>
std::optional<T> boundedInteger(std::string_view text,T low,T high) noexcept {
    static_assert(std::is_integral_v<T>);
    if(text.empty()||low>high)return std::nullopt;
    T value{};
    const auto end=text.data()+text.size();
    const auto parsed=std::from_chars(text.data(),end,value);
    if(parsed.ec!=std::errc{}||parsed.ptr!=end||value<low||value>high)return std::nullopt;
    return value;
}
}
