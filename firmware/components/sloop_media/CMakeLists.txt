# sloop_media — 纯函数媒体编解码（5E-1：WAV / IMA ADPCM / resample / normalize；
# 5E-2 Task 7：Chop / 采样槽组装；5E-5 Task 22：SMF pattern 交换；
# 5E-6 Task 27：压限器 / 频谱 / WAV 头写出）。无 IDF 依赖；
# host 门禁 scripts/media-test.sh 同源编译。
idf_component_register(
    SRCS "src/wav.c" "src/adpcm.c" "src/resample.c" "src/chop.c" "src/slot.c" "src/smf.c"
         "src/dyn.c" "src/spec.c" "src/wav_write.c"
    INCLUDE_DIRS "include"
)
