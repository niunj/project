#include <vsgraysim/optics/BandResponse.h>
#include <vsgraysim/optics/Visibility.h>
#include <vsgraysim/engine/Science.h>
#include <vsgraysim/engine/Resources.h>
#include <sqlite3.h>
#include <vsgraysim/asset_runtime/Digest.h>
#include "ReferenceDigest.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
#ifdef __linux__
#include <dlfcn.h>
#endif

namespace vsgraysim::sdk {
namespace {
namespace fs=std::filesystem;
void require(bool ok,const std::string& reason) {
    if(!ok) throw std::invalid_argument("scientific resource: "+reason);
}
struct Query {
    sqlite3_stmt* stmt=nullptr;
    Query(sqlite3* db,const char* sql) {
        if(sqlite3_prepare_v2(db,sql,-1,&stmt,nullptr)!=SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(db));
    }
    ~Query(){sqlite3_finalize(stmt);}
    bool next() {
        const auto rc=sqlite3_step(stmt);
        require(rc==SQLITE_ROW||rc==SQLITE_DONE,"invalid catalog row");
        return rc==SQLITE_ROW;
    }
    std::string text(int i) {
        const auto p=sqlite3_column_text(stmt,i);
        require(p,"missing reference metadata");
        return reinterpret_cast<const char*>(p);
    }
    void appendRow(std::vector<uint8_t>& out) {
        for(int i=0;i<sqlite3_column_count(stmt);++i) {
            const void* data=nullptr;
            double value=0;
            uint64_t size=0;
            if(sqlite3_column_type(stmt,i)==SQLITE_FLOAT) {
                value=sqlite3_column_double(stmt,i);
                data=&value;
                size=sizeof(value);
            }else{
                data=sqlite3_column_blob(stmt,i);
                size=sqlite3_column_bytes(stmt,i);
            }
            require(size<=(64<<20),"oversize reference");
            auto add=[&](const void* src,size_t n) {
                auto ptr=static_cast<const uint8_t*>(src);
                if(n)out.insert(out.end(),ptr,ptr+n);
            };
            add(&size,sizeof(size));
            add(data,size);
        }
    }
    std::vector<double> numbers(int i) {
        const auto n=sqlite3_column_bytes(stmt,i);
        require(n>=0&&n%8==0&&n<=(64<<20),"invalid curve length");
        std::vector<double> values(n/8);
        if(n) std::memcpy(values.data(),sqlite3_column_blob(stmt,i),n);
        return values;
    }
};
bool ordered(const std::vector<double>& a) {
    double previous=0;
    for(double x:a) {
        if(!std::isfinite(x)||x<=previous)return false;
        previous=x;
    }
    return true;
}

struct Curve {
    SpectrumInfo info;
    std::vector<double> x,y;

