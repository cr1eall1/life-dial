/**
 * dial_link.cpp  see dial_link.h for what this does.
 *
 * Messages (raw ESP-NOW payloads, every struct packed, fixed-width types):
 *   TABLE    host -> broadcast, twice a second and right after any change.
 *            The whole shared table: seats, turn, triggers, each dial's
 *            life, the last few trigger events and a per-seat request ack.
 *            Also how a scanning dial finds tables.
 *   JOIN     joiner -> host, repeated until WELCOME arrives.
 *   WELCOME  host -> joiner: your seat (or 0xFF: table full).
 *   STATUS   joiner -> host, every second and when its life changes.
 *   REQUEST  joiner -> host: one turn/trigger command, repeated until the
 *            TABLE's ack for that seat covers it (ESP-NOW can drop packets).
 *   LEAVE    joiner -> host.
 *
 * Trigger events (who lost or gained what when a turn passed or was undone)
 * ride inside every TABLE with a sequence number, the last LINK_EVENTS of
 * them, so a dial that missed one packet still applies each change once.
 *
 * Everything here runs from loop() (the radio callback only queues
 * packets), so it can touch g_game/g_turns and the screens directly.
 */

#include "dial_link.h"
#include "../app_state.h"
#include "../life_history.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#if defined(DIAL_LINK_TEST) || defined(BOARD_WAVESHARE_S3)
#define LINK_ENABLED 1
#else
#define LINK_ENABLED 0
#endif

#if !LINK_ENABLED

/* ---- other boards: no link, commands go straight to the engine --------- */

void dial_link_poll() {}
link_status_t dial_link_status() { return LINK_OFF; }
bool dial_link_active() { return false; }
bool dial_link_is_host() { return false; }
uint8_t dial_link_dial_count() { return 1; }
uint8_t dial_link_my_table_seat() { return 0; }
void dial_link_host_start() {}
void dial_link_scan_start() {}
uint8_t dial_link_found_count() { return 0; }
void dial_link_found_label(uint8_t idx, char *buf, uint8_t len) { (void)idx; if (len) buf[0] = '\0'; }
void dial_link_join(uint8_t idx) { (void)idx; }
void dial_link_stop() {}
bool dial_link_seat_life(uint8_t local_seat, int16_t *life) { (void)local_seat; (void)life; return false; }

bool tc_go(turn_report_t *out) {
    if (turns_started()) turns_pass(g_game, out);
    else turns_start(g_game, g_turns.first, out);
    return true;
}
bool tc_undo(turn_report_t *out) { return turns_undo(g_game, out); }
bool tc_can_undo() { return turns_can_undo(); }
void tc_stop() { turns_stop(g_game); }
int8_t tc_add_trigger(const trigger_t &t) { return turns_add_trigger(t); }
void tc_update_trigger(uint8_t slot, const trigger_t &t) { turns_update_trigger(slot, t); }
void tc_remove_trigger(uint8_t slot) { turns_remove_trigger(slot); }
void tc_toggle_trigger(uint8_t slot) {
    if (slot >= TRIG_MAX || !g_turns.triggers[slot].used) return;
    trigger_t &t = g_turns.triggers[slot];
    t.enabled = !t.enabled;
    if (t.enabled && t.turns_left == 0) t.turns_left = 1;
}
void tc_set_table_size(uint8_t seats) { turns_set_table_size(g_game, seats); }
void tc_set_first(uint8_t seat) {
    uint8_t n = turns_seat_count(g_game);
    g_turns.first = (uint8_t)(seat % n);
}
void tc_set_seat_out(uint8_t seat, bool out) { turns_set_seat_out(seat, out); }
uint8_t tc_min_table_size() { return 2; }

#else  /* LINK_ENABLED */

/* ---- platform -------------------------------------------------------------
 * The test build (tools/dial_link_test) supplies these itself. */

#if defined(DIAL_LINK_TEST)
uint32_t link_millis();
uint32_t link_random();
bool link_radio_on();
void link_radio_off();
void link_send(const uint8_t *mac, const uint8_t *data, uint8_t len);
bool link_recv(uint8_t *mac, uint8_t *data, uint8_t *len);
void link_ui_notify(const turn_report_t *ev, bool undo);
void link_ui_joined();
bool link_ui_on_life_screen();
#define LINK_LOG(...) ((void)0)
#else
#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_idf_version.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include "../haptic.h"
#include "../screens/counter_screen.h"
#include "../screens/turns_screen.h"
#include "../screens/triggers_screen.h"
#include "../screens/menu_screen.h"
#define LINK_LOG(...) Serial.printf(__VA_ARGS__)
#endif

/* ---- wire format ------------------------------------------------------------ */

#define LINK_MAGIC   0x4D544744UL   /* "MTGD": not table_sync's "MTGC" */
#define LINK_VERSION 1
#define LINK_SEATS   TURN_MAX_SEATS
#define LINK_EVENTS  4
#define SEAT_NONE    0xFF

enum : uint8_t {
    MSG_TABLE = 1,
    MSG_JOIN = 2,
    MSG_WELCOME = 3,
    MSG_STATUS = 4,
    MSG_REQUEST = 5,
    MSG_LEAVE = 6,
};

enum : uint8_t {
    REQ_GO = 1,
    REQ_UNDO,
    REQ_STOP,
    REQ_ADD,
    REQ_UPDATE,      /* a = slot */
    REQ_REMOVE,      /* a = slot */
    REQ_TABLE_SIZE,  /* a = seats */
    REQ_FIRST,       /* a = seat */
    REQ_OUT,         /* a = seat, b = out */
};

