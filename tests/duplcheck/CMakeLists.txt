nt_add_console_exe(duplcheck main.cpp)
target_link_libraries(duplcheck PRIVATE dxguid)
add_dependencies(duplcheck d3d11 dxgi)
