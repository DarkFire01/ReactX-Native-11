nt_add_usermode_dll(msauddecmft
    DEF msauddecmft.def
    SOURCES
        aacdecoder.cpp
        aacmft.cpp
        aactables.cpp
        main.cpp
        mpadecoder.cpp
        mpamft.cpp
        transform.cpp)

target_link_libraries(msauddecmft PRIVATE rxcommon mfplat mfuuid ole32 uuid)

set_target_properties(msauddecmft PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
