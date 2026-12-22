#include <vsgraysim/vegetation_runtime/WoodyPlant.h>
#include <cmath>
#include <vsgraysim/vegetation_runtime/TreePart.h>
#include <sstream>
#include <vsgraysim/vegetation_runtime/Understory.h>
#include <vsgraysim/vegetation_runtime/VegetationRuntime.h>
#include <vsgraysim/vegetation_runtime/GrassBlade.h>
#include <algorithm>
#include <stdexcept>
using namespace vsgraysim::vegetation;
int main(){
    {
        bool hay=false,green=false,bent=false;
        for(unsigned i=1;i<512;i++) {
            auto patch=grassPatch(i*.84f,-.34f*i,.14f,1.f,.22f,-.08f);
            auto stem=grassBlade(patch,3.9f,i*746483u);
            auto again=grassBlade(patch,3.9f,i*746483u);
            hay|=stem.dryness>.72f;
            green|=stem.dryness<.2f;
            bent|=patch.lodging>.8f&&stem.sections.back().center[1]<.08f;
            if(stem.sections.front().center!=std::array<float,3>{}||
               stem.sections.back().edge!=std::array<float,3>{})
                throw std::runtime_error("unanchored stem or blunt tip");
            float previous=0;
            for(unsigned j=1;j<=stem.segments;j++) {
                const auto& a=stem.sections[j-1].center;
                const auto& b=stem.sections[j].center;
                float step=std::hypot(b[0]-a[0],b[1]-a[1],b[2]-a[2]);
                auto edge=stem.sections[j].edge;
                if(!(step>0&&step<.024f)||b!=again.sections[j].center||
                   std::hypot(edge[0],edge[2])>.0025f||(j>1&&std::abs(step-previous)>1e-6f))
                    throw std::runtime_error("blade length, width or deterministic rest shape");
                previous=step;
            }
        }
        if(!hay||!green||!bent)throw std::runtime_error("missing dry, live or lodged shoots");
    }
    std::string encoded="TR01";
    auto append=[&](uint32_t value,unsigned bytes=4) {
        for(unsigned i=0;i<bytes;++i)encoded.push_back(char(value>>(8*i)));
    };
    append(3);append(3);
    for(int i=0;i<3;++i)
        for(int v:{i==1?150:0, i==2?350:0, 0, 0, 15000+i*7500, 0, 4096, 0})append(v,2);
    append(0);append(1);append(2);
    std::istringstream valid(encoded);
    const auto part=readTreePart(valid);
    if(part.indices.back()!=2||part.vertices.at(2)[4]!=30000)
        throw std::runtime_error("tree page decoding");
    auto corrupt=[](std::string input) {
        std::istringstream stream(input);
        try{readTreePart(stream);}catch(const std::invalid_argument&){return;}
        throw std::runtime_error("accepted invalid tree");
    };
    corrupt(encoded.substr(0,17));
    corrupt(encoded+"x");
    corrupt(std::string(encoded).replace(4,4,4,char(255)));
    corrupt(std::string(encoded).replace(20,2,2,char(0)));
    corrupt(std::string(encoded).replace(encoded.size()-4,1,1,char(3)));
    auto page=meadow(0);
    if(page!=meadow(0))throw std::runtime_error("unstable page");
    for(unsigned level=1;level<=3;++level) {
        auto next=meadow(level);
        auto first=page.begin();
        for(auto leaf:next) {
            first=std::find(first,page.end(),leaf);
            if(first==page.end())throw std::runtime_error("root changed on transition");
            ++first;
        }
        page=std::move(next);
    }
    if(shrubSprays().size()!=48*48*3 || select(0,true,false).sprays ||
       select(48*48,false,true).sprays || !select(25*25,false,true).sprays)
        throw std::runtime_error("invalid shrub spray range");
    for(size_t i=0;i+2<page.size();i+=3) {
        if(page[i].member!=0||page[i+1].member!=1||page[i+2].member!=4||
           page[i].u!=page[i+2].u||page[i].v!=page[i+2].v)
            throw std::runtime_error("far grass fan lost its root");
    }
    if(page.size()!=256*3||select(49,true,false).level!=1||select(0,false,false).turf||
        !select(46*46,true,true).turf||!select(46*46,true,true).blades||
        select(80*80,true,true).turf||select(57*57,true,true).blades||!select(43*43,true,true).shrub)
        throw std::runtime_error("invalid vegetation selection");

    if(selectSpecies(22,8,8,7,42)!=Species::Pine||
       selectSpecies(18,10,10,6,42)!=Species::Gum||
       selectSpecies(7,7,7,2,42)!=Species::Willow||
       selectSpecies(7,5,5,3,42)!=Species::Broadleaf)
        throw std::runtime_error("invalid tree classification");
    for(float height:{2.f,9.f,35.f}) {
        float previous=0;
        for(int step=0;step<=5000;++step) {
            float f=crownBlend(step*.01f,height);
            if(!std::isfinite(f)||f<previous||f>1||f-previous>.003f)
                throw std::runtime_error("crown transition discontinuity");
            previous=f;
        }
        if(previous!=1.f)throw std::runtime_error("crown never reaches distant layer");
    }
    bool unknown=false;
    try{speciesByName("unknown");}catch(const std::invalid_argument&){unknown=true;}
    if(!unknown)throw std::runtime_error("unsafe species fallback");
    for(auto& preset:speciesLibrary) {
        const auto id=speciesByName(preset.name);
        const bool shrub=id==Species::Scrub;
        const auto sample=forestSamples(45,id,4,5),again=forestSamples(45,id,4,5);
        if(sample.empty()||sample.size()!=again.size())throw std::runtime_error("forest samples missing");
        size_t herbs=0;
        for(const auto& item:sample)herbs+=item.kind==DebrisKind::Rosette;
        if(!shrub&&herbs<26)throw std::runtime_error("missing understory cohorts");
        for(size_t i=0;i<sample.size();++i) {
            auto& a=sample[i];
            if(a.x!=again[i].x||a.z!=again[i].z||a.kind!=again[i].kind||
                std::hypot(a.x/4,a.z/5)>.566f||a.radius<=0)
                throw std::runtime_error("unstable forest footprint");
        }
        const auto near=growPlant(17,.39f,shrub,false,id),far=growPlant(17,.39f,shrub,true,id);
        if(near.indices.size()<=far.indices.size()||near.indices.size()%3)
            throw std::runtime_error("invalid woody LOD");
        for(const auto* mesh:{&near,&far}) {
            bool bark=false,tip=false;
            float top=0;
            for(auto index:mesh->indices) {
                const auto& v=mesh->vertices.at(index);
                if(!(v.across>=0&&v.across<=1)||!std::isfinite(v.position[1])||std::abs(v.position[0])>.50001f||
                   std::abs(v.position[2])>.50001f||
                   std::abs(std::hypot(v.normal[0],v.normal[1],v.normal[2])-1.f)>.001f)
                    throw std::runtime_error("woody envelope or normal");
                if(v.pigment<0&&v.flexibility!=0)throw std::runtime_error("wood has leaf flutter");
                top=std::max(top,v.position[1]);
                bark|=v.pigment<0&&v.position[1]<0;
                tip|=v.pigment>0&&v.flexibility==1;
            }
            if(!bark||!tip||std::abs(top-1)>.00001f)throw std::runtime_error("missing tree structure");
        }
    }
}
