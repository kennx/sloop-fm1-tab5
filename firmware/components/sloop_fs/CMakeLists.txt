idf_component_register(
    SRCS "src/sloop_fs.c"
    INCLUDE_DIRS "include"
    REQUIRES fatfs
    PRIV_REQUIRES esp_partition esp_timer espressif__m5stack_tab5 heap log
)