#pragma pack(push, 1)
typedef struct {
    uint32_t magic;
    uint8_t version;
    uint8_t type;
    uint32_t table_id;
} link_hdr_t;

typedef struct {
    uint8_t used, enabled, owner, phase, when, preset;
    int8_t turns_left;
    uint8_t target[2];
    int8_t amount[2];
    uint8_t per_opp[2];
} wire_trig_t;

typedef struct {
    uint16_t seq;
    uint8_t undo;
    uint8_t fired;
    int16_t delta[LINK_SEATS];   /* host's seat numbering */
} wire_event_t;

typedef struct {
    uint8_t table_size;
    uint8_t dial_mask;           /* bit s: seat s has a dial */
    uint8_t out_mask;            /* bit s: seat s is out */
    uint8_t flags;               /* bit 0: the host can undo */
    uint16_t number;
    uint8_t active;
    uint8_t first;
    int16_t life[LINK_SEATS];
    uint16_t ack[LINK_SEATS];    /* last request id applied, per seat */
    uint8_t event_count;
    wire_event_t events[LINK_EVENTS];   /* oldest first */
    wire_trig_t trig[TRIG_MAX];
} table_msg_t;

typedef struct {
    uint8_t seat;                /* SEAT_NONE: table full */
    uint16_t last_req;           /* continue request ids after this */
} welcome_msg_t;

typedef struct {
    uint8_t seat;
    int16_t life;
    uint8_t out;
} status_msg_t;

typedef struct {
    uint8_t seat;
    uint16_t id;
    uint8_t kind;
    uint8_t a;
    uint8_t b;
    wire_trig_t trig;
} request_msg_t;
#pragma pack(pop)

#define LINK_MAX_PACKET (sizeof(link_hdr_t) + sizeof(table_msg_t))
static_assert(LINK_MAX_PACKET <= 250, "ESP-NOW payloads are 250 bytes at most");
static_assert(TRIG_MAX_EFFECTS == 2, "wire_trig_t carries two effects");
static_assert(LINK_SEATS <= 8, "seat masks are 8 bits");

static const uint8_t BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

#define TABLE_EVERY_MS     500
#define TABLE_MIN_GAP_MS   40
#define STATUS_EVERY_MS    1000
#define JOIN_RETRY_MS      400
#define JOIN_GIVE_UP_MS    5000
#define HOST_LOST_MS       4000
#define REQ_RETRY_MS       250
#define FOUND_STALE_MS     4000
#define MAX_FOUND          4
#define REQ_QUEUE          6

/* ---- state ------------------------------------------------------------------ */

static link_status_t s_status = LINK_OFF;
static uint32_t s_table_id = 0;

/* Host: one entry per seat; seat 0 is the host itself. */
typedef struct {
    bool used;
    uint8_t mac[6];
    int16_t life;
    uint8_t out;
    uint16_t last_req;
} dial_t;
static dial_t s_dials[LINK_SEATS];
static wire_event_t s_events[LINK_EVENTS];
static uint8_t s_event_count = 0;
static uint16_t s_event_seq = 0;
static bool s_dirty = false;
static uint32_t s_last_table_ms = 0;
static int16_t s_sent_life = 0;
static uint8_t s_sent_out = 0;

/* Joiner */
static uint8_t s_host_mac[6];
static uint8_t s_my_seat = 0;           /* table seat; 0 when hosting or off */
static uint32_t s_last_host_ms = 0;
static uint32_t s_join_started_ms = 0;
static uint32_t s_join_sent_ms = 0;
static bool s_events_synced = false;
static uint16_t s_applied_seq = 0;
static uint8_t s_remote_mask = 0;       /* local seats with another dial */
static int16_t s_remote_life[LINK_SEATS];
static bool s_host_can_undo = false;
static request_msg_t s_queue[REQ_QUEUE];
static uint8_t s_queue_count = 0;
static uint16_t s_next_req = 1;
static uint32_t s_req_sent_ms = 0;
static uint32_t s_status_ms = 0;
static int16_t s_status_life = 0;
static uint8_t s_status_out = 0;
static table_msg_t s_last_table;
static bool s_have_table = false;

/* Scanning */
typedef struct {
    uint8_t mac[6];
    uint32_t table_id;
    uint8_t dials;
    uint32_t last_seen;
} found_t;
static found_t s_found[MAX_FOUND];
static uint8_t s_found_count = 0;

/* ---- platform (hardware build) ---------------------------------------------- */

#if !defined(DIAL_LINK_TEST)

typedef struct {
    uint8_t mac[6];
    uint8_t len;
    uint8_t data[LINK_MAX_PACKET];
} rx_packet_t;

static QueueHandle_t s_rxq = nullptr;
static bool s_radio = false;

#if ESP_IDF_VERSION_MAJOR >= 5
static void on_recv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
    const uint8_t *mac = info->src_addr;
#else
static void on_recv(const uint8_t *mac, const uint8_t *data, int len) {
#endif
    if (!s_rxq || len < (int)sizeof(link_hdr_t) || len > (int)LINK_MAX_PACKET) return;
    rx_packet_t p;
    memcpy(p.mac, mac, 6);
    memcpy(p.data, data, (size_t)len);
    p.len = (uint8_t)len;
    xQueueSend(s_rxq, &p, 0);
}

static uint32_t link_millis() { return millis(); }
static uint32_t link_random() { return esp_random(); }

