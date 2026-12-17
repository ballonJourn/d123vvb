/*
 * ble_service.c - glue: GATT writes -> BNP engine / Chronos parser -> disp_sink
 * SPDX-License-Identifier: Apache-2.0
 */
#include <rtthread.h>
#include <stdlib.h>
#include <string.h>
#include "aic_core.h"
#include "ble_service.h"
#include "disp_sink.h"
#ifdef BLE_NAVI_ERYA
#include "pic_capture.h"
#include "pic_stats.h"
#include "pic_tune.h"
#endif
#include <rtdevice.h>
#include <time.h>

#ifndef BLE_NAVI_MAX_FRAME_BYTES
#define BLE_NAVI_MAX_FRAME_BYTES (1024 * 600 * 2)  /* demo88 panel */
#endif
#ifndef BLE_NAVI_PIC_MAX_PIXELS
#define BLE_NAVI_PIC_MAX_PIXELS 245760
#endif
#ifndef BLE_NAVI_DEV_NAME
#define BLE_NAVI_DEV_NAME "D133-Navi"
#endif
/* ChronosESP32 default ctor: _infoTimer.duration = 3 * 1000 */
#define CHRONOS_INFO_DELAY_MS 3000

struct ble_navi g_ble_navi;
static rt_timer_t s_chronos_timer;

/* ---------------- bir_ops ---------------- */
static int ops_notify(void *ctx, const uint8_t *b, uint16_t n)
{
    (void)ctx;
    int rc = ble_port_notify_ctrl(b, n);
    if (rc)
        g_ble_navi.notify_fail++;
    return rc;
}

/* frame buffers: CMA so GE can blit RGB565 straight from them (phys addr),
 * 64B aligned for cache maintenance. JPEG is memcpy'd into the VE packet. */
static void *ops_alloc(void *ctx, size_t n)
{
    (void)ctx;
    return aicos_malloc_align(MEM_CMA, n, CACHE_LINE_SIZE);
}
static void ops_free(void *ctx, void *p)
{
    (void)ctx;
    aicos_free_align(MEM_CMA, p);
}
static uint32_t ops_now(void *ctx)
{
    (void)ctx;
    return (uint32_t)rt_tick_get_millisecond();   /* tick * 1000 overflowed 32 bit every 71.6 min */
}
static int ops_frame(void *ctx, const struct bir_frame *f)
{
    (void)ctx;
    return disp_sink_submit(f); /* queue only; never decode in BLE host thread */
}
static void ops_nav(void *ctx, const uint8_t *tlv, uint16_t n)
{
    (void)ctx;
    struct nav_state ns;
    nav_state_from_bnp_tlv(&ns, tlv, n);
    disp_sink_nav(&ns);
}

/* ---------------- 尔雅 BLE 导航协议 ---------------- */
#ifdef BLE_NAVI_ERYA
#ifndef BLE_NAVI_ERYA_MODEL_KEY
#define BLE_NAVI_ERYA_MODEL_KEY ""
#endif
#ifdef BLE_NAVI_ERYA_LOG
/* print a value the way the protocol document writes it:
 *   EY frame -> EY len=N {json}   EB frame -> EB json=N bin=M {json}
 *   text     -> "text"            other    -> hex */
static void erya_log_value(const char *what, uint16_t uuid, const uint8_t *b, uint16_t n)
{
    char t[200];
    uint16_t k = 0, i, start = 0;
    if (n >= 6 && b[0] == 'E' && b[1] == 'Y') {
        uint32_t jl = ((uint32_t)b[2] << 24) | (b[3] << 16) | (b[4] << 8) | b[5];
        rt_kprintf("[erya] %s %04X: EY len=%u ", what, uuid, jl);
        start = 6;
    } else if (n >= 10 && b[0] == 'E' && b[1] == 'B') {
        uint32_t jl = ((uint32_t)b[2] << 24) | (b[3] << 16) | (b[4] << 8) | b[5];
        uint32_t bl = ((uint32_t)b[6] << 24) | (b[7] << 16) | (b[8] << 8) | b[9];
        rt_kprintf("[erya] %s %04X: EB json=%u bin=%u ", what, uuid, jl, bl);
        start = 10;
        if (jl < (uint32_t)(n - 10))
            n = (uint16_t)(10 + jl);       /* do not print the JPEG bytes */
    } else {
        int text = 1;
        for (i = 0; i < n; i++)
            if (b[i] < 0x20 && b[i] != '\t') text = 0;
        if (!text || n == 0) {
            rt_kprintf("[erya] %s %04X: %u bytes hex", what, uuid, n);
            for (i = 0; i < n && i < 32; i++)
                rt_kprintf(" %02x", b[i]);
            rt_kprintf("\n");
            return;
        }
        rt_kprintf("[erya] %s %04X: ", what, uuid);
    }
    for (i = start; i < n && k < sizeof(t) - 1; i++)
        t[k++] = (char)b[i];
    t[k] = 0;
    rt_kprintf("%s%s\n", t, (n - start > k) ? " ..." : "");
}
#define ERYA_LOG(...) rt_kprintf(__VA_ARGS__)
#else
#define erya_log_value(w, u, b, n) do { } while (0)
#define ERYA_LOG(...) do { } while (0)
#endif

