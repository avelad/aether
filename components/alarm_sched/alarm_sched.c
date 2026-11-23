#include "alarm_sched.h"

#define SECS_PER_MIN  60
#define SECS_PER_HOUR 3600
#define SECS_PER_DAY  86400
#define SECS_PER_WEEK 604800

static bool valid(const alarm_t *a)
{
    return a && a->enabled && a->hour <= 23 && a->minute <= 59;
}

bool alarm_is_one_shot(const alarm_t *a)
{
    return a && a->days == 0;
}

int32_t alarm_snooze_seconds(int minutes)
{
    if (minutes < 1) {
        minutes = 1;
    }
    if (minutes > 60) {
        minutes = 60;
    }
    return (int32_t)minutes * SECS_PER_MIN;
}

int32_t alarm_seconds_until(const alarm_t *a, const alarm_now_t *now)
{
    if (!valid(a) || !now) {
        return -1;
    }
    if (now->wday < 0 || now->wday > 6) {
        return -1;
    }

    int32_t now_s = now->hour * SECS_PER_HOUR + now->minute * SECS_PER_MIN + now->second;
    int32_t alarm_s = a->hour * SECS_PER_HOUR + a->minute * SECS_PER_MIN;

    /* Strictly future: an alarm asked about at its own instant is due next time,
     * not now. Without this the service — which recomputes the moment it fires —
     * would find the same alarm due in zero seconds and ring forever. */
    if (a->days == 0) {
        int32_t d = alarm_s - now_s;
        return d > 0 ? d : d + SECS_PER_DAY;   /* today if still ahead, else tomorrow */
    }

    /* Repeating: walk forward day by day to the first set weekday whose time has
     * not already passed. Offset 7 is the same weekday a week out, which is what
     * makes "Monday 07:00, asked at 07:01 Monday" come back as next Monday
     * rather than as a minute ago. */
    for (int offset = 0; offset <= 7; offset++) {
        int wday = (now->wday + offset) % 7;
        if (!(a->days & (1u << wday))) {
            continue;
        }
        int32_t d = offset * SECS_PER_DAY + alarm_s - now_s;
        if (d > 0) {
            return d;
        }
    }
    return -1;   /* unreachable while days != 0, but never fall off the end */
}

int32_t alarm_next_due(const alarm_t *list, int count, const alarm_now_t *now, int *which)
{
    if (which) {
        *which = -1;
    }
    if (!list || count <= 0) {
        return -1;
    }
    if (count > ALARM_MAX) {
        count = ALARM_MAX;
    }

    int32_t best = -1;
    for (int i = 0; i < count; i++) {
        int32_t s = alarm_seconds_until(&list[i], now);
        if (s < 0) {
            continue;
        }
        /* Strictly less-than keeps ties on the lowest index, so two alarms at
         * the same minute always resolve the same way. */
        if (best < 0 || s < best) {
            best = s;
            if (which) {
                *which = i;
            }
        }
    }
    return best;
}
