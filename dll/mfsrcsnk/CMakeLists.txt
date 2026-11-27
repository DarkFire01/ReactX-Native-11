add_subdirectory(container)

nt_add_usermode_dll(mfsrcsnk
    DEF mfsrcsnk.def
    SOURCES
        audiodemux.cpp
        handler.cpp
        main.cpp
        mediasink.cpp
        mediasource.cpp
        mkvdemux.cpp
        mp4demux.cpp
        mp4mux.cpp
        rawmux.cpp
        sinkfactory.cpp
        util.cpp)

target_link_libraries(mfsrcsnk PRIVATE rxmfshared rxcontainer rxcommon mfplat.lib mfuuid ole32 propsys)

set_target_properties(mfsrcsnk PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
