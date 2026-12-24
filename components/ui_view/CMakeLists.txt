idf_component_register(SRCS "src/ui_view.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES link_analysis packet_gen router_core M5GFX)
# Our tasks have stacks of 4 to 12 KB, and overflowing one restarts the device.
target_compile_options(${COMPONENT_LIB} PRIVATE -Werror=frame-larger-than=1024)
