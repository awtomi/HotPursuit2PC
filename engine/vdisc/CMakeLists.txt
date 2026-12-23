# Virtual disc: the ROM folder as disc sectors (our code, C++20 like hp2core). A directory of its own because the
# native game links it: it must exist without the Play! source that the rest of engine/ needs.
add_library(hp2vdisc STATIC virtual_disc.cpp virtual_disc.h)
target_include_directories(hp2vdisc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(hp2vdisc PRIVATE hp2_build_flags hp2core)   # hp2core: converter/
