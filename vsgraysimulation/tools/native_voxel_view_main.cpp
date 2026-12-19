#include "native_voxel_view.h"

#include <string_view>

int main(int argc,char** argv) {
    if (argc > 1 && std::string_view(argv[1]) == "--native-flight") { ++argv; --argc; }
    return captureNativeEarth(argc,argv);
}
