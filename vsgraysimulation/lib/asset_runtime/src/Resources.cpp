#include <vsgraysim/engine/Resources.h>
#include <vsgraysim/asset_runtime/File.h>
#include <sqlite3.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <limits>
#ifdef __linux__
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif
namespace vsgraysim::sdk {
namespace {
using namespace std::chrono;
namespace fs=std::filesystem;
using File=asset::File;
constexpr uint64_t maxPayload=64ull<<20;
struct DbError:std::runtime_error {using std::runtime_error::runtime_error;};
void check(sqlite3* db,int rc) {
    if(rc!=SQLITE_OK)throw DbError(db?sqlite3_errmsg(db):"SQLite unavailable");
}
void exec(sqlite3* db,const char* sql){check(db,sqlite3_exec(db,sql,nullptr,nullptr,nullptr));}
struct Transaction {
    sqlite3* db;
    explicit Transaction(sqlite3* d):db(d){exec(db,"BEGIN IMMEDIATE");}
    void commit(){exec(db,"COMMIT");db=nullptr;}
    ~Transaction(){if(db)sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr);}
};
struct Query {
    sqlite3* db;
    sqlite3_stmt* stmt=nullptr;
    Query(sqlite3* d,const char* sql):db(d){check(db,sqlite3_prepare_v2(db,sql,-1,&stmt,nullptr));}
    ~Query(){sqlite3_finalize(stmt);}
    Query& bind(int i,const std::string& s) {
        check(db,sqlite3_bind_text64(stmt,i,s.data(),s.size(),SQLITE_TRANSIENT,SQLITE_UTF8));return *this;
    }
    Query& bind(int i,uint64_t n){check(db,sqlite3_bind_int64(stmt,i,sqlite3_int64(n)));return *this;}
    bool step(){
        const int rc=sqlite3_step(stmt);
        if(rc==SQLITE_ROW)return true;
        if(rc!=SQLITE_DONE)check(db,rc);
        return false;
    }
    uint64_t number(int i)const{return uint64_t(sqlite3_column_int64(stmt,i));}
    std::string text(int i)const{return reinterpret_cast<const char*>(sqlite3_column_text(stmt,i));}
};
uint64_t now(){return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();}
void field(std::string& key,const std::string& value){key+=std::to_string(value.size())+":"+value;}
uint64_t digest(const void* p,size_t n) {
    // Corruption check only. SQL keys always compare all input bytes.
    auto data=static_cast<const uint8_t*>(p);
    uint64_t h=14695981039346656037ull;
    while(n>=8){uint64_t v;std::memcpy(&v,data,8);h=(h^v)*1099511628211ull;data+=8;n-=8;}
    while(n--)h=(h^*data++)*1099511628211ull;
    return h;
}
struct BuildLock {
#ifdef __linux__
    int fd=-1;
    BuildLock(const fs::path& root,const std::string& key,bool interactive) {
        // Fixed lock count. Do not block a nested recipe on its own stripe.
        auto path=root/("build-"+std::to_string(digest(key.data(),key.size())%257)+".lock");
        fd=open(path.c_str(),O_CREAT|O_CLOEXEC|O_RDWR,0600);
        if(fd>=0) {
            int rc;
            do {rc=flock(fd,LOCK_EX|((depth||interactive)?LOCK_NB:0));}while(rc<0&&errno==EINTR);
            if(rc<0&&interactive){close(fd);throw DbError("busy recipe");}
        }
        ++depth;
    }
    ~BuildLock(){--depth;if(fd>=0)close(fd);}
    inline static thread_local int depth=0;
#else
    BuildLock(const fs::path&,const std::string&,bool){}
#endif
};
void removeDependent(sqlite3* db,const std::string& path){
    Query(db,"DELETE FROM products WHERE id IN (SELECT product FROM dependencies WHERE path=?)").bind(1,path).step();
}
void registerFile(sqlite3* db,const File& f,const std::string& category) {
    const auto path=f.path.generic_string();
    Query old(db,"SELECT generation FROM sources WHERE path=?");
    if(old.bind(1,path).step()&&old.text(0)!=f.version)removeDependent(db,path);
    Query(db,"INSERT INTO sources VALUES(?,?,?) ON CONFLICT(path) DO UPDATE SET generation=excluded.generation,"
             "size=excluded.size WHERE generation!=excluded.generation")
        .bind(1,path).bind(2,f.version).bind(3,f.bytes).step();
    Query(db,"INSERT OR IGNORE INTO roles VALUES(?,?)").bind(1,category).bind(2,path).step();
}
void evict(sqlite3* db,uint64_t target) {
    Query sum(db,"SELECT bytes FROM product_totals WHERE id=1");
    if(!sum.step())throw DbError("missing product totals");
    uint64_t size=sum.number(0);
    while(size>target){
        Query oldest(db,"SELECT id,size FROM products ORDER BY touched,id LIMIT 1");
        if(!oldest.step())break;
        size-=oldest.number(1);
        Query(db,"DELETE FROM products WHERE id=?").bind(1,oldest.number(0)).step();
    }
}
}
struct Resources::Impl {
    fs::path root;
    uint64_t budget;
    std::timed_mutex mutex;
    struct Access {
        std::unique_lock<std::timed_mutex> guard;
        sqlite3* limited;
        Access(Impl& owner,bool interactive):
            guard(owner.mutex,std::defer_lock),limited(interactive?owner.db.get():nullptr) {
            if(!interactive)guard.lock();
            else {
                if(!guard.try_lock_for(milliseconds(2)))throw DbError("busy cache");
                sqlite3_busy_timeout(limited,1);
            }
        }
        ~Access(){if(limited)sqlite3_busy_timeout(limited,5000);}
    };
    std::atomic<uint64_t> hits{},builds{},corrupt{},bypass{};
    std::unique_ptr<sqlite3,decltype(&sqlite3_close_v2)> db{nullptr,sqlite3_close_v2};
    Impl(fs::path directory,uint64_t bytes):root(std::move(directory)),budget(bytes){
        if(root.empty())return;
        fs::create_directories(root);
        sqlite3* handle=nullptr;
        int rc=sqlite3_open_v2((root/"resources.sqlite3").c_str(),&handle,
           SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX,nullptr);
        db.reset(handle);check(handle,rc);
        sqlite3_busy_timeout(handle,5000);
        exec(handle,"PRAGMA foreign_keys=ON;PRAGMA journal_mode=WAL;PRAGMA synchronous=NORMAL;");
        Transaction tx(handle);
        Query version(handle,"PRAGMA user_version");version.step();
        if(version.number(0)>1)throw DbError("unsupported resource database version");
        exec(handle,R"sql(
            CREATE TABLE IF NOT EXISTS sources(path TEXT PRIMARY KEY,generation TEXT NOT NULL,size INTEGER NOT NULL);
            CREATE TABLE IF NOT EXISTS roles(category TEXT,path TEXT REFERENCES sources(path) ON DELETE CASCADE,
                PRIMARY KEY(category,path)) WITHOUT ROWID;
            CREATE TABLE IF NOT EXISTS products(id INTEGER PRIMARY KEY,identity TEXT NOT NULL UNIQUE,
                category TEXT,algorithm TEXT,version INTEGER,parameters TEXT,touched INTEGER,
                size INTEGER,checksum INTEGER,payload BLOB NOT NULL);
            CREATE INDEX IF NOT EXISTS lru ON products(touched,id);
            CREATE TABLE IF NOT EXISTS dependencies(product INTEGER REFERENCES products(id) ON DELETE CASCADE,
                path TEXT REFERENCES sources(path),PRIMARY KEY(product,path)) WITHOUT ROWID;
            CREATE INDEX IF NOT EXISTS by_source ON dependencies(path,product);
            CREATE TABLE IF NOT EXISTS product_totals(
                id INTEGER PRIMARY KEY CHECK(id=1), entries INTEGER NOT NULL CHECK(entries>=0),
                bytes INTEGER NOT NULL CHECK(bytes>=0));
            INSERT INTO product_totals SELECT 1,(SELECT count(*) FROM products),
                (SELECT coalesce(sum(size),0) FROM products) WHERE NOT EXISTS (SELECT 1 FROM product_totals WHERE id=1);
            CREATE TRIGGER IF NOT EXISTS product_added AFTER INSERT ON products BEGIN
                UPDATE product_totals SET entries=entries+1,bytes=bytes+NEW.size WHERE id=1;
            END;
            CREATE TRIGGER IF NOT EXISTS product_removed AFTER DELETE ON products BEGIN
                UPDATE product_totals SET entries=entries-1,bytes=bytes-OLD.size WHERE id=1;
            END;
            CREATE TRIGGER IF NOT EXISTS product_resized AFTER UPDATE OF size ON products BEGIN
                UPDATE product_totals SET bytes=bytes+NEW.size-OLD.size WHERE id=1;
            END;
            PRAGMA user_version=1;
        )sql");
        evict(handle,budget);tx.commit();
    }
    Bytes lookup(const std::string& key,uint64_t expected,bool interactive) {
        Access access(*this,interactive);
        auto d=db.get();
        uint64_t id,touched;
        Bytes out;
        {
            Query q(d,"SELECT id,size,checksum,touched,payload FROM products WHERE identity=?");
            if(!q.bind(1,key).step())return {};
            id=q.number(0);touched=q.number(3);
            const auto n=q.number(1);
            if(n&&n<=maxPayload&&(!expected||expected==n)&&uint64_t(sqlite3_column_bytes(q.stmt,4))==n){
                auto p=static_cast<const uint8_t*>(sqlite3_column_blob(q.stmt,4));
                if(p&&digest(p,n)==q.number(2))out.assign(p,p+n);
            }
        }
        if(out.empty()) {
            ++corrupt;
            Query(d,"DELETE FROM products WHERE id=? AND identity=?").bind(1,id).bind(2,key).step();
        } else if(touched+30<now()) {
            Query(d,"UPDATE products SET touched=? WHERE id=? AND identity=?").bind(1,now()).bind(2,id).bind(3,key).step();
        }
        return out;
    }
    void store(const Computation& c,const std::vector<File>& files,const std::string& key,const Bytes& bytes,bool interactive) {
        auto sum=digest(bytes.data(),bytes.size());
        Access access(*this,interactive);
        auto d=db.get();
        Transaction tx(d);
        for(size_t i=0;i<files.size();++i){
            files[i].verify();
            registerFile(d,files[i],c.inputs[i].category);
        }
        evict(d,budget-bytes.size());
        Query put(d,"INSERT OR IGNORE INTO products(identity,category,algorithm,version,parameters,touched,size,checksum,payload)"
                    " VALUES(?,?,?,?,?,?,?,?,?)");
        put.bind(1,key).bind(2,c.category).bind(3,c.algorithm).bind(4,c.version).bind(5,c.parameters)
           .bind(6,now()).bind(7,bytes.size()).bind(8,sum);
        check(d,sqlite3_bind_blob64(put.stmt,9,bytes.data(),bytes.size(),SQLITE_STATIC));
        put.step();
        if(sqlite3_changes(d)){
            auto id=sqlite3_last_insert_rowid(d);
            for(auto& f:files)Query(d,"INSERT OR IGNORE INTO dependencies VALUES(?,?)").bind(1,id).bind(2,f.path.generic_string()).step();
        }
        tx.commit();
    }
};
Resources::Resources(const fs::path& p,uint64_t b):impl_(std::make_unique<Impl>(p,b)){}
Resources::~Resources()=default;
bool Resources::enabled() const{return bool(impl_->db);}
Resources& Resources::shared(){
    static Resources shared=[]{
        try{
            fs::path root;
            if(auto path=std::getenv("VSGRAYSIM_RESOURCE_DIR"))root=path;
            else if(auto cache=std::getenv("XDG_CACHE_HOME");cache&&*cache)root=fs::path(cache)/"voxel-engine";
            else if(auto home=std::getenv("HOME");home&&*home)root=fs::path(home)/".cache/voxel-engine";
            uint64_t budget=2048;
            if(auto v=std::getenv("VSGRAYSIM_RESOURCE_MIB"))budget=std::min<uint64_t>(std::stoull(v),65536);
            return Resources(root,budget<<20);
        }catch(const std::exception& e){
            std::fprintf(stderr,"Resource persistence disabled: %s\n",e.what());
            return Resources({});
        }
    }();
    return shared;
}
void Resources::index(const std::vector<ResourceSource>& inputs){
    if(!enabled())return;
    std::vector<File> files;
    for(auto& s:inputs){
        if(s.category.empty())throw std::invalid_argument("empty resource category");
        files.emplace_back(s.path);
    }
    std::lock_guard lock(impl_->mutex);
    auto db=impl_->db.get();
    Transaction tx(db);
    for(size_t i=0;i<files.size();++i) {
        files[i].verify();
        registerFile(db,files[i],inputs[i].category);
    }
    tx.commit();
}
std::vector<ResourceRecord> Resources::find(const std::string& category,size_t limit,size_t offset)const{
    std::vector<ResourceRecord> result;
    if(!enabled())return result;
    std::lock_guard lock(impl_->mutex);
    Query q(impl_->db.get(),"SELECT category,path,generation,size FROM roles JOIN sources USING(path) "
                            "WHERE category=? ORDER BY path LIMIT ? OFFSET ?");
    q.bind(1,category).bind(2,std::min<size_t>(limit,10000)).bind(3,offset);
    while(q.step())result.push_back({{q.text(0),q.text(1)},q.text(2),q.number(3)});
    return result;
}
std::vector<ResourceGroup> Resources::groups(bool computed)const{
    std::vector<ResourceGroup> rows;
    if(!enabled())return rows;
    std::lock_guard lock(impl_->mutex);
    Query q(impl_->db.get(),computed?
        "SELECT category,count(*),sum(size) FROM products GROUP BY category ORDER BY category":
        "SELECT category,count(*),sum(size) FROM roles JOIN sources USING(path) GROUP BY category ORDER BY category");
    while(q.step())rows.push_back({q.text(0),q.number(1),q.number(2)});
    return rows;
}
ResourceStats Resources::stats()const{
    auto& p=*impl_;
    ResourceStats result{0,0,0,p.hits,p.builds,p.corrupt,p.bypass};
    if(enabled()){
        std::lock_guard lock(p.mutex);
        Query q(p.db.get(),"SELECT (SELECT count(*) FROM sources),entries,bytes FROM product_totals WHERE id=1");
        q.step();result.sources=q.number(0);result.products=q.number(1);result.bytes=q.number(2);
    }
    return result;
}
void Resources::invalidate(const fs::path& path){
    if(!enabled())return;
    std::lock_guard lock(impl_->mutex);
    removeDependent(impl_->db.get(),fs::weakly_canonical(fs::absolute(path)).generic_string());
}
void Resources::trim(uint64_t bytes){
    if(!enabled())return;
    std::lock_guard lock(impl_->mutex);
    auto db=impl_->db.get();
    Transaction tx(db);evict(db,bytes);tx.commit();
}
Resources::Bytes Resources::reuse(const Computation& c,const Builder& build) {
    return reuseImpl(c,build,false);
}
Resources::Bytes Resources::reuseInteractive(const Computation& c,const Builder& build) {
    return reuseImpl(c,build,true);
}
Resources::Bytes Resources::reuseImpl(const Computation& c,const Builder& build,bool interactive) {
    auto& p=*impl_;
    if(c.category.empty()||c.algorithm.empty()||!build||!c.version)throw std::invalid_argument("invalid computation");
    auto run=[&]{
        ++p.builds;
        auto value=build();
        if(c.expectedBytes&&value.size()!=c.expectedBytes)throw std::runtime_error("computed resource size mismatch");
        return value;
    };
    if(!enabled()||!p.budget||c.expectedBytes>std::min(maxPayload,p.budget)){++p.bypass;return run();}
    std::string key;
    field(key,c.category);field(key,c.algorithm);field(key,std::to_string(c.version));
    field(key,c.parameters);field(key,std::to_string(c.expectedBytes));
    std::vector<File> files;
    for(auto& in:c.inputs){
        if(in.category.empty())throw std::invalid_argument("empty dependency category");
        const auto& f=files.emplace_back(in.path);
        field(key,in.category);field(key,f.path.generic_string());field(key,f.version);
    }
    auto verify=[&]{for(auto& f:files)f.verify();};
    auto load=[&]{
        auto value=p.lookup(key,c.expectedBytes,interactive);
        if(!value.empty()){verify();++p.hits;}
        return value;
    };
    try {
        if(auto value=load();!value.empty())return value;
        BuildLock lock(p.root,key,interactive);
        if(auto value=load();!value.empty())return value;
        auto bytes=run();
        verify();
        if(bytes.empty()||bytes.size()>std::min(p.budget,maxPayload))++p.bypass;
        else try{p.store(c,files,key,bytes,interactive);}catch(const DbError&){++p.bypass;}
        return bytes;
    }catch(const DbError&){
        ++p.bypass;
        auto bytes=run();verify();return bytes;
    }
}
}
