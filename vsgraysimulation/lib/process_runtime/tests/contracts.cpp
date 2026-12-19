#include <system_error>
#include <vsgraysim/process/ProcessPool.h>
#include <vsgraysim/process/Process.h>
#include <vsgraysim/process/Mailbox.h>
#include <poll.h>
#include <unistd.h>
#include <stdexcept>
#include <csignal>
using namespace vsgraysim::process;
using namespace std::chrono_literals;
void check(bool ok){if(!ok)throw std::runtime_error("process contract");}
int main(int argc,char** argv) {
    if(argc==3&&std::string(argv[1])=="ledger"){
        auto held=NodeBudget({2,500,250},argv[2]).reserve({2,500,250});
        char c;
        return held&&write(1,"!",1)==1&&read(0,&c,1)==1?0:1;
    }
    if(argc>1) {
        Mailbox box(3,4,1024);
        for(int i=0;i<100;++i)box.publish(std::getenv("WORKER_TEST"),std::string(1023,char(i)));
        char c;
        return read(0,&c,1)==1&&c=='q'?0:3;
    }
    Child child;
    Mailbox box(1024);
    Launch spec;
    spec.executable=argv[0];spec.arguments={"child"};spec.environment["WORKER_TEST"]="a";
    spec.pass=box.descriptors();
    Mailbox::Record record;
    check(!box.read(record));
    try {box.publish("h",std::string(1024,'x'));check(false);}catch(const std::length_error&){}
    for(int i=0;i<3;i++){
        child.start(spec);
        Monitor monitor;
        check(monitor.sample(child.pid()).threads>0);
        pollfd fd{box.notification(),POLLIN,0};
        while(record.sequence<100u*(i+1)) {
            check(poll(&fd,1,1500)==1);
            box.acknowledge();
            if(box.read(record))check(record.header=="a"&&record.payload==std::string(1023,char((record.sequence-1)%100)));
        }
        check(!box.read(record));
        if(i==1)child.kill();else check(child.send("q"));
        check(child.wait(1000));
        check(i==1?child.signal()==SIGKILL:child.exitCode()==0);
        check(child.generation()==uint64_t(i+1));
    }
    spec.executable="/nonexistent/xyz";
    try{child.start(spec);check(false);}catch(const std::system_error&){}
    check(!child.running());
    char path[]="/tmp/voxel-budget-XXXXXX";
    int temp=mkstemp(path);
    check(temp>=0);
    close(temp);
    NodeBudget ledger({2,500,250},path);
    Launch owner;
    owner.executable=argv[0];owner.arguments={"ledger",path};owner.captureOutput=true;
    child.start(owner);
    pollfd ready{child.output(),POLLIN,0};
    char marker;
    check(poll(&ready,1,2000)==1&&read(ready.fd,&marker,1)==1&&marker=='!');
    check(ledger.used().cpu==2&&!ledger.reserve({0,1,0}));
    child.kill();
    check(child.wait(1000)&&ledger.used().cpu==0);
    auto ram=ledger.reserve({0,500,0});
    check(ram&&ledger.used().ramMiB==500&&!ledger.reserve({1,1,0}));
    ram.reset();
    check(ledger.used().ramMiB==0);
    unlink(path);
    ProcessPool pool;
    auto worker=pool.acquire("one");
    check(worker==pool.acquire("one")&&worker!=pool.acquire("two"));
    worker->spec.executable="/bin/cat";
    auto start=Clock::now();
    worker->replace(start);
    check(worker->active());
    worker->child.kill();
    check(worker->child.wait(1000));
    int resets=0;
    auto reset=[&]{++resets;};
    worker->poll(start,reset);
    check(worker->recovering()&&!resets);
    worker->poll(start+301ms,reset);
    check(worker->active()&&worker->child.generation()==2&&resets==1);
    worker->close();
    check(worker->child.wait(1000));
    check(openApplication("/bin/true",{})>0);
    try{openApplication("/nonexistent/xyz",{});check(false);}catch(const std::system_error&){}
    RestartPolicy policy;
    auto now=Clock::now();
    check(!policy.fail(now,false)&&policy.fail(now,true)&&!policy.due(now)&&policy.due(now+300ms));
    check(policy.fail(now,true)&&!policy.due(now+300ms)&&!policy.fail(now,true));
}
