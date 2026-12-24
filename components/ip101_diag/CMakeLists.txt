idf_component_register(SRCS "src/ip101_diag.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_eth link_analysis)
# Our tasks have stacks of 4 to 12 KB, and overflowing one restarts the device.
target_compile_options(${COMPONENT_LIB} PRIVATE -Werror=frame-larger-than=1024)
