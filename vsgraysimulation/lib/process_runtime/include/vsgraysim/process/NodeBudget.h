#pragma once
#include <cstdint>
#include <memory>
#include <string>

namespace vsgraysim::process {
struct Resources {
    unsigned cpu=0;
    uint64_t ramMiB=0,gpuMiB=0;
};
// Per-user host ledger. A slot is live only while its supervisor holds the
// open-file-description lock. Kernel cleanup also covers SIGKILL and exec.
class NodeBudget {
public:
    explicit NodeBudget(Resources capacity,std::string path={});
    static Resources hostCapacity();
    struct Token {
        Token()=default;
        Token(const Token&)=delete;
        Token& operator=(const Token&)=delete;
        ~Token();
    private:
        friend class NodeBudget;
        int fd=-1;
    };
    std::shared_ptr<Token> reserve(Resources request) const;
    Resources used() const;
private:
    std::string path_;
    Resources capacity_;
    std::shared_ptr<Token> scan(Resources request,Resources& used) const;
};
}
