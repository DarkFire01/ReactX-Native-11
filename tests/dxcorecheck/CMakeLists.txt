nt_add_console_exe(dxcorecheck main.cpp)
target_link_libraries(dxcorecheck PRIVATE dxguid)

# IDXCoreAdapterFactory2 is newer than the installed SDK headers
target_include_directories(dxcorecheck BEFORE PRIVATE ${CMAKE_SOURCE_DIR}/third_party/include)