static void ensure_peer(const uint8_t *mac) {
    if (esp_now_is_peer_exist(mac)) return;
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, mac, 6);
    peer.channel = 0;
    peer.encrypt = false;
    esp_now_add_peer(&peer);
}

static bool link_radio_on() {
    if (s_radio) return true;
    if (!s_rxq) s_rxq = xQueueCreate(12, sizeof(rx_packet_t));
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    if (esp_now_init() != ESP_OK) {
        LINK_LOG("[link] esp_now_init failed\n");
        WiFi.mode(WIFI_OFF);
        return false;
    }
    esp_now_register_recv_cb(on_recv);
    ensure_peer(BROADCAST);
    s_radio = true;
    LINK_LOG("[link] radio on\n");
    return true;
}

static void link_radio_off() {
    if (!s_radio) return;
    esp_now_unregister_recv_cb();
    esp_now_deinit();
    WiFi.mode(WIFI_OFF);
    s_radio = false;
    if (s_rxq) xQueueReset(s_rxq);
    LINK_LOG("[link] radio off\n");
}

static void link_send(const uint8_t *mac, const uint8_t *data, uint8_t len) {
    if (!s_radio) return;
    ensure_peer(mac);
    esp_now_send(mac, data, len);
}

static bool link_recv(uint8_t *mac, uint8_t *data, uint8_t *len) {
    if (!s_rxq) return false;
    rx_packet_t p;
    if (xQueueReceive(s_rxq, &p, 0) != pdTRUE) return false;
    memcpy(mac, p.mac, 6);
    memcpy(data, p.data, p.len);
    *len = p.len;
    return true;
}

static bool link_ui_on_life_screen() { return g_game.current_screen == SCREEN_COUNTER; }

/* Something the link changed: redraw whatever screen is up. `ev` is a
 * trigger event (turn passed or undone), in this dial's local seats. */
static void link_ui_notify(const turn_report_t *ev, bool undo) {
    switch (g_game.current_screen) {
        case SCREEN_COUNTER:  counter_screen_link_update(ev, undo); break;
        case SCREEN_TURNS:    turns_screen_link_update(ev, undo); break;
        case SCREEN_TRIGGERS: triggers_screen_link_update(); break;
        default:
            if (ev && !undo) haptic_play(ev->fired ? HAPTIC_BUZZ : HAPTIC_DOUBLE_CLICK);
            break;
    }
}

/* Just joined: from the menu, go to the life screen. */
static void link_ui_joined() {
    if (g_game.current_screen == SCREEN_MENU) {
        counter_screen_create();
        menu_screen_destroy();
    } else {
        link_ui_notify(nullptr, false);
    }
}

#endif  /* !DIAL_LINK_TEST */

/* ---- helpers ------------------------------------------------------------------ */

static uint8_t table_n() { return turns_seat_count(g_game); }

static uint8_t to_local(uint8_t table_seat, uint8_t n) {
    return (uint8_t)((table_seat + n - (s_my_seat % n)) % n);
}

static uint8_t to_table(uint8_t local_seat, uint8_t n) {
    return (uint8_t)((local_seat + s_my_seat) % n);
}

static void trig_to_wire(const trigger_t &t, uint8_t owner, wire_trig_t &w) {
    memset(&w, 0, sizeof(w));
    if (!t.used) return;
    w.used = 1;
    w.enabled = t.enabled;
    w.owner = owner;
    w.phase = t.phase;
    w.when = t.when;
    w.preset = t.preset;
    w.turns_left = t.turns_left;
    for (uint8_t f = 0; f < 2; f++) {
        w.target[f] = t.fx[f].target;
        w.amount[f] = t.fx[f].amount;
        w.per_opp[f] = t.fx[f].per_opp;
    }
}

static void trig_from_wire(const wire_trig_t &w, uint8_t owner, trigger_t &t) {
    memset(&t, 0, sizeof(t));
    if (!w.used) return;
    t.used = 1;
    t.enabled = w.enabled ? 1 : 0;
    t.owner = owner;
    t.phase = w.phase == TRIG_PHASE_END ? TRIG_PHASE_END : TRIG_PHASE_UPKEEP;
    t.when = w.when == TRIG_WHEN_EACH ? TRIG_WHEN_EACH : TRIG_WHEN_YOURS;
    t.preset = w.preset;
    t.turns_left = w.turns_left;
    for (uint8_t f = 0; f < 2; f++) {
        t.fx[f].target = w.target[f] < TRIG_TGT_COUNT ? w.target[f] : (uint8_t)TRIG_TGT_SELF;
        t.fx[f].amount = w.amount[f];
        t.fx[f].per_opp = w.per_opp[f] ? 1 : 0;
    }
}

static bool seq_newer(uint16_t a, uint16_t b) { return (int16_t)(a - b) > 0; }

static void send_msg(const uint8_t *mac, uint8_t type, const void *body, uint8_t body_len) {
    uint8_t buf[LINK_MAX_PACKET];
    link_hdr_t h;
    h.magic = LINK_MAGIC;
    h.version = LINK_VERSION;
    h.type = type;
    h.table_id = s_table_id;
    memcpy(buf, &h, sizeof(h));
    if (body_len) memcpy(buf + sizeof(h), body, body_len);
    link_send(mac, buf, (uint8_t)(sizeof(h) + body_len));
}