    double at(double nm,std::optional<double> mm={}) const {
        auto interp=[](const auto& axis,double t,auto value) {
            if(!(t>=axis.front()&&t<=axis.back()))throw std::out_of_range("outside spectral reference domain");
            size_t hi=std::lower_bound(axis.begin(),axis.end(),t)-axis.begin();
            if(axis[hi]==t)return value(hi);
            const double a=value(hi-1),b=value(hi);
            return a+(b-a)*((t-axis[hi-1])/(axis[hi]-axis[hi-1]));
        };
        auto row=[&](size_t r){
            return interp(x,nm,[&](size_t i) {
                double v=y.at(r*x.size()+i);
                if(v<0)throw std::domain_error("missing channel in "+info.id);
                return v;
            });
        };
        require(mm.has_value()==!info.thicknessMm.empty(),"thickness dimension mismatch");
        if(!mm)return row(0);
        // Tabulated optical glass internal transmission. Interpolate optical depth
        // between measured thicknesses. Never infer interface transmission.
        return std::exp(interp(info.thicknessMm,*mm,[&](size_t r){return std::log(row(r));}));
    }
};

fs::path defaultDatabase() {
    if(const char* path=std::getenv("VSGRAYSIM_SCIENCE_DB"))return path;
#ifdef __linux__
    Dl_info module{};
    if(dladdr(reinterpret_cast<const void*>(&defaultDatabase),&module)&&module.dli_fname) {
        auto p=fs::absolute(module.dli_fname).parent_path()/SCIENCE_INSTALLED_DB;
        if(fs::is_regular_file(p))return p;
    }
#endif
    return SCIENCE_BUILD_DB;
}
double toNm(double value,WavelengthUnit unit) {
    switch(unit){
        case WavelengthUnit::Nanometre:return value;
        case WavelengthUnit::Micrometre:return value*1e3;
        case WavelengthUnit::Metre:return value*1e9;
    }
    throw std::invalid_argument("unknown wavelength unit");
}
}

struct Science::State {
    std::string version;
    fs::path path;
    mutable std::mutex mutex;
    mutable std::map<std::string,double> visible;
    struct Grid {int start,stop;std::vector<float> k;};
    std::map<std::string,Grid> grids;
    std::map<std::string,Curve> curves;
    std::map<std::string,std::pair<double,std::string>> constants;

