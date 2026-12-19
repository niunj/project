# Collect all failures before stopping. nm on the final executables also finds
# references contributed by archive members that have no direct GUI call site.
foreach(product IN LISTS PRODUCTS)
    if(NOT DEFINED ${product} OR NOT EXISTS "${${product}}")
        message(SEND_ERROR "${product}: missing from this configuration")
        continue()
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DNM=${NM}" "-DBINARY=${${product}}"
                    -P "${CMAKE_CURRENT_LIST_DIR}/CheckNativeSymbols.cmake"
                    RESULT_VARIABLE status ERROR_VARIABLE details)
    if(NOT status EQUAL 0)
        message(SEND_ERROR "${product}: ${details}")
    else()
        message(STATUS "${product}: no legacy symbols")
    endif()
endforeach()
