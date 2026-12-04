idf_component_register(SRCS "src/fm1_ctrl.c" "src/fm1_ctrl_payload.c" "src/fm1_ctrl_task.c" INCLUDE_DIRS "include"
                   PRIV_REQUIRES freertos usb_fm1 editor_proto)
