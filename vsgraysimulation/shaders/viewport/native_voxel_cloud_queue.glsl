// The first three words are a VkDispatchIndirectCommand. One slot per
// observed display ray bounds the list, including odd checkerboard widths.
layout(std430,set=0,binding=10) buffer RayQueue {
    uint groupsX,groupsY,groupsZ,count;
    uint profile;
    uint causes[7];
    uint pixels[];
} queue;
layout(set=0,binding=8,rgba16f) uniform writeonly image2D rawRadiance;
layout(set=0,binding=9,rgba16f) uniform writeonly image2D rawMotion;

ivec2 traceAddress(ivec2 pixel) {
    if(voxelFrame.cloudHistorySampling.x!=0u)pixel.x/=2;
    return pixel;
}