static int erya_notify(void *ctx, uint16_t uuid, const uint8_t *b, uint16_t n)
{
    (void)ctx;
    int rc = ble_port_notify_erya(uuid, b, n);
    if (rc)
        g_ble_navi.notify_fail++;
    erya_log_value(rc ? "notify FAILED" : "notify ->phone", uuid, b, n);
    return rc;
}
/* msh "ble_navi nodisp on": pictures are received and logged but not shown,
 * to tell the link speed from the cost of decoding / drawing them */
static volatile uint8_t s_nodisp;
/* the last 16 pictures: delivered frame rate, link speed, gap (BLE host thread
 * writes, the shell reads: a torn read only skews one printed line) */
static struct pic_stats s_pics;
#ifndef BLE_NAVI_ERYA_LOG_EVERY
#define BLE_NAVI_ERYA_LOG_EVERY 1
#endif
static volatile uint16_t s_log_every = BLE_NAVI_ERYA_LOG_EVERY;
#ifndef BLE_NAVI_ERYA_TARGET_FPS
#define BLE_NAVI_ERYA_TARGET_FPS 0
#endif
#define TUNE_HOLD_MS 3000
#define TUNE_MIN_W   160
static struct pic_tune s_tune;     /* picture size for the target frame rate */

static void tune_setup(uint16_t target_fps_x10, uint16_t max_w, uint16_t max_h)
{
    struct pic_tune_cfg c = { .target_fps_x10 = target_fps_x10, .max_w = max_w, .max_h = max_h,
                              .min_w = TUNE_MIN_W, .hold_ms = TUNE_HOLD_MS };
    pic_tune_init(&s_tune, &c);
}

/* point the tuner at the size asked right now (it may differ from the top of
 * the ladder after a run-time change); a size not on the ladder: ask the top */
static void tune_sync_cur(void)
{
    struct erya *e = &g_ble_navi.erya;
    for (unsigned i = 0; i < s_tune.n_sizes; i++)
        if (s_tune.sizes[i].w == e->cfg.pic_w && s_tune.sizes[i].h == e->cfg.pic_h) {
            s_tune.cur = (uint8_t)i;
            return;
        }
    s_tune.cur = (uint8_t)(s_tune.n_sizes - 1);
    erya_set_pic(e, s_tune.sizes[s_tune.cur].w, s_tune.sizes[s_tune.cur].h, e->cfg.pic_q,
                 e->cfg.pic_type);
}

/* after every picture (BLE host thread): maybe ask the phone for another size */
static void tune_after_picture(uint16_t jw, uint16_t jh, uint32_t now)
{
    struct erya *e = &g_ble_navi.erya;
    struct pic_rate r;
    uint16_t k = pic_tune_on_picture(&s_tune, jw, jh), w, h;
    pic_stats_rate(&s_pics, k > PIC_STATS_N ? PIC_STATS_N : k, &r);
    if (!pic_tune_decide(&s_tune, &r, now, &w, &h))
        return;
    int rc = erya_set_pic(e, w, h, e->cfg.pic_q, e->cfg.pic_type);
    rt_kprintf("[erya] tune: %u.%u fps at %ux%u (%u B, link %u KB/s, gap %u ms), target %u.%u "
               "-> asking %ux%u, predicted %u.%u fps%s\n",
               r.fps_x10 / 10, r.fps_x10 % 10, jw, jh, r.bytes, r.link_Bps / 1024, r.gap_ms,
               s_tune.cfg.target_fps_x10 / 10, s_tune.cfg.target_fps_x10 % 10, w, h,
               s_tune.pred_fps_x10 / 10, s_tune.pred_fps_x10 % 10, rc ? " (AAA6 refused?)" : "");
}
/* the picture being received (or just completed) is one to log: decided
 * from the count of pictures started, so start / complete / [disp] agree */
static uint32_t s_pics_started;
int ble_navi_pic_log_due(void)
{
    uint16_t n = s_log_every ? s_log_every : 1;
    return (s_pics_started % n) == 1 % n;
}

