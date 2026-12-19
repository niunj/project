execute_process(COMMAND "${NM}" -C -u "${BINARY}" "${NATIVE}" OUTPUT_VARIABLE symbols RESULT_VARIABLE status)
if(NOT status EQUAL 0 OR symbols STREQUAL "")
    message(FATAL_ERROR "Cannot inspect sensor archive ${BINARY}")
endif()
foreach(forbidden IN ITEMS "vsg::Viewer::" "vsg::DeviceFeatures::" "vsg::ComputePipeline::"
        "vsg::BindDescriptorSet::" "vsg::BindDescriptorSets::" "vsg::DescriptorSetLayout::"
        "vsg::DescriptorSet::" "vsg::PipelineLayout::" "vsg::PushConstants::" "vsg::Dispatch::"
        "vsg::GraphicsPipeline::" "vsg::BindGraphicsPipeline::"
        "vsg::BindComputePipeline::" "vsg::RecordAndSubmitTask::" "vsg::Fence::"
        "vsg::RayTracingPipeline::" "vsg::BindRayTracingPipeline::" "vsg::TraceRays::"
        "vsg::TopLevelAccelerationStructure::" "vsg::BottomLevelAccelerationStructure::"
        "vsg::DeviceMemory::" "vsg::createImageView(" "vkCreateDevice" "vkCreateInstance")
    string(FIND "${symbols}" "${forbidden}" found)
    if(NOT found EQUAL -1)
        message(FATAL_ERROR "Sensor archive bypasses the engine Vulkan backend via ${forbidden}")
    endif()
endforeach()
foreach(required IN ITEMS "vsgraysim::render::VulkanSceneDevice::" "vsgraysim::render::createComputeKernel("
        "vsgraysim::render::VulkanGraphicsPipeline::" "vkCmdBindDescriptorSets" "vkUpdateDescriptorSets"
        "vsgraysim::render::VulkanRayScene::" "vsgraysim::render::VulkanRayKernel::trace("
        "vsgraysim::render::VoxelGpuAllocator::bindImage(" "vsgraysim::render::VoxelGpuAllocator::bindBuffer(")
    string(FIND "${symbols}" "${required}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "Sensor archive is missing the native path ${required}")
    endif()
endforeach()
