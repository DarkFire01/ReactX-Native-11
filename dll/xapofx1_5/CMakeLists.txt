nt_add_usermode_dll(xapofx1_5
    DEF xapofx1_5.def
    SOURCES
        xapofx.cpp)

# The effects come from XAudio2 2.9, found at run time
target_link_libraries(xapofx1_5 PRIVATE ole32 uuid)

set_target_properties(xapofx1_5 PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
