/*
 * telemetryd - the gateway daemon.
 *
 * Subscribes to every "lin/..." MQTT topic on the local Mosquitto broker and:
 *   - stores hub telemetry and all events in SQLite (/var/lib/freertos-linux-iot-gateway/telemetry.db)
 *   - keeps /tmp/freertos-linux-iot-gateway/latest.json up to date for the web dashboard's CGI scripts
 *   - deletes telemetry older than one hour so the disk never fills up
 *
 * Embedded-Linux ideas shown here: a long-running daemon started by an init
 * script, syslog logging, clean shutdown on SIGTERM, atomic file updates
 * (write temp file + rename), and a cross-compiled C program packaged by
 * Buildroot (see package/telemetryd/).
 *
 * Usage: telemetryd [-f] [-h broker_host] [-p port] [-d db_path] [-s state_dir]
 *        -f  stay in the foreground and log to stderr too
 */
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include <mosquitto.h>
#include <sqlite3.h>

#define RETENTION_S     3600
#define MAX_EVENTS      12
#define MAX_PAYLOAD     512

static const char *g_host = "127.0.0.1";
static int         g_port = 1883;
static const char *g_db_path = "/var/lib/freertos-linux-iot-gateway/telemetry.db";
static const char *g_state_dir = "/tmp/freertos-linux-iot-gateway";
static int         g_foreground;

static volatile sig_atomic_t g_stop;
static sqlite3      *g_db;
static sqlite3_stmt *g_ins_tel, *g_ins_ev;

/* latest state, rendered into latest.json */
static char   g_telemetry[MAX_PAYLOAD] = "null";
static char   g_bridge[MAX_PAYLOAD] = "null";
static char   g_events[MAX_EVENTS][MAX_PAYLOAD + 96];
static int    g_ev_head, g_ev_count;
static double g_last_tel_ts;
static unsigned long g_msgs, g_rows;
static int    g_mqtt_up;
static time_t g_started;

/* ---------------- helpers ---------------- */
static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void logmsg(int prio, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsyslog(prio, fmt, ap);
    va_end(ap);
    if (g_foreground) {
        va_start(ap, fmt);
        vfprintf(stderr, fmt, ap);
        fputc('\n', stderr);
        va_end(ap);
    }
}

/* Tiny JSON number lookup: finds "key": and parses the number after it.
 * Good enough for the flat objects the bridge sends; no library needed. */
static double json_num(const char *json, const char *key, double def)
{
    char pat[48];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = strstr(json, pat);
    if (!p) return def;
    p += strlen(pat);
    while (*p == ' ') p++;
    char *end;
    double v = strtod(p, &end);
    return end == p ? def : v;
}

/* only keep payloads that at least look like a JSON object */
static int looks_like_json(const char *s, int len)
{
    return len > 1 && len < MAX_PAYLOAD && s[0] == '{' && s[len - 1] == '}';
}

/* ---------------- database ---------------- */
static int db_open(void)
{
    if (sqlite3_open(g_db_path, &g_db) != SQLITE_OK) {
        logmsg(LOG_ERR, "cannot open %s: %s", g_db_path, sqlite3_errmsg(g_db));
        return -1;
    }
    sqlite3_busy_timeout(g_db, 2000);
    const char *schema =
        "PRAGMA journal_mode=WAL;"          /* readers (CGI) never block the writer */
        "PRAGMA synchronous=NORMAL;"
        "CREATE TABLE IF NOT EXISTS telemetry("
        "  id INTEGER PRIMARY KEY, ts REAL, seq INTEGER,"
        "  gx REAL, gy REAL, gz REAL, ax REAL, ay REAL, az REAL,"
        "  rate INTEGER, mode INTEGER, led INTEGER, cpu INTEGER, heap INTEGER);"
        "CREATE INDEX IF NOT EXISTS telemetry_ts ON telemetry(ts);"
        "CREATE TABLE IF NOT EXISTS events("
        "  id INTEGER PRIMARY KEY, ts REAL, source TEXT, json TEXT);";
    char *err = NULL;
    if (sqlite3_exec(g_db, schema, NULL, NULL, &err) != SQLITE_OK) {
        logmsg(LOG_ERR, "schema: %s", err);
        sqlite3_free(err);
        return -1;
    }
    sqlite3_prepare_v2(g_db,
        "INSERT INTO telemetry(ts,seq,gx,gy,gz,ax,ay,az,rate,mode,led,cpu,heap)"
        " VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)", -1, &g_ins_tel, NULL);
    sqlite3_prepare_v2(g_db, "INSERT INTO events(ts,source,json) VALUES(?,?,?)", -1, &g_ins_ev, NULL);
    return (g_ins_tel && g_ins_ev) ? 0 : -1;
}

