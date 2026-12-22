#pragma once
#include <nlohmann/json.hpp>
#include <cmath>
#include <stdexcept>

namespace vsgraysim::stations {
using Json=nlohmann::json;
inline Json field(const char* key,const char* label,double value,double lo,double hi,double step=.1) {
    return {{"key",key},{"label",label},{"value",value},{"min",lo},{"max",hi},{"step",step}};
}
inline Json choices(const char* key,const char* label,std::string value,Json options) {
    return {{"key",key},{"label",label},{"value",value},{"options",std::move(options)}};
}
// Both clients consume this same schema. The owner validates again before committing.
inline Json settings(const Json& schema,const Json& input) {
    if(!input.is_object()||input.empty())throw std::invalid_argument("缺少操作参数");
    Json out=Json::object();
    for(const auto& item:schema) {
        const auto key=item.at("key").get<std::string>();
        const auto& value=input.contains(key)?input.at(key):item.at("value");
        if(item.contains("options")){
            if(!value.is_string()||!item.at("options").contains(value.get<std::string>()))
                throw std::invalid_argument("不支持的选项 "+key);
        }else if(!value.is_number()||!std::isfinite(value.get<double>())||
                 value<item.at("min")||value>item.at("max"))
            throw std::invalid_argument("参数超出范围 "+key);
        out[key]=value;
    }
    for(const auto& [key,_]:input.items())if(!out.contains(key))throw std::invalid_argument("不支持的参数 "+key);
    return out;
}
inline Json withValues(Json schema,const Json& values) {
    for(auto& item:schema){
        const auto key=item.at("key").get<std::string>();
        if(values.contains(key))item["value"]=values.at(key);
    }
    return schema;
}
}
