# Every source of the directory, so the parts of the module can come and go without touching this file
file(GLOB _mfplat_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)

# The target keeps a name of its own so that "mfplat" elsewhere still means the SDK import library
nt_add_usermode_dll(rxmfplat
    DEF mfplat.def
    SOURCES ${_mfplat_sources})

target_link_libraries(rxmfplat PRIVATE rxcommon rxrtworkq ole32 oleaut32 propsys shlwapi advapi32 mfuuid strmiids dxguid uuid bcrypt runtimeobject)

set_target_properties(rxmfplat PROPERTIES
    OUTPUT_NAME mfplat
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/reactx")
