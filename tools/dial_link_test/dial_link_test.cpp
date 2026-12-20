/**
 * Host-side checks for src/net/dial_link.cpp: the multi-dial protocol,
 * with the radio replaced by a list of captured packets (no board needed).
 *
 *   g++ -std=c++17 -DDIAL_LINK_TEST -I src tools/dial_link_test/dial_link_test.cpp \
 *       src/net/dial_link.cpp src/turns.cpp -o dial_link_test && ./dial_link_test
 *
 * One process can only be one dial at a time (the firmware keeps its state
 * in globals), so the test plays the host first, keeping every packet it
 * sends, then resets and plays a joiner fed those same packets.
 */

#include "../../src/net/dial_link.h"
#include "../../src/app_state.h"
#include <stdio.h>
#include <string.h>
#include <vector>

void dial_link_test_reset();
void dial_link_test_poll_rx(const uint8_t *mac, const uint8_t *data, uint8_t len);

/* ---- fakes for what the firmware gets from the board -------------------- */

game_state_t g_game;
static uint32_t s_now = 1000;

struct packet { uint8_t to[6]; std::vector<uint8_t> data; };
static std::vector<packet> s_sent;
static int s_notify_events = 0, s_notify_plain = 0, s_joined_calls = 0;
static turn_report_t s_last_event;
static bool s_last_undo = false;

uint32_t link_millis() { return s_now; }
uint32_t link_random() { return 0x12343F2Au; }
bool link_radio_on() { return true; }
void link_radio_off() {}
void link_send(const uint8_t *mac, const uint8_t *data, uint8_t len) {
    packet p;
    memcpy(p.to, mac, 6);
    p.data.assign(data, data + len);
    s_sent.push_back(p);
}
bool link_recv(uint8_t *, uint8_t *, uint8_t *) { return false; }
void link_ui_notify(const turn_report_t *ev, bool undo) {
    if (ev) { s_notify_events++; s_last_event = *ev; s_last_undo = undo; }
    else s_notify_plain++;
}
void link_ui_joined() { s_joined_calls++; }
bool link_ui_on_life_screen() { return true; }
void life_history_push(int16_t, int16_t) {}

/* ---- checks ----------------------------------------------------------------- */

static int s_failed = 0;
#define CHECK_EQ(actual, expected) do {                                         \
    long _a = (long)(actual), _e = (long)(expected);                            \
    if (_a != _e) {                                                             \
        printf("FAIL line %d: %s = %ld, expected %ld\n", __LINE__, #actual, _a, _e); \
        s_failed++;                                                             \
    }                                                                           \
} while (0)

/* Mirrors of the wire structs (same packing as dial_link.cpp). */
#pragma pack(push, 1)
struct hdr_t { uint32_t magic; uint8_t version; uint8_t type; uint32_t table_id; };
struct wire_trig_t { uint8_t used, enabled, owner, phase, when, preset; int8_t turns_left;
                     uint8_t target[2]; int8_t amount[2]; uint8_t per_opp[2]; };
struct request_t { uint8_t seat; uint16_t id; uint8_t kind, a, b; wire_trig_t trig; };
struct status_t { uint8_t seat; int16_t life; uint8_t out; };
struct welcome_t { uint8_t seat; uint16_t last_req; };
#pragma pack(pop)

static const uint8_t HOST[6] = {0xAA, 1, 2, 3, 4, 5};
static const uint8_t J1[6] = {0xBB, 1, 2, 3, 4, 5};
static const uint8_t J2[6] = {0xCC, 1, 2, 3, 4, 5};
static const uint32_t TABLE_ID = 0x12343F2Au;

static std::vector<uint8_t> msg(uint8_t type, const void *body, size_t len) {
    std::vector<uint8_t> v(sizeof(hdr_t) + len);
    hdr_t h = {0x4D544744UL, 1, type, TABLE_ID};
    memcpy(v.data(), &h, sizeof(h));
    if (len) memcpy(v.data() + sizeof(h), body, len);
    return v;
}
static void rx(const uint8_t *mac, const std::vector<uint8_t> &v) {
    dial_link_test_poll_rx(mac, v.data(), (uint8_t)v.size());
}
static uint8_t type_of(const packet &p) { return p.data[5]; }