static void erya_picture(void *ctx, uint8_t *buf, uint32_t len)
{
    (void)ctx;
    struct bir_frame f;
    memset(&f, 0, sizeof(f));
    f.fmt = BNP_FMT_JPEG;
    f.layer = BNP_LAYER_MAP;
    f.x = BLE_NAVI_ERYA_DISP_X;
    f.y = BLE_NAVI_ERYA_DISP_Y;
    f.width = BLE_NAVI_ERYA_DISP_W;     /* 0 = as decoded */
    f.height = BLE_NAVI_ERYA_DISP_H;
    f.data = buf;
    f.len = len;
    f.rx_ms = ops_now(NULL);
    uint32_t gap = s_pics.n ? g_ble_navi.erya.pic_t0 - s_pics.s[(s_pics.head + PIC_STATS_N - 1) % PIC_STATS_N].t_done
                            : 0;
    {
        uint16_t jw = 0, jh = 0;
        pic_jpeg_size(buf, len, &jw, &jh);
        pic_capture_take(buf, len, jw, jh);
        pic_stats_add(&s_pics, g_ble_navi.erya.pic_t0, f.rx_ms, len, jw, jh);
        tune_after_picture(jw, jh, f.rx_ms);
    }
#ifdef BLE_NAVI_ERYA_LOG       /* ms / pk are only used by the log line */
    {
        /* receive speed of this picture: tells the link (phone + air + HCI UART)
         * from the display, which runs later in the "disp" / LVGL thread.
         * pkts/event = packets per connection event (interval from the last
         * connection update): how much the phone gets through per event. */
        uint32_t ms = g_ble_navi.erya.st.last_pic_ms, pk = g_ble_navi.erya.pic_sum;
        uint32_t ci_us = (uint32_t)g_ble_navi.link.conn_interval * 1250u;
        uint32_t pe_x10 = (ms && ci_us) ? pk * ci_us / ms / 100u : 0;
        struct pic_rate r;
        pic_stats_rate(&s_pics, 0, &r);
        if (ble_navi_pic_log_due()) {
            /* two lines: the console buffer of rt_kprintf is 128 characters, a longer one is cut */
            int qex = 0, q = pic_jpeg_quality(buf, len, &qex);
            ERYA_LOG("[erya] AAA7 picture complete: %u bytes in %u ms (%u KB/s, %u pkts, %u us/pkt, "
                     "%u.%u pkts/event)\n",
                     len, ms, ms ? len * 1000u / ms / 1024u : 0, pk, pk ? ms * 1000u / pk : 0,
                     pe_x10 / 10, pe_x10 % 10);
            ERYA_LOG("[erya]   gap %u ms, %u.%u fps, JPEG %s, quality %s%u (board q %s%u) -> display\n",
                     gap, r.fps_x10 / 10, r.fps_x10 % 10,
                     (len > 3 && buf[0] == 0xFF && buf[1] == 0xD8) ? "SOI ok" : "NO SOI",
                     qex ? "" : "~", q, qex ? "" : "~", q ? q + 100 : 0);
        }
    }
#else
    (void)gap;
#endif
    if (s_nodisp) {
        ops_free(NULL, buf);
        return;
    }
    disp_sink_submit_owned(&f);         /* sink frees buf */
}
static void erya_navi(void *ctx, const struct nav_state *ns)
{
    (void)ctx;
    disp_sink_nav(ns);
}

/* {"fun":"time"}: UTC seconds + time zone hours -> RTC (UTC) */
static void erya_time(void *ctx, uint32_t utc, int tz)
{
    (void)ctx;
#ifdef RT_USING_RTC
    rt_err_t rc = set_timestamp((time_t)utc);
#else
    int rc = -1;
#endif
    time_t lt = (time_t)utc + (time_t)tz * 3600;
    struct tm tmv;
    gmtime_r(&lt, &tmv);
    rt_kprintf("[erya] time sync from phone: %04d-%02d-%02d %02d:%02d:%02d (UTC%+d), rtc %s\n",
               tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min,
               tmv.tm_sec, tz, rc == 0 ? "set" : "NOT set");
}

/* {"fun":"activate","type":n}: meaning not documented in Ver 1.2; with an
 * empty model key the app sent type 2 and showed "device not activated" */
static void erya_activate(void *ctx, int type)
{
    (void)ctx;
    rt_kprintf("[erya] ===== activate type=%d from the app%s =====\n", type,
               type == 2 ? " (seen with an empty/unknown key: not activated)" : "");
}

static void erya_setup(void)
{
    struct erya_cfg cfg;
    memset(&cfg, 0, sizeof(cfg));
    strcpy(cfg.mac, "000000000000");    /* replaced by the backend once synced */
    rt_strncpy(cfg.model_key, BLE_NAVI_ERYA_MODEL_KEY, sizeof(cfg.model_key) - 1);
    cfg.pic_w = BLE_NAVI_ERYA_PIC_W;
    cfg.pic_h = BLE_NAVI_ERYA_PIC_H;
    cfg.pic_q = BLE_NAVI_ERYA_PIC_Q;
    rt_strncpy(cfg.pic_type, BLE_NAVI_ERYA_PIC_TYPE, sizeof(cfg.pic_type) - 1);
    cfg.max_pic_bytes = BLE_NAVI_ERYA_MAX_PIC_BYTES;
    struct erya_ops ops = { .notify = erya_notify, .alloc = ops_alloc, .free = ops_free,
                            .now_ms = ops_now, .on_picture = erya_picture, .on_navi = erya_navi,
                            .on_time = erya_time, .on_activate = erya_activate, .ctx = NULL };
    erya_init(&g_ble_navi.erya, &cfg, &ops);
    tune_setup(BLE_NAVI_ERYA_TARGET_FPS * 10, cfg.pic_w, cfg.pic_h);
    if (BLE_NAVI_ERYA_TARGET_FPS)
        rt_kprintf("[erya] target %u fps: the picture shrinks from %ux%u when slower "
                   "(%u sizes down to %ux%u)\n", BLE_NAVI_ERYA_TARGET_FPS, cfg.pic_w, cfg.pic_h,
                   s_tune.n_sizes, s_tune.sizes[0].w, s_tune.sizes[0].h);
    rt_kprintf("[erya] model key %s (AAA5 = <MAC>&<key>)\n",
               cfg.model_key[0] ? "set" : "EMPTY");
    if (!cfg.model_key[0])
        rt_kprintf("[erya] BLE_NAVI_ERYA_MODEL_KEY is empty: the app may refuse the "
                   "device until 尔雅 issues a 车型 key\n");
}

