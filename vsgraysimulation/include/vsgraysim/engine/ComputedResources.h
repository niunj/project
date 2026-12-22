#pragma once
#include <vsgraysim/engine/Resources.h>
#include <vsgraysim/compute/Recipe.h>

namespace vsgraysim::sdk {
// Explicit bridge to the process-independent byte cache. The caller supplies
// every source file used by the job, including transitive external inputs.
inline Computation persistentComputation(const compute::Job& job,std::string category,
        std::vector<ResourceSource> inputs,uint64_t expectedBytes=0) {
    if(job.scope!=compute::Scope::Persistent||job.key.value.empty())
        throw std::invalid_argument("live computation cannot be persisted");
    // SQLite metadata is text. Do not embed binary keys or native handles.
    constexpr char hex[]="0123456789abcdef";
    std::string parameters="recipe-v1/";
    parameters.reserve(parameters.size()+job.key.value.size()*2);
    for(unsigned char byte:job.key.value){
        parameters.push_back(hex[byte>>4]);
        parameters.push_back(hex[byte&15]);
    }
    return {std::move(category),job.recipe,std::move(parameters),job.version,std::move(inputs),expectedBytes};
}
}
