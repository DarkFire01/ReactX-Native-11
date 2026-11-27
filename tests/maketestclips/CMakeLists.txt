# The AV1 syntax reader comes from the shared container library, for building the WebM CodecPrivate
nt_add_console_exe(maketestclips
    main.cpp
    mftencoder.cpp
    pattern.cpp
    webmwriter.cpp)

target_link_libraries(maketestclips PRIVATE rxcontainer d3d11 mfplat mfreadwrite mfuuid ole32 oleaut32)
