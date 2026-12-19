#include <vsgraysim/environment/VoxelEnvironmentHost.h>
#include <type_traits>
static_assert(std::is_same_v<decltype(vsgraysim::environment::voxelEnvironmentHost(
    std::declval<vsgraysim::earth::VoxelScene&>(),"scene","instance")),vsgraysim::environment::Host>);
