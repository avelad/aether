/*
 * svc_calendar — the events, the reminders, and the birthdays, with no UI.
 *
 * It lives outside app_calendar for the reason svc_alarms lives outside
 * app_alarms: "remind me at nine" only means anything if you can leave the
 * app, and apps are torn down when closed. The app draws and edits; this owns
 * the schedule and the store.
 *
 * `/store/calendar.ics` on the internal partition, never the microSD — a
 * reminder that vanishes when you pull the card is not a reminder. The file IS
 * an .ics, so a calendar exported from a phone imports and ours opens
 * anywhere.
 *
 * Two things it deliberately does NOT do. It does not fire while the device is
 * off — there is no sleep support in this firmware, so the honest promise is
 * "reminds while powered". And it does not schedule birthdays: those are a
 * question about the address book, answered when you pick the device up.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "ical.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SVC_CAL_MAX_EVENTS 512

/* Why a save did not happen. The app shows a different sentence for each,
 * because "no room" and "cannot read what is already there" call for different
 * things from the person holding it. */
typedef enum {
    SVC_CAL_OK = 0,
    SVC_CAL_FULL,        /* the list is at SVC_CAL_MAX_EVENTS */
    SVC_CAL_NO_SPACE,    /* the write failed and the partition is nearly full */
    SVC_CAL_UNREADABLE,  /* the file exists but could not be read; never
                          * written over, because overwriting what we failed to
                          * read is how a calendar disappears */
    SVC_CAL_FAILED,      /* the write failed for some other reason */
} svc_cal_err_t;

/* Load the file, arm the next reminder, register the tick and the unlock hook.
 * Call once at boot, after os_store, os_notify and os_time. */
void svc_calendar_init(void);

/* --- the events ---
 * The service owns the array; the app reads and edits through these so there
 * is exactly one copy and one writer. */
int  svc_calendar_count(void);

/* Add or replace by UID. An event with no UID gets one. */
svc_cal_err_t svc_calendar_put(const ical_event_t *e);
svc_cal_err_t svc_calendar_remove(const char *uid);

/* Whether an event that came from outside -- a scanned code -- is already
 * here, by the import's own test. SAME_UID matters most: svc_calendar_put()
 * would REPLACE that event, so saving updates it rather than adding one. */
typedef enum {
    SVC_CAL_MATCH_NONE = 0,
    SVC_CAL_MATCH_UID,       /* same UID: saving replaces it */
    SVC_CAL_MATCH_TIME,      /* same title at the same start: saving adds a copy */
} svc_cal_match_t;
svc_cal_match_t svc_calendar_match(const ical_event_t *e);

/* Was the file unreadable at load? While this is true nothing is saved over
 * it, and the app says so rather than showing an empty calendar. */
bool svc_calendar_unreadable(void);

/* WHAT THE STORE LOOKED LIKE LAST TIME YOU ASKED.
 *
 * A number that changes whenever the events do -- added, edited, removed,
 * imported, pruned, or reloaded from the file. It says nothing about WHAT
 * changed and does not need to: the one question a screen has when it comes
 * back to the front is "is what I drew still true", and comparing two integers
 * answers it.
 *
 * Without it the calendar would rebuild itself on every resume, and its year
 * view is over four hundred objects and twelve grid layouts -- a third of a
 * second of frozen interface each time a detail screen closes over it, whether
 * or not anything has been touched. */
uint32_t svc_calendar_revision(void);

/* --- what is on a day ---
 * Fills `out` with the events on that date, occurrences expanded, sorted by
 * time with all-day first. Returns how many, up to `max`. */
int svc_calendar_on_day(int year, int month, int day, ical_event_t *out, int max);

/* Just "is there anything", for drawing a dot under a date. Cheap enough to
 * ask for every square of a month. */
bool svc_calendar_any_on(int year, int month, int day);

/* --- birthdays ---
 * Read from the address book, shown as all-day entries, never stored here and
 * never editable from the calendar. `name` is the contact's display name. */
int svc_calendar_birthdays_on(int year, int month, int day,
                              char names[][64], int max);

/* Re-read the address book. The Contacts app calls this when it saves, so a
 * birthday added there shows here without a reboot. */
void svc_calendar_refresh_birthdays(void);

/* --- import and prune --- */

/* What a file would add, counted without adding it, the way Contacts does: a
 * merge into one file has no undo, so the summary comes first. */
typedef struct {
    int  fresh;        /* events not already in the calendar */
    int  dup;          /* already here, or twice in the file */
    int  opaque;       /* of the fresh ones: a repeat rule kept as it came */
    int  skipped;      /* VEVENTs that did not parse -- no start date, mostly */
    bool has_first;    /* `first` is set */
    ical_dt_t first;   /* where to look afterwards: the first fresh event from
                        * today on, or the earliest if all are in the past */
} svc_cal_scan_t;

/* Returns how many events the file holds. */
int svc_calendar_scan_file(const char *path, svc_cal_scan_t *out);

/* Commit the file scanned above. */
svc_cal_err_t svc_calendar_import(const char *path, int *added);

/* Write every event to a new .ics in the root of the card, named
 * "<stem>-YYYY-MM-DD.ics" (see os_storage_export_file). The file's name comes
 * back in `name_out`. False when there is nothing honest to write -- no
 * events, or a calendar file that could not be read -- or the write failed. */
bool svc_calendar_export(const char *stem, char *name_out, size_t cap);

/* How many events ended before `days_ago` and could go. An event whose series
 * still has occurrences ahead of it is never counted, whenever it started. */
int svc_calendar_prune_count(int days_ago);

/* Delete them. Returns how many went. */
int svc_calendar_prune(int days_ago);

/* --- the app's way back ---
 * A reminder tapped in the shade should land on the day it is about, not on
 * whatever month the calendar was last showing. The service records the day;
 * the app reads it once when it builds. Returns false when there is none. */
bool svc_calendar_take_focus_day(int *year, int *month, int *day);

/* The app supplies the words, the service owns the timing — the same seam
 * every other service here uses. `reminder` formats a notification body for an
 * event starting in `minutes` (negative when it has already started);
 * `birthday` names the notification for one or more birthdays today. */
typedef struct {
    void (*reminder)(const ical_event_t *e, int minutes, char *out, size_t max);
    void (*birthday)(const char names[][64], int n, char *title, size_t tmax,
                     char *body, size_t bmax);
} svc_calendar_words_t;

void svc_calendar_set_words(const svc_calendar_words_t *w);

#ifdef __cplusplus
}
#endif
