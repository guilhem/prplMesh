# Stock hostapd publishes individual reports on the monitor control socket.
if (BWL_TYPE STREQUAL "NL80211")
    add_compile_definitions(BEACON_REPORTS_FROM_MONITOR)
endif()

# Build Beerocks Modules
add_subdirectory("slave")
add_subdirectory("fronthaul_manager")
