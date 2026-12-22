#pragma once
#include <vsgraysim/engine/Science.h>
#include <nlohmann/json.hpp>
#include <algorithm>

namespace vsgraysim::earth::detail {
// Bind only declared properties. Preserve authored density, temperatures,
// full-band SWIR, radar, surface textures and every collision parameter.
inline nlohmann::json bindReference(const nlohmann::json& binding,nlohmann::json& target,bool allowColor) {
    using namespace vsgraysim::sdk;
    if(!binding.is_object())throw std::invalid_argument("expected scientific material binding");
    for(const auto& field:binding.items())
        if(field.key()!="opaque_diffuse_ir"&&field.key()!="sample"&&field.key()!="release"&&field.key()!="mode"&&field.key()!="display_color")
            throw std::invalid_argument("unknown scientific field "+field.key());
    const auto& db=Science::shared();
    const auto mode=binding.value("mode","engineering");
    if(mode!="engineering"&&mode!="strict"&&mode!="preview")throw std::invalid_argument("unknown scientific mode");
    const auto policy=mode=="preview"?ScienceMode::Preview:mode=="strict"?ScienceMode::Strict:ScienceMode::Engineering;
    if(binding.value("release",db.release())!=db.release())throw std::invalid_argument("scientific release mismatch");
    auto record=binding;
    record["release"]=db.release();
    if(binding.contains("opaque_diffuse_ir")) {
        const auto id=binding.at("opaque_diffuse_ir").get<std::string>();
        const double kelvin=target.at("temperature_k").get<double>();
        target["eps_mwir"]=db.opaqueEmissivity(id,false,kelvin,policy);
        target["eps_lwir"]=db.opaqueEmissivity(id,true,kelvin,policy);
        record["ir_projection"]={{"grade","inferred"},{"source_sha256",db.describe(id).sha256},
            {"assumption","opaque diffuse equilibrium"},{"temperature_k",kelvin},
            {"eps_mwir",target["eps_mwir"]},{"eps_lwir",target["eps_lwir"]}};
    }
    if(!binding.contains("sample")) {
        if(!binding.contains("opaque_diffuse_ir")||binding.value("display_color",false))
            throw std::invalid_argument("missing scientific material sample");
        return record;
    }
    const auto id=binding.at("sample").get<std::string>();
    const auto info=db.describe(id);
    if(info.quantity!="reflectance")throw std::invalid_argument("TV requires reflectance");
    const double tv=db.visibleReflectance(id,policy);
    target["rho_tv"]=tv;
    record["source"]=info.source;
    record["source_sha256"]=info.sha256;
    record["grade"]=info.grade;
    record["response"]="flat-380-780nm";
    record["rho_tv"]=tv;
    if(binding.value("display_color",false)) {
        if(!allowColor)throw std::invalid_argument("display_color requires a uniform untextured surface");
        auto rgb=db.color(id,policy).linearSrgb;
        for(int i=0;i<3;++i)target["color_rgba"][i]=std::clamp(rgb[i],0.,1.);
        record["illuminant"]="CIE D65 2deg";
    }
    return record;
}
}