    explicit State(const fs::path& file):path(fs::canonical(file)) {
        const unsigned short endian=1;
        static_assert(sizeof(double)==8);
        require(*reinterpret_cast<const unsigned char*>(&endian)==1,"expected little-endian binary64");
        sqlite3* raw=nullptr;
        int status=sqlite3_open_v2(path.string().c_str(),&raw,SQLITE_OPEN_READONLY,nullptr);
        std::unique_ptr<sqlite3,decltype(&sqlite3_close)> db(raw,sqlite3_close);
        require(status==SQLITE_OK,"open database");
        sqlite3_db_config(raw,SQLITE_DBCONFIG_TRUSTED_SCHEMA,0,nullptr);
        Query check(raw,"SELECT id FROM release,pragma_application_id,pragma_user_version "
                        "WHERE application_id=1448301105 AND user_version=2");
        require(check.next(),"wrong catalog type or schema");
        version=check.text(0);
        require(version.size()==64&&!check.next(),"invalid release");
        Query cases(raw,"SELECT count(*),sum(abs(observed-reference)>tolerance) FROM validation");
        require(cases.next()&&sqlite3_column_int(cases.stmt,0)>=14&&sqlite3_column_int(cases.stmt,1)==0,
                "incomplete reference checks");
        std::vector<uint8_t> reference;
        Query gas(raw,"SELECT band,start_cm,end_cm,coefficients,provenance FROM gas_grid ORDER BY band");
        while(gas.next()) {
            gas.appendRow(reference);
            Grid grid{sqlite3_column_int(gas.stmt,1),sqlite3_column_int(gas.stmt,2),{}};
            int n=sqlite3_column_bytes(gas.stmt,3);
            require(grid.start>=710&&grid.stop<=10000&&grid.start<grid.stop&&
                    n==(grid.stop-grid.start)/10*4*16*2*4,"invalid gas grid");
            grid.k.resize(n/sizeof(float));
            std::memcpy(grid.k.data(),sqlite3_column_blob(gas.stmt,3),n);
            grids.emplace(gas.text(0),std::move(grid));
        }
        Query c(raw,"SELECT id,unit,value FROM constants ORDER BY id");
        while(c.next()) {
            c.appendRow(reference);
            constants.emplace(c.text(0),std::make_pair(sqlite3_column_double(c.stmt,2),c.text(1)));
        }
        Query q(raw,"SELECT s.id,s.quantity,s.unit,s.description,d.source,d.edition,f.sha256,s.grade,"
                    "s.conditions,d.rights,s.uncertainty,s.wavelength_nm,s.thickness_mm,s.samples "
                    "FROM samples s JOIN sources f ON s.source=f.name JOIN datasets d ON d.id=f.dataset ORDER BY s.id");
        while(q.next()) {
            if(q.text(7)!="local")q.appendRow(reference);
            else require(q.text(0).rfind("jpl.",0)==0,"invalid local sample namespace");
            Curve v;
            auto& m=v.info;
            m.id=q.text(0);m.quantity=q.text(1);m.unit=q.text(2);m.description=q.text(3);
            m.source=q.text(4);m.edition=q.text(5);m.sha256=q.text(6);m.grade=q.text(7);
            m.conditions=q.text(8);m.rights=q.text(9);
            if(sqlite3_column_type(q.stmt,10)!=SQLITE_NULL)m.uncertainty=sqlite3_column_double(q.stmt,10);
            v.x=q.numbers(11);m.thicknessMm=q.numbers(12);v.y=q.numbers(13);
            require(v.x.size()>=2&&ordered(v.x)&&ordered(m.thicknessMm)&&
                    v.x.size()*std::max<size_t>(1,m.thicknessMm.size())==v.y.size(),"invalid axes");
            m.firstNm=v.x.front();m.lastNm=v.x.back();
            require(m.grade=="standard"||m.grade=="local"||m.grade=="reference"||m.grade=="nominal","unknown grade");
            for(double n:v.y)require(std::isfinite(n)&&(n==-1||(n>=0&&(n<=1||m.grade=="standard")))&&
                                    (m.thicknessMm.empty()||n>0),"unphysical spectrum");
            const auto id=m.id;
            require(curves.emplace(id,std::move(v)).second,"duplicate sample");
        }
        require(asset::sha256(reference)==SCIENCE_REFERENCE_SHA256,"reference release contents changed");
        for(auto id:{"cie.x","cie.y","cie.z","cie.d65"})require(curves.count(id),"missing CIE data");
    }
    const Curve& curve(const std::string& id,ScienceMode mode)const {
        auto it=curves.find(id);
        if(it==curves.end())throw std::out_of_range("unknown spectrum "+id);
        const auto& info=it->second.info;
        if(mode==ScienceMode::Strict)
            require(info.grade=="standard","not approved for strict use: "+id);
        else if(mode==ScienceMode::Engineering)
            require(info.grade!="local","unreviewed local import: "+id);
        else require(mode==ScienceMode::Preview,"invalid policy");
        return it->second;
    }
};
Science::Science(const fs::path& file):state_(std::make_shared<State>(file)){}
const Science& Science::shared(){static const Science db(defaultDatabase());return db;}
std::string Science::release()const{return state_->version;}
std::vector<SpectrumInfo> Science::catalog()const{
    std::vector<SpectrumInfo> out;
    for(const auto& entry:state_->curves)out.push_back(entry.second.info);
    return out;
}
SpectrumInfo Science::describe(const std::string& id)const{return state_->curve(id,ScienceMode::Preview).info;}
double Science::constant(const std::string& id,const std::string& unit)const{
    const auto& c=state_->constants.at(id);
    require(c.second==unit,"constant unit mismatch");
    return c.first;
}
double Science::sample(const std::string& id,double wavelength,WavelengthUnit unit,
                       ScienceMode mode,std::optional<double> mm)const{
    return state_->curve(id,mode).at(toNm(wavelength,unit),mm);
}
double Science::weightedMean(const std::string& id,const std::vector<SpectralWeight>& weights,ScienceMode mode)const{
    const Curve& c=state_->curve(id,mode);
    require(weights.size()>=2&&c.info.thicknessMm.empty()&&
            (c.info.quantity=="reflectance"||c.info.quantity=="emissivity"||c.info.quantity=="transmittance"),
            "expected a weighting curve and a one-dimensional material");
    double sum=0,norm=0,prev=0;
    for(auto w:weights){
        require(std::isfinite(w.wavelengthNm)&&w.wavelengthNm>prev&&w.weight>=0&&std::isfinite(w.weight),
                "invalid spectral weighting");
        prev=w.wavelengthNm;
    }
    // Integrate the product of two piecewise linear functions exactly on the union of knots.
    for(size_t i=1;i<weights.size();++i){
        const auto a=weights[i-1],b=weights[i];
        if(a.weight==0&&b.weight==0)continue;
        double x=a.wavelengthNm,u=c.at(x),p=a.weight;
        auto it=std::upper_bound(c.x.begin(),c.x.end(),x);
        while(x<b.wavelengthNm){
            const double end=it==c.x.end()?b.wavelengthNm:std::min(*it,b.wavelengthNm);
            const double v=c.at(end);
            const double q=a.weight+(b.weight-a.weight)*((end-a.wavelengthNm)/(b.wavelengthNm-a.wavelengthNm));
            sum+=(end-x)*(u*(2*p+q)+v*(p+2*q))/6;
            norm+=(end-x)*(p+q)/2;
            x=end;u=v;p=q;
            if(it!=c.x.end())++it;
        }
    }
    require(norm>0&&std::isfinite(norm)&&std::isfinite(sum),"invalid integrated response");
    return sum/norm;
}
double Science::visibleReflectance(const std::string& id,ScienceMode mode)const{
    require(state_->curve(id,mode).info.quantity=="reflectance","TV needs reflectance");
    std::lock_guard lock(state_->mutex);
    if(auto it=state_->visible.find(id);it!=state_->visible.end())return it->second;
    Computation task{"science.reflectance","flat-380-780nm",release()+"/"+id,1,
                     {{"science.reference",state_->path}},sizeof(double)};
    auto bytes=Resources::shared().reuse(task,[&]{
        double v=weightedMean(id,{{380,1},{780,1}},mode);
        Resources::Bytes data(sizeof v);
        std::memcpy(data.data(),&v,sizeof v);
        return data;
    });
    double v;
    std::memcpy(&v,bytes.data(),sizeof v);
    require(v>=0&&v<=1,"invalid cached TV reflectance");
    state_->visible.emplace(id,v);
    return v;
}
ReferenceColor Science::color(const std::string& id,ScienceMode mode)const{
    const auto& c=state_->curve(id,mode);
    require(c.info.quantity=="reflectance","color needs reflectance");
    Computation task{"science.color","CIE1931-D65-380-780nm-1nm",release()+"/"+id,1,
                     {{"science.reference",state_->path}},6*sizeof(double)};
    const auto bytes=Resources::shared().reuse(task,[&] {
        const auto& d=state_->curves.at("cie.d65");
        const Curve* cmf[]={&state_->curves.at("cie.x"),&state_->curves.at("cie.y"),&state_->curves.at("cie.z")};
        double norm=0,values[6]={};
        for(int nm=380;nm<=780;++nm){
            double light=d.at(nm),r=c.at(nm);
            for(int i=0;i<3;++i){
                double w=light*cmf[i]->at(nm);
                if(i==1)norm+=w;
                values[i]+=r*w;
            }
        }
        require(norm>0,"zero illuminant");
        for(int i=0;i<3;++i)values[i]/=norm;
        const auto x=values[0],y=values[1],z=values[2];
        values[3]=3.2404542*x-1.5371385*y-0.4985314*z;
        values[4]=-0.969266*x+1.8760108*y+0.041556*z;
        values[5]=0.0556434*x-0.2040259*y+1.0572252*z;
        Resources::Bytes out(sizeof values);
        std::memcpy(out.data(),values,sizeof values);
        return out;
    });
    ReferenceColor rgb;
    std::memcpy(rgb.xyz.data(),bytes.data(),3*sizeof(double));
    std::memcpy(rgb.linearSrgb.data(),bytes.data()+3*sizeof(double),3*sizeof(double));
    return rgb;
}
}

