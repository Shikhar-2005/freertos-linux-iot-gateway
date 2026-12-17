/*
 * task_ui.c - the 240x320 LCD dashboard and touch screen.
 *
 * Three screens (tap the screen, press the blue button, use the ESP32 remote,
 * or click in the web dashboard to switch):
 *   GRAPH - scrolling trace of the X/Y/Z angular rate
 *   TILT  - bubble level + compass needle from the integrated angles
 *   STATS - live FreeRTOS task table, CPU load, heap, link counters
 *
 * The UI runs at low priority: if the CPU gets busy, the screen slows down
 * but the sensor keeps its exact timing. That is the whole point of priorities.
 */
#include "main.h"
#include "stm32f429i_discovery_lcd.h"
#include "stm32f429i_discovery_ts.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

#define W 240
#define H 320
#define HEADER_H 28
#define FOOTER_Y 296
#define BODY_Y   (HEADER_H + 2)
#define BODY_H   (FOOTER_Y - BODY_Y - 2)

#define C_BG     LCD_COLOR_BLACK
#define C_PANEL  0xFF1E2A3A
#define C_TEXT   LCD_COLOR_WHITE
#define C_DIM    0xFF8090A0
#define C_X      0xFFFF5050
#define C_Y      0xFF50FF70
#define C_Z      0xFF50A0FF
#define C_ACCENT 0xFFFFB000

static const char *mode_names[LIN_MODE_COUNT] = { "GRAPH", "TILT", "STATS" };

/* Called from main() BEFORE the scheduler starts: the LCD init shares SPI5 with
 * the gyroscope, so we do it while nothing else can touch the bus. */
void ui_hw_init(void)
{
    BSP_LCD_Init();
    BSP_LCD_LayerDefaultInit(1, LCD_FRAME_BUFFER);   /* frame buffer lives in the 8 MB SDRAM */
    BSP_LCD_SelectLayer(1);
    BSP_LCD_DisplayOn();
    BSP_LCD_Clear(C_BG);
    BSP_TS_Init(W, H);
}

static void text(uint16_t x, uint16_t y, sFONT *f, uint32_t fg, uint32_t bg, const char *s)
{
    BSP_LCD_SetFont(f);
    BSP_LCD_SetTextColor(fg);
    BSP_LCD_SetBackColor(bg);
    BSP_LCD_DisplayStringAt(x, y, (uint8_t *)s, LEFT_MODE);
}

static void fill(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint32_t c)
{
    BSP_LCD_SetTextColor(c);
    BSP_LCD_FillRect(x, y, w, h);
}

/* print a value given in tenths as "-12.3" without needing printf float support */
static void fmt_tenths(char *out, size_t n, int v)
{
    int a = v < 0 ? -v : v;
    snprintf(out, n, "%s%d.%d", v < 0 ? "-" : "", a / 10, a % 10);
}

/* ---------------- header & footer ---------------- */
static void draw_dot(uint16_t x, const char *label, int on)
{
    BSP_LCD_SetTextColor(on ? LCD_COLOR_GREEN : 0xFF603030);
    BSP_LCD_FillCircle(x, 14, 5);
    text(x + 7, 8, &Font12, C_TEXT, C_PANEL, label);
}

static void draw_header(uint8_t mode, const lin_bridge_stat_t *b)
{
    fill(0, 0, W, HEADER_H, C_PANEL);
    text(4, 6, &Font16, C_ACCENT, C_PANEL, mode_names[mode]);
    draw_dot(110, "W", b->wifi);
    draw_dot(150, "M", b->mqtt);
    draw_dot(190, "R", b->remote);
}

static void draw_footer(void)
{
    char line[40];
    state_lock();
    unsigned rate = g_state.rate_hz, cpu = g_state.cpu_load, rx = g_state.rx_frames, err = g_state.rx_errors;
    state_unlock();
    snprintf(line, sizeof line, "%3uHz cpu%3u%% rx%5u e%u   ", rate, cpu, rx, err);
    text(2, FOOTER_Y + 8, &Font12, C_DIM, C_BG, line);
}

/* ---------------- GRAPH screen ---------------- */
#define G_TOP   (BODY_Y + 20)
#define G_H     (BODY_H - 22)
#define G_MID   (G_TOP + G_H / 2)
static uint16_t g_x;
static int16_t  g_prev[3];

static int16_t graph_y(int16_t tenths)
{
    /* +-250 deg/s maps to the full graph height */
    int32_t y = G_MID - ((int32_t)tenths * (G_H / 2)) / 2500;
    if (y < G_TOP) y = G_TOP;
    if (y > G_TOP + G_H - 1) y = G_TOP + G_H - 1;
    return (int16_t)y;
}

