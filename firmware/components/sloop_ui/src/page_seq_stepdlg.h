#pragma once

#include "page_seq_internal.h"

void page_seq_stepdlg_reset(void);
seq_hit_t page_seq_stepdlg_hit(int32_t x, int32_t y);
uint8_t page_seq_stepdlg_action(const seq_hit_t *h, sloop_tap_result_t *out);
void page_seq_stepdlg_draw(lv_layer_t *layer, const lv_area_t *v, uint8_t dialog);
bool page_seq_stepdlg_refresh(uint8_t track, uint8_t step);
void page_seq_stepdlg_commit(void);
void page_seq_stepdlg_tick(uint8_t track);
bool page_seq_stepdlg_expired(uint8_t track, bool companion, bool valid, uint8_t len);
uint8_t page_seq_stepdlg_step(void);
void page_seq_stepdlg_move(int8_t delta);
void page_seq_stepdlg_cancel(void);
