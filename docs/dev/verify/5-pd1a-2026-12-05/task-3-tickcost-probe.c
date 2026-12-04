/* 临时探针（未提交）：量 page_seq_update 每拍整轨读的耗时，100 拍一组打 min/avg/max。
 * 用法：包住读循环 → `const int64_t t0 = esp_timer_get_time();` … 循环 … 下面的块。
 * 读数见 task-3-tickcost.log；提交前删除。 */
{
    static int32_t n, mn = INT32_MAX, mx, sum;
    const int32_t us = (int32_t)(esp_timer_get_time() - t0);
    n++; sum += us; if (us < mn) mn = us; if (us > mx) mx = us;
    if (n >= 100) {
        ESP_LOGI("SEQCOST", "ticks=100 len=%u valid=%d drum=%d read64_us min=%ld avg=%ld max=%ld",
                 (unsigned)len, (int)key.valid, (int)key.drum, (long)mn, (long)(sum / n), (long)mx);
        n = 0; mn = INT32_MAX; mx = 0; sum = 0;
    }
}
