nt_add_usermode_lib(rxmfshared mfshared.cpp)

target_include_directories(rxmfshared PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(rxmfshared PUBLIC rxcommon mfplat.lib mfuuid ole32 propsys)
