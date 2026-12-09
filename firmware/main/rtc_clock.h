/*
 * rtc_clock.h — Tab5 板载 RX8130CE 实时时钟（5E-6 Task 30）
 *
 * 只读：录音文件名需要本地时间（`+date` 的 YYYYMMDD-HHMMSS）。设备挂在 BSP 板载
 * I2C 总线（G31/G32，`bsp_i2c_get_handle()`，与 ES8388 / 触摸 / INA226 同总线），
 * 地址 0x32；不写任何寄存器（时间由用户在其他系统里设置，固件只取）。
 */
#ifndef APP_RTC_CLOCK_H
#define APP_RTC_CLOCK_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 读 RX8130CE 的 BCD 时间并做范围校验（含大小月）。成功填 0-based 语义的整数字段
 * （year 是完整公历年，mon 1..12，day 1..31，hour 0..23，min/sec 0..59）并返回 true；
 * I2C 失败、设备无应答或寄存器值越界（未初始化/掉电）返回 false，出参不动。 */
bool app_rtc_now(int *year, int *mon, int *day, int *hour, int *min, int *sec);

#ifdef __cplusplus
}
#endif

#endif /* APP_RTC_CLOCK_H */
