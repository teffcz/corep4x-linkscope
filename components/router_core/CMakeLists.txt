# Plain C with no ESP-IDF dependencies, so host_test/ can build it on a PC.
idf_component_register(SRCS "src/router_config.c"
                       INCLUDE_DIRS "include")
# Our tasks have stacks of 4 to 12 KB, and overflowing one restarts the device.
target_compile_options(${COMPONENT_LIB} PRIVATE -Werror=frame-larger-than=1024)
