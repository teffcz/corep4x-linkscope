# Plain C with no ESP-IDF dependencies, so host_test/ can build it on a PC.
idf_component_register(SRCS "src/custom_gen.c" "src/device_list.c" "src/load_gen.c" "src/ping_check.c" "src/ping_frame.c" "src/port_stats.c"
                       INCLUDE_DIRS "include"
                       REQUIRES link_analysis)
# Our tasks have stacks of 4 to 12 KB, and overflowing one restarts the device.
target_compile_options(${COMPONENT_LIB} PRIVATE -Werror=frame-larger-than=1024)
