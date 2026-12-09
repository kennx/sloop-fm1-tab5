/*
 * rtc_clock.c — RX8130CE 时间读取（5E-6 Task 30）
 *
 * 寄存器（RX8130CE 寄存器手册）：0x10 秒 / 0x11 分 / 0x12 时 / 0x13 周 / 0x14 日 /
 * 0x15 月 / 0x16 年，全部 BCD；年 00..99 = 2000..2099。RX8130CE 的寄存器指针行为
 * 在手册里以「地址自动递增」描述，这里不依赖它：每个寄存器单独一笔「写指针 + 读 1 字节」
 * （与 INA226 的读法同口径），跨秒边界时整组重读一次。
 *
 * 与 power_sensor.c 同一总线、同一个 BSP 句柄；单设备句柄、20 ms 超时。只读，不写任何
 * 寄存器，也不碰 ES8388/触摸。失败（无应答 / 越界）返回 false，只在状态翻转时记一行日志，
 * 避免每秒一次的读取把串口刷满。
 */
#include "rtc_clock.h"

#include <stddef.h>
#include <stdint.h>

#include "bsp/m5stack_tab5.h"
#include "driver/i2c_master.h"
#include "esp_log.h"

#define RTC_I2C_ADDR 0x32
#define RTC_XFER_TIMEOUT_MS 20

#define RTC_REG_SEC 0x10
#define RTC_REG_MIN 0x11
#define RTC_REG_HOUR 0x12
#define RTC_REG_DAY 0x14
#define RTC_REG_MON 0x15
#define RTC_REG_YEAR 0x16

static const char *TAG = "rtc_clock";

static i2c_master_dev_handle_t s_dev;
static bool s_bad; /* 上一拍的状态：只在翻转时记日志 */

static esp_err_t dev_ensure(void)
{
    if (s_dev != NULL) return ESP_OK;
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = RTC_I2C_ADDR,
        .scl_speed_hz = 400000,
    };
    return i2c_master_bus_add_device(bsp_i2c_get_handle(), &cfg, &s_dev);
}

static esp_err_t read_reg(uint8_t reg, uint8_t *val)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, val, 1, RTC_XFER_TIMEOUT_MS);
}

static bool bcd(uint8_t raw, int *out)
{
    const uint8_t hi = (uint8_t)(raw >> 4), lo = (uint8_t)(raw & 0x0Fu);
    if (hi > 9u || lo > 9u) return false;
    *out = (int)hi * 10 + (int)lo;
    return true;
}

static int days_in_month(int year, int mon)
{
    static const uint8_t days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (mon < 1 || mon > 12) return 0;
    if (mon == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0)) return 29;
    return days[mon - 1];
}

/* 整组读一次；成功且范围有效才写 out。 */
static bool read_once(int out[6])
{
    uint8_t raw[7];
    const uint8_t regs[7] = {RTC_REG_SEC, RTC_REG_MIN, RTC_REG_HOUR, RTC_REG_DAY, RTC_REG_MON,
                             RTC_REG_YEAR, RTC_REG_SEC};
    for (size_t i = 0; i < 7; i++) {
        if (read_reg(regs[i], &raw[i]) != ESP_OK) return false;
    }

    int sec = 0, min = 0, hour = 0, day = 0, mon = 0, year = 0;
    if (!bcd((uint8_t)(raw[0] & 0x7Fu), &sec) || !bcd(raw[1], &min)) return false;
    if (raw[2] & 0x40u) {
        /* 12 小时制：bit5 = PM/AM，bit4..0 = 时（1..12）。 */
        int h12 = 0;
        if (!bcd((uint8_t)(raw[2] & 0x1Fu), &h12) || h12 < 1 || h12 > 12) return false;
        h12 %= 12;
        hour = (raw[2] & 0x20u) ? h12 + 12 : h12;
    } else if (!bcd((uint8_t)(raw[2] & 0x3Fu), &hour)) {
        return false;
    }
    if (!bcd((uint8_t)(raw[3] & 0x3Fu), &day) || !bcd((uint8_t)(raw[4] & 0x1Fu), &mon) ||
        !bcd(raw[5], &year)) {
        return false;
    }
    const int full_year = 2000 + year;
    if (mon < 1 || mon > 12 || day < 1 || day > days_in_month(full_year, mon) || hour > 23 ||
        min > 59 || sec > 59) {
        return false;
    }
    /* 跨秒边界：秒在两次读之间变了，整组值可能混了两个时刻，判失败让上层重读。 */
    if ((uint8_t)(raw[6] & 0x7Fu) != (uint8_t)(raw[0] & 0x7Fu)) return false;

    out[0] = full_year;
    out[1] = mon;
    out[2] = day;
    out[3] = hour;
    out[4] = min;
    out[5] = sec;
    return true;
}

bool app_rtc_now(int *year, int *mon, int *day, int *hour, int *min, int *sec)
{
    if (year == NULL || mon == NULL || day == NULL || hour == NULL || min == NULL || sec == NULL) {
        return false;
    }
    bool ok = dev_ensure() == ESP_OK;
    int t[6];
    if (ok) {
        /* 跨秒边界上 read_once 自检失败：再读一次；仍失败就是设备/数据问题。 */
        ok = read_once(t) || read_once(t);
    }
    if (ok != s_bad) {
        s_bad = !ok;
        if (!ok) {
            ESP_LOGW(TAG, "RX8130CE @0x%02X 无应答或时间无效（录音回退序号命名）", RTC_I2C_ADDR);
        } else {
            ESP_LOGI(TAG, "RX8130CE 时间有效: %04d-%02d-%02d %02d:%02d:%02d", t[0], t[1], t[2], t[3],
                     t[4], t[5]);
        }
    }
    if (!ok) return false;
    *year = t[0];
    *mon = t[1];
    *day = t[2];
    *hour = t[3];
    *min = t[4];
    *sec = t[5];
    return true;
}