void ble_navi_erya_set_mac(const char *mac12)
{
    rt_strncpy(g_ble_navi.erya.cfg.mac, mac12, 12);
    g_ble_navi.erya.cfg.mac[12] = 0;
}
void ble_navi_on_erya_write(uint16_t uuid, const uint8_t *b, uint16_t n)
{
    struct erya *e = &g_ble_navi.erya;
#ifdef BLE_NAVI_ERYA_LOG
    uint32_t lost0 = e->st.pics_lost, big0 = e->st.pics_too_big, jerr0 = e->st.json_err;
    int32_t next0 = e->pic_next;
    if (uuid != ERYA_UUID_AAA7)            /* AAA7 = JPEG packets: summarised below */
        erya_log_value("write <-phone", uuid, b, n);
#endif
    erya_on_write(e, uuid, b, n);
#ifdef BLE_NAVI_ERYA_LOG
    if (uuid == ERYA_UUID_AAA5)
        rt_kprintf("[erya] phone type = %d (0 Android, 1 iOS)\n", e->phone);
    if (next0 < 1 && e->pic_next >= 1 && (++s_pics_started, ble_navi_pic_log_due()))
        rt_kprintf("[erya] AAA7 picture start: sum=%u size=%u (first packet %u bytes)\n",
                   e->pic_sum, e->pic_size, e->pic_got);
    if (e->st.pics_lost != lost0)
        rt_kprintf("[erya] AAA7 picture dropped (packet gap/out of order), lost=%u\n",
                   e->st.pics_lost);
    if (e->st.pics_too_big != big0)
        rt_kprintf("[erya] AAA7 picture too big (> BLE_NAVI_ERYA_MAX_PIC_BYTES)\n");
    if (e->st.json_err != jerr0)
        rt_kprintf("[erya] %04X JSON not understood, json_err=%u\n", uuid, e->st.json_err);
#endif
}
void ble_navi_on_erya_subscribe(uint16_t uuid)
{
    erya_on_subscribe(&g_ble_navi.erya, uuid);
}
uint16_t ble_navi_erya_read(uint16_t uuid, uint8_t *out, uint16_t cap)
{
    uint16_t n = erya_read(&g_ble_navi.erya, uuid, out, cap);
#ifdef BLE_NAVI_ERYA_LOG
    /* the app polls AAA5 until it gets the address: log the first reads only */
    static uint32_t reads[ERYA_NUM_CHR];
    uint32_t c = (uuid >= 0xAAA1 && uuid <= 0xAAAA) ? ++reads[uuid - 0xAAA1] : 0;
    if (c <= 3 || c % 50 == 0) {
        char what[24];
        rt_snprintf(what, sizeof(what), "read #%u ->phone", c);
        erya_log_value(what, uuid, out, n);
    }
#endif
    return n;
}
#endif

/* ---------------- chronos hooks ---------------- */
static int chronos_notify(void *ctx, const uint8_t *b, uint16_t n)
{
    (void)ctx;
    return ble_port_notify_chronos(b, n);
}
static void chronos_event(void *ctx, enum chronos_evt e, int arg, const struct nav_state *ns)
{
    (void)ctx;
    if (e == CHRONOS_EVT_NAV_DATA)
        disp_sink_nav(ns);
    else if (e == CHRONOS_EVT_NAV_ICON && ns->icon_parts == 0x7)
        disp_sink_turn_icon_1bpp(ns->icon, CHRONOS_ICON_SIZE, CHRONOS_ICON_SIZE);
    (void)arg;
}
static void chronos_timer_cb(void *p)
{
    (void)p;
    chronos_nav_on_subscribe(&g_ble_navi.chronos);
}

/* ---------------- BT power ---------------- */
/* BT is brought up entirely by the AIC8800 WiFi driver on this SDK:
 *  - wifi_port_rtx.c pulses AIC_DEV_AIC8800_BT_RST_GPIO (demo88: PD.6) low->high
 *    right after WiFi power-on;
 *  - rwnx_fdrv_init() -> aicbt_init() (CONFIG_BT_SUPPORT, from
 *    CONFIG_AIC8800_BT_SUPPORT) loads the BT patch over SDIO and sets the BT
 *    UART to 1.5 Mbps + flow control.
 * Do not reset BT again here: that would discard the downloaded patch.
 * The driver exposes no "done" flag, so `ble_navi start` is run by hand after
 * "rwnx_fdrv_init exit" has been printed. */
int ble_navi_bt_power_on(void)
{
    return ble_navi_bt_vendor_init();
}

RT_WEAK int ble_navi_bt_vendor_init(void)
{
    /* nothing to do: aicbt_init ran inside the AIC8800 WiFi driver init.
     * Check with the vendor tool: `bt_test -c 01 03 0c 00` (HCI_Reset). */
    return 0;
}