static void db_insert_telemetry(double ts, const char *j)
{
    static const char *keys[] = { "seq", "gx", "gy", "gz", "ax", "ay", "az", "rate_hz", "mode", "led", "cpu", "heap" };
    sqlite3_bind_double(g_ins_tel, 1, ts);
    for (int i = 0; i < 12; i++) sqlite3_bind_double(g_ins_tel, i + 2, json_num(j, keys[i], 0));
    if (sqlite3_step(g_ins_tel) == SQLITE_DONE) g_rows++;
    else logmsg(LOG_WARNING, "insert telemetry: %s", sqlite3_errmsg(g_db));
    sqlite3_reset(g_ins_tel);
}

static void db_insert_event(double ts, const char *source, const char *j)
{
    sqlite3_bind_double(g_ins_ev, 1, ts);
    sqlite3_bind_text(g_ins_ev, 2, source, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g_ins_ev, 3, j, -1, SQLITE_TRANSIENT);
    sqlite3_step(g_ins_ev);
    sqlite3_reset(g_ins_ev);
}

static void db_prune(void)
{
    char sql[96];
    snprintf(sql, sizeof sql, "DELETE FROM telemetry WHERE ts < %.0f;", now_s() - RETENTION_S);
    sqlite3_exec(g_db, sql, NULL, NULL, NULL);
}

/* ---------------- latest.json (atomic: write temp file, then rename) ---------------- */
static void write_state(void)
{
    char tmp[256], path[256];
    snprintf(path, sizeof path, "%s/latest.json", g_state_dir);
    snprintf(tmp, sizeof tmp, "%s/.latest.json.tmp", g_state_dir);
    FILE *f = fopen(tmp, "w");
    if (!f) return;

    double now = now_s();
    fprintf(f, "{\"telemetry\":%s,\"bridge\":%s,\"events\":[", g_telemetry, g_bridge);
    for (int i = 0; i < g_ev_count; i++) {
        int idx = (g_ev_head - 1 - i + MAX_EVENTS) % MAX_EVENTS;   /* newest first */
        fprintf(f, "%s%s", i ? "," : "", g_events[idx]);
    }
    fprintf(f, "],\"gateway\":{\"uptime_s\":%ld,\"mqtt\":%s,\"messages\":%lu,\"rows\":%lu,"
               "\"telemetry_age_ms\":%ld,\"time\":%.3f}}\n",
            (long)(time(NULL) - g_started), g_mqtt_up ? "true" : "false", g_msgs, g_rows,
            g_last_tel_ts > 0 ? (long)((now - g_last_tel_ts) * 1000) : -1L, now);
    fclose(f);
    rename(tmp, path);
}

/* ---------------- MQTT ---------------- */
static void on_connect(struct mosquitto *m, void *ud, int rc)
{
    if (rc == 0) {
        g_mqtt_up = 1;
        logmsg(LOG_INFO, "connected to broker %s:%d", g_host, g_port);
        mosquitto_subscribe(m, NULL, "lin/#", 0);
    } else {
        logmsg(LOG_WARNING, "broker refused connection: %s", mosquitto_connack_string(rc));
    }
}

static void on_disconnect(struct mosquitto *m, void *ud, int rc)
{
    g_mqtt_up = 0;
    if (!g_stop) logmsg(LOG_WARNING, "disconnected from broker (rc=%d), will retry", rc);
}

static void push_event(double ts, const char *source, const char *json)
{
    snprintf(g_events[g_ev_head], sizeof g_events[0],
             "{\"ts\":%.3f,\"source\":\"%s\",\"data\":%s}", ts, source, json);
    g_ev_head = (g_ev_head + 1) % MAX_EVENTS;
    if (g_ev_count < MAX_EVENTS) g_ev_count++;
    db_insert_event(ts, source, json);
    logmsg(LOG_INFO, "event from %s: %s", source, json);
}

