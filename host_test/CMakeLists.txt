# PC build of the diagnosis logic and the screens. Needs SDL2 headers (libsdl2-dev) for M5GFX.
#   cmake -S host_test -B host_test/build && cmake --build host_test/build -j && ctest --test-dir host_test/build
cmake_minimum_required(VERSION 3.22)
project(linkscope_host C CXX)
enable_testing()
set(CMAKE_CXX_STANDARD 17)
set(ROOT ${CMAKE_CURRENT_LIST_DIR}/..)

add_library(link_analysis ${ROOT}/components/link_analysis/src/link_monitor.c
                          ${ROOT}/components/link_analysis/src/neighbor.c)
target_include_directories(link_analysis PUBLIC ${ROOT}/components/link_analysis/include)
target_compile_options(link_analysis PUBLIC -Wall -Wextra -fsanitize=address,undefined)
target_link_options(link_analysis PUBLIC -fsanitize=address,undefined)

add_executable(test_analysis test_analysis.c)
target_link_libraries(test_analysis link_analysis)
add_test(NAME analysis COMMAND test_analysis)

# idf.py build downloads M5GFX here
set(M5GFX_DIR ${ROOT}/managed_components/M5GFX CACHE PATH "M5GFX checkout")
if(EXISTS ${M5GFX_DIR}/src/M5GFX.h)
    find_package(SDL2 REQUIRED)
    file(GLOB_RECURSE M5GFX_SRCS ${M5GFX_DIR}/src/*.c ${M5GFX_DIR}/src/*.cpp)
    add_library(m5gfx STATIC ${M5GFX_SRCS})
    target_include_directories(m5gfx PUBLIC ${M5GFX_DIR}/src ${SDL2_INCLUDE_DIRS})
    target_link_libraries(m5gfx PUBLIC SDL2::SDL2)
    target_compile_options(m5gfx PRIVATE -w)

    add_executable(render_screens render_screens.cpp ${ROOT}/components/ui_view/src/ui_view.cpp)
    target_include_directories(render_screens PRIVATE ${ROOT}/components/ui_view/include)
    target_link_libraries(render_screens link_analysis m5gfx)
    add_test(NAME screens COMMAND render_screens ${CMAKE_BINARY_DIR})
else()
    message(STATUS "M5GFX not found at ${M5GFX_DIR}: skipping screen rendering")
endif()