/* ---------------- public ---------------- */
int ble_navi_init(void)
{
    static int s_started;
    struct ble_navi *b = &g_ble_navi;

    /* `ble_navi start` by hand after a board-level autostart (or twice):
     * a second init would re-register the GATT services and timers. */
    if (s_started) {
        rt_kprintf("[ble_navi] already started\n");
        return 0;
    }
    /* BT controller first: without it NimBLE never syncs and the only sign
     * was a later "host reset" line. On failure nothing is set up, so
     * "ble_navi start" can try again. */
    static volatile int s_starting;
    if (s_starting) {               /* autostart thread still waiting for the controller */
        rt_kprintf("[ble_navi] start in progress\n");
        return 0;
    }
    s_starting = 1;
    int prc = ble_navi_bt_power_on();
    s_starting = 0;
    if (prc != 0) {
        rt_kprintf("[ble_navi] BT controller bring-up failed (%d): BLE not started, "
                   "\"ble_navi start\" retries\n", prc);
        return prc;
    }
    s_started = 1;
    memset(&b->link, 0, sizeof(b->link));
    b->link.conn_handle = 0xFFFF;
    b->link.att_mtu = 23;

    struct bir_ops ops = { ops_notify, ops_alloc, ops_free, ops_now, ops_frame, ops_nav, b };
    bir_init(&b->rx, &ops, BLE_NAVI_MAX_FRAME_BYTES);

    memset(&b->chronos, 0, sizeof(b->chronos));
    b->chronos.notify = chronos_notify;
    b->chronos.on_event = chronos_event;
    b->chronos.screen_conf = 0; /* CS_0x0_000_CFF: let the app not assume a watch face */
    chronos_nav_init(&b->chronos);

    s_chronos_timer = rt_timer_create("chrinfo", chronos_timer_cb, RT_NULL,
                                      rt_tick_from_millisecond(CHRONOS_INFO_DELAY_MS),
                                      RT_TIMER_FLAG_ONE_SHOT | RT_TIMER_FLAG_SOFT_TIMER);
#ifdef BLE_NAVI_ERYA
    erya_setup();
#endif
    if (disp_sink_init() != 0)
        rt_kprintf("[ble_navi] display sink init failed, frames will be dropped\n");
    return ble_port_start(BLE_NAVI_DEV_NAME);
}

void ble_navi_on_connect(uint16_t conn)
{
    g_ble_navi.link.conn_handle = conn;
    rt_kprintf("[ble_navi] connected handle=%u\n", conn);
#ifdef BLE_NAVI_ERYA
    erya_on_connect(&g_ble_navi.erya);
#endif
}

void ble_navi_on_disconnect(void)
{
    g_ble_navi.link.conn_handle = 0xFFFF;
    g_ble_navi.link.att_mtu = 23;
    bir_on_disconnect(&g_ble_navi.rx);      /* partial frames kept for resume */
    chronos_nav_on_disconnect(&g_ble_navi.chronos);
#ifdef BLE_NAVI_ERYA
    erya_on_disconnect(&g_ble_navi.erya);
    pic_stats_reset(&s_pics);       /* the next connection starts its own rate */
    s_tune.pics_at_cur = 0;         /* keeps the size it found; AAA6 on reconnect says it */
    s_tune.pending = 0;
#endif
    if (s_chronos_timer)
        rt_timer_stop(s_chronos_timer);
}

void ble_navi_on_mtu(uint16_t mtu)
{
    g_ble_navi.link.att_mtu = mtu;
    bir_set_mtu(&g_ble_navi.rx, mtu);
    rt_kprintf("[ble_navi] ATT MTU %u -> chunk %u\n", mtu, g_ble_navi.rx.max_chunk);
}

static void send_params(void)
{
    struct ble_navi_link *l = &g_ble_navi.link;
    ble_port_refresh_link(l);
    uint8_t p[sizeof(struct bnp_params)];
    p[0] = BNP_RSP_PARAMS;
    p[1] = l->att_mtu; p[2] = l->att_mtu >> 8;
    p[3] = l->conn_interval; p[4] = l->conn_interval >> 8;
    p[5] = l->conn_latency; p[6] = l->conn_latency >> 8;
    p[7] = l->supervision_to; p[8] = l->supervision_to >> 8;
    p[9] = l->tx_phy; p[10] = l->rx_phy;
    p[11] = l->max_tx_octets; p[12] = l->max_tx_octets >> 8;
    p[13] = l->max_rx_octets; p[14] = l->max_rx_octets >> 8;
    p[15] = l->backend;
    ops_notify(NULL, p, sizeof(p));
}

void ble_navi_on_ctrl_write(const uint8_t *b, uint16_t n)
{
    if (!n)
        return;
    switch (b[0]) {
    case BNP_OP_GET_PARAMS:
        send_params();
        break;
    case BNP_OP_REQ_PHY:
        if (n >= 2)
            ble_port_request_phy(b[1]);
        break;
    case BNP_OP_REQ_CONN:
        if (n >= 9)
            ble_port_request_conn(b[1] | (b[2] << 8), b[3] | (b[4] << 8),
                                  b[5] | (b[6] << 8), b[7] | (b[8] << 8));
        break;
    default:
        bir_on_ctrl(&g_ble_navi.rx, b, n);
        break;
    }
}

void ble_navi_on_data_write(const uint8_t *b, uint16_t n)
{
    bir_on_data(&g_ble_navi.rx, b, n);
}

void ble_navi_on_chronos_write(const uint8_t *b, uint16_t n)
{
    chronos_nav_on_write(&g_ble_navi.chronos, b, n);
}