static void reset_game() {
    memset(&g_game, 0, sizeof(g_game));
    g_game.player_count = 1;
    g_game.starting_life = 40;
    g_game.players[0].life = 40;
    g_game.players[0].active = true;
    memset(&g_turns, 0, sizeof(g_turns));
    turns_reset(g_game);
}

static trigger_t make_trig(uint8_t owner, uint8_t phase, uint8_t when,
                           uint8_t tgt0, int8_t amt0, uint8_t tgt1 = 0, int8_t amt1 = 0, uint8_t per1 = 0) {
    trigger_t t;
    memset(&t, 0, sizeof(t));
    t.used = 1; t.enabled = 1; t.owner = owner; t.phase = phase; t.when = when;
    t.turns_left = TRIG_FOREVER;
    t.fx[0] = {tgt0, amt0, 0};
    t.fx[1] = {tgt1, amt1, per1};
    return t;
}

static wire_trig_t to_wire(const trigger_t &t) {
    wire_trig_t w;
    memset(&w, 0, sizeof(w));
    w.used = 1; w.enabled = t.enabled; w.owner = t.owner; w.phase = t.phase; w.when = t.when;
    w.turns_left = t.turns_left;
    for (int f = 0; f < 2; f++) { w.target[f] = t.fx[f].target; w.amount[f] = t.fx[f].amount; w.per_opp[f] = t.fx[f].per_opp; }
    return w;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    /* ---------- not linked: commands behave exactly like the engine ---------- */
    reset_game();
    g_turns.table_size = 2;
    tc_add_trigger(make_trig(0, TRIG_PHASE_UPKEEP, TRIG_WHEN_YOURS, TRIG_TGT_SELF, -1));
    turn_report_t r;
    CHECK_EQ(tc_go(&r), 1);                       /* start: my upkeep, -1 */
    CHECK_EQ(g_game.players[0].life, 39);
    CHECK_EQ(tc_undo(&r), 1);
    CHECK_EQ(g_game.players[0].life, 40);
    CHECK_EQ(s_sent.size(), 0);

    /* ---------- host ---------- */
    reset_game();
    dial_link_test_reset();
    dial_link_host_start();
    CHECK_EQ(dial_link_status(), LINK_HOSTING);
    dial_link_poll();
    CHECK_EQ(s_sent.size(), 1);
    CHECK_EQ(type_of(s_sent[0]), 1);              /* TABLE, broadcast */

    /* Two dials join; they get seats 1 and 2, the table grows to 3. */
    rx(J1, msg(2, nullptr, 0));
    rx(J2, msg(2, nullptr, 0));
    CHECK_EQ(dial_link_dial_count(), 3);
    CHECK_EQ(turns_seat_count(g_game), 3);
    std::vector<uint8_t> welcome_j1;
    for (auto &p : s_sent) {
        if (type_of(p) == 3 && memcmp(p.to, J1, 6) == 0) welcome_j1 = p.data;
    }
    CHECK_EQ(welcome_j1.size(), sizeof(hdr_t) + sizeof(welcome_t));
    welcome_t w;
    memcpy(&w, welcome_j1.data() + sizeof(hdr_t), sizeof(w));
    CHECK_EQ(w.seat, 1);
    rx(J1, msg(2, nullptr, 0));                    /* a repeat JOIN keeps the seat */
    CHECK_EQ(dial_link_dial_count(), 3);

    status_t st = {1, 40, 0};
    rx(J1, msg(4, &st, sizeof(st)));
    st = {2, 40, 0};
    rx(J2, msg(4, &st, sizeof(st)));
    int16_t life = 0;
    CHECK_EQ(dial_link_seat_life(1, &life), 1);
    CHECK_EQ(life, 40);
    CHECK_EQ(dial_link_seat_life(3, &life), 0);

    /* Host: drain 1 at my end step. J1 asks for "lose 1 on my upkeep". */
    tc_add_trigger(make_trig(0, TRIG_PHASE_END, TRIG_WHEN_YOURS, TRIG_TGT_EACH_OPP, -1, TRIG_TGT_SELF, 1, 1));
    request_t q;
    memset(&q, 0, sizeof(q));
    q.seat = 1; q.id = 1; q.kind = 4;   /* REQ_ADD */
    q.trig = to_wire(make_trig(1, TRIG_PHASE_UPKEEP, TRIG_WHEN_YOURS, TRIG_TGT_SELF, -1));
    rx(J1, msg(5, &q, sizeof(q)));
    rx(J1, msg(5, &q, sizeof(q)));                 /* repeats are applied once */
    CHECK_EQ(turns_trigger_count(), 2);

    /* Host starts (turn 1, host's upkeep, nothing), then passes: host end
     * step drains J1 and J2 by 1 and gains 2, J1's upkeep costs J1 1 more. */
    CHECK_EQ(tc_go(&r), 1);
    CHECK_EQ(tc_go(&r), 1);
    CHECK_EQ(g_game.players[0].life, 42);
    CHECK_EQ(r.seat_delta[1], -2);
    CHECK_EQ(r.seat_delta[2], -1);
    CHECK_EQ(g_turns.active, 1);

    /* J2 asks the host to pass (J1's end step, J2's upkeep: no triggers). */
    memset(&q, 0, sizeof(q));
    q.seat = 2; q.id = 1; q.kind = 1;   /* REQ_GO */
    int before_events = s_notify_events;
    rx(J2, msg(5, &q, sizeof(q)));
    CHECK_EQ(g_turns.active, 2);
    CHECK_EQ(s_notify_events, before_events + 1);   /* host's own screen heard */
    q.seat = 1;                                      /* J2 can't pass as J1 */
    rx(J2, msg(5, &q, sizeof(q)));
    CHECK_EQ(g_turns.active, 2);

    /* J1 knocked out: the host's turn order skips it. */
    st = {1, 0, 1};
    rx(J1, msg(4, &st, sizeof(st)));
    CHECK_EQ(tc_go(&r), 1);                          /* J2 -> host (turn 4) */
    CHECK_EQ(g_turns.active, 0);
    CHECK_EQ(tc_go(&r), 1);                          /* host end (drain J2 only) -> J2, not J1 */
    CHECK_EQ(g_turns.active, 2);
    CHECK_EQ(r.seat_delta[1], 0);
    CHECK_EQ(r.seat_delta[2], -1);
    CHECK_EQ(g_game.players[0].life, 43);

    /* Undo gives the host its 1 back and tells J2 to take its 1 back too. */
    CHECK_EQ(tc_undo(&r), 1);
    CHECK_EQ(g_game.players[0].life, 42);
    CHECK_EQ(r.seat_delta[2], 1);

    /* The table packets the joiners will get. */
    s_sent.clear();
    s_now += 600;
    dial_link_poll();
    CHECK_EQ(s_sent.size(), 1);
    std::vector<uint8_t> table_now = s_sent[0].data;

    /* ---------- joiner (as J1, seat 1) ---------- */
    std::vector<std::vector<uint8_t>> host_tables;
    host_tables.push_back(table_now);

    reset_game();
    dial_link_test_reset();
    s_sent.clear();
    dial_link_scan_start();
    rx(HOST, table_now);
    CHECK_EQ(dial_link_found_count(), 1);
    char label[32];
    dial_link_found_label(0, label, sizeof(label));
    CHECK_EQ(strcmp(label, "TABLE 3F2A - 3 DIALS"), 0);
    dial_link_join(0);
    CHECK_EQ(dial_link_status(), LINK_JOINING);
    CHECK_EQ(type_of(s_sent.back()), 2);
    CHECK_EQ(memcmp(s_sent.back().to, HOST, 6), 0);
    rx(HOST, welcome_j1);
    CHECK_EQ(dial_link_status(), LINK_JOINED);
    CHECK_EQ(dial_link_my_table_seat(), 1);
    CHECK_EQ(s_joined_calls, 1);

    /* First table: synced, old events not applied. */
    g_game.players[0].life = 37;
    rx(HOST, table_now);
    CHECK_EQ(g_game.players[0].life, 37);
    CHECK_EQ(turns_seat_count(g_game), 3);
    /* Host's seat 2 is J2 = J1's OPP 1; the host is J1's OPP 2. */
    CHECK_EQ(g_turns.active, 2);                     /* host's turn = J1's OPP 2 */
    CHECK_EQ(dial_link_seat_life(2, &life), 1);
    CHECK_EQ(life, 42);                              /* host */
    CHECK_EQ(dial_link_seat_life(1, &life), 1);      /* J2 */
    /* Triggers turned around: the host's drain belongs to local seat 2,
     * J1's own upkeep trigger to local seat 0 ("YOUR UPKEEP"). */
    int mine = -1, hosts = -1;
    for (int i = 0; i < TRIG_MAX; i++) {
        if (!g_turns.triggers[i].used) continue;
        if (g_turns.triggers[i].phase == TRIG_PHASE_UPKEEP) mine = g_turns.triggers[i].owner;
        else hosts = g_turns.triggers[i].owner;
    }
    CHECK_EQ(mine, 0);
    CHECK_EQ(hosts, 2);
    CHECK_EQ(tc_can_undo(), 1);

    /* A new event in the next table is applied once, even if repeated. */
    {
        /* Build it by editing the host's table: one more event, -3 for seat 1. */
        std::vector<uint8_t> t2 = table_now;
        size_t off = sizeof(hdr_t) + 4 + 4 + 2 * 4 + 2 * 4;   /* event_count */
        uint8_t count = t2[off];
        size_t ev0 = off + 1;
        size_t ev_size = 2 + 1 + 1 + 2 * 4;
        uint16_t last_seq;
        memcpy(&last_seq, &t2[ev0 + (count - 1) * ev_size], 2);
        /* Overwrite the oldest event slot with the newest + 1 and rotate. */
        std::vector<uint8_t> evs(t2.begin() + ev0, t2.begin() + ev0 + count * ev_size);
        evs.erase(evs.begin(), evs.begin() + ev_size);
        std::vector<uint8_t> e(ev_size, 0);
        uint16_t seq = (uint16_t)(last_seq + 1);
        memcpy(&e[0], &seq, 2);
        e[3] = 1;                                     /* fired */
        int16_t d1 = -3;
        memcpy(&e[4 + 2 * 1], &d1, 2);                /* seat 1 */
        evs.insert(evs.end(), e.begin(), e.end());
        memcpy(&t2[ev0], evs.data(), evs.size());
        int ev_before = s_notify_events;
        rx(HOST, t2);
        rx(HOST, t2);
        CHECK_EQ(g_game.players[0].life, 34);
        CHECK_EQ(s_notify_events, ev_before + 1);
        CHECK_EQ(s_last_event.seat_delta[0], -3);
        CHECK_EQ(s_last_undo, 0);
    }

    /* Commands go to the host, in its seat numbering, until acked. */
    s_sent.clear();
    CHECK_EQ(tc_go(&r), 0);
    tc_set_seat_out(1, true);                        /* local OPP 1 = host seat 2 */
    dial_link_poll();
    request_t sent;
    bool got = false;
    for (auto &p : s_sent) {
        if (type_of(p) == 5) { memcpy(&sent, p.data.data() + sizeof(hdr_t), sizeof(sent)); got = true; }
    }
    CHECK_EQ(got, 1);
    CHECK_EQ(sent.seat, 1);
    CHECK_EQ(sent.kind, 1);
    CHECK_EQ(sent.id, 2);                            /* the host's ack says id 1 was used */
    {
        /* Host acks id 2: the queue moves on to the seat-out request. */
        std::vector<uint8_t> t3 = table_now;
        size_t ack_off = sizeof(hdr_t) + 4 + 4 + 2 * 4 + 2 * 1;   /* ack[1] */
        uint16_t ack = 2;
        memcpy(&t3[ack_off], &ack, 2);
        rx(HOST, t3);
        s_sent.clear();
        s_now += 300;
        dial_link_poll();
        got = false;
        for (auto &p : s_sent) {
            if (type_of(p) == 5) { memcpy(&sent, p.data.data() + sizeof(hdr_t), sizeof(sent)); got = true; }
        }
        CHECK_EQ(got, 1);
        CHECK_EQ(sent.kind, 9);                      /* REQ_OUT */
        CHECK_EQ(sent.a, 2);                         /* host's seat 2 */
        CHECK_EQ(sent.b, 1);
    }

    /* Leaving tells the host and turns the radio off. */
    s_sent.clear();
    dial_link_stop();
    CHECK_EQ(dial_link_status(), LINK_OFF);
    CHECK_EQ(type_of(s_sent.back()), 6);

    if (s_failed) {
        printf("dial link: %d check(s) failed\n", s_failed);
        return 1;
    }
    printf("dial link: all checks passed\n");
    return 0;
}
