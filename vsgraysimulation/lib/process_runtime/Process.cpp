#include <vsgraysim/process/Process.h>
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <fstream>
#include <sstream>
#include <spawn.h>
#include <stdexcept>
#include <system_error>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace vsgraysim::process {
namespace {
void checked(int error) {if(error)throw std::system_error(error,std::generic_category(),"worker launch");}
struct Actions {
    posix_spawn_file_actions_t data;
    Actions(){checked(posix_spawn_file_actions_init(&data));}
    ~Actions(){posix_spawn_file_actions_destroy(&data);}
};
constexpr int maxPassedFds=32;  // heartbeat pair and five descriptors per camera for six views
struct Descriptors {
    std::vector<int> all;
    ~Descriptors(){for(int fd:all)if(fd>=0)::close(fd);}
    int save(int fd) {
        int copy=fcntl(fd,F_DUPFD_CLOEXEC,3+maxPassedFds);
        if(copy<0)checked(errno);
        all.push_back(copy);
        return copy;
    }
};
}
Child::~Child(){stop(0);}
void Child::start(const Launch& spec) {
    if(running())throw std::logic_error("worker already running");
    if(spec.executable.empty()||spec.pass.size()>maxPassedFds)throw std::invalid_argument("invalid worker spec");
    const bool reserve=spec.cost.cpu||spec.cost.ramMiB||spec.cost.gpuMiB;
    auto lease=reserve?NodeBudget(NodeBudget::hostCapacity()).reserve(spec.cost):nullptr;
    if(reserve&&!lease)throw std::system_error(EBUSY,std::generic_category(),"worker resource limit");
    Actions actions;
    Descriptors fds;
    fds.all.reserve(8+spec.pass.size());
    int pair[2];
    if(socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair))checked(errno);
    fds.all.push_back(pair[0]);fds.all.push_back(pair[1]);
    checked(posix_spawn_file_actions_adddup2(&actions.data,fds.save(pair[1]),STDIN_FILENO));
    int response[2]{-1,-1};
    if(spec.captureOutput) {
        if(pipe2(response,O_CLOEXEC))checked(errno);
        fds.all.push_back(response[0]);fds.all.push_back(response[1]);
        checked(posix_spawn_file_actions_adddup2(&actions.data,fds.save(response[1]),STDOUT_FILENO));
    } else checked(posix_spawn_file_actions_addopen(&actions.data,STDOUT_FILENO,"/dev/null",O_WRONLY,0));
    if(!spec.errorLog.empty())
        checked(posix_spawn_file_actions_addopen(&actions.data,STDERR_FILENO,spec.errorLog.c_str(),O_CREAT|O_TRUNC|O_WRONLY,0600));
    if(!spec.workingDirectory.empty())
        checked(posix_spawn_file_actions_addchdir_np(&actions.data,spec.workingDirectory.c_str()));
    int next=3;
    for(int fd:spec.pass)checked(posix_spawn_file_actions_adddup2(&actions.data,fds.save(fd),next++));
#if defined(__GLIBC__) && __GLIBC_PREREQ(2,34)
    checked(posix_spawn_file_actions_addclosefrom_np(&actions.data,next));
