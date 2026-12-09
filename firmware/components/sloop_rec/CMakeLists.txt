# sloop_rec — FM-1 UAC1 采集环 + 监听混音 + 录音服务（5E-6）。
# 唯一 UAC 打开路径：usb_fm1 已装 USB Host Library，本组件只装 UAC 类驱动。
idf_component_register(
    SRCS "src/sloop_rec.c" "src/uac.c" "src/ring.c" "src/src.c" "src/name.c" "src/writer.c"
    INCLUDE_DIRS "include"
    REQUIRES sloop_media
    PRIV_REQUIRES espressif__usb_host_uac usb usb_fm1 freertos heap log esp_timer
                  sloop_fs esp_rom
)
