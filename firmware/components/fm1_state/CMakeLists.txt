idf_component_register(SRCS "src/fm1_state.c" "src/fm1_state_task.c" "src/fm1_draft.c" "src/fm1_song.c" "src/fm1_smp.c" "src/fm1_dsyn.c" "src/fm1_fm6.c"
                   INCLUDE_DIRS "include"
                   REQUIRES editor_proto fm1_ctrl sloop_core
                   PRIV_REQUIRES freertos usb_fm1 log heap esp_timer)
