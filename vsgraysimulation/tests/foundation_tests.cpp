#include <vsgraysim/foundation/TaskExecutor.h>
#include <vsgraysim/foundation/DeviceId.h>
#include <atomic>
#include <memory>
#include <stdexcept>

using namespace vsgraysim::foundation;
static void require(bool ok) {if(!ok)throw std::runtime_error("foundation contract failed");}

int main() {
    using Pool=TaskExecutor<2>;
    DeviceId id;
    require(!id.valid());
    id.uuid[15]=42;
    require(id.valid()&&!(id==DeviceId{}));
    bool invalid=false;
    try {Pool bad({1,{1,1},{0}});}catch(const std::invalid_argument&){invalid=true;}
    require(invalid);
    std::future<int> final;
    {
        Pool pool({2,{1,1},{0,1},2});
        std::promise<void> entered,release;
        auto active=pool.submit(0,[&]{entered.set_value();release.get_future().wait();});
        entered.get_future().wait();
        auto queued=pool.submit(0,[item=std::make_unique<int>(9)]{return *item;});
        auto other=pool.submit(1,[&]{return pool.submit(1,[]{return 8;}).get();});
        require(other.get()==8);
        require(queued.wait_for(std::chrono::seconds(0))==std::future_status::timeout);
        final=pool.trySubmit(0,[]{return 11;});
        require(final.valid()&&!pool.trySubmit(0,[]{return 0;}).valid());
        release.set_value();
        active.get();
        require(queued.get()==9);
        std::atomic<int> completed=0;
        bool failed=false;
        try {
            pool.parallelFor(1,30,[&](auto begin,auto end){
                if(!begin)throw std::runtime_error("expected");
                completed+=int(end-begin);
            });
        } catch(const std::runtime_error&){failed=true;}
        require(failed&&completed==20);
    }
    require(final.get()==11);
}