namespace vsgraysim::sdk {
std::vector<SpectralWeight> Science::response(const std::string& id,ScienceMode mode) const {
    const auto& c=state_->curve(id,mode);
    require(c.info.quantity=="response","expected instrument response");
    std::vector<SpectralWeight> out;
    for(size_t i=0;i<c.x.size();++i)out.push_back({c.x[i],c.y[i]});
    return out;
}

namespace {
struct AirLayer {
    int level;
    double fraction, km, temperature, dry, wet, haze, rain, snow, aerosol;
};
constexpr double levels[]={0,3000,8000,15000};
constexpr double pressures[]={1,.692,.351,.119};

AirLayer layer(const AirState& air,double height,double km){
    int i=height<3000?0:height<8000?1:2;
    double f=(height-levels[i])/(levels[i+1]-levels[i]);
    double p=pressures[i]*std::pow(pressures[i+1]/pressures[i],f);
    double T=std::max(193.,air.temperatureK-.0065*std::min(11000.,height));
    // Buck saturation vapour pressure over water, Pa. Water number density
    // decays separately from dry air, to avoid applying pressure twice.
    double c=air.temperatureK-273.15;
    double vapor=air.humidity*611.21*std::exp((18.678-c/234.5)*c/(257.14+c));
    double wet=vapor/101325.*288.15/air.temperatureK*std::exp(-height/2000.);
    double aerosol=optics::aerosol(air.aerosolTurbidity,air.humidity,air.windMps);
    double budget=optics::suspendedBudget(air.visibilityM,aerosol);
    // Measured visibility already includes hydrometeors. Assign its residual
    // to haze instead of adding a second visibility loss. Inconsistent clear
    // visibility cannot mask an explicit rain/snow rate.
    auto weather=optics::precipitation(1.f,air.rainMmHour,air.snowMmHour,air.cloudBaseM,air.cloudTopM);
    double precip=weather[0]+weather[1];
    double fall=precip>0?std::clamp((weather[3]-height)/(weather[3]-weather[2]),0.,1.):0.;
    return {i,std::min(f,1.),km,T,std::max(0.,p*288.15/T-wet)/.99,wet/.01,
            1000.*std::max(0.,budget-precip)*std::exp(-height/air.fogHeightM),
            1000.*weather[0]*fall,1000.*weather[1]*fall,.004444*aerosol*std::exp(-height/1200.)};
}
double planckNm(double nm,double temperature) {
    constexpr double k=1.380649e-23,h=6.62607015e-34,c=299792458.;
    const double lambda=nm*1.e-9;
    return 2.*h*c*c*1.e-9/(std::pow(lambda,5)*std::expm1(h*c/(k*lambda*temperature)));
}
}

double Science::opaqueEmissivity(const std::string& id,bool longwave,double temperatureK,ScienceMode mode) const {
    require(mode!=ScienceMode::Strict&&temperatureK>=100&&temperatureK<=5000,
            "opaque material estimate requires engineering temperature range");
    require(state_->curve(id,mode).info.quantity=="reflectance","expected reflectance");
    std::vector<SpectralWeight> weights;
    for(int nm=longwave?8000:3000;nm<=(longwave?14000:5000);nm+=5)
        weights.push_back({double(nm),optics::cameraResponse(longwave,nm*.001)*planckNm(nm,temperatureK)});
    return std::clamp(1.-weightedMean(id,weights,mode),0.,1.);
}

BandTransport Science::transport(const AirState& air,const InfraredPath& path,ScienceMode mode) const {
    require(mode==ScienceMode::Engineering||mode==ScienceMode::Preview,"gas closure is engineering grade");
    auto between=[](double v,double low,double high){return v>=low&&v<=high;};
    require(between(air.temperatureK,193,334)&&between(air.humidity,0,1)&&between(air.visibilityM,10,1.e7)&&
            between(air.windMps,0,200)&&between(air.rainMmHour,0,2000)&&between(air.snowMmHour,0,2000)&&
            between(air.cloudBaseM,0,30000)&&between(air.cloudTopM,air.cloudBaseM,40000)&&
            between(air.fogHeightM,1,30000)&&between(air.aerosolTurbidity,.01,100),"invalid meteorology");
    const double dh=path.endpointM-path.observerM;
    require(between(path.observerM,0,18000)&&between(path.endpointM,0,18000)&&
            between(path.distanceM,std::abs(dh),256000),"invalid air column");
    const auto lo=path.firstNm,hi=path.lastNm;
    const char* band=lo>=1000&&hi<=3000?"sw":lo>=3000&&hi<=5000?"mw":lo>=8000&&hi<=14000?"lw":nullptr;
    require(band&&hi>lo,"unsupported IR interval");
    const auto& grid=state_->grids.at(band);
    const bool camera=path.response=="camera";
    const Curve* rsr=(path.response.empty()||camera)?nullptr:&state_->curve(path.response,mode);
    if(rsr)require(rsr->info.quantity=="response"&&lo<=rsr->x.front()&&hi>=rsr->x.back(),
                   "response outside interval");
    const int count=std::max(1,int(std::ceil(std::abs(dh)/250.)));
    std::array<AirLayer,72> layers;
    BandTransport out;
    for(int i=0;i<count;++i){
        layers[i]=layer(air,path.observerM+dh*((i+.5)/count),.001*path.distanceM/count);
        out.weatherOpticalDepth+=(layers[i].rain+layers[i].snow)*layers[i].km;
    }
    const double observerT=layer(air,path.observerM,0).temperature;
    const int bins=(grid.stop-grid.start)/10;
    double norm=0,transmit=0;
    for(int b=0;b<bins;++b) {
        double nu=grid.start+b*10;
        double left=std::max(lo,1e7/(nu+10)),right=std::min(hi,1e7/nu);
        if(rsr){left=std::max(left,rsr->x.front());right=std::min(right,rsr->x.back());}
        if(left>=right)continue;
        double nm=(left+right)*.5;
        const double response=rsr?rsr->at(nm):camera&&lo>=3000?optics::cameraResponse(lo>=8000,nm*.001):1.;
        const double weight=(right-left)*response;
        norm+=weight;
        out.observerBlackbody+=planckNm(nm,observerT)*weight;
        std::array<double,16> t;
        t.fill(1.);
        const double scatter=std::pow(550./nm,1.3);
        for(int i=0;i<count;++i) {
            const auto& a=layers[i];
            const float* lower=&grid.k[(a.level*bins+b)*32];
            const float* upper=lower+bins*32;
            const double B=planckNm(nm,a.temperature);
            const double weather=a.haze+a.rain+a.snow+a.aerosol*scatter;
            // Large-particle approximation. Thermal emission comes only from
            // absorption, never the whole scattering optical depth. Effective
            // absorption fractions are engineering assumptions, not a Mie LUT.
            const double absorption=nm>=3000?.5*a.rain+.35*a.snow:0.;
            for(int j=0;j<16;++j) {
                double base=lower[2*j]*a.dry+lower[2*j+1]*a.wet;
                double above=upper[2*j]*a.dry+upper[2*j+1]*a.wet;
                double gas=base+(above-base)*a.fraction;
                double ext=gas+weather;
                if(ext<=0)continue;
                double next=t[j]*std::exp(-ext*a.km);
                out.pathRadiance+=(t[j]-next)*B*((gas+absorption)/ext)*weight/16.;
                t[j]=next;
            }
        }
        for(double v:t)transmit+=v*weight/16.;
    }
    require(norm>0,"no samples in response");
    out.transmittance=std::clamp(transmit/norm,0.,1.);
    if(camera) {
        out.pathRadiance*=(hi-lo)/norm;
        out.observerBlackbody*=(hi-lo)/norm;
    }
    return out;
}
}