static void reset_state() {
    s_status = LINK_OFF;
    s_table_id = 0;
    memset(s_dials, 0, sizeof(s_dials));
    s_event_count = 0;
    s_event_seq = 0;
    s_dirty = false;
    s_last_table_ms = 0;
    s_my_seat = 0;
    s_events_synced = false;
    s_applied_seq = 0;
    s_remote_mask = 0;
    memset(s_remote_life, 0, sizeof(s_remote_life));
    s_host_can_undo = false;
    s_queue_count = 0;
    s_next_req = 1;
    s_have_table = false;
    s_found_count = 0;
}

static uint8_t popcount8(uint8_t m) {
    uint8_t c = 0;
    while (m) { c += m & 1u; m >>= 1; }
    return c;
}

static bool own_out() { return turns_seat_out(g_game, 0); }

/* ---- host ---------------------------------------------------------------------- */

static uint8_t host_min_table() {
    uint8_t need = 2;
    for (uint8_t s = 1; s < LINK_SEATS; s++) {
        if (s_dials[s].used && s + 1 > need) need = (uint8_t)(s + 1);
    }
    return need;
}

/* Dials report their own knockouts; seats without a dial keep the
 * IN/OUT switch from the Turns screen. */
static void host_sync_outs() {
    for (uint8_t s = 1; s < LINK_SEATS; s++) {
        if (s_dials[s].used) g_turns.seat_out[s] = s_dials[s].out ? 1 : 0;
    }
}

static void host_record_event(const turn_report_t &r, bool undo) {
    if (s_event_count == LINK_EVENTS) {
        memmove(&s_events[0], &s_events[1], sizeof(wire_event_t) * (LINK_EVENTS - 1));
        s_event_count--;
    }
    wire_event_t &e = s_events[s_event_count++];
    memset(&e, 0, sizeof(e));
    e.seq = ++s_event_seq;
    e.undo = undo ? 1 : 0;
    e.fired = r.fired;
    for (uint8_t s = 0; s < LINK_SEATS; s++) e.delta[s] = r.seat_delta[s];
    s_dirty = true;
}

static void host_send_table() {
    table_msg_t m;
    memset(&m, 0, sizeof(m));
    const uint8_t n = table_n();
    m.table_size = n;
    for (uint8_t s = 0; s < LINK_SEATS; s++) {
        if (s == 0 || s_dials[s].used) m.dial_mask |= (uint8_t)(1u << s);
        if (s < n && turns_seat_out(g_game, s)) m.out_mask |= (uint8_t)(1u << s);
        m.life[s] = s == 0 ? g_game.players[0].life : s_dials[s].life;
        m.ack[s] = s_dials[s].last_req;
    }
    m.flags = turns_can_undo() ? 1 : 0;
    m.number = g_turns.number;
    m.active = g_turns.active;
    m.first = g_turns.first;
    m.event_count = s_event_count;
    memcpy(m.events, s_events, sizeof(wire_event_t) * s_event_count);
    for (uint8_t i = 0; i < TRIG_MAX; i++) {
        trig_to_wire(g_turns.triggers[i], g_turns.triggers[i].owner, m.trig[i]);
    }
    send_msg(BROADCAST, MSG_TABLE, &m, sizeof(m));
    s_last_table_ms = link_millis();
    s_dirty = false;
    s_sent_life = g_game.players[0].life;
    s_sent_out = own_out() ? 1 : 0;
}

/* Host life history for changes made from another dial's request. */
static void host_note_own_change(int16_t before) {
    int16_t diff = g_game.players[0].life - before;
    if (diff != 0 && !link_ui_on_life_screen()) life_history_push(diff, g_game.players[0].life);
}

/* One command, in the host's seat numbering; `remote` when it came from
 * another dial (then this dial's screen is told about it). */
static void host_apply(uint8_t kind, uint8_t a, uint8_t b, const wire_trig_t *wt, bool remote) {
    const uint8_t n = table_n();
    switch (kind) {
        case REQ_GO: {
            host_sync_outs();
            int16_t before = g_game.players[0].life;
            turn_report_t r;
            if (turns_started()) turns_pass(g_game, &r);
            else turns_start(g_game, g_turns.first, &r);
            host_record_event(r, false);
            if (remote) {
                host_note_own_change(before);
                link_ui_notify(&r, false);
            }
            return;
        }
        case REQ_UNDO: {
            int16_t before = g_game.players[0].life;
            turn_report_t r;
            if (!turns_undo(g_game, &r)) break;
            host_record_event(r, true);
            if (remote) {
                host_note_own_change(before);
                link_ui_notify(&r, true);
            }
            return;
        }
        case REQ_STOP:
            turns_stop(g_game);
            break;
        case REQ_ADD:
            if (wt && wt->owner < n) {
                trigger_t t;
                trig_from_wire(*wt, wt->owner, t);
                turns_add_trigger(t);
            }
            break;
        case REQ_UPDATE:
            if (wt && a < TRIG_MAX && wt->owner < n) {
                trigger_t t;
                trig_from_wire(*wt, wt->owner, t);
                turns_update_trigger(a, t);
            }
            break;
        case REQ_REMOVE:
            if (a < TRIG_MAX) turns_remove_trigger(a);
            break;
        case REQ_TABLE_SIZE: {
            uint8_t want = a < host_min_table() ? host_min_table() : a;
            turns_set_table_size(g_game, want);
            break;
        }
        case REQ_FIRST:
            g_turns.first = (uint8_t)(a % n);
            break;
        case REQ_OUT:
            if (a > 0 && a < LINK_SEATS && !s_dials[a].used) turns_set_seat_out(a, b != 0);
            break;
        default:
            return;
    }
    s_dirty = true;
    if (remote) link_ui_notify(nullptr, false);
}