static void on_message(struct mosquitto *m, void *ud, const struct mosquitto_message *msg)
{
    if (!msg->payload || !looks_like_json(msg->payload, msg->payloadlen)) return;
    char json[MAX_PAYLOAD];
    memcpy(json, msg->payload, msg->payloadlen);
    json[msg->payloadlen] = '\0';

    double ts = now_s();
    g_msgs++;

    if (!strcmp(msg->topic, "lin/hub/telemetry")) {
        strcpy(g_telemetry, json);
        g_last_tel_ts = ts;
        db_insert_telemetry(ts, json);
    } else if (!strcmp(msg->topic, "lin/bridge/status")) {
        strcpy(g_bridge, json);
    } else if (!strcmp(msg->topic, "lin/hub/event")) {
        push_event(ts, "hub", json);
    } else if (!strcmp(msg->topic, "lin/remote/event")) {
        push_event(ts, "remote", json);
    } else if (!strcmp(msg->topic, "lin/cmd")) {
        push_event(ts, "web", json);       /* commands are events too: nice for the log */
    }
}

/* ---------------- main ---------------- */
static void on_signal(int s) { (void)s; g_stop = 1; }

static void mkdir_p(const char *path)
{
    char buf[256];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; p++)
        if (*p == '/') { *p = 0; mkdir(buf, 0755); *p = '/'; }
    mkdir(buf, 0755);
}

int main(int argc, char **argv)
{
    int opt;
    while ((opt = getopt(argc, argv, "fh:p:d:s:")) != -1) {
        switch (opt) {
        case 'f': g_foreground = 1; break;
        case 'h': g_host = optarg; break;
        case 'p': g_port = atoi(optarg); break;
        case 'd': g_db_path = optarg; break;
        case 's': g_state_dir = optarg; break;
        default:
            fprintf(stderr, "usage: %s [-f] [-h host] [-p port] [-d db] [-s state_dir]\n", argv[0]);
            return 2;
        }
    }

    openlog("telemetryd", LOG_PID, LOG_DAEMON);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    g_started = time(NULL);

    char dbdir[256];
    snprintf(dbdir, sizeof dbdir, "%s", g_db_path);
    char *slash = strrchr(dbdir, '/');
    if (slash) { *slash = 0; mkdir_p(dbdir); }
    mkdir_p(g_state_dir);

    if (db_open() != 0) return 1;
    write_state();

    mosquitto_lib_init();
    struct mosquitto *m = mosquitto_new("telemetryd", true, NULL);
    if (!m) { logmsg(LOG_ERR, "mosquitto_new failed"); return 1; }
    mosquitto_connect_callback_set(m, on_connect);
    mosquitto_disconnect_callback_set(m, on_disconnect);
    mosquitto_message_callback_set(m, on_message);
    mosquitto_reconnect_delay_set(m, 1, 10, true);

    logmsg(LOG_INFO, "starting: broker %s:%d, db %s, state %s/latest.json", g_host, g_port, g_db_path, g_state_dir);
    while (!g_stop && mosquitto_connect(m, g_host, g_port, 30) != MOSQ_ERR_SUCCESS) {
        logmsg(LOG_WARNING, "broker not reachable yet, retrying in 2 s");
        sleep(2);
    }

    double last_state = 0, last_prune = 0;
    while (!g_stop) {
        int rc = mosquitto_loop(m, 100, 1);          /* wait up to 100 ms for network traffic */
        if (rc != MOSQ_ERR_SUCCESS && !g_stop) {
            g_mqtt_up = 0;
            sleep(1);
            mosquitto_reconnect(m);
        }
        double now = now_s();
        if (now - last_state >= 0.1) { write_state(); last_state = now; }   /* 10 Hz, on tmpfs */
        if (now - last_prune >= 60)  { db_prune(); last_prune = now; }
    }

    logmsg(LOG_INFO, "shutting down");
    mosquitto_disconnect(m);
    mosquitto_destroy(m);
    mosquitto_lib_cleanup();
    sqlite3_finalize(g_ins_tel);
    sqlite3_finalize(g_ins_ev);
    sqlite3_close(g_db);
    return 0;
}
