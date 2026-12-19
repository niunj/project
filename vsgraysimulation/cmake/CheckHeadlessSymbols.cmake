# A product runtime can still contain legacy asset decoders during migration.
# It must never own a viewer, the windowed simulation adapter or an ImGui context.
execute_process(COMMAND "${NM}" -C "${BINARY}" OUTPUT_VARIABLE symbols RESULT_VARIABLE status)
if(NOT status EQUAL 0 OR symbols STREQUAL "")
    message(FATAL_ERROR "Cannot inspect headless binary ${BINARY}")
endif()
if(symbols MATCHES "(^|[^a-zA-Z0-9_])(vsgImGui|ImGui|vsg::Viewer|vsgraysim::Visualizer|rocky)::")
    message(FATAL_ERROR "Presentation code in headless runtime ${BINARY}: ${CMAKE_MATCH_0}")
endif()
