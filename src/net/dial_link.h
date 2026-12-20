/**
 * dial_link.h  links several Waveshare knob dials at one table over
 * ESP-NOW, so they share one turn order and one set of per-turn triggers,
 * and each dial shows the other dials' life totals.
 *
 * One dial hosts (it becomes seat 1 and runs the turn engine for the
 * table); the others join and take the next free seats, in the order they
 * join, so join going around the table from the host. Each dial still
 * tracks only its own life: when a trigger hits a seat, the host sends the
 * change and that seat's dial applies it.
 *
 * Every dial keeps seeing itself as "YOU" (seat 0 locally), so the turn
 * and trigger screens work unchanged: a joiner turns the host's table
 * around so its own seat comes first, and OPP 1 is always the next player
 * after you in turn order.
 *
 * The radio only runs while hosting or joined (it costs battery). With no
 * link, the tc_* commands below just call the turn engine, exactly as
 * before. Boards other than the Waveshare knob never link.
 *
 * Wire format: dial_link.cpp, separate from table_sync's (different magic).
 */

#pragma once

#include <stdint.h>
#include "../turns.h"

typedef enum {
    LINK_OFF = 0,
    LINK_HOSTING,
    LINK_SCANNING,
    LINK_JOINING,
    LINK_JOINED,
    LINK_LOST,      /* joined, but the host hasn't been heard for a while */
    LINK_FULL,      /* the host turned us away: every seat has a dial */
} link_status_t;

/* Call every loop() iteration; cheap when the link is off. */
void dial_link_poll();

link_status_t dial_link_status();
/* Hosting, or joined (even while the host is briefly out of range). */
bool dial_link_active();
bool dial_link_is_host();
/* Dials at the table, this one included (1 when not linked). */
uint8_t dial_link_dial_count();
/* This dial's seat in the host's numbering, 0 = host. */
uint8_t dial_link_my_table_seat();

void dial_link_host_start();
void dial_link_scan_start();
/* Tables heard while scanning. */
uint8_t dial_link_found_count();
/* Short label for a found table, e.g. "TABLE 3F2A - 2 DIALS". */
void dial_link_found_label(uint8_t idx, char *buf, uint8_t len);
void dial_link_join(uint8_t idx);
/* Stops hosting, leaves, or cancels a scan/join, and turns the radio off. */
void dial_link_stop();

/* Another dial tracks this (local) seat; its life is in *life. */
bool dial_link_seat_life(uint8_t local_seat, int16_t *life);

/* ---- turn commands -------------------------------------------------------
 * Screens call these instead of the turns_* mutators. Not linked or
 * hosting: applied right here (the host then tells the other dials).
 * Joined: sent to the host, and the result arrives a moment later, when
 * the screens are refreshed and the toast/buzz shows like any other pass.
 * Seats are this dial's local seats (0 = YOU). */

/* Start (with g_turns.first) or pass. True when applied here; then *out
 * says what the triggers did. */
bool tc_go(turn_report_t *out);
/* True when undone here; then *out has the life given back. */
bool tc_undo(turn_report_t *out);
bool tc_can_undo();
void tc_stop();
/* Slot used, or -1 when full or sent to the host. */
int8_t tc_add_trigger(const trigger_t &t);
void tc_update_trigger(uint8_t slot, const trigger_t &t);
void tc_remove_trigger(uint8_t slot);
/* Switch on/off; an expired trigger switched back on gets one more firing. */
void tc_toggle_trigger(uint8_t slot);
void tc_set_table_size(uint8_t seats);
void tc_set_first(uint8_t seat);
void tc_set_seat_out(uint8_t seat, bool out);
/* Smallest table the linked dials allow (2 when not linked). */
uint8_t tc_min_table_size();
