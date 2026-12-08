# sloop_sample — 采样源模型 + 异步导入 job（5E-2 Task 8）。
# 服务层组件：依赖媒体编解码、文件系统与本地存储；页面不直接 include。
idf_component_register(
    SRCS "src/sample_source.c" "src/sample_job.c"
    INCLUDE_DIRS "include"
    REQUIRES sloop_media sloop_fs sloop_core sloop_state fm1_state
    PRIV_REQUIRES freertos heap log
)
