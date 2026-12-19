#pragma once
#include <string_view>

namespace vsgraysim::render { struct NativeSceneWeather; }

void configureNativeCaptureWeather(vsgraysim::render::NativeSceneWeather&,std::string_view);

int captureNativeEarth(int argc,char** argv);
