#pragma once

#include <stdint.h>

#include "sloop_ui.h"

const char *sloop_ui_seq_lane_name(uint8_t lane);
void sloop_ui_step_tool(uint8_t tool);
void sloop_ui_step_erase(uint8_t pitch_class);
