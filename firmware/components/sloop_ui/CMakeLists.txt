# 上游生成表（TIME_MS_X10/CUTOFF_HZ/LFO_HZ_X100/LEVEL_DB_X10）的目录：knob_math.c
# 用它做与上游 param_format 同表同算法的显示格式化（host 单测 scripts/knob-test.sh
# 也引用同一目录）。表头由 scripts/host-test.sh（tools/gen_tables.py）生成；
# sloop_core 的构建本来就硬依赖它，这里给出同样明确的失败信息。
set(SLOOP_TABLES_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../third_party/sloop-fm1/build/gen")
if(NOT EXISTS "${SLOOP_TABLES_DIR}/felucca_tables.h")
    message(FATAL_ERROR "缺少 ${SLOOP_TABLES_DIR}/felucca_tables.h；先运行 scripts/host-test.sh（生成上游表头）")
endif()

idf_component_register(
    SRCS "src/ui.c" "src/input.c" "src/page_mixer.c" "src/knob.c" "src/knob_math.c"
         "src/page_layout.c"
         "src/sound_layout.c" "src/page_sound.c" "src/page_sound_picker.c"
         "src/page_params.c" "src/page_projects.c" "src/page_presets.c" "src/page_song.c"
         "src/page_dsyn.c" "src/dsyn_layout.c" "src/page_fm6p.c" "src/fm6_alg_layout.c"
         "src/page_fm6p_layout.c" "src/page_system.c" "src/page_tools.c"
         "src/page_device.c" "src/page_seq.c" "src/page_seq_roll.c" "src/page_seq_stepdlg.c"
         "src/song_editor.c" "src/page_sample.c"
         "src/page_seq_tools.c" "src/page_live.c" "src/view.c" "src/seq_notes.c"
         "src/pattern_model.c" "src/page_patterns.c"
         "src/page_recorder.c"
         "src/text_input.c"
         "src/shell_menu.c"
         "src/fonts/jbmono_14.c" "src/fonts/jbmono_20.c" "src/fonts/jbmono_28.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES espressif__m5stack_tab5 esp_lvgl_port esp_app_format sloop_state sloop_core
                  sloop_hal_tab5 tab5_keyboard freertos fm1_state sloop_sample sloop_fs sloop_media
                  sloop_patterns sloop_rec
)
target_include_directories(${COMPONENT_LIB} PRIVATE "${SLOOP_TABLES_DIR}")
# 5F-3：三档字体到 5F Task 9 才被页面引用；先强制链入，避免 --gc-sections 把
# 未被引用的字体段丢掉（app 体积增量与 map 里的 .rodata 证据以这里的链入为准）。
target_link_options(${COMPONENT_LIB} INTERFACE
    "-Wl,--undefined=jbmono_14" "-Wl,--undefined=jbmono_20" "-Wl,--undefined=jbmono_28")
