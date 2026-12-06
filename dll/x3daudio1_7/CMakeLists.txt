nt_add_usermode_dll(x3daudio1_7
    DEF x3daudio1_7.def
    SOURCES
        forward.cpp)

# The linker resolves each forwarder against the import library of its target
target_link_libraries(x3daudio1_7 PRIVATE xaudio2_9)

set_target_properties(x3daudio1_7 PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
