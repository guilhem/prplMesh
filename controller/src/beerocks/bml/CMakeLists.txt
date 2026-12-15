project(bml VERSION ${prplmesh_VERSION})
message("${BoldWhite}Preparing ${BoldGreen}${PROJECT_NAME}${BoldWhite} for the ${BoldGreen}${TARGET_PLATFORM}${BoldWhite} platform${ColourReset}")

# Set the base path for the current module
set(MODULE_PATH ${CMAKE_CURRENT_LIST_DIR})

# Common Sources
file(GLOB bml_common_sources 
    ${MODULE_PATH}/*.c*
    ${MODULE_PATH}/internal/*.c*
)

# Build the library
add_library(${PROJECT_NAME} ${bml_common_sources})
target_link_libraries(${PROJECT_NAME} PRIVATE bcl tlvf elpp btlvf)
set_target_properties(${PROJECT_NAME} PROPERTIES LINK_FLAGS "-Wl,-z,defs" VERSION ${prplmesh_VERSION} SOVERSION ${prplmesh_VERSION_MAJOR})
if(BUILD_SHARED_LIBS AND TARGET_PLATFORM STREQUAL "openwrt" AND TARGET_PLATFORM_TYPE STREQUAL "stock")
    # Keep the C API public and let the linker discard unused C++ implementation details.
    set(exports "${CMAKE_CURRENT_SOURCE_DIR}/bml.map")
    set_property(TARGET bml APPEND_STRING PROPERTY LINK_FLAGS " -Wl,--version-script=${exports}")
    set_property(TARGET bml APPEND PROPERTY LINK_DEPENDS "${exports}")
endif()
target_include_directories(${PROJECT_NAME} PRIVATE
    ${MODULE_PATH}
    $<TARGET_PROPERTY:bcl,INTERFACE_INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:btlvf,INTERFACE_INCLUDE_DIRECTORIES>
)

# Install
install(
    TARGETS ${PROJECT_NAME} EXPORT bmlConfig
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

file(GLOB bml_install_files ${MODULE_PATH}/*.h)
install(FILES ${bml_install_files} DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/beerocks/${PROJECT_NAME})
install(EXPORT bmlConfig NAMESPACE beerocks:: DESTINATION lib/cmake/beerocks/${PROJECT_NAME})