void ble_navi_on_chronos_subscribe(void)
{
    if (s_chronos_timer)
        rt_timer_start(s_chronos_timer);
}

void ble_navi_release(uint8_t layer)
{
    bir_release(&g_ble_navi.rx, layer);
}

/* ---------------- msh ---------------- */
/*
 * Read-only check whether the PSRAM above AIC_PSRAM_SW_SIZE (code, data, CMA)
 * and the heap_psram_sw region below it are the same physical memory, i.e.
 * the board has less PSRAM than AIC_PSRAM_SIZE says. Compares 1024 words of
 * this module's code with the words AIC_PSRAM_SW_SIZE lower. Nothing is
 * written.
 */
static void psram_alias_check(void)
{
#if defined(AIC_PSRAM_SIZE) && defined(AIC_PSRAM_SW_SIZE) && AIC_PSRAM_SW_SIZE > 0
    uintptr_t code = (uintptr_t)&ble_navi_init & ~(uintptr_t)0xFFF;
    uintptr_t sw_lo = 0x40000000u, sw_hi = 0x40000000u + AIC_PSRAM_SW_SIZE;
    rt_kprintf("AIC_PSRAM_SIZE=0x%x AIC_PSRAM_SW_SIZE=0x%x, code at 0x%08lx\n",
               (unsigned)AIC_PSRAM_SIZE, (unsigned)AIC_PSRAM_SW_SIZE, (unsigned long)code);
    if (code < sw_hi || code - AIC_PSRAM_SW_SIZE < sw_lo) {
        rt_kprintf("code is not above the psram_sw region, nothing to compare\n");
        return;
    }
    const volatile uint32_t *a = (const volatile uint32_t *)code;
    const volatile uint32_t *b = (const volatile uint32_t *)(code - AIC_PSRAM_SW_SIZE);
    int same = 0, n = 1024;
    for (int i = 0; i < n; i++)
        same += (a[i] == b[i]);
    rt_kprintf("0x%08lx vs 0x%08lx: %d/%d words identical\n", (unsigned long)code,
               (unsigned long)(code - AIC_PSRAM_SW_SIZE), same, n);
    if (same == n)
        rt_kprintf("=> ALIASED: the board has %u MB PSRAM or less. heap_psram_sw overlaps the "
                   "code/CMA region: nothing may allocate MEM_PSRAM_SW. Set AIC_PSRAM_SIZE to the "
                   "real size in the defconfig.\n", (unsigned)(AIC_PSRAM_SW_SIZE >> 20));
    else
        rt_kprintf("=> not aliased: heap_psram_sw is separate memory\n");
#else
    rt_kprintf("no PSRAM software region configured\n");
#endif
}

