file(GLOB _mfplatcheck_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)

nt_add_console_exe(mfplatcheck ${_mfplatcheck_sources})

# Both are delay loaded so that -runtime picks which copy the calls reach
target_link_libraries(mfplatcheck PRIVATE mfplat.lib rtworkq.lib mfuuid strmiids dxguid ole32 oleaut32 propsys shlwapi
                      d3d11 dxgi delayimp)
target_link_options(mfplatcheck PRIVATE /DELAYLOAD:mfplat.dll /DELAYLOAD:rtworkq.dll)
add_dependencies(mfplatcheck rxmfplat rxrtworkq)
