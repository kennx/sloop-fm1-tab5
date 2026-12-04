idf_component_register(SRCS "src/fm1_state.c" "src/fm1_state_task.c" "src/fm1_draft.c" INCLUDE_DIRS "include"
                   REQUIRES editor_proto PRIV_REQUIRES freertos usb_fm1 log heap esp_timer)
