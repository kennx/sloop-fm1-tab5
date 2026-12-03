idf_component_register(SRCS "src/usb_fm1.c" "src/midi_stream.c" "src/fm1_session.c" INCLUDE_DIRS "include" REQUIRES editor_proto PRIV_REQUIRES usb log freertos esp_timer heap espressif__m5stack_tab5)
