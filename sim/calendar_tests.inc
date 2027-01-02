/* A reminder a day ahead: said while it is still a day away, and opened on the
 * day it is about. */
static int run_calendar_test(void)
{
    if (!harness_boot()) {
        return 1;
    }
    harness_unlock();
    const int failures = s_story_fail;
    os_i18n_set_lang(OS_LANG_EN);
    const time_t now = time(NULL);
    const time_t then = now + 86400;
    struct tm tm;
    localtime_r(&then, &tm);
    ical_event_t e;
    memset(&e, 0, sizeof e);
    snprintf(e.uid, sizeof e.uid, "sim-tomorrow");
    snprintf(e.summary, sizeof e.summary, "Dentist");
    snprintf(e.location, sizeof e.location, "Room 2");
    e.start = (ical_dt_t){(int16_t)(tm.tm_year + 1900), (int8_t)(tm.tm_mon + 1), (int8_t)tm.tm_mday,
        (int8_t)tm.tm_hour, (int8_t)tm.tm_min};
    e.end = e.start;
    e.alarm_min = 1440;
    step("an event for tomorrow is kept", svc_calendar_put(&e) == SVC_CAL_OK);
    os_note_view_t note = {0};
    char want[48];
    snprintf(want, sizeof want, "Tomorrow · %02d:%02d · Room 2", tm.tm_hour, tm.tm_min);
    bool said = false;
    for (int t = 0; t < 100 && !said; t++) { /* the service looks once a second */
        settle(20);
        for (int i = 0; i < os_notify_count() && !said; i++) {
            said = os_notify_at(i, &note) && !strcmp(note.title, "Dentist") && !strcmp(note.body, want);
        }
    }
    step("its reminder is said a day before", said);
    step("the reminder opens", said && os_notify_activate_id(note.id));
    settle(200);
    step("the calendar shows the event", !strcmp(os_app_current(), "calendar") && says("Dentist"));
    step("the event is deleted", svc_calendar_remove(e.uid) == SVC_CAL_OK);
    const int bad = s_story_fail - failures;
    printf("calendar: %d failure(s)\n", bad);
    return bad ? 1 : 0;
}
