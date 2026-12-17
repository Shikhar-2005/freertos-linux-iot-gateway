/*
 * lin_proto.h - the wire protocol shared by every device in the project.
 *
 *   STM32 hub  <== UART (binary frames below) ==>  ESP32 bridge
 *   ESP32 bridge <== ESP-NOW (lin_espnow_* below) ==> ESP32 remote
 *   ESP32 bridge <== MQTT (JSON, see PROTOCOL.md) ==> Linux gateway
 *
 * This one header is compiled into the STM32 firmware AND both ESP32
 * firmwares, so the two sides of every link can never disagree.
 *
 * UART frame layout (little-endian):
 *
 *   +------+------+------+-----+-----------------+---------+
 *   | 0xAA | 0x55 | type | len | payload[len]    | crc16   |
 *   +------+------+------+-----+-----------------+---------+
 *     sync   sync    1B    1B     0..LIN_MAX_PAYLOAD   2B
 *
 *   crc16 = CRC-16/CCITT-FALSE over [type, len, payload...]
 */
#ifndef LIN_PROTO_H
#define LIN_PROTO_H

#include <stdint.h>
#include <stddef.h>

#define LIN_SYNC0        0xAAu
#define LIN_SYNC1        0x55u
#define LIN_MAX_PAYLOAD  64u
#define LIN_FRAME_OVERHEAD 6u  /* 2 sync + type + len + 2 crc */
#define LIN_UART_BAUD    115200u

/* ---------------- frame types ---------------- */
enum {
    /* hub -> bridge */
    LIN_T_TELEMETRY   = 0x01,
    LIN_T_EVENT       = 0x02,

    /* bridge -> hub */
    LIN_T_CMD_RATE    = 0x10, /* payload: lin_cmd_rate_t  */
    LIN_T_CMD_LED     = 0x11, /* payload: lin_cmd_led_t   */
    LIN_T_CMD_MODE    = 0x12, /* payload: lin_cmd_mode_t  */
    LIN_T_CMD_ZERO    = 0x13, /* payload: none            */
    LIN_T_BRIDGE_STAT = 0x20, /* payload: lin_bridge_stat_t */
};

/* UI screens on the hub LCD */
enum { LIN_MODE_GRAPH = 0, LIN_MODE_TILT = 1, LIN_MODE_STATS = 2, LIN_MODE_COUNT = 3 };

/* events reported by the hub */
enum { LIN_EV_BUTTON = 1, LIN_EV_TOUCH = 2, LIN_EV_BOOT = 3 };

/* LED command states */
enum { LIN_LED_OFF = 0, LIN_LED_ON = 1, LIN_LED_TOGGLE = 2 };

#if defined(__GNUC__)
#define LIN_PACKED __attribute__((packed))
#else
#define LIN_PACKED
#endif

typedef struct LIN_PACKED {
    uint32_t seq;          /* increments every telemetry frame        */
    uint32_t uptime_ms;    /* hub uptime                              */
    int16_t  gx, gy, gz;   /* angular rate, units of 0.1 deg/s        */
    int16_t  ax, ay, az;   /* integrated angle, units of 0.1 deg      */
    uint16_t rate_hz;      /* current sensor sample rate              */
    uint8_t  mode;         /* LIN_MODE_*                              */
    uint8_t  led;          /* bit0 = green LED, bit1 = red LED        */
    uint8_t  cpu_load;     /* percent, 0..100                         */
    uint8_t  task_count;   /* number of FreeRTOS tasks                */
    uint32_t free_heap;    /* FreeRTOS heap bytes free                */
    uint16_t rx_frames;    /* good frames received from bridge        */
    uint16_t rx_errors;    /* bad CRC / framing errors                */
} lin_telemetry_t;

typedef struct LIN_PACKED {
    uint8_t  kind;         /* LIN_EV_*                                */
    uint8_t  value;
} lin_event_t;

typedef struct LIN_PACKED { uint16_t hz; } lin_cmd_rate_t;
typedef struct LIN_PACKED { uint8_t led; uint8_t state; } lin_cmd_led_t;  /* led: 0 green, 1 red */
typedef struct LIN_PACKED { uint8_t mode; } lin_cmd_mode_t;               /* 0xFF = next mode  */

