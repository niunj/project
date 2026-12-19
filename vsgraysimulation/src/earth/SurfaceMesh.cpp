#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <vsgraysim/earth/LocalLightingSurfaceBinding.h>
#include <vsgraysim/earth/SurfaceMesh.h>
#include <vsgraysim/earth/TerrainDisplay.h>
#include <vsgraysim/earth/TransparentSurfaceBinding.h>
#include <vsgraysim/earth/EmissionEncoding.h>
#include <rocky_env/VoxelWeather.h>
#include "EarthShader.h"
#include "VoxelTerrain.h"
#include "VsgGraphicsPipelineBinding.h"
#include <vsg/utils/Builder.h>
#include <vsg/utils/GraphicsPipelineConfigurator.h>
#include <vsg/utils/ShaderSet.h>
#include <vsg/state/material.h>
#include <vsg/state/ColorBlendState.h>
#include <vsg/state/DepthStencilState.h>
#include <vsg/state/ImageInfo.h>
#include <vsg/nodes/DepthSorted.h>
#include <vsg/utils/ComputeBounds.h>
#include <vsg/core/Array2D.h>
#include <vsg/core/Version.h>
#include <cstring>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <vsg/core/Array.h>
#include <vsg/maths/transform.h>
#include <limits>

namespace vsgraysim::earth {
namespace {
struct DisplayAtlas : vsg::Inherit<vsg::Object,DisplayAtlas> {
    vsg::ref_ptr<vsg::ImageInfo> color, normal, material, emission;
    bool packedMaterial=false;
};

vsg::ref_ptr<vsg::ImageInfo> displayTexture(const EarthSurfaceSnapshot& surface,
    const std::vector<uint8_t>& bytes,VkFormat format,vsg::ref_ptr<vsg::Sampler> sampler,
    vsg::ref_ptr<vsg::ImageInfo> previous,SurfaceTextureUpdates* updates) {
    if (bytes.empty()) return {};
    if (!surface.imagery_width || !surface.imagery_height ||
        bytes.size()!=4ULL*surface.imagery_width*surface.imagery_height)
        throw std::invalid_argument("invalid display atlas dimensions");
    if (previous && previous->sampler->maxLod==sampler->maxLod) {
        const auto& data=previous->imageView->image->data;
        if (data && data->properties.format==format && data->width()==surface.imagery_width && data->height()==surface.imagery_height &&
            data->dataSize()==bytes.size() && !std::memcmp(data->dataPointer(),bytes.data(),bytes.size())) {
            if (updates) updates->reusedBytes+=bytes.size();
            return previous;
        }
    }
    vsg::ref_ptr<vsg::Data> data;
    if(format==VK_FORMAT_E5B9G9R9_UFLOAT_PACK32){
        auto words=vsg::uintArray2D::create(surface.imagery_width,surface.imagery_height);
        for(size_t i=0;i<words->size();++i)(*words)[i]=emissionWord(bytes.data()+4*i);
        data=words;
    }else{
        data=vsg::ubvec4Array2D::create(surface.imagery_width,surface.imagery_height);
        std::memcpy(data->dataPointer(),bytes.data(),bytes.size());
    }
    data->properties.format=format;
    if (updates) updates->stagedBytes+=bytes.size();
    return vsg::ImageInfo::create(sampler,data);
}

vsg::ref_ptr<vsg::ShaderSet> atlasPbrShaderSet(bool sharedSky) {
#ifdef VSG_SUPPORTS_ShaderCompiler
    const auto make=[](bool sharedSky) {
        auto shaderSet=vsg::createPhysicsBasedRenderingShaderSet();
        for(auto& stage:shaderSet->stages){
            auto& module=*stage->module;
            if(stage->stage==VK_SHADER_STAGE_VERTEX_BIT) {
                constexpr std::string_view output="layout(location = 4) out vec2 texCoord[VSG_TEXCOORD_COUNT];";
                constexpr std::string_view assignment="    texCoord[0] = vsg_TexCoord0;";
                const auto declaration=module.source.find(output);
                const auto value=module.source.find(assignment,declaration);
                if(declaration==std::string::npos||value==std::string::npos)
                    throw std::runtime_error("unexpected VSG atlas vertex shader source");
                module.source.insert(value,"    atlasCenterUv = vsg_TexCoord0;\n");
                const auto nextLine=module.source.find("#endif",value);
                module.source.insert(nextLine,"#else\n    atlasCenterUv = vec2(0.);\n");
                module.source.insert(declaration+output.size(),"\nlayout(location = 8) out vec2 atlasCenterUv;");
                module.code.clear();
                continue;
            }
            if(stage->stage!=VK_SHADER_STAGE_FRAGMENT_BIT)continue;
            constexpr std::string_view declaration="layout(location = 4) in vec2 texCoord[";
            const auto input=module.source.find(declaration);
            // With MSAA a tiny clipped triangle can cover samples without
            // covering the pixel centre. Do not extrapolate UVs into other tiles.
            if(input==std::string::npos)throw std::runtime_error("unexpected VSG atlas fragment input");
            module.source.insert(input,"layout(location = 8) in vec2 atlasCenterUv;\n");
            const auto sampleUV=module.source.find(declaration,input);
            module.source.insert(sampleUV+declaration.find("in vec2"),"centroid ");
            const auto normal=module.source.find("vec3 getNormal()");
            const auto endNormal=module.source.find("// Basic Lambertian diffuse",normal);
            if(normal==std::string::npos||endNormal==std::string::npos)
                throw std::runtime_error("unexpected VSG normal mapping shader source");
            module.source.replace(normal,endNormal-normal,R"(
layout(set=MATERIAL_DESCRIPTOR_SET,binding=25) uniform AtlasFrame { vec4 encoding, glass; } atlas;

// Use the pixel-centre UV derivatives for the basis, and centroid UVs for the
// texture sample. The Jacobian sign is independent of raster winding.
vec3 surfaceTangent(vec3 n, vec2 uvDx, vec2 uvDy) {
    float determinant = uvDx.x * uvDy.y - uvDx.y * uvDy.x;
    float scale = max(dot(uvDx, uvDx), dot(uvDy, uvDy));
    vec3 t = (dFdx(eyePos) * uvDy.y - dFdy(eyePos) * uvDx.y) * sign(determinant);
    t -= n * dot(n, t);
    float magnitude = dot(t,t);
    if (abs(determinant) <= scale * 1.e-5 || magnitude < 1.e-26) return vec3(0.);
    return t * inversesqrt(magnitude);
}
vec3 getNormal() {
    vec3 n = normalize(normalDir);
#ifdef VSG_NORMAL_MAP
    vec3 t = surfaceTangent(n, dFdx(atlasCenterUv), dFdy(atlasCenterUv));
    vec3 detail = texture(normalMap, texCoord[texCoordIndices.normalMap]).xyz * 2. - 1.;
    bool neutral = all(lessThanEqual(abs(detail.xy), vec2(.004))) && detail.z >= .999;
    if (!neutral && dot(t,t) > .5) {
        // Clipped source charts bake +cross(N,T), legacy cell charts bake -cross.
        vec3 b = atlas.encoding.x * cross(n,t);
        vec3 mapped = mat3(t,b,n) * detail;
        if (dot(mapped,mapped) > 1.e-8) n = normalize(mapped);
    }
#endif
#ifdef VSG_TWO_SIDED_LIGHTING
    if (!gl_FrontFacing) n = -n;
#endif
    return n;
}

vec3 surfaceEmission() {
    vec3 factor = pbr.emissiveFactor.rgb * pbr.emissiveFactor.a;
#ifdef VSG_EMISSIVE_MAP
    return texture(emissiveMap, texCoord[texCoordIndices.emissiveMap]).rgb * factor;
#else
    return factor;
#endif
}

)");
            constexpr std::string_view startEmission="#ifdef VSG_EMISSIVE_MAP\n    vec3 emissive";
            const auto emissionStart=module.source.find(startEmission);
            const auto emissionEnd=module.source.find("    color += emissive;",emissionStart);
            if(emissionStart==std::string::npos||emissionEnd==std::string::npos)
                throw std::runtime_error("unexpected VSG emissive shader source");
            module.source.replace(emissionStart,emissionEnd-emissionStart,
                "    vec3 emissive = surfaceEmission();\n");
            constexpr std::string_view packedMetal="metallic = mrSample.b * metallic;";
            constexpr std::string_view directOcclusion="    color *= ao;\n";
            const auto direct=module.source.find(directOcclusion);
            if(direct!=std::string::npos&&module.source.find(packedMetal)!=std::string::npos) {
                // The voxel atlas stores glTF occlusion in the same sample.
                // It only attenuates indirect illumination.
                module.source.erase(direct,directOcclusion.size());
                module.source.insert(module.source.find(packedMetal)+packedMetal.size(),
                    "\n        ambientOcclusion = mrSample.r;\n"
                    "        float tag = round(mrSample.a * 255.);\n"
                    "        if (tag >= 1. && tag < 255.) thinTransmission = (tag - 1.) / 253.;");
            }
            if(sharedSky) {
                constexpr std::string_view lastDefine="VSG_ALPHA_TEST)";
                const auto defines=module.source.find(lastDefine);
                if(defines==std::string::npos)
                    throw std::runtime_error("unexpected VSG fragment shader defines");
                module.source.insert(defines+lastDefine.size()-1,", VSG_VOXEL_BLEND");
                stage->specializationConstants[31]=vsg::uintValue::create(0u);
                if(!std::getenv("VSGRAYSIM_REFERENCE_DIRECT_ENERGY")) {
                    constexpr std::string_view legacyDiffuse="BRDF_Diffuse_Disney(pbrInputs);";
                    constexpr std::string_view legacyCosine="vec3 color = NdotL * u_LightColor";
                    const auto diffuse=module.source.find(legacyDiffuse);
                    if(diffuse==std::string::npos||module.source.find(legacyCosine)==std::string::npos)
                        throw std::runtime_error("unexpected VSG direct BRDF shader source");
                    // The shared sky and transport probes use normalized diffuse
                    // reflectance. glTF roughness still controls the GGX lobe.
                    module.source.replace(diffuse,legacyDiffuse.size(),"BRDF_Diffuse_Lambert(pbrInputs);");
                    module.source.replace(module.source.find(legacyCosine),legacyCosine.size(),
                        "vec3 color = max(unclmapped_NdotL, 0.) * u_LightColor");
                }
                const auto main=module.source.find("void main()");
                constexpr std::string_view legacyAmbient=
                    "color += (baseColor.rgb * ambient_color.rgb)";
                const auto ambient=module.source.find(legacyAmbient);
                constexpr std::string_view emission="    vec3 emissive = surfaceEmission();";
                const auto lighting=module.source.find(emission);
                constexpr std::string_view directIntensity="float intensity = lightColor.a;";
                const auto directional=module.source.find(directIntensity,
                    module.source.find("// directional lights",main));
                constexpr std::string_view shadowLine=
                    "intensity *= (1.0-calculateShadowCoverageForDirectionalLight(lightDataIndex, shadowMapIndex, T, B, color));";
                constexpr std::string_view directionalTerm="color.rgb += BRDF(lightColor.rgb * scale,";
                constexpr std::string_view lightAdvance="// if light is too shadowed";
                if(main==std::string::npos||ambient==std::string::npos||lighting==std::string::npos||
                   directional==std::string::npos||module.source.find(shadowLine,directional)==std::string::npos||
                   module.source.find(directionalTerm,directional)==std::string::npos||
                   module.source.find(lightAdvance,directional)==std::string::npos)
                    throw std::runtime_error("unexpected VSG PBR shader source for sky lighting");
                const auto directionalStart=module.source.find(directionalTerm,directional);
                const auto directionalEnd=module.source.find(';',directionalStart)+1;
                module.source.replace(directionalStart,directionalTerm.size(),"vec3 contribution = BRDF(lightColor.rgb * scale,");
                module.source.insert(directionalEnd+std::string_view("vec3 contribution = BRDF(lightColor.rgb * scale,").size()-
                    directionalTerm.size(),R"(
            color.rgb += contribution;
            if (channel >= 10 && isSun) sunDirect = contribution;
)");
                module.source.insert(module.source.find(lightAdvance,directional),R"(
            if (channel >= 10 && isSun) sunVisibility = visibility;

            )");
                module.source.replace(module.source.find(shadowLine,directional),shadowLine.size(),R"({
                    visibility = 1.0-calculateShadowCoverageForDirectionalLight(lightDataIndex, shadowMapIndex, T, B, color);
                    intensity *= visibility;
                })");
                const auto environment=module.source.find(emission,lighting);
                module.source.insert(environment,R"(
    vec3 otherLights = color - sunDirect;
    vec3 skyDiffuseLight = vec3(0.);
    vec3 openSkyDiffuseLight = vec3(0.);
    vec3 localDiffuseLight = vec3(0.);
    vec3 environmentSpecular = vec3(0.);
    if (skyProbe.state.y > .5) {
        mat3 viewToSky = transpose(skyProbeBasis(skyProbe.eye.xyz)) * mat3(skyView.toWorld);
        vec3 N = normalize(viewToSky * n);
        vec3 V = normalize(viewToSky * v);
        float roughness = clamp(perceptualRoughness, 0., 1.);
        vec3 geometricNormal = gl_FrontFacing ? normalize(normalDir) : -normalize(normalDir);
        LocalIrradiance indirect = localIrradianceSample(localIrradiance, localLight.value, eyePos, n, geometricNormal);
        vec3 incomingSky = skyDiffuse(skyLighting, N);
        vec3 diffuse = diffuseColor * (incomingSky * indirect.skyTransmission + indirect.bounce);
        vec3 reflectionDirection = reflect(-v, n);
        vec3 skyDirection = reflect(-V, N);
        float incidence = max(dot(N,V), 0.);
        float visibleReflection = 1.;
#ifdef VSG_VOXEL_BLEND
        vec3 glassFace = glassFaceNormal(dFdx(eyePos), dFdy(eyePos), v, geometricNormal);
        if (transmission > 0. && metallic < 1.) {
            vec3 opticalNormal = glassOpticalNormal(n, glassFace, v);
            reflectionDirection = reflect(-v, opticalNormal);
            skyDirection = normalize(viewToSky * reflectionDirection);
            incidence = max(dot(opticalNormal, v), 0.);
            visibleReflection = glassReflectionVisibility(opticalNormal, glassFace, v, reflectionDirection, roughness);
        }
#endif
        vec3 reflected = skySpecular(skyLighting, skyDirection, roughness);
        reflected = localSpecularRadiance(localReflectionCapture, localReflection, specularProbe.value,
                                          eyePos, reflectionDirection, roughness, reflected);
        vec3 specular = reflected * skySpecularFactor(skyLighting, specularColor, incidence, roughness)
                        * visibleReflection;
        color += (diffuse + specular) * ambientOcclusion;
        environmentSpecular = specular * ambientOcclusion;
        if (channel >= 10) {
            openSkyDiffuseLight = diffuseColor * incomingSky;
            skyDiffuseLight = openSkyDiffuseLight * (indirect.skyTransmission * ambientOcclusion);
            localDiffuseLight = diffuseColor * indirect.bounce * ambientOcclusion;
        }
    }
)");
                module.source.insert(directional+directIntensity.size(),R"(
            float visibility = 1.;
            vec3 ray = normalize(mat3(skyView.toWorld) * direction);
            bool isSun = dot(ray, skyProbe.sun.xyz) > .9999;
            if (skyProbe.state.y > .5) {
                if (isSun || dot(ray, skyProbe.moon.xyz) > .9999) {
                    vec3 local = transpose(skyProbeBasis(skyProbe.eye.xyz)) * ray;
                    intensity *= clamp(1. - textureLod(skyRadiance, skyHemisphereUv(local), 0.).a, .02, 1.);
                }
            }
)");
                module.source.insert(ambient,"if (skyProbe.state.y <= .5) ");
                const auto ambientEnd=module.source.find(';',ambient);
                module.source.insert(ambientEnd," * diffuseWeight");
                constexpr std::string_view shading="    vec3 v = normalize(viewDir);";
                const auto diagnostics=module.source.find(shading);
                if(diagnostics==std::string::npos)
                    throw std::runtime_error("unexpected VSG material shader source");
                module.source.insert(diagnostics+shading.size(),R"(
    // The direct and indirect diffuse lobes share the untransmitted fraction.
    // GGX and the environment BRDF already include Fresnel for reflection.
    diffuseColor *= diffuseWeight;
)");
                module.source.insert(diagnostics,R"(
    int channel = int(materialView.value.x);
    float transmission = 0.;
#ifdef VSG_VOXEL_BLEND
    transmission = thinTransmission;
    captureGlassReflection = channel == 18 && transmission > 0.;
#endif
    float diffuseWeight = 1. - transmission;
    vec3 sunDirect = vec3(0.);
    float sunVisibility = 1.;
    if (channel > 0 && channel < 10) {
        vec3 outputValue = vec3(0.);
        if (channel == 1) outputValue = baseColor.rgb;
        if (channel == 2) outputValue = .5 + .5 * n;
        if (channel == 3) {
            outputValue = .5 + .5 * surfaceTangent(normalize(normalDir),dFdx(atlasCenterUv),dFdy(atlasCenterUv));
        }
        if (channel == 4) outputValue = vec3(perceptualRoughness);
        if (channel == 5) outputValue = vec3(metallic);
        if (channel == 6) outputValue = surfaceEmission();
        if (channel == 7) outputValue = .5 + .5 * normalize(normalDir);
        if (channel == 8) outputValue = vec3(ambientOcclusion);
        if (channel == 9) {
            vec3 sun = normalize(transpose(mat3(skyView.toWorld)) * skyProbe.sun.xyz);
            outputValue = diffuseColor * max(dot(n,sun),0.);
        }
        outColor = voxelSurfaceColor(outputValue,baseColor.a);
        return;
    }
)");
                module.source.insert(main,std::string(skyLightingShaderSource())+std::string(localIrradianceShaderSource())+
                    std::string(localReflectionShaderSource())+std::string(voxelGlassShaderSource())+R"(
layout(set=MATERIAL_DESCRIPTOR_SET,binding=16) uniform sampler2DArray skyLighting;
layout(set=MATERIAL_DESCRIPTOR_SET,binding=17) uniform SkyLightingState { vec4 state, eye, sun, moon; } skyProbe;
layout(set=MATERIAL_DESCRIPTOR_SET,binding=18) uniform SkyView { mat4 toWorld; } skyView;
layout(set=MATERIAL_DESCRIPTOR_SET,binding=19) uniform sampler2D skyRadiance;
layout(set=2,binding=0) uniform sampler2DArray localIrradiance;
layout(set=2,binding=1) uniform LocalLighting {LocalIrradianceState value;} localLight;
layout(set=2,binding=2) uniform sampler2D localReflectionCapture;
layout(set=2,binding=3) uniform sampler2DArray localReflection;
layout(set=2,binding=4) uniform SpecularProbe {LocalReflectionState value;} specularProbe;
layout(set=MATERIAL_DESCRIPTOR_SET,binding=26) uniform MaterialView {vec4 value;} materialView;

)");
                const auto brdf=module.source.find("vec3 BRDF(");
                constexpr std::string_view contribution="    vec3 color = ";
                const auto scaleLight=module.source.find(contribution,brdf);
                constexpr std::string_view lobes=" * (diffuseContrib + specContrib);";
                const auto specAfter=module.source.find(lobes,scaleLight);
                if(brdf==std::string::npos||scaleLight==std::string::npos||specAfter==std::string::npos)
                    throw std::runtime_error("unexpected VSG light contribution shader source");
                const auto lightStart=scaleLight+contribution.size();
                const auto incidentRadiance=module.source.substr(lightStart,specAfter-lightStart);
                module.source.insert(specAfter+lobes.size(),R"(
#ifdef VSG_VOXEL_BLEND
    if (captureGlassReflection)
        directGlassReflection += )"+incidentRadiance+R"( * specContrib;
#endif
)");
                module.source.insert(brdf,R"(
#ifdef VSG_VOXEL_BLEND
bool captureGlassReflection = false;
vec3 directGlassReflection = vec3(0.);
#endif
)");
            } else if(input==std::string::npos&&direct==std::string::npos)continue;
            if(sharedSky&&!std::getenv("VSGRAYSIM_REFERENCE_DIRECT_SHADOWS")) {
                constexpr std::string_view function=
                    "float calculateShadowCoverageForDirectionalLight(int lightDataIndex,";
                const auto start=module.source.find(function);
                const auto receiverArgument=module.source.find("inout vec3 color",start);
                const auto call=module.source.find("calculateShadowCoverageForDirectionalLight(lightDataIndex, shadowMapIndex, T, B, color)",
                    module.source.find("void main()",start));
                if(start==std::string::npos||receiverArgument==std::string::npos||call==std::string::npos)
                    throw std::runtime_error("unexpected VSG directional shadow shader source");
                module.source.insert(module.source.find("color)",call),"normalize(cross(q1, q2)), ");
                module.source.insert(receiverArgument,"vec3 receiver, ");
                const auto body=module.source.find('{',receiverArgument);
                module.source.insert(body+1,R"(
    if (lightData.values[lightDataIndex].g > 0. && lightData.values[lightDataIndex].b < 0.) {
        int count = int(lightData.values[lightDataIndex].r);
        float radius = clamp(lightData.values[lightDataIndex].g, .001, .015);
        float remaining = 1., coverage = 0.;
        for (int layer=0; layer<count; ++layer) {
            int k=lightDataIndex+1+8*layer;
            mat4 projection=mat4(lightData.values[k],lightData.values[k+1],lightData.values[k+2],lightData.values[k+3]);
            vec3 p=(projection*vec4(eyePos,1.)).xyz;
            float edge=min(min(p.x,1.-p.x),min(p.y,1.-p.y));
            if(edge<=0. || p.z<=0. || p.z>=1.)continue;
            mat4 toEye=mat4(lightData.values[k+4],lightData.values[k+5],lightData.values[k+6],lightData.values[k+7]);
            float weight=remaining*smoothstep(0.,.025,edge);
            coverage+=weight*directionalShadowCascade(shadowMaps,shadowMapDirectSampler,
                shadowMapIndex+layer,p,toEye,receiver,radius,.065);
            remaining-=weight;
            if(remaining<.001)break;
        }
        return coverage;
    }
)");
                module.source.insert(start,std::string(directionalShadowShaderSource())+R"(
#ifndef VSG_SHADOWS_PCSS
layout(set=VIEW_DESCRIPTOR_SET,binding=3) uniform sampler shadowMapDirectSampler;
#endif

)");
            }
            const auto pbrInputs=module.source.find("    float ambientOcclusion = 1.0;");
            const auto outColor=module.source.rfind("    outColor = vec4(color, baseColor.a);");
            if(pbrInputs==std::string::npos||outColor==std::string::npos)
                throw std::runtime_error("unexpected VSG material output shader source");
            if(sharedSky)module.source.replace(outColor,std::string_view("    outColor = vec4(color, baseColor.a);").size(),R"(
    if (channel >= 10 && channel <= 17 && channel != 16) {
        vec3 layer = vec3(0.);
        if (channel == 10) layer = sunDirect;
        if (channel == 11) layer = vec3(sunVisibility);
        if (channel == 12) layer = skyDiffuseLight;
        if (channel == 13) layer = localDiffuseLight;
        if (channel == 14) layer = environmentSpecular;
        if (channel == 15) layer = otherLights;
        if (channel == 17) layer = openSkyDiffuseLight;
        outColor = voxelSurfaceColor(layer,baseColor.a);
        return;
    }
#ifdef VSG_VOXEL_BLEND
    vec3 slabFace = vec3(0.);
    if (atlas.glass.w > 0.)
        slabFace = glassFaceNormal(dFdx(eyePos), dFdy(eyePos), v, gl_FrontFacing ? normalize(normalDir) : -normalize(normalDir));
    if (transmission > 0.) {
        GlassTransport glass = glassTransport(transmission, metallic, baseColor.rgb, clamp(abs(dot(n,v)), 0., 1.));
        vec3 exitPoint = eyePos;
        if (atlas.glass.w > 0.) {
            if (!gl_FrontFacing) discard;
            vec3 inside = refract(-v, slabFace, 1. / glassIor);
            float path = atlas.glass.w / max(-dot(inside, slabFace), 1.e-4);
            exitPoint += inside * path;
            vec3 attenuation = atlas.encoding.y > 0. ? pow(atlas.glass.rgb, vec3(path / atlas.encoding.y)) : vec3(1.);
            glass.absorption += glass.transmittance * (1. - attenuation);
            glass.transmittance *= attenuation;
        }
        vec3 background = linearHdrView != 0 ? glassBackground(exitPoint, -v, atlas.glass.w) : vec3(0.);
        vec3 transmitted = glass.transmittance * background;
        if (channel == 18) color = directGlassReflection + environmentSpecular;
        else if (channel == 19) color = transmitted;
        else if (channel == 20) color = glass.absorption;
        else if (channel == 21) color = background;
        else if (linearHdrView != 0) color += transmitted;
        else {
            // Standalone LDR views have no opaque export. Approximate the
            // transmitted background with scalar attenuation in fixed blending.
            float through = dot(glass.transmittance, vec3(.2126,.7152,.0722));
            outColor = vec4(color * baseColor.a, baseColor.a * (1. - through));
            return;
        }
    }
#endif
    outColor = voxelSurfaceColor(color,baseColor.a);
)");
            else module.source.insert(outColor,"    baseColor.a *= 1. - thinTransmission;\n");
            module.source.insert(pbrInputs,"    float thinTransmission = 0.;\n");
            module.code.clear();
            shaderSet->variants.clear();
        }
        shaderSet->addDescriptorBinding("atlasFrame","",1,25,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
        if (sharedSky) {
            shaderSet->addDescriptorBinding("materialView","",1,26,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
            shaderSet->addDescriptorBinding("skyLighting","",1,16,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
            shaderSet->addDescriptorBinding("skyLightingState","",1,17,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
            shaderSet->addDescriptorBinding("skyView","",1,18,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
            shaderSet->addDescriptorBinding("skyRadiance","",1,19,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
            declareLocalLightingSurface(*shaderSet);
            declareOpaqueTransmission(*shaderSet);
        }
        return shaderSet;
    };
    if(sharedSky) {static const auto shaders=make(true);return shaders;}
    static const auto shaders=make(false);
    return shaders;
#else
    return vsg::createPhysicsBasedRenderingShaderSet();
#endif
}

vsg::ref_ptr<vsg::vec3Array> surfaceNormals(const EarthSurfaceSnapshot& surface) {
    const auto& vertices=surface.vertices();
    const auto& indices=surface.indices();
    auto normals=vsg::vec3Array::create(vertices.size(),vsg::vec3(0,0,0));
    if(!surface.surface_normals.empty()) {
        if(surface.surface_normals.size()!=vertices.size())throw std::invalid_argument("surface normal count mismatch");
        std::transform(surface.surface_normals.begin(),surface.surface_normals.end(),normals->begin(),[](const auto& v){return simcore::toScene(v);});
        return normals;
    }
    for(size_t i=0;i<indices.size();i+=3) {
        const auto a=indices[i],b=indices[i+1],c=indices[i+2];
        const auto area=glm::cross(vertices[b]-vertices[a],vertices[c]-vertices[a]);
        if(glm::dot(area,area)<1e-24)continue;
        for(auto vertex:{a,b,c})(*normals)[vertex]+=vsg::vec3(simcore::toScene(area));
    }
    for(auto& normal:*normals)if(vsg::dot(normal,normal)>0)normal=vsg::normalize(normal);
    return normals;
}
}

vsg::ref_ptr<vsg::VertexIndexDraw> makeSurfaceDraw(const EarthSurfaceSnapshot& surface, bool shaded) {
    const auto& vertices = surface.vertices();
    const auto& indices = surface.indices();
    auto positions = vsg::vec3Array::create(vertices.size());
    auto elements = vsg::uintArray::create(indices.size());
    for (size_t i = 0; i < vertices.size(); ++i) (*positions)[i] = vsg::vec3(simcore::toScene(vertices[i]));
    std::copy(indices.begin(), indices.end(), elements->begin());
    vsg::DataList arrays{positions};
    if (shaded) {
        arrays.push_back(surfaceNormals(surface));
        auto uv = vsg::vec2Array::create(vertices.size(), vsg::vec2(0,0));
        if (!surface.imagery_uv.empty()) std::transform(surface.imagery_uv.begin(),surface.imagery_uv.end(),uv->begin(),[](const auto& v){return simcore::toScene(v);});
        arrays.push_back(uv);
        arrays.push_back(vsg::vec4Array::create(1, surface.imagery_rgba.empty() ? vsg::vec4(.54f,.49f,.37f,1.f) : vsg::vec4(1,1,1,1)));
    }
    auto draw = vsg::VertexIndexDraw::create();
    draw->assignArrays(arrays);
    draw->assignIndices(elements);
    draw->indexCount = static_cast<uint32_t>(indices.size());
    draw->instanceCount = 1;
    return draw;
}

vsg::ref_ptr<vsg::StateGroup> makeTerrainDisplay(const EarthSurfaceSnapshot& surface,
    std::optional<vsg::vec4> tint,const vsg::StateGroup* previous,SurfaceTextureUpdates* updates,
    const rockyenv::CloudGpuResources* sky,const SurfaceInstances* instances,bool uniformTint,const GlassSlab& glass) {
#ifndef VSG_SUPPORTS_ShaderCompiler
    sky=nullptr;
#endif
    vsg::StateInfo state;
    state.lighting=true;
    const auto* prior=previous?previous->getObject<DisplayAtlas>("display-atlas"):nullptr;
    auto atlas=DisplayAtlas::create();
    auto draw=makeSurfaceDraw(surface,true);
    if(instances){
        draw->instanceCount=instances->translation->size();
        draw->arrays.push_back(vsg::BufferInfo::create(instances->translation));
        draw->arrays.push_back(vsg::BufferInfo::create(instances->rotation));
        draw->arrays.push_back(vsg::BufferInfo::create(instances->scale));
    }
    if(tint||instances)draw->arrays[3]->data=vsg::vec4Array::create(draw->instanceCount,
        uniformTint?vsg::vec4(1,1,1,1):tint.value_or(vsg::vec4(1,1,1,1)));
    if(sky||!surface.mr_rgba.empty()||instances) {
        atlas->packedMaterial=true;
        auto sampler=vsg::Sampler::create();sampler->addressModeU=sampler->addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        const auto tile=surface.material_atlas_tile_texels;
        // An aligned 2x2 downsample stays inside each chart. Its bilinear
        // footprint is covered by the existing gutter. Preserve full-rate
        // alpha testing and blending for charts with non-opaque samples.
        if(tile>=4&&tile%2==0&&!surface.hasMaterialBlend&&!std::getenv("VSGRAYSIM_REFERENCE_SURFACE_FILTERING")){
            bool opaque=true;
            for(size_t i=3;i<surface.imagery_rgba.size();i+=4)if(surface.imagery_rgba[i]!=255){opaque=false;break;}
            if(opaque)sampler->maxLod=2.f;
        }
        auto texture=[&](const std::vector<uint8_t>& bytes,VkFormat format,
                         vsg::ref_ptr<vsg::ImageInfo> DisplayAtlas::* field) {
            return displayTexture(surface,bytes,format,sampler,prior?prior->*field:nullptr,updates);
        };
        atlas->color=texture(surface.imagery_rgba,VK_FORMAT_R8G8B8A8_SRGB,&DisplayAtlas::color);
        atlas->material=texture(surface.mr_rgba,VK_FORMAT_R8G8B8A8_UNORM,&DisplayAtlas::material);
        atlas->normal=texture(surface.normal_rgba,VK_FORMAT_R8G8B8A8_UNORM,&DisplayAtlas::normal);
        if(surface.hdrEmission) {
            auto hdrSampler=vsg::Sampler::create(*sampler);
            hdrSampler->maxLod=0.f;
            atlas->emission=displayTexture(surface,surface.emissive_rgba,VK_FORMAT_E5B9G9R9_UFLOAT_PACK32,
                hdrSampler,prior?prior->emission:nullptr,updates);
        }else atlas->emission=texture(surface.emissive_rgba,VK_FORMAT_R8G8B8A8_UNORM,&DisplayAtlas::emission);
#ifdef VSG_SUPPORTS_ShaderCompiler
        const auto* volume=dynamic_cast<const VoxelTerrain*>(&surface);
        const bool clipped=volume&&volume->appearance()&&volume->appearance()->detailed();
        auto atlasFrame=vsg::vec4Array::create(2);
        (*atlasFrame)[0]=vsg::vec4(clipped?1.f:-1.f,glass.attenuationDistanceM,0,0);
        (*atlasFrame)[1]=vsg::vec4(simcore::toScene(glass.attenuationColor),glass.thicknessM);
#endif
        auto pass=[&](bool blend){
            auto pipeline=vsg::GraphicsPipelineConfigurator::create(atlasPbrShaderSet(sky!=nullptr));
            pipeline->enableArray("vsg_Vertex",VK_VERTEX_INPUT_RATE_VERTEX,12);
            pipeline->enableArray("vsg_Normal",VK_VERTEX_INPUT_RATE_VERTEX,12);
            pipeline->enableArray("vsg_TexCoord0",VK_VERTEX_INPUT_RATE_VERTEX,8);
            pipeline->enableArray("vsg_Color",VK_VERTEX_INPUT_RATE_INSTANCE,16);
            if(instances&&(!pipeline->enableArray("vsg_Translation",VK_VERTEX_INPUT_RATE_INSTANCE,12)||
                           !pipeline->enableArray("vsg_Rotation",VK_VERTEX_INPUT_RATE_INSTANCE,16)||
                           !pipeline->enableArray("vsg_Scale",VK_VERTEX_INPUT_RATE_INSTANCE,12)))
                throw std::runtime_error("VSG PBR shader does not support rigid instancing");
            if(atlas->color)pipeline->assignTexture("diffuseMap",vsg::ImageInfoList{atlas->color});
            if(atlas->material)pipeline->assignTexture("mrMap",vsg::ImageInfoList{atlas->material});
            if(atlas->normal)pipeline->assignTexture("normalMap",vsg::ImageInfoList{atlas->normal});
#ifdef VSG_SUPPORTS_ShaderCompiler
            pipeline->assignDescriptor("atlasFrame",atlasFrame);
#endif
            auto material=vsg::PbrMaterialValue::create();
            if(uniformTint&&tint)material->value().baseColorFactor=*tint;
            material->value().metallicFactor=atlas->material?1.f:0.f;
            material->value().roughnessFactor=atlas->material?1.f:.86f;
            if(sky) {
                pipeline->assignTexture("skyLighting",vsg::ImageInfoList{sky->skyLighting});
                pipeline->assignDescriptor("skyLightingState",sky->reflectionState);
                pipeline->assignDescriptor("materialView",sky->surfaceMaterialView);
                pipeline->assignDescriptor("skyView",sky->skyViewToWorld);
                pipeline->assignTexture("skyRadiance",vsg::ImageInfoList{sky->reflection});
                assignLocalLightingSurface(*pipeline,*sky);
            }
            if(atlas->emission){
                pipeline->assignTexture("emissiveMap",vsg::ImageInfoList{atlas->emission});
                material->value().emissiveFactor=vsg::vec4(1,1,1,1);
            }
            if(blend){
                material->value().alphaMask=0;
                if(sky)assignOpaqueTransmission(*pipeline);
                for(auto& state:pipeline->pipelineStates){
                    if(auto depth=state.cast<vsg::DepthStencilState>())depth->depthWriteEnable=VK_FALSE;
                    if(auto color=state.cast<vsg::ColorBlendState>()){
                        color->configureAttachments(true);
                        if(sky)for(auto& attachment:color->attachments){
                            attachment.srcColorBlendFactor=VK_BLEND_FACTOR_ONE;
                            attachment.srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE;
                            attachment.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                        }
                    }
                }
            }
            pipeline->assignDescriptor("material",material);
            pipeline->init();
            auto group=vsg::StateGroup::create();
            pipeline->copyTo(group);
            if(sky)bindLocalLightingSurface(*group,*sky);
            if(sky&&blend)bindOpaqueTransmission(*group);
            if(sky)render::bindNativeVoxelGraphics(*group);
            return group;
        };
        auto opaque=pass(false);
        opaque->setObject("display-atlas",atlas);
        if(!surface.hasMaterialBlend){opaque->addChild(draw);return opaque;}
        std::vector<uint32_t> solidIndices,blendIndices;
        const auto& indices=surface.indices();
        const auto& uv=surface.imagery_uv;
        if(uv.size()!=surface.vertices().size())throw std::invalid_argument("PBR atlas UV count mismatch");
        for(size_t i=0;i<indices.size();i+=3){
            const auto centre=(uv[indices[i]]+uv[indices[i+1]]+uv[indices[i+2]])/3.f;
            const auto x=std::clamp(int(centre.x*surface.imagery_width),0,int(surface.imagery_width)-1);
            const auto y=std::clamp(int(centre.y*surface.imagery_height),0,int(surface.imagery_height)-1);
            auto& batch=surface.mr_rgba[4*(size_t(y)*surface.imagery_width+x)+3]<255?blendIndices:solidIndices;
            batch.insert(batch.end(),indices.begin()+i,indices.begin()+i+3);
        }
        if(blendIndices.empty()){opaque->addChild(draw);return opaque;}
        auto blend=pass(true);
        if(solidIndices.empty())blend->addChild(draw);
        else {
            // VSG packs indices and attributes in the same allocation for
            // VertexIndexDraw. Use two ranges of a single shared buffer.
            auto elements=vsg::uintArray::create(indices.size());
            const auto solidEnd=std::copy(solidIndices.begin(),solidIndices.end(),elements->begin());
            std::copy(blendIndices.begin(),blendIndices.end(),solidEnd);
            draw->assignIndices(elements);
            auto glass=vsg::VertexIndexDraw::create();
            glass->arrays=draw->arrays;
            glass->assignIndices(elements);
            glass->indices=draw->indices;
            glass->firstIndex=solidIndices.size();
            glass->indexCount=blendIndices.size();
            glass->instanceCount=1;
            blend->addChild(glass);
            draw->indexCount=solidIndices.size();
            opaque->addChild(draw);
        }
        auto sorted=vsg::DepthSorted::create();
        sorted->binNumber=10;
        const auto bounds=vsg::visit<vsg::ComputeBounds>(draw).bounds;
        const auto centre=(bounds.min+bounds.max)*.5;
        sorted->bound={centre,vsg::length(bounds.max-bounds.min)*.5};
        sorted->child=blend;
        opaque->addChild(sorted);
        return opaque;
    }
    // The stock Phong material has a narrow plastic specular highlight. Land
    // imagery represents diffuse surface colour; adding that white highlight
    // erases its contrast around the sun and makes mountains look polished.
    // This is a presentation material, never a change to sensor reflectance.
    atlas->color=displayTexture(surface,surface.imagery_rgba,VK_FORMAT_R8G8B8A8_SRGB,
        vsg::Sampler::create(),prior&&!prior->packedMaterial?prior->color:nullptr,updates);
    if(prior&&!uniformTint&&!prior->packedMaterial&&prior->color==atlas->color) {
        auto group=vsg::StateGroup::create(*previous);
        group->children={draw};
        return group;
    }
    if(atlas->color)state.image=atlas->color->imageView->image->data;
    auto builder=vsg::Builder::create();builder->shaderSet=vsg::createPhongShaderSet();
    auto land=vsg::PhongMaterialValue::create();
    land->value().diffuse=uniformTint?tint.value_or(vsg::vec4(1,1,1,1)):vsg::vec4(1,1,1,1);
    land->value().specular=vsg::vec4(0,0,0,1);land->value().shininess=1;
    for(auto& binding:builder->shaderSet->descriptorBindings)if(binding.name=="material")binding.data=land;
    auto group=builder->createStateGroup(state);
    if (!group) throw std::runtime_error("cannot create terrain display pipeline");
    group->setObject("display-atlas",atlas);
    group->addChild(draw);
    return group;
}
SurfaceMaterialImages surfaceMaterialImages(const vsg::StateGroup& node) {
    const auto* atlas=node.getObject<DisplayAtlas>("display-atlas");
    return atlas?SurfaceMaterialImages{atlas->color,atlas->normal,atlas->material,atlas->emission}:SurfaceMaterialImages{};
}

vsg::ref_ptr<vsg::StateGroup> makeTerrainContextDisplay(const EarthSurfaceSnapshot& source,
    const simcore::geo::GeoAnchor& anchor,const std::vector<vsg::dbox>& windows,std::function<double(double,double)> seaLevel) {
    struct Vertex {vsg::dvec3 p;vsg::vec2 uv;vsg::vec3 normal;};
    struct ContextMesh final : EarthSurfaceSnapshot {
        uint32_t vertex(const Vertex& v) {
            if(vertices_.size()>=4'000'000)throw std::runtime_error("surrounding Earth preview exceeds 4M clipped vertices");
            const auto index=uint32_t(vertices_.size());
            vertices_.push_back(simcore::toBody(v.p));imagery_uv.push_back(simcore::toBody(v.uv));surface_normals.push_back(simcore::toBody(v.normal));
            return index;
        }
        void triangle(uint32_t a,uint32_t b,uint32_t c){indices_.insert(indices_.end(),{a,b,c});}
        void polygon(const std::vector<Vertex>& polygon) {
            for(size_t i=1;i+1<polygon.size();++i) {
                if(vsg::length(vsg::cross(polygon[i].p-polygon[0].p,polygon[i+1].p-polygon[0].p))<1e-12)continue;
                const auto a=vertex(polygon[0]),b=vertex(polygon[i]),c=vertex(polygon[i+1]);
                triangle(a,b,c);
            }
        }
    } mesh;
    mesh.imagery_rgba=source.imagery_rgba;mesh.imagery_width=source.imagery_width;mesh.imagery_height=source.imagery_height;
    const auto transform=vsg::inverse(simcore::geo::makeEnuToWorldMatrix(anchor))*simcore::geo::makeEnuToWorldMatrix(source.anchor);
    auto clip=[](const std::vector<Vertex>& input,int axis,double limit,bool greater,bool boundary=true) {
        std::vector<Vertex> output;if(input.empty())return output;
        auto inside=[&](const Vertex& v){return greater?(boundary?v.p[axis]>=limit:v.p[axis]>limit):(boundary?v.p[axis]<=limit:v.p[axis]<limit);};
        auto previous=input.back();bool old=inside(previous);
        for(const auto& v:input) {
            const bool next=inside(v);
            if(next!=old){const double t=(limit-previous.p[axis])/(v.p[axis]-previous.p[axis]);output.push_back({previous.p+(v.p-previous.p)*t,previous.uv+(v.uv-previous.uv)*float(t),vsg::normalize(previous.normal+(v.normal-previous.normal)*float(t))});}
            if(next)output.push_back(v);previous=v;old=next;
        }
        return output;
    };
    const auto sourceNormals=surfaceNormals(source);
    std::vector<Vertex> points;points.reserve(source.vertices().size());
    for(size_t i=0;i<source.vertices().size();++i) {
        const auto n=transform*vsg::dvec4(vsg::dvec3((*sourceNormals)[i]),0.);
        points.push_back({transform*simcore::toScene(source.vertices()[i]),source.imagery_uv.empty()?vsg::vec2{}:simcore::toScene(source.imagery_uv[i]),vsg::normalize(vsg::vec3(n.x,n.y,n.z))});
    }
    constexpr auto unassigned=std::numeric_limits<uint32_t>::max();
    std::vector<uint32_t> indexedVertices(points.size(),unassigned);
    auto addShared=[&](uint32_t index) {
        auto& vertex=indexedVertices[index];
        if(vertex==unassigned)vertex=mesh.vertex(points[index]);
        return vertex;
    };
    for(size_t i=0;i<source.indices().size();i+=3) {
        const auto a=source.indices()[i],b=source.indices()[i+1],c=source.indices()[i+2];
        vsg::dbox bounds;for(const auto index:{a,b,c})bounds.add(points[index].p);
        const auto crosses=[&](const vsg::dbox& window){return bounds.min.x<=window.max.x&&bounds.max.x>=window.min.x&&bounds.min.z<=window.max.z&&bounds.max.z>=window.min.z;};
        if(!seaLevel&&std::none_of(windows.begin(),windows.end(),crosses)) {
            if(vsg::length(vsg::cross(points[b].p-points[a].p,points[c].p-points[a].p))<1e-12)continue;
            const auto aa=addShared(a),bb=addShared(b),cc=addShared(c);
            mesh.triangle(aa,bb,cc);
            continue;
        }
        std::vector<Vertex> original{points[a],points[b],points[c]};
        if(seaLevel){std::vector<Vertex> land;auto previous=original.back();double old=previous.p.y-seaLevel(previous.p.x,previous.p.z);for(const auto& v:original){const double next=v.p.y-seaLevel(v.p.x,v.p.z);if((old>0)!=(next>0)){const double t=old/(old-next);land.push_back({previous.p+(v.p-previous.p)*t,previous.uv+(v.uv-previous.uv)*float(t),vsg::normalize(previous.normal+(v.normal-previous.normal)*float(t))});}if(next>0)land.push_back(v);previous=v;old=next;}original=std::move(land);if(original.size()<3)continue;}
        std::vector<std::vector<Vertex>> pieces{original};
        for(const auto& window:windows) {
            if(!crosses(window))continue;
            std::vector<std::vector<Vertex>> next;
            for(auto interior:pieces) {
                for(int plane=0;plane<4&&!interior.empty();++plane) {
                    const int axis=plane<2?0:2;const bool greater=plane%2==0;
                    const double limit=greater?window.min[axis]:window.max[axis];
                    auto outside=clip(interior,axis,limit,!greater,false);if(outside.size()>=3)next.push_back(std::move(outside));
                    interior=clip(interior,axis,limit,greater);
                }
            }
            pieces=std::move(next);
        }
        for(const auto& piece:pieces)mesh.polygon(piece);
    }
    return makeTerrainDisplay(mesh);
}
}
