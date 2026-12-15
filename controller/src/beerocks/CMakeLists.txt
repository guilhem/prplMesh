# Build Beerocks Modules
add_subdirectory("bml")
target_sources(bml PRIVATE $<TARGET_OBJECTS:bml_messages>)
if (ENABLE_BEEROCKS_CLI)
    add_subdirectory("cli")
    target_sources(beerocks_cli PRIVATE $<TARGET_OBJECTS:cli_messages>)
endif()
add_subdirectory("master")
target_sources(beerocks_controller PRIVATE $<TARGET_OBJECTS:bml_messages> $<TARGET_OBJECTS:cli_messages>)

if (ENABLE_NBAPI AND ENABLE_PRPLMESH_CLI)
    add_subdirectory("prplmesh-cli")
endif()