static int cmd_ble_navi(int argc, char **argv)
{
    struct ble_navi *b = &g_ble_navi;
    if (argc >= 2 && !strcmp(argv[1], "start"))
        return ble_navi_init();
#ifdef BLE_NAVI_ERYA
    if (argc >= 2 && !strcmp(argv[1], "pic")) {
        /* "ble_navi pic" shows, "ble_navi pic <w> <h> <q> [420|422]" changes the picture
         * format asked from the phone (AAA6). Lost at reboot. */
        struct erya_cfg *c = &b->erya.cfg;
        if (argc >= 5) {
            uint32_t w = (uint32_t)atoi(argv[2]), h = (uint32_t)atoi(argv[3]);
            uint32_t q = (uint32_t)atoi(argv[4]);
            const char *t = argc >= 6 ? argv[5] : c->pic_type;
            if (w > 2048 || h > 2048 || w * h > BLE_NAVI_PIC_MAX_PIXELS) {
                rt_kprintf("pic: %ux%u refused, more than %u pixels (decoded RGB565 sits in CMA)\n",
                           w, h, (uint32_t)BLE_NAVI_PIC_MAX_PIXELS);
                return -1;
            }
            if (erya_set_pic(&b->erya, (uint16_t)w, (uint16_t)h, (uint16_t)q, t) != 0) {
                rt_kprintf("pic: refused: w and h 16..2048 and multiples of 16, q 120..200, type 420 or 422\n");
                return -1;
            }
            rt_kprintf("pic: AAA6 notified, look at the size of the phone's next pictures\n");
            if (s_tune.cfg.target_fps_x10) {
                s_tune.cfg.target_fps_x10 = 0;      /* a size by hand: the tuner stops */
                rt_kprintf("pic: frame rate target off, \"ble_navi fps <n>\" turns it on again "
                           "with this picture as the largest\n");
            }
        }
        rt_kprintf("pic: asked from the phone %ux%u q=%u (JPEG quality %u) type %s, decoded %u KB in CMA\n",
                   c->pic_w, c->pic_h, c->pic_q, c->pic_q - 100u, c->pic_type,
                   (uint32_t)c->pic_w * c->pic_h * 2 / 1024);
        if (argc < 5)
            rt_kprintf("pic: ble_navi pic <w> <h> <q 120..200> [420|422]\n");
        return 0;
    }
#endif
    if (argc >= 2 && !strcmp(argv[1], "rssi")) {
        /* "ble_navi rssi [n]": n readings, 100 ms apart (default 20, max 200).
         * Runs in the shell thread; the read waits for the controller. */
        int n = argc >= 3 ? atoi(argv[2]) : 20, ok = 0, sum = 0, mn = 127, mx = -128, rc = 0;
        if (n < 1)
            n = 1;
        if (n > 200)
            n = 200;
        for (int i = 0; i < n; i++) {
            int8_t r = 0;
            rc = ble_port_read_rssi(&r);
            if (rc != 0)
                break;
            ok++;
            sum += r;
            if (r < mn)
                mn = r;
            if (r > mx)
                mx = r;
            rt_thread_mdelay(100);
        }
        if (ok)
            rt_kprintf("rssi: %d readings over ~%d ms: min %d avg %d max %d dBm\n",
                       ok, ok * 100, mn, sum / ok, mx);
        else
            rt_kprintf("rssi: read failed rc=%d (not connected, or the controller does not support Read RSSI)\n", rc);
        return 0;
    }
    if (argc >= 2 && (!strcmp(argv[1], "conn") || !strcmp(argv[1], "l2cap"))) {
        /* "ble_navi conn|l2cap <min> <max> [latency] [timeout]": LL connection
         * update request, or the L2CAP signalling one, interval in 1.25 ms units (6 = 7.5 ms, 12 = 15 ms), timeout
         * in 10 ms units. The answer is the "[nimble] conn update" line. */
        if (argc < 4) {
            rt_kprintf("%s: ble_navi %s <min> <max> [latency] [timeout] (x1.25 ms, x10 ms)\n", argv[1], argv[1]);
            return -1;
        }
        int mn = atoi(argv[2]), mx = atoi(argv[3]);
        int lat = argc >= 5 ? atoi(argv[4]) : 0, to = argc >= 6 ? atoi(argv[5]) : 400;
        if (mn < 6 || mx > 3200 || mn > mx || lat < 0 || lat > 499 || to < 10 || to > 3200) {
            rt_kprintf("%s: refused, interval 6..3200 and min <= max, latency 0..499, timeout 10..3200\n", argv[1]);
            return -1;
        }
        int l2 = !strcmp(argv[1], "l2cap");
        int rc = l2 ? ble_port_request_l2cap((uint16_t)mn, (uint16_t)mx, (uint16_t)lat, (uint16_t)to)
                    : ble_port_request_conn((uint16_t)mn, (uint16_t)mx, (uint16_t)lat, (uint16_t)to);
        rt_kprintf("%s: request %d..%d (%d.%02d..%d.%02d ms) latency %d timeout %d0 ms rc=%d\n",
                   argv[1], mn, mx, mn * 125 / 100, mn * 125 % 100, mx * 125 / 100, mx * 125 % 100,
                   lat, to, rc);
        return 0;
    }
#ifdef BLE_NAVI_ERYA
    if (argc >= 2 && !strcmp(argv[1], "fps")) {
        /* "ble_navi fps <n>": frame rate target, 0 = off. The largest size is
         * the one asked right now (Kconfig or "ble_navi pic"). */
        if (argc >= 3) {
            int n = atoi(argv[2]);
            if (n < 0 || n > 30) {
                rt_kprintf("fps: 0..30\n");
                return -1;
            }
            struct erya_cfg *c = &b->erya.cfg;
            tune_setup((uint16_t)(n * 10), c->pic_w, c->pic_h);
            tune_sync_cur();
        }
        if (s_tune.cfg.target_fps_x10)
            rt_kprintf("fps: target %u fps, sizes %ux%u .. %ux%u (%u), now %ux%u\n",
                       s_tune.cfg.target_fps_x10 / 10, s_tune.sizes[0].w, s_tune.sizes[0].h,
                       s_tune.sizes[s_tune.n_sizes - 1].w, s_tune.sizes[s_tune.n_sizes - 1].h,
                       s_tune.n_sizes, s_tune.sizes[s_tune.cur].w, s_tune.sizes[s_tune.cur].h);
        else
            rt_kprintf("fps: target off\n");
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "save"))
        return pic_capture_arm();
    if (argc >= 2 && !strcmp(argv[1], "dump"))
        return pic_capture_dump();
    if (argc >= 2 && !strcmp(argv[1], "log")) {
        /* "ble_navi log [n]": per-picture lines for every nth picture */
        if (argc >= 3 && atoi(argv[2]) >= 1)
            s_log_every = (uint16_t)atoi(argv[2]);
        rt_kprintf("log: per-picture lines for 1 picture in %u\n", s_log_every);
        return 0;
    }
#endif
    if (argc >= 2 && !strcmp(argv[1], "ce")) {
        /* "ble_navi ce [n]": max_ce_len of the next "ble_navi conn" request,
         * 0.625 ms units; 0 = NimBLE default, 65535 = whole interval */
        if (argc >= 3)
            ble_port_set_max_ce_len((uint16_t)strtoul(argv[2], NULL, 0));
        rt_kprintf("ce: max_ce_len %u for the next connection update request (0 = none, 65535 = whole interval)\n",
                   ble_port_get_max_ce_len());
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "psram")) {
        psram_alias_check();
        return 0;
    }
