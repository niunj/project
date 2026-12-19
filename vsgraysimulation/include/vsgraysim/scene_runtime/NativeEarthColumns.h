#pragma once

#include <vsgraysim/render/NativeEarth.h>
#include "NativeEarthDemand.h"
#include <vsgraysim/render/NativeEarthCharts.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace vsgraysim::render::detail {

// A grid cell is one occupied column with a continuous bilinear top.
// Columns share the ordinary immutable 8^3 brick pool, texture budget,
// instance hierarchy and object ID. No changes to the simulation grid.
inline std::shared_ptr<const NativeSolidInstance> earthColumns(
        const NativeEarthTile& tile,std::span<const NativeVec3> samples,
        std::shared_ptr<const NativeEarthDemand::Grid>* raster=nullptr) {
    const uint32_t nx=tile.width-1,nz=tile.height-1;
    if(!nx||!nz||nx>64||nz>64||samples.size()!=size_t(tile.width)*tile.height)return {};
    NativeVec3 low=samples.front(),high=low;
    for(auto p:samples)for(int i=0;i<3;++i) {
        if(!std::isfinite(p[i]))return {};
        low[i]=std::min(low[i],p[i]);
        high[i]=std::max(high[i],p[i]);
    }
    // Grid axes are local east and south. Only use an affine column chart
    // if the horizontal approximation stays below 1/32 of the source cell.
    const float dx=(high[0]-low[0])/nx,dz=(high[2]-low[2])/nz;
    if(std::min(dx,dz)<.01f)return {};
    for(uint32_t z=0;z<=nz;++z)for(uint32_t x=0;x<=nx;++x) {
        auto p=samples[z*tile.width+x];
        if(std::abs(p[0]-low[0]-dx*x)>dx/32||std::abs(p[2]-low[2]-dz*z)>dz/32)return {};
    }
    // Extend under the lowest sample to close the base at a grazing angle.
    // These are visual bounds, not surveyed bedrock.
    low[1]-=std::max(1.f,.1f*std::min(dx,dz));
    high[1]+=1.f;
    const float dy=high[1]-low[1];
    auto solid=std::make_shared<NativeSolidInstance>();
    solid->terrain=true;
    solid->dimensions={nx,1,nz};
    solid->cellSize=std::min(dx,dz);
    solid->pose[0]=dx/solid->cellSize;
    solid->pose[5]=dy/solid->cellSize;
    solid->pose[10]=dz/solid->cellSize;
    std::copy(low.begin(),low.end(),solid->pose.begin()+12);
    const auto& image=tile.imagery;
    const bool textured=!image.rgba.empty();
    const auto* charts=tile.preparedCharts.get();
    if(charts&&(charts->owner.lock().get()!=&tile||charts->revision!=tile.revision))charts=nullptr;
    auto texels=charts?nullptr:std::make_shared<std::vector<uint32_t>>();
    // Reuse the exact nearest-neighbour coordinates and shared corner
    // heights across adjacent charts. The validated grid is at most 64x64.
    std::array<uint32_t,64*8> columns,rows;
    if(textured&&!charts) {
        texels->reserve(size_t(nx)*nz*64);
        for(uint32_t i=0;i<8*nx;++i)columns[i]=(2*i+1)*image.width/(16*nx);
        for(uint32_t i=0;i<8*nz;++i)rows[i]=(2*i+1)*image.height/(16*nz);
    }
    std::array<uint16_t,65*65> corners;
    for(size_t i=0;i<samples.size();++i)
        corners[i]=uint16_t(std::lround(std::clamp((samples[i][1]-low[1])/dy,0.f,1.f)*65535.f));
    const auto height=[&](size_t index){return uint32_t(corners[index]);};
    for(uint32_t bz=0;bz<nz;bz+=8)for(uint32_t bx=0;bx<nx;bx+=8) {
        auto page=std::make_shared<NativeSolidPage>();
        for(uint32_t iz=0;iz<8&&bz+iz<nz;++iz)for(uint32_t ix=0;ix<8&&bx+ix<nx;++ix) {
            auto& c=page->cells[64*iz+ix];
            const auto x=bx+ix,z=bz+iz,k=z*tile.width+x;
            const uint32_t h11=height(k+tile.width+1);
            c.plane=float(height(k))/65535.f;
            c.normal=height(k+1)|((h11&255u)<<16);
            c.shadingNormal=height(k+tile.width)|((h11>>8)<<16);
            c.surface=0x00ff00dbu|((NativeSolidCell::Occupied|NativeSolidCell::Contour|
                NativeSolidCell::HeightPatch)<<24);
            if(charts) {
                const auto ordinal=uint32_t(solid->pages.size())*64+8*iz+ix;
                c.normal|=(1u|NativeSolidCell::colorPatchFine)<<24;
                c.surface|=NativeSolidCell::ColorPatch<<24;
                c.emission=ordinal*4+1;
                c.rgba=charts->average[ordinal];
            } else earthChartColor(c,*texels,image,x,z,nx,nz,columns.data(),rows.data());
        }
        solid->pages.push_back(std::move(page));
    }
    if(textured)solid->surfaceTexels=charts?charts->texels:std::move(texels);
    if(raster&&textured&&nx%8==0&&nz%8==0) {
        auto grid=std::make_shared<NativeEarthDemand::Grid>();
        grid->bottom=low[1];
        grid->range=dy;
        grid->source=solid;
        grid->elevations.reserve(samples.size());
        for(const auto& p:samples)grid->elevations.push_back(p[1]);
        *raster=std::move(grid);
    }
    return solid;
}