static int8_t host_dial_by_mac(const uint8_t *mac) {
    for (uint8_t s = 1; s < LINK_SEATS; s++) {
        if (s_dials[s].used && memcmp(s_dials[s].mac, mac, 6) == 0) return (int8_t)s;
    }
    return -1;
}

static void host_on_join(const uint8_t *mac) {
    welcome_msg_t w;
    int8_t seat = host_dial_by_mac(mac);
    if (seat < 0) {
        for (uint8_t s = 1; s < LINK_SEATS; s++) {
            if (!s_dials[s].used) { seat = (int8_t)s; break; }
        }
        if (seat < 0) {
            w.seat = SEAT_NONE;
            w.last_req = 0;
            send_msg(mac, MSG_WELCOME, &w, sizeof(w));
            return;
        }
        dial_t &d = s_dials[seat];
        memset(&d, 0, sizeof(d));
        d.used = true;
        memcpy(d.mac, mac, 6);
        d.life = g_game.starting_life;
        if (table_n() < seat + 1) turns_set_table_size(g_game, (uint8_t)(seat + 1));
        g_turns.seat_out[seat] = 0;
        LINK_LOG("[link] dial joined as seat %d\n", (int)seat + 1);
        s_dirty = true;
        link_ui_notify(nullptr, false);
    }
    w.seat = (uint8_t)seat;
    w.last_req = s_dials[seat].last_req;
    send_msg(mac, MSG_WELCOME, &w, sizeof(w));
}

static void host_on_status(const uint8_t *mac, const status_msg_t &st) {
    int8_t seat = host_dial_by_mac(mac);
    if (seat < 0 || st.seat != (uint8_t)seat) return;
    dial_t &d = s_dials[seat];
    uint8_t out = st.out ? 1 : 0;
    if (d.life != st.life || d.out != out) {
        d.life = st.life;
        d.out = out;
        host_sync_outs();
        s_dirty = true;
        link_ui_notify(nullptr, false);
    }
}

static void host_on_request(const uint8_t *mac, const request_msg_t &q) {
    int8_t seat = host_dial_by_mac(mac);
    if (seat < 0 || q.seat != (uint8_t)seat) return;
    dial_t &d = s_dials[seat];
    s_dirty = true;   /* resend the ack even for a repeat */
    if (!seq_newer(q.id, d.last_req)) return;
    d.last_req = q.id;
    host_apply(q.kind, q.a, q.b, &q.trig, true);
}

static void host_on_leave(const uint8_t *mac) {
    int8_t seat = host_dial_by_mac(mac);
    if (seat < 0) return;
    memset(&s_dials[seat], 0, sizeof(dial_t));
    g_turns.seat_out[seat] = 0;
    LINK_LOG("[link] seat %d left\n", (int)seat + 1);
    s_dirty = true;
    link_ui_notify(nullptr, false);
}

/* ---- joiner ---------------------------------------------------------------------- */

static void joiner_send_status() {
    status_msg_t st;
    st.seat = s_my_seat;
    st.life = g_game.players[0].life;
    st.out = own_out() ? 1 : 0;
    send_msg(s_host_mac, MSG_STATUS, &st, sizeof(st));
    s_status_ms = link_millis();
    s_status_life = st.life;
    s_status_out = st.out;
}

static void joiner_queue(uint8_t kind, uint8_t a, uint8_t b, const trigger_t *t) {
    if (s_queue_count == REQ_QUEUE) return;   /* host hasn't answered six in a row */
    request_msg_t &q = s_queue[s_queue_count++];
    memset(&q, 0, sizeof(q));
    q.seat = s_my_seat;
    q.id = s_next_req++;
    q.kind = kind;
    q.a = a;
    q.b = b;
    if (t) trig_to_wire(*t, to_table(t->owner, table_n()), q.trig);
    s_req_sent_ms = 0;   /* send on the next poll */
}

static void joiner_on_welcome(const uint8_t *mac, const welcome_msg_t &w) {
    if (memcmp(mac, s_host_mac, 6) != 0) return;
    if (w.seat == SEAT_NONE) {
        s_status = LINK_FULL;
        link_ui_notify(nullptr, false);
        return;
    }
    if (w.seat == 0 || w.seat >= LINK_SEATS) return;
    s_my_seat = w.seat;
    s_next_req = (uint16_t)(w.last_req + 1);
    s_queue_count = 0;
    s_events_synced = false;
    s_have_table = false;
    s_status = LINK_JOINED;
    s_last_host_ms = link_millis();
    turns_clear_undo();   /* the host keeps the table's undo now */
    LINK_LOG("[link] joined as seat %d\n", (int)s_my_seat + 1);
    joiner_send_status();
    link_ui_joined();
}