typedef struct LIN_PACKED {
    uint8_t wifi;          /* 1 = connected to access point           */
    uint8_t mqtt;          /* 1 = connected to the Linux broker       */
    uint8_t remote;        /* 1 = remote node heard recently          */
    int8_t  rssi;          /* Wi-Fi signal strength, dBm              */
} lin_bridge_stat_t;

#define LIN_MODE_NEXT 0xFFu
#define LIN_RATE_MIN  1u
#define LIN_RATE_MAX  200u

/* ---------------- ESP-NOW (bridge <-> remote) ---------------- */
#define LIN_ESPNOW_BEACON_MAGIC 0x4E494C42u /* "BLIN" */
#define LIN_ESPNOW_REMOTE_MAGIC 0x4E494C52u /* "RLIN" */

typedef struct LIN_PACKED {
    uint32_t magic;        /* LIN_ESPNOW_BEACON_MAGIC                 */
    uint8_t  channel;      /* Wi-Fi channel the bridge is on          */
    uint8_t  mqtt;         /* gateway reachable                       */
    uint8_t  hub_mode;     /* echo of the hub's current screen        */
    uint8_t  hub_led;      /* echo of the hub's LEDs                  */
} lin_espnow_beacon_t;

enum { LIN_REMOTE_HEARTBEAT = 0, LIN_REMOTE_NEXT_MODE = 1, LIN_REMOTE_TOGGLE_LED = 2, LIN_REMOTE_ZERO = 3 };

typedef struct LIN_PACKED {
    uint32_t magic;        /* LIN_ESPNOW_REMOTE_MAGIC                 */
    uint16_t seq;
    uint8_t  action;       /* LIN_REMOTE_*                            */
    uint8_t  pad;          /* which touch pad / button fired          */
} lin_espnow_remote_t;

/* ---------------- helpers (header-only) ---------------- */
static inline uint16_t lin_crc16(const uint8_t *d, size_t n)
{
    uint16_t crc = 0xFFFF;
    while (n--) {
        crc ^= (uint16_t)(*d++) << 8;
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

/* Build a frame into out (size >= len + LIN_FRAME_OVERHEAD). Returns total bytes. */
static inline size_t lin_frame_build(uint8_t *out, uint8_t type, const void *payload, uint8_t len)
{
    out[0] = LIN_SYNC0; out[1] = LIN_SYNC1; out[2] = type; out[3] = len;
    for (uint8_t i = 0; i < len; i++) out[4 + i] = ((const uint8_t *)payload)[i];
    uint16_t crc = lin_crc16(&out[2], (size_t)len + 2);
    out[4 + len] = (uint8_t)(crc & 0xFF);
    out[5 + len] = (uint8_t)(crc >> 8);
    return (size_t)len + LIN_FRAME_OVERHEAD;
}

/* Byte-at-a-time frame parser: a small state machine, safe to call from a task. */
typedef struct {
    uint8_t state, type, len, idx;
    uint8_t buf[LIN_MAX_PAYLOAD + 2];
    uint32_t good, bad;
} lin_parser_t;

/* Feed one byte. Returns 1 when a complete, CRC-valid frame is ready
 * (p->type, p->len, p->buf hold it), otherwise 0. */
static inline int lin_parser_feed(lin_parser_t *p, uint8_t b)
{
    switch (p->state) {
    case 0: if (b == LIN_SYNC0) p->state = 1; break;
    case 1: p->state = (b == LIN_SYNC1) ? 2 : (b == LIN_SYNC0 ? 1 : 0); break;
    case 2: p->type = b; p->state = 3; break;
    case 3:
        if (b > LIN_MAX_PAYLOAD) { p->bad++; p->state = 0; break; }
        p->len = b; p->idx = 0; p->state = 4; break;
    case 4:
        p->buf[p->idx++] = b;
        if (p->idx == (uint8_t)(p->len + 2)) {
            uint8_t hdr[2 + LIN_MAX_PAYLOAD];
            hdr[0] = p->type; hdr[1] = p->len;
            for (uint8_t i = 0; i < p->len; i++) hdr[2 + i] = p->buf[i];
            uint16_t want = lin_crc16(hdr, (size_t)p->len + 2);
            uint16_t got = (uint16_t)(p->buf[p->len] | (p->buf[p->len + 1] << 8));
            p->state = 0;
            if (want == got) { p->good++; return 1; }
            p->bad++;
        }
        break;
    default: p->state = 0;
    }
    return 0;
}

#endif /* LIN_PROTO_H */
