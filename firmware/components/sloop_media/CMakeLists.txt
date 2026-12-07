# sloop_media — 纯函数媒体编解码（5E-1 Task 3：WAV / IMA ADPCM / resample / normalize）。
# 无 IDF 依赖；host 门禁 scripts/media-test.sh 同源编译 src/*.c。
idf_component_register(
    SRCS "src/wav.c" "src/adpcm.c" "src/resample.c"
    INCLUDE_DIRS "include"
)
