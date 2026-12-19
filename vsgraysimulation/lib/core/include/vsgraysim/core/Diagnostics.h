#pragma once
#include <vsgraysim/core/Types.h>
#include <chrono>
#include <string_view>
#include <system_error>

namespace vsgraysim::core {

enum class Level {Trace,Info,Warning,Error,Off};
struct Diagnostic {
    Level level;
    std::string_view subsystem,message;
    std::error_code error{};
    Version version{};
};
// Synchronous, borrowed data. Hosts install their own log adapter. No shared
// registry or formatting in the hot path when a category is disabled.
struct Diagnostics {
    using Sink=void(*)(void*,const Diagnostic&) noexcept;
    Sink write=nullptr;
    void* context=nullptr;
    Level minimum=Level::Warning;
    bool enabled(Level level) const noexcept {return write&&level>=minimum&&level!=Level::Off;}
    void report(const Diagnostic& event) const noexcept {
        if(enabled(event.level))write(context,event);
    }
};
class Stopwatch {
    using Clock=std::chrono::steady_clock;
    Clock::time_point start_=Clock::now();
public:
    void restart() noexcept {start_=Clock::now();}
    double milliseconds() const noexcept {
        return std::chrono::duration<double,std::milli>(Clock::now()-start_).count();
    }
};
}