static void joiner_on_table(const table_msg_t &m) {
    uint8_t n = m.table_size;
    if (n < 2) n = 2;
    if (n > LINK_SEATS) n = LINK_SEATS;
    if (s_my_seat >= n) return;   /* stale: sent before we were seated */

    s_last_host_ms = link_millis();
    if (s_status == LINK_LOST) s_status = LINK_JOINED;

    /* Acked requests leave the queue. Request ids carry on after the
     * host's last ack, in case this seat's earlier ids were used before. */
    uint16_t ack = m.ack[s_my_seat];
    if (!s_events_synced && s_queue_count == 0 && seq_newer((uint16_t)(ack + 1), s_next_req)) {
        s_next_req = (uint16_t)(ack + 1);
    }
    uint8_t done = 0;
    while (done < s_queue_count && !seq_newer(s_queue[done].id, ack)) done++;
    if (done) {
        memmove(&s_queue[0], &s_queue[done], sizeof(request_msg_t) * (s_queue_count - done));
        s_queue_count = (uint8_t)(s_queue_count - done);
        s_req_sent_ms = 0;
    }

    /* Ignore events and acks when comparing: a repeat of the same table
     * shouldn't redraw anything. */
    table_msg_t cmp = m;
    bool changed = !s_have_table ||
                   memcmp(&cmp.table_size, &s_last_table.table_size,
                          offsetof(table_msg_t, ack) - offsetof(table_msg_t, table_size)) != 0 ||
                   memcmp(cmp.trig, s_last_table.trig, sizeof(cmp.trig)) != 0;
    s_last_table = m;
    s_have_table = true;

    /* The shared table, turned so this dial is seat 0. */
    g_turns.table_size = n;
    g_turns.number = m.number;
    g_turns.active = to_local(m.active < n ? m.active : 0, n);
    g_turns.first = to_local(m.first < n ? m.first : 0, n);
    for (uint8_t l = 0; l < TURN_MAX_SEATS; l++) g_turns.seat_out[l] = 0;
    s_remote_mask = 0;
    for (uint8_t t = 0; t < n; t++) {
        if (t == s_my_seat) continue;
        uint8_t l = to_local(t, n);
        g_turns.seat_out[l] = (m.out_mask >> t) & 1u;
        if ((m.dial_mask >> t) & 1u) {
            s_remote_mask |= (uint8_t)(1u << l);
            s_remote_life[l] = m.life[t];
        }
    }
    for (uint8_t i = 0; i < TRIG_MAX; i++) {
        const wire_trig_t &w = m.trig[i];
        trig_from_wire(w, w.used && w.owner < n ? to_local(w.owner, n) : 0, g_turns.triggers[i]);
        if (w.used && w.owner >= n) g_turns.triggers[i].used = 0;
    }
    s_host_can_undo = (m.flags & 1u) != 0;

    uint8_t count = m.event_count > LINK_EVENTS ? LINK_EVENTS : m.event_count;
    if (!s_events_synced) {
        /* Just joined: everything before now is already in our life total. */
        s_applied_seq = count ? m.events[count - 1].seq : 0;
        s_events_synced = true;
        link_ui_notify(nullptr, false);
        return;
    }

    bool any_event = false;
    for (uint8_t i = 0; i < count; i++) {
        const wire_event_t &e = m.events[i];
        if (!seq_newer(e.seq, s_applied_seq)) continue;
        s_applied_seq = e.seq;
        int16_t mine = e.delta[s_my_seat];
        if (mine != 0) {
            g_game.players[0].life += mine;
            if (!link_ui_on_life_screen()) life_history_push(mine, g_game.players[0].life);
        }
        turn_report_t r;
        memset(&r, 0, sizeof(r));
        r.fired = e.fired;
        for (uint8_t t = 0; t < n; t++) {
            uint8_t l = to_local(t, n);
            r.seat_delta[l] = e.delta[t];
            if (l != 0 && e.delta[t] != 0) r.untracked_mask |= (uint8_t)(1u << l);
        }
        link_ui_notify(&r, e.undo != 0);
        any_event = true;
    }
    if (!any_event && changed) link_ui_notify(nullptr, false);
}

/* ---- scanning ----------------------------------------------------------------------- */

static void scan_on_table(const uint8_t *mac, uint32_t table_id, const table_msg_t &m) {
    uint32_t now = link_millis();
    for (uint8_t i = 0; i < s_found_count; i++) {
        if (s_found[i].table_id == table_id) {
            memcpy(s_found[i].mac, mac, 6);
            s_found[i].dials = popcount8(m.dial_mask);
            s_found[i].last_seen = now;
            return;
        }
    }
    if (s_found_count == MAX_FOUND) return;
    found_t &f = s_found[s_found_count++];
    memcpy(f.mac, mac, 6);
    f.table_id = table_id;
    f.dials = popcount8(m.dial_mask);
    f.last_seen = now;
}

/* ---- packets -------------------------------------------------------------------------- */

static void on_packet(const uint8_t *mac, const uint8_t *data, uint8_t len) {
    if (len < sizeof(link_hdr_t)) return;
    link_hdr_t h;
    memcpy(&h, data, sizeof(h));
    if (h.magic != LINK_MAGIC || h.version != LINK_VERSION) return;
    const uint8_t *body = data + sizeof(h);
    const uint8_t blen = (uint8_t)(len - sizeof(h));

    switch (s_status) {
        case LINK_HOSTING:
            if (h.table_id != s_table_id) return;
            if (h.type == MSG_JOIN) {
                host_on_join(mac);
            } else if (h.type == MSG_STATUS && blen >= sizeof(status_msg_t)) {
                status_msg_t st;
                memcpy(&st, body, sizeof(st));
                host_on_status(mac, st);
            } else if (h.type == MSG_REQUEST && blen >= sizeof(request_msg_t)) {
                request_msg_t q;
                memcpy(&q, body, sizeof(q));
                host_on_request(mac, q);
            } else if (h.type == MSG_LEAVE) {
                host_on_leave(mac);
            }
            break;
        case LINK_SCANNING:
            if (h.type == MSG_TABLE && blen >= sizeof(table_msg_t)) {
                table_msg_t m;
                memcpy(&m, body, sizeof(m));
                scan_on_table(mac, h.table_id, m);
            }
            break;
        case LINK_JOINING:
            if (h.type == MSG_WELCOME && h.table_id == s_table_id && blen >= sizeof(welcome_msg_t)) {
                welcome_msg_t w;
                memcpy(&w, body, sizeof(w));
                joiner_on_welcome(mac, w);
            }
            break;
        case LINK_JOINED:
        case LINK_LOST:
            if (h.type == MSG_TABLE && h.table_id == s_table_id && memcmp(mac, s_host_mac, 6) == 0 &&
                blen >= sizeof(table_msg_t)) {
                table_msg_t m;
                memcpy(&m, body, sizeof(m));
                joiner_on_table(m);
            }
            break;
        default:
            break;
    }
}

