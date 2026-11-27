# The H.264 decoder runs on the D3D11 decoder code NativeVideoDecode already has
set(_nvd_dir "${CMAKE_SOURCE_DIR}/NativeVideoDecode")
set(_nvd_sources
    ${_nvd_dir}/h264decoder.cpp
    ${_nvd_dir}/h264syntax.cpp
    ${_nvd_dir}/stats.cpp
    ${_nvd_dir}/videodecoder.cpp)

nt_add_usermode_dll(msmpeg2vdec
    DEF msmpeg2vdec.def
    SOURCES
        annexb.cpp
        codecapi.cpp
        h264mft.cpp
        main.cpp
        remux.cpp
        swh264.cpp
        swh264deblock.cpp
        swh264entropy.cpp
        swh264inter.cpp
        swh264mb.cpp
        swh264recon.cpp
        swh264tables.cpp
        ${_nvd_sources})

# The shared decoder prints its diagnostics; inside a transform they go to the ReactX trace instead
set_source_files_properties(${_nvd_sources} PROPERTIES
    COMPILE_OPTIONS "/FI${CMAKE_CURRENT_SOURCE_DIR}/nvdtrace.hpp")

target_include_directories(msmpeg2vdec PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${_nvd_dir}")
target_link_libraries(msmpeg2vdec PRIVATE rxcommon rxcontainer mfplat mfuuid d3d11 dxguid ole32 uuid wmcodecdspuuid)

set_target_properties(msmpeg2vdec PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
