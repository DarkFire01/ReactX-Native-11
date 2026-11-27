add_subdirectory(shared)

nt_add_usermode_dll(mf
    DEF mf.def
    SOURCES
        audiorenderer.cpp
        clock.cpp
        mfmain.cpp
        propstore.cpp
        proxysource.cpp
        quality.cpp
        resolver.cpp
        samplecopier.cpp
        samplegrabber.cpp
        schemes.cpp
        sequencer.cpp
        services.cpp
        session.cpp
        sinks.cpp
        stubs.cpp
        topoloader.cpp
        topology.cpp
        transcode.cpp
        videorenderer.cpp)

# Plain .lib names so the Windows import libraries are used even where ReactX has a target of the same name
target_link_libraries(mf PRIVATE
    rxmfshared mfplat.lib mfuuid.lib strmiids.lib wmcodecdspuuid.lib ole32 oleaut32 propsys uuid mmdevapi avrt user32 advapi32 shlwapi)

set_target_properties(mf PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