static void graph_enter(void)
{
    fill(0, BODY_Y, W, BODY_H, C_BG);
    text(4,   BODY_Y + 4, &Font12, C_X, C_BG, "X");
    text(84,  BODY_Y + 4, &Font12, C_Y, C_BG, "Y");
    text(164, BODY_Y + 4, &Font12, C_Z, C_BG, "Z");
    g_x = 0;
    g_prev[0] = g_prev[1] = g_prev[2] = G_MID;
}

static void graph_vline(uint16_t x, int16_t a, int16_t b, uint32_t c)
{
    if (a > b) { int16_t t = a; a = b; b = t; }
    BSP_LCD_SetTextColor(c);
    BSP_LCD_DrawVLine(x, a, (uint16_t)(b - a + 1));
}

static void graph_update(void)
{
    gyro_sample_t s;
    int got = 0;
    /* drain everything the sensor produced since last frame */
    while (xQueueReceive(q_samples, &s, 0) == pdTRUE) {
        got = 1;
        /* erase a few columns ahead: a "sweep" display, no full-screen redraw needed */
        uint16_t clear_x = (uint16_t)((g_x + 1) % W);
        uint16_t cw = (uint16_t)((clear_x + 4 <= W) ? 4 : W - clear_x);
        fill(clear_x, G_TOP, cw, G_H, C_BG);
        BSP_LCD_SetTextColor(0xFF303030);
        BSP_LCD_DrawPixel(g_x, G_MID, 0xFF404040);

        int16_t v[3] = { s.gx, s.gy, s.gz };
        uint32_t col[3] = { C_X, C_Y, C_Z };
        for (int i = 0; i < 3; i++) {
            int16_t y = graph_y(v[i]);
            graph_vline(g_x, g_x == 0 ? y : g_prev[i], y, col[i]);
            g_prev[i] = y;
        }
        g_x = (uint16_t)((g_x + 1) % W);
    }
    if (!got) return;

    char a[12], line[24];
    int16_t v[3] = { s.gx, s.gy, s.gz };
    uint32_t col[3] = { C_X, C_Y, C_Z };
    for (int i = 0; i < 3; i++) {
        fmt_tenths(a, sizeof a, v[i]);
        snprintf(line, sizeof line, "%-7s", a);
        text((uint16_t)(14 + 80 * i), BODY_Y + 4, &Font12, col[i], C_BG, line);
    }
}

/* ---------------- TILT screen ---------------- */
#define T_CX 120
#define T_CY (BODY_Y + 120)
#define T_R  95
static int16_t t_bx = T_CX, t_by = T_CY, t_nx = T_CX, t_ny = T_CY;

static void tilt_frame(void)
{
    BSP_LCD_SetTextColor(C_DIM);
    BSP_LCD_DrawCircle(T_CX, T_CY, T_R);
    BSP_LCD_DrawCircle(T_CX, T_CY, T_R / 2);
    BSP_LCD_DrawHLine(T_CX - T_R, T_CY, 2 * T_R);
    BSP_LCD_DrawVLine(T_CX, T_CY - T_R, 2 * T_R);
}

static void tilt_enter(void)
{
    fill(0, BODY_Y, W, BODY_H, C_BG);
    tilt_frame();
    t_bx = t_nx = T_CX; t_by = t_ny = T_CY;
}

static void tilt_update(void)
{
    gyro_sample_t s;
    while (xQueueReceive(q_samples, &s, 0) == pdTRUE) { }   /* keep the queue empty */

    state_lock();
    float ax = g_state.ax, ay = g_state.ay, az = g_state.az;
    state_unlock();

    /* erase previous bubble and needle */
    BSP_LCD_SetTextColor(C_BG);
    BSP_LCD_FillCircle(t_bx, t_by, 11);
    BSP_LCD_DrawLine(T_CX, T_CY, t_nx, t_ny);
    tilt_frame();

    /* bubble: 1 px per 0.5 degree, clamped inside the ring */
    float dx = ay * 2.f, dy = -ax * 2.f;
    float r = sqrtf(dx * dx + dy * dy), lim = T_R - 13;
    if (r > lim) { dx *= lim / r; dy *= lim / r; }
    t_bx = (int16_t)(T_CX + dx); t_by = (int16_t)(T_CY + dy);

    /* needle: yaw (Z) angle */
    float rad = az * 3.14159265f / 180.f;
    t_nx = (int16_t)(T_CX + sinf(rad) * (T_R - 4));
    t_ny = (int16_t)(T_CY - cosf(rad) * (T_R - 4));

    BSP_LCD_SetTextColor(C_ACCENT);
    BSP_LCD_DrawLine(T_CX, T_CY, t_nx, t_ny);
    BSP_LCD_SetTextColor(C_Y);
    BSP_LCD_FillCircle(t_bx, t_by, 10);

    char a[12], b[12], c[12], line[40];
    fmt_tenths(a, sizeof a, (int)(ax * 10)); fmt_tenths(b, sizeof b, (int)(ay * 10)); fmt_tenths(c, sizeof c, (int)(az * 10));
    snprintf(line, sizeof line, "X%-6s Y%-6s Z%-6s", a, b, c);
    text(4, BODY_Y + 2 * T_R + 40, &Font12, C_TEXT, C_BG, line);
    text(4, BODY_Y + 2 * T_R + 56, &Font12, C_DIM, C_BG, "angles drift: tap Zero on web/remote");
}

