#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vsgraysim::process {
// Single producer, latest-value transport. Reliable commands stay on Child's
// control socket. All mappings are anonymous and owned by descriptor lifetime.
class Mailbox {
public:
    struct Record {std::string header,payload;uint64_t sequence=0;};
    explicit Mailbox(size_t capacity);
    Mailbox(int memory,int event,size_t capacity);
    ~Mailbox();
    Mailbox(const Mailbox&)=delete;
    Mailbox& operator=(const Mailbox&)=delete;
    int notification() const {return event_;}
    std::vector<int> descriptors() const {return {fd_,event_};}
    void acknowledge();
    void publish(std::string_view header,std::string_view payload);
    bool read(Record& latest) const;
private:
    struct Header;
    void map(bool initialize);
    int fd_=-1,event_=-1;
    size_t capacity_;
    Header* shared_=nullptr;
};
}