#ifdef BLE_NAVI_ERYA
    if (argc >= 3 && !strcmp(argv[1], "nodisp")) {
        s_nodisp = !strcmp(argv[2], "on");
        rt_kprintf("erya pictures are %s\n", s_nodisp ? "received only, NOT shown" : "shown");
        return 0;
    }
#endif
    struct bir_stats *s = &b->rx.st;
    ble_port_refresh_link(&b->link);
    rt_kprintf("conn=0x%04x mtu=%u ci=%u*1.25ms lat=%u to=%u*10ms phy=%u/%u dle=%u/%u backend=%u\n",
               b->link.conn_handle, b->link.att_mtu, b->link.conn_interval, b->link.conn_latency,
               b->link.supervision_to, b->link.tx_phy, b->link.rx_phy,
               b->link.max_tx_octets, b->link.max_rx_octets, b->link.backend);
    rt_kprintf("frames ok=%u crc_err=%u resumes=%u aborts=%u\n",
               s->frames_ok, s->frames_crc_err, s->resumes, s->aborts);
    rt_kprintf("chunks rx=%u dup=%u bad=%u bytes=%u notify_fail=%u\n",
               s->chunks_rx, s->chunks_dup, s->chunks_bad, s->bytes_rx, b->notify_fail);
#ifdef BLE_NAVI_ERYA
    {
        struct erya *e = &b->erya;
        rt_kprintf("erya mac=%s phone=%d pics ok=%u lost=%u big=%u alloc_fail=%u pkts=%u "
                   "last=%uB/%ums navi=%u ey=%u eb=%u bad_magic=%u json_err=%u\n",
                   e->cfg.mac, e->phone, e->st.pics_ok, e->st.pics_lost, e->st.pics_too_big,
                   e->st.pics_alloc_fail, e->st.pkts, e->st.last_pic_bytes, e->st.last_pic_ms,
                   e->st.navi_msgs, e->st.frames_ey, e->st.frames_eb, e->st.bad_magic,
                   e->st.json_err);
        struct pic_rate r;
        if (pic_stats_rate(&s_pics, 0, &r))
            rt_kprintf("erya rate (last %u pictures): %u.%u fps, link %u KB/s, %u B/picture "
                       "(%u B per 1000 px), receive %u ms + gap %u ms\n",
                       r.pics, r.fps_x10 / 10, r.fps_x10 % 10, r.link_Bps / 1024, r.bytes,
                       r.bytes_per_kpx, r.xfer_ms, r.gap_ms);
        else
            rt_kprintf("erya rate: fewer than 2 pictures yet\n");
        if (s_tune.cfg.target_fps_x10)
            rt_kprintf("erya tune: target %u.%u fps, asking %ux%u (%u of %u sizes), %u changes, "
                       "%u sizes not taken by the phone\n",
                       s_tune.cfg.target_fps_x10 / 10, s_tune.cfg.target_fps_x10 % 10,
                       s_tune.sizes[s_tune.cur].w, s_tune.sizes[s_tune.cur].h, s_tune.cur + 1u,
                       s_tune.n_sizes, s_tune.changes, s_tune.not_taken);
        else
            rt_kprintf("erya tune: off (ble_navi fps <n>)\n");
        rt_kprintf("erya display: %s\n", s_nodisp ? "OFF (ble_navi nodisp off to restore)" : "on");
        rt_kprintf("erya activate=%d (msgs %u) time_utc=%u tz=%d (msgs %u) unknown_fun=%u key=%s\n",
                   e->activate, e->st.activate_msgs, e->time_utc, e->time_tz, e->st.time_msgs,
                   e->st.unknown_fun, e->cfg.model_key[0] ? "set" : "EMPTY");
    }
#endif
#if defined(LPKG_NIMBLE_HCI_H4)
    {
        extern volatile uint32_t hci_h4_resync_count;
        rt_kprintf("hci h4 resync (uart bytes lost, frame dropped): %u\n", hci_h4_resync_count);
    }
#endif
#if defined(LPKG_NIMBLE_HCI_USING_RTT_UART)
    {
        /* HCI UART load since the previous "ble_navi": 1.5 Mbps 8N1 carries
         * at most 150000 B/s, the ceiling once the air link gets faster */
        extern volatile uint32_t hci_uart_rx_bytes;
        static uint32_t last_b, last_ms;
        uint32_t b = hci_uart_rx_bytes, ms = ops_now(NULL);
        uint32_t dt = ms - last_ms, db = b - last_b;
        if (last_ms && dt) {
            uint32_t bps = (uint32_t)((uint64_t)db * 1000u / dt);
            rt_kprintf("hci uart rx: %u bytes total, %u B/s over the last %u ms = %u%% of 1.5 Mbps\n",
                       b, bps, dt, bps / 1500u);
        } else {
            rt_kprintf("hci uart rx: %u bytes total (run \"ble_navi\" again for a rate)\n", b);
        }
        last_b = b;
        last_ms = ms;
    }
#endif
    disp_sink_dump_stats();
    return 0;
}
MSH_CMD_EXPORT_ALIAS(cmd_ble_navi, ble_navi, ble_navi [start|psram|nodisp on|off|rssi [n]|pic [w h q [420|422]]|conn|l2cap min max [lat to]|ce [n]|log [n]|fps [n]|save|dump] - BLE navigation image receiver);
