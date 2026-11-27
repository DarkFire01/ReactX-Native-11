nt_add_usermode_dll(mfh264enc
    DEF mfh264enc.def
    SOURCES
        avcbits.cpp
        avcdeblock.cpp
        avccavlc.cpp
        avcencoder.cpp
        avcinterp.cpp
        avcmacroblock.cpp
        codecapi.cpp
        main.cpp
        transform.cpp)

target_link_libraries(mfh264enc PRIVATE mfplat mfuuid wmcodecdspuuid strmiids ole32 oleaut32 advapi32)

set_target_properties(mfh264enc PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