#endif
    std::vector<char*> args{const_cast<char*>(spec.executable.c_str())},env;
    for(const auto& s:spec.arguments)args.push_back(const_cast<char*>(s.c_str()));
    args.push_back(nullptr);
    for(char** p=environ;*p;++p) {
        std::string_view entry(*p);
        if(!spec.environment.count(std::string(entry.substr(0,entry.find('=')))))env.push_back(*p);
    }
    std::vector<std::string> extra;
    for(const auto& [key,value]:spec.environment)extra.push_back(key+"="+value);
    for(auto& s:extra)env.push_back(s.data());
    env.push_back(nullptr);
    pid_t child=0;
    checked(posix_spawn(&child,spec.executable.c_str(),&actions.data,nullptr,args.data(),env.data()));
    in_=pair[0];out_=response[0];
    for(auto& fd:fds.all)if(fd==in_||fd==out_)fd=-1;
    lease_=std::move(lease);
    pid_=child;exit_=-1;signal_=0;++generation_;
}
bool Child::running() {
    if(!pid_)return false;
    int status=0;
    pid_t result;
    do result=waitpid(pid_,&status,WNOHANG);while(result<0&&errno==EINTR);
    if(!result)return true;
    if(result<0&&errno!=ECHILD)return true;
    signal_=result>0&&WIFSIGNALED(status)?WTERMSIG(status):0;
    exit_=result<0?-1:signal_?128+signal_:WEXITSTATUS(status);
    lease_.reset();
    pid_=0;
    closeInput();
    if(out_>=0){::close(out_);out_=-1;}
    return false;
}
bool Child::send(std::string_view record) {
    if(in_<0||record.empty()||record.size()>65536)return false;
    ssize_t n;
    do n=::send(in_,record.data(),record.size(),MSG_DONTWAIT|MSG_NOSIGNAL);while(n<0&&errno==EINTR);
    if(n==ssize_t(record.size()))return true;
    if(n>0)closeInput(); // never append a second record to a truncated command
    return false;
}
void Child::closeInput(){if(in_>=0){::close(in_);in_=-1;}}
void Child::terminate(){if(pid_>0)::kill(pid_,SIGTERM);}
void Child::kill(){if(pid_>0)::kill(pid_,SIGKILL);}
bool Child::wait(int ms) {
    auto end=Clock::now()+std::chrono::milliseconds(ms);
    while(running()){
        if(Clock::now()>=end)return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    return true;
}
void Child::stop(int grace) {
    closeInput();
    if(!wait(grace)){kill();while(!wait(100)){}}
}
int openApplication(const std::string& path,const std::vector<std::string>& arguments){
    if(path.empty())throw std::invalid_argument("empty application path");
    Actions actions;
    checked(posix_spawn_file_actions_addopen(&actions.data,STDIN_FILENO,"/dev/null",O_RDONLY,0));
#if defined(__GLIBC__) && __GLIBC_PREREQ(2,34)
    checked(posix_spawn_file_actions_addclosefrom_np(&actions.data,3));
#endif
    std::vector<char*> argv{const_cast<char*>(path.c_str())};
    for(const auto& s:arguments)argv.push_back(const_cast<char*>(s.c_str()));
    argv.push_back(nullptr);
    posix_spawnattr_t attr;
    checked(posix_spawnattr_init(&attr));
    pid_t pid=0;
    int error=posix_spawnattr_setflags(&attr,POSIX_SPAWN_SETSID);
    if(!error)error=posix_spawn(&pid,path.c_str(),&actions.data,&attr,argv.data(),environ);
    posix_spawnattr_destroy(&attr);
    checked(error);
    try {
        std::thread([pid]{while(waitpid(pid,nullptr,0)<0&&errno==EINTR){}}).detach();
    }catch(...){
        ::kill(pid,SIGKILL);
        while(waitpid(pid,nullptr,0)<0&&errno==EINTR){}
        throw;
    }
    return pid;
}
bool RestartPolicy::fail(Clock::time_point now,bool recoverable) {
    if(!recoverable||attempts_>=limit_){cancel();return false;}
    retry_=now+std::chrono::milliseconds(300u<<std::min(5u,attempts_));
    ++attempts_;return pending_=true;
}
Usage Monitor::sample(int pid) {
    auto now=Clock::now();
    if(pid<=0)return {};
    if(pid==lastPid_&&now-at_<std::chrono::milliseconds(200))return last_;
    auto path="/proc/"+std::to_string(pid);
    std::ifstream stat(path+"/stat");
    std::string line;
    if(!std::getline(stat,line)||line.rfind(')')==line.npos)return {};
    std::istringstream fields(line.substr(line.rfind(')')+2));
    uint64_t user=0,sys=0,start=0;
    Usage sample;
    for(int i=3;i<=22;++i) {
        if(i==14)fields>>user;
        else if(i==15)fields>>sys;
        else if(i==20)fields>>sample.threads;
        else if(i==22)fields>>start;
        else fields>>line;
    }
    if(!fields)return {};
    std::ifstream status(path+"/status");
    while(std::getline(status,line)){
        if(line.compare(0,6,"VmRSS:")==0)sample.rss=strtoull(line.c_str()+6,nullptr,10)*1024;
        if(line.compare(0,6,"VmHWM:")==0)sample.peakRss=strtoull(line.c_str()+6,nullptr,10)*1024;
    }
    const auto ticks=user+sys;
    if(lastPid_==pid&&start==start_&&ticks>=ticks_)
        sample.cpuPercent=100.*(ticks-ticks_)/sysconf(_SC_CLK_TCK)/std::chrono::duration<double>(now-at_).count();
    lastPid_=pid;start_=start;ticks_=ticks;at_=now;
    return last_=sample;
}
}
