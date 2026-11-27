file(GLOB _rtworkq_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)

# The target keeps a name of its own so that "rtworkq" elsewhere still means the SDK import library
nt_add_usermode_dll(rxrtworkq
    DEF rtworkq.def
    SOURCES ${_rtworkq_sources})

target_link_libraries(rxrtworkq PRIVATE rxcommon ole32 avrt)

set_target_properties(rxrtworkq PROPERTIES
    OUTPUT_NAME rtworkq
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