// Canonical volume catalogs already encode exact [bottom,top) intervals.
// Never infer a vertical step from imagery or bridge an empty stratum.
struct EarthVolumeLayout {
    double bottom=0.;
    uint32_t levels=0;
};
inline EarthVolumeLayout earthVolumeLayout(const NativeEarthTile& tile) {
    const double step=tile.occupiedStepM;
    if(!std::isfinite(step)||step<.001||step>10000.||tile.occupiedRuns.empty())return {};
    double lo=1.e6,hi=-1.e6;
    for(auto [bottom,top]:tile.occupiedRuns) {
        if(!(top>bottom&&bottom>=-100000.&&top<=100000.))return {};
        lo=std::min(lo,double(bottom));
        hi=std::max(hi,double(top));
    }
    const double units=std::round(hi/step)-std::round(lo/step);
    if(!(units>=1.&&units<=16384.))return {};
    return {std::round(lo/step)*step,uint32_t(units)};
}

inline std::shared_ptr<const NativeSolidInstance> earthVolume(
        const NativeEarthTile& tile,NativeVec3 origin,float dx,float dz) {
    const auto layout=earthVolumeLayout(tile);
    const auto nx=tile.width,nz=tile.height,ny=layout.levels;
    if(!ny||!nx||!nz||nx>64||nz>64||std::min(dx,dz)<.01f||
       tile.columnOffsets.size()!=size_t(nx)*nz+1)return {};
    const auto step=tile.occupiedStepM;
    auto solid=std::make_shared<NativeSolidInstance>();
    solid->terrain=true;
    solid->dimensions={nx,ny,nz};
    solid->cellSize=std::min({dx,dz,float(step)});
    solid->pose[0]=dx/solid->cellSize;
    solid->pose[5]=float(step)/solid->cellSize;
    solid->pose[10]=dz/solid->cellSize;
    std::copy(origin.begin(),origin.end(),solid->pose.begin()+12);
    const uint32_t bx=(nx+7)/8,by=(ny+7)/8,bz=(nz+7)/8;
    std::vector<std::shared_ptr<NativeSolidPage>> pages(size_t(bx)*by*bz);
    auto texels=std::make_shared<std::vector<uint32_t>>();
    const auto index=[&](float h) {
        const auto n=std::round((h-layout.bottom)/step);
        return n>=0.&&n<=ny&&float(layout.bottom+n*step)==h?uint32_t(n):UINT32_MAX;
    };
    for(uint32_t z=0;z<nz;++z)for(uint32_t x=0;x<nx;++x) {
        const uint32_t c=z*nx+x,first=tile.columnOffsets[c],end=tile.columnOffsets[c+1];
        if(end>tile.occupiedRuns.size()||first>end)return {};
        if(first==end)continue;
        NativeSolidCell top;
        top.surface=0x00ff00dbu|((NativeSolidCell::Occupied|NativeSolidCell::Contour)<<24);
        top.plane=solid->cellSize*.5f;
        top.normal=0x7f00u;
        earthChartColor(top,*texels,tile.imagery,x,z,nx,nz);
        NativeSolidCell interior;
        interior.surface=0x00ff00dbu|(NativeSolidCell::Occupied<<24);
        interior.rgba=top.rgba;
        for(uint32_t r=first;r<end;++r) {
            const auto low=index(tile.occupiedRuns[r][0]),high=index(tile.occupiedRuns[r][1]);
            if(low>=high||high>ny)return {};
            for(uint32_t y=low;y<high;++y) {
                auto& page=pages[((z/8)*by+y/8)*bx+x/8];
                if(!page)page=std::make_shared<NativeSolidPage>();
                page->cells[(z%8)*64+(y%8)*8+x%8]=(y+1==high&&r+1==end)?top:interior;
            }
        }
    }
    solid->pages.assign(pages.begin(),pages.end());
    if(!texels->empty())solid->surfaceTexels=std::move(texels);
    return solid;
}

inline NativeMatrix placeColumns(const NativeMatrix& chart,const NativeMatrix& tile) {
    auto result=chart;
    for(int row=0;row<3;++row)for(int i=0;i<3;++i) {
        result[row+12]+=chart[4*i+row]*tile[i+12];
        result[row+4*i]*=tile[5*i];
    }
    return result;
}

}