void dial_link_poll() {
    if (s_status == LINK_OFF || s_status == LINK_FULL) return;

    uint8_t mac[6];
    uint8_t buf[LINK_MAX_PACKET];
    uint8_t len = 0;
    while (link_recv(mac, buf, &len)) on_packet(mac, buf, len);

    const uint32_t now = link_millis();
    switch (s_status) {
        case LINK_HOSTING: {
            if (g_game.players[0].life != s_sent_life || (own_out() ? 1 : 0) != s_sent_out) s_dirty = true;
            uint32_t since = now - s_last_table_ms;
            if (since >= TABLE_EVERY_MS || (s_dirty && since >= TABLE_MIN_GAP_MS)) host_send_table();
            break;
        }
        case LINK_SCANNING:
            for (uint8_t i = 0; i < s_found_count;) {
                if (now - s_found[i].last_seen > FOUND_STALE_MS) {
                    memmove(&s_found[i], &s_found[i + 1], sizeof(found_t) * (s_found_count - i - 1));
                    s_found_count--;
                } else {
                    i++;
                }
            }
            break;
        case LINK_JOINING:
            if (now - s_join_started_ms > JOIN_GIVE_UP_MS) {
                s_status = LINK_SCANNING;
            } else if (now - s_join_sent_ms >= JOIN_RETRY_MS) {
                send_msg(s_host_mac, MSG_JOIN, nullptr, 0);
                s_join_sent_ms = now;
            }
            break;
        case LINK_JOINED:
        case LINK_LOST: {
            if (s_status == LINK_JOINED && now - s_last_host_ms > HOST_LOST_MS) {
                s_status = LINK_LOST;
                link_ui_notify(nullptr, false);
            }
            if (now - s_status_ms >= STATUS_EVERY_MS || g_game.players[0].life != s_status_life ||
                (own_out() ? 1 : 0) != s_status_out) {
                joiner_send_status();
            }
            if (s_queue_count && (s_req_sent_ms == 0 || now - s_req_sent_ms >= REQ_RETRY_MS)) {
                send_msg(s_host_mac, MSG_REQUEST, &s_queue[0], sizeof(request_msg_t));
                s_req_sent_ms = now;
            }
            break;
        }
        default:
            break;
    }
}

/* ---- control ---------------------------------------------------------------------------- */

link_status_t dial_link_status() { return s_status; }
bool dial_link_active() {
    return s_status == LINK_HOSTING || s_status == LINK_JOINED || s_status == LINK_LOST;
}
bool dial_link_is_host() { return s_status == LINK_HOSTING; }
static bool joined() { return s_status == LINK_JOINED || s_status == LINK_LOST; }

uint8_t dial_link_dial_count() {
    if (s_status == LINK_HOSTING) {
        uint8_t c = 0;
        for (uint8_t s = 0; s < LINK_SEATS; s++) {
            if (s == 0 || s_dials[s].used) c++;
        }
        return c;
    }
    if (joined()) return (uint8_t)(1 + popcount8(s_remote_mask));
    return 1;
}

uint8_t dial_link_my_table_seat() { return s_my_seat; }

void dial_link_host_start() {
    if (s_status != LINK_OFF && s_status != LINK_FULL) dial_link_stop();
    reset_state();
    if (!link_radio_on()) return;
    s_table_id = link_random();
    if (s_table_id == 0) s_table_id = 1;
    s_dials[0].used = true;
    s_status = LINK_HOSTING;
    s_dirty = true;
    LINK_LOG("[link] hosting table %04lX\n", (unsigned long)(s_table_id & 0xFFFF));
}

void dial_link_scan_start() {
    if (s_status != LINK_OFF && s_status != LINK_FULL) dial_link_stop();
    reset_state();
    if (!link_radio_on()) return;
    s_status = LINK_SCANNING;
}

uint8_t dial_link_found_count() { return s_status == LINK_SCANNING ? s_found_count : 0; }

void dial_link_found_label(uint8_t idx, char *buf, uint8_t len) {
    if (!len) return;
    buf[0] = '\0';
    if (idx >= s_found_count) return;
    const found_t &f = s_found[idx];
    snprintf(buf, len, "TABLE %04X - %u DIAL%s", (unsigned)(f.table_id & 0xFFFFu), (unsigned)f.dials,
             f.dials == 1 ? "" : "S");
}

void dial_link_join(uint8_t idx) {
    if (s_status != LINK_SCANNING || idx >= s_found_count) return;
    memcpy(s_host_mac, s_found[idx].mac, 6);
    s_table_id = s_found[idx].table_id;
    s_status = LINK_JOINING;
    s_join_started_ms = link_millis();
    s_join_sent_ms = s_join_started_ms;
    send_msg(s_host_mac, MSG_JOIN, nullptr, 0);
}

