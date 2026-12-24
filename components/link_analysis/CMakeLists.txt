# Plain C with no ESP-IDF dependencies, so host_test/ can build it on a PC.
idf_component_register(SRCS "src/link_monitor.c" "src/neighbor.c"
                       INCLUDE_DIRS "include")
