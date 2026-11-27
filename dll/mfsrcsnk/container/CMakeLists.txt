nt_add_usermode_lib(rxcontainer
    codecconfig.cpp
    isobmff.cpp)

target_include_directories(rxcontainer PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
