/* SONG 读口的执行端分叉 host 单测（5D-3 复审）：sloop_ui_song_{config,valid,busy,rc,refresh}
 * 在 LOCAL 只读存储、在 COMPANION 只读 fm1_state，互不串线。view.c 用 -DHOST_TEST 编译
 * （互斥空实现），其余函数由 --gc-sections 丢弃，只为这几个 getter 提供替身。 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "fm1_state_task.h"
#include "sloop_state.h"
#include "sloop_store.h"
#include "view.h"

static app_mode_t g_mode;
static esp_err_t g_store_rc;
static sloop_song_config_t g_store_cfg;
static int g_store_calls;
static int g_copy_calls;
static int g_refresh_calls;
static bool g_copy_ok;
static bool g_busy;
static uint8_t g_rc;

app_mode_t state_mode(void) { return g_mode; }

esp_err_t sloop_store_song_get(sloop_song_config_t *out)
{
    g_store_calls++;
    if (g_store_rc != ESP_OK || out == NULL) return g_store_rc != ESP_OK ? g_store_rc : ESP_ERR_INVALID_ARG;
    *out = g_store_cfg;
    return ESP_OK;
}

bool fm1_state_task_song_copy(sloop_song_config_t *out)
{
    g_copy_calls++;
    if (!g_copy_ok || out == NULL) return false;
    *out = g_store_cfg; /* 两个源的 fixture 分开设置时也能用同一个字段 */
    return true;
}

bool fm1_state_task_song_busy(void) { return g_busy; }
uint8_t fm1_state_task_song_rc(void) { return g_rc; }
void fm1_state_task_song_refresh(void) { g_refresh_calls++; }

static int g_fail;
static int g_case;

#define CHECK(expr)                                                                  \
    do {                                                                             \
        if (!(expr)) {                                                               \
            printf("  FAIL k=%d %s:%d: %s\n", g_case, __func__, __LINE__, #expr);   \
            g_fail++;                                                                \
        }                                                                            \
    } while (0)

static void reset(void)
{
    g_mode = APP_MODE_LOCAL;
    g_store_rc = ESP_OK;
    g_store_calls = g_copy_calls = g_refresh_calls = 0;
    g_copy_ok = true;
    g_busy = false;
    g_rc = 0;
    memset(&g_store_cfg, 0, sizeof g_store_cfg);
    g_store_cfg.count = 3;
    g_store_cfg.loop = 1;
    g_store_cfg.entry[0] = (sloop_song_entry_t){2, 8};
}

static void case_local(void)
{
    sloop_song_config_t cfg;
    reset();
    g_mode = APP_MODE_LOCAL;
    CHECK(sloop_ui_companion() == false);
    CHECK(sloop_ui_song_config(&cfg));
    CHECK(g_store_calls == 1 && g_copy_calls == 0);
    CHECK(cfg.count == 3 && cfg.loop == 1 && cfg.entry[0].scene == 2 && cfg.entry[0].bars == 8);
    CHECK(sloop_ui_song_valid());
    /* LOCAL 不读 FM-1 状态：busy/rc 恒为否/0 */
    g_busy = true;
    g_rc = 5;
    CHECK(!sloop_ui_song_busy());
    CHECK(sloop_ui_song_rc() == 0);
    sloop_ui_song_refresh();
    CHECK(g_refresh_calls == 0);

    g_store_rc = ESP_ERR_INVALID_STATE;
    CHECK(!sloop_ui_song_config(&cfg));
    CHECK(!sloop_ui_song_valid());
    CHECK(g_copy_calls == 0);
}

static void case_companion(void)
{
    sloop_song_config_t cfg;
    reset();
    g_mode = APP_MODE_COMPANION;
    CHECK(sloop_ui_companion());
    CHECK(sloop_ui_song_config(&cfg));
    CHECK(g_copy_calls == 1 && g_store_calls == 0);
    CHECK(cfg.count == 3);
    CHECK(sloop_ui_song_valid());

    g_copy_ok = false;
    CHECK(!sloop_ui_song_config(&cfg));
    CHECK(!sloop_ui_song_valid());

    g_copy_ok = true;
    g_busy = true;
    g_rc = 4;
    CHECK(sloop_ui_song_busy());
    CHECK(sloop_ui_song_rc() == 4);
    sloop_ui_song_refresh();
    CHECK(g_refresh_calls == 1);
}

int main(void)
{
    sloop_ui_view_init();
    case_local();
    g_case = 1;
    case_companion();
    if (g_fail != 0) {
        printf("view test: %d failed\n", g_fail);
        return 1;
    }
    printf("view test: 2 passed, 0 failed\n");
    return 0;
}