/* ---------------- STATS screen ---------------- */
static void stats_enter(void) { fill(0, BODY_Y, W, BODY_H, C_BG); }

static void stats_update(void)
{
    gyro_sample_t s;
    while (xQueueReceive(q_samples, &s, 0) == pdTRUE) { }

    static TickType_t last;
    if (xTaskGetTickCount() - last < pdMS_TO_TICKS(500)) return;
    last = xTaskGetTickCount();

    TaskStatus_t ts[10];
    UBaseType_t n = uxTaskGetSystemState(ts, 10, NULL);
    static const char st[] = "RrBSD";   /* Running ready Blocked Suspended Deleted */

    char line[40];
    uint16_t y = BODY_Y + 4;
    text(4, y, &Font12, C_ACCENT, C_BG, "task       st pri stack-free");
    y += 14;
    for (UBaseType_t i = 0; i < n && y < FOOTER_Y - 100; i++, y += 13) {
        snprintf(line, sizeof line, "%-10s %c  %u   %4u words   ",
                 ts[i].pcTaskName, st[ts[i].eCurrentState < 5 ? ts[i].eCurrentState : 4],
                 (unsigned)ts[i].uxCurrentPriority, (unsigned)ts[i].usStackHighWaterMark);
        text(4, y, &Font12, C_TEXT, C_BG, line);
    }

    state_lock();
    app_state_t c = g_state;
    state_unlock();

    y = FOOTER_Y - 92;
    snprintf(line, sizeof line, "CPU load   %3u%%       ", c.cpu_load);                    text(4, y, &Font12, C_TEXT, C_BG, line); y += 14;
    snprintf(line, sizeof line, "heap free  %lu (min %lu)  ", c.free_heap, c.min_free_heap); text(4, y, &Font12, C_TEXT, C_BG, line); y += 14;
    snprintf(line, sizeof line, "uptime     %lu s       ", (unsigned long)(xTaskGetTickCount() / configTICK_RATE_HZ)); text(4, y, &Font12, C_TEXT, C_BG, line); y += 14;
    snprintf(line, sizeof line, "gyro       %s id 0x%02X  ", c.gyro_ok ? "ok" : "FAIL", c.gyro_id); text(4, y, &Font12, C_TEXT, C_BG, line); y += 14;
    snprintf(line, sizeof line, "uart tx %lu rx %u err %u   ", c.tx_frames, c.rx_frames, c.rx_errors); text(4, y, &Font12, C_TEXT, C_BG, line); y += 14;
    snprintf(line, sizeof line, "wifi rssi  %d dBm      ", c.bridge.wifi ? c.bridge.rssi : 0); text(4, y, &Font12, C_TEXT, C_BG, line);
}

/* ---------------- the task ---------------- */
void task_ui(void *arg)
{
    (void)arg;
    uint8_t shown_mode = 0xFF;
    lin_bridge_stat_t shown_bridge = { 0xFF, 0xFF, 0xFF, 0 };
    uint8_t was_touched = 0;
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(40));       /* ~25 frames per second */

        uint32_t note = 0;
        xTaskNotifyWait(0, UINT32_MAX, &note, 0);

        state_lock();
        uint8_t mode = g_state.mode;
        lin_bridge_stat_t b = g_state.bridge;
        state_unlock();

        if (mode != shown_mode || (note & NOTIFY_UI_REDRAW)) {
            shown_mode = mode;
            draw_header(mode, &b);
            shown_bridge = b;
            if (mode == LIN_MODE_GRAPH) graph_enter();
            else if (mode == LIN_MODE_TILT) tilt_enter();
            else stats_enter();
        }
        if (memcmp(&b, &shown_bridge, 3) != 0) { draw_header(mode, &b); shown_bridge = b; }

        if (mode == LIN_MODE_GRAPH) graph_update();
        else if (mode == LIN_MODE_TILT) tilt_update();
        else stats_update();

        draw_footer();

        /* tap anywhere = next screen (edge-triggered) */
        TS_StateTypeDef t;
        BSP_TS_GetState(&t);
        if (t.TouchDetected && !was_touched) {
            app_set_mode(LIN_MODE_NEXT);
            lin_event_t ev = { LIN_EV_TOUCH, 1 };
            comms_send(LIN_T_EVENT, &ev, sizeof ev);
        }
        was_touched = t.TouchDetected ? 1 : 0;

        xEventGroupSetBits(eg_alive, ALIVE_UI);
    }
}
