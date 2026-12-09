# sloop_patterns — MIDI pattern 库（5E-5 Task 22，ADR-016）。
# 服务层：SMF 纯函数来自 sloop_media，文件访问经 sloop_fs；页面不直接 include。
idf_component_register(
    SRCS "src/pattern_store.c" "src/pattern_name.c" "src/pattern_seed.c"
    INCLUDE_DIRS "include"
    REQUIRES sloop_media sloop_fs
    PRIV_REQUIRES heap log
)