void dial_link_stop() {
    if (joined()) {
        for (uint8_t i = 0; i < 3; i++) send_msg(s_host_mac, MSG_LEAVE, nullptr, 0);
    }
    if (s_status == LINK_HOSTING) {
        /* Seats that had dials become ordinary seats again. */
        for (uint8_t s = 1; s < LINK_SEATS; s++) {
            if (s_dials[s].used) g_turns.seat_out[s] = 0;
        }
    }
    link_radio_off();
    reset_state();
}

bool dial_link_seat_life(uint8_t local_seat, int16_t *life) {
    if (local_seat == 0 || local_seat >= LINK_SEATS) return false;
    if (s_status == LINK_HOSTING) {
        if (!s_dials[local_seat].used) return false;
        if (life) *life = s_dials[local_seat].life;
        return true;
    }
    if (joined() && (s_remote_mask >> local_seat) & 1u) {
        if (life) *life = s_remote_life[local_seat];
        return true;
    }
    return false;
}

/* ---- turn commands ------------------------------------------------------------------------- */

bool tc_go(turn_report_t *out) {
    if (joined()) {
        joiner_queue(REQ_GO, 0, 0, nullptr);
        return false;
    }
    if (s_status == LINK_HOSTING) host_sync_outs();
    turn_report_t r;
    if (turns_started()) turns_pass(g_game, &r);
    else turns_start(g_game, g_turns.first, &r);
    if (s_status == LINK_HOSTING) host_record_event(r, false);
    if (out) *out = r;
    return true;
}

bool tc_undo(turn_report_t *out) {
    if (joined()) {
        if (!s_host_can_undo) return false;
        joiner_queue(REQ_UNDO, 0, 0, nullptr);
        return false;
    }
    turn_report_t r;
    if (!turns_undo(g_game, &r)) return false;
    if (s_status == LINK_HOSTING) host_record_event(r, true);
    if (out) *out = r;
    return true;
}

bool tc_can_undo() { return joined() ? s_host_can_undo : turns_can_undo(); }

void tc_stop() {
    if (joined()) { joiner_queue(REQ_STOP, 0, 0, nullptr); return; }
    turns_stop(g_game);
    s_dirty = true;
}

int8_t tc_add_trigger(const trigger_t &t) {
    if (joined()) {
        if (turns_trigger_count() >= TRIG_MAX) return -1;
        joiner_queue(REQ_ADD, 0, 0, &t);
        return -1;
    }
    s_dirty = true;
    return turns_add_trigger(t);
}

void tc_update_trigger(uint8_t slot, const trigger_t &t) {
    if (slot >= TRIG_MAX) return;
    if (joined()) {
        joiner_queue(REQ_UPDATE, slot, 0, &t);
        /* Show it right away; the host's next table confirms it. */
        if (g_turns.triggers[slot].used) {
            g_turns.triggers[slot] = t;
            g_turns.triggers[slot].used = 1;
        }
        return;
    }
    turns_update_trigger(slot, t);
    s_dirty = true;
}

void tc_remove_trigger(uint8_t slot) {
    if (slot >= TRIG_MAX) return;
    if (joined()) {
        joiner_queue(REQ_REMOVE, slot, 0, nullptr);
        memset(&g_turns.triggers[slot], 0, sizeof(trigger_t));
        return;
    }
    turns_remove_trigger(slot);
    s_dirty = true;
}

void tc_toggle_trigger(uint8_t slot) {
    if (slot >= TRIG_MAX || !g_turns.triggers[slot].used) return;
    trigger_t t = g_turns.triggers[slot];
    t.enabled = !t.enabled;
    if (t.enabled && t.turns_left == 0) t.turns_left = 1;   /* an expired one gets one more */
    tc_update_trigger(slot, t);
}

void tc_set_table_size(uint8_t seats) {
    if (joined()) { joiner_queue(REQ_TABLE_SIZE, seats, 0, nullptr); return; }
    if (s_status == LINK_HOSTING && seats < host_min_table()) seats = host_min_table();
    turns_set_table_size(g_game, seats);
    s_dirty = true;
}

void tc_set_first(uint8_t seat) {
    const uint8_t n = table_n();
    if (joined()) { joiner_queue(REQ_FIRST, to_table((uint8_t)(seat % n), n), 0, nullptr); return; }
    g_turns.first = (uint8_t)(seat % n);
    s_dirty = true;
}

void tc_set_seat_out(uint8_t seat, bool out) {
    if (joined()) {
        joiner_queue(REQ_OUT, to_table(seat, table_n()), out ? 1 : 0, nullptr);
        return;
    }
    if (s_status == LINK_HOSTING && seat < LINK_SEATS && s_dials[seat].used) return;  /* its dial decides */
    turns_set_seat_out(seat, out);
    s_dirty = true;
}

uint8_t tc_min_table_size() {
    if (s_status == LINK_HOSTING) return host_min_table();
    if (joined()) {
        uint8_t need = 2;
        for (uint8_t s = 0; s < LINK_SEATS; s++) {
            if (((s_remote_mask >> s) & 1u) && s + 1 > need) need = (uint8_t)(s + 1);
        }
        return need;
    }
    return 2;
}

#if defined(DIAL_LINK_TEST)
void dial_link_test_reset() { reset_state(); }
void dial_link_test_poll_rx(const uint8_t *mac, const uint8_t *data, uint8_t len) { on_packet(mac, data, len); }
#endif

#endif  /* LINK_ENABLED */
