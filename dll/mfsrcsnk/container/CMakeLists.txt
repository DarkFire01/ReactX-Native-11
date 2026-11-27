nt_add_usermode_lib(rxcontainer
    av1syntax.cpp
    codecconfig.cpp
    isobmff.cpp)

target_include_directories(rxcontainer PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
