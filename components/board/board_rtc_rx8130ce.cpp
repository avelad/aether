/* The RX8130CE on the AIR. The flag policy follows LILYGO's
 * lilygobox-espidf, main/hal/device/t_glasses_p4/rtc.cpp, the one board where
 * its firmware uses this chip. */
#include "board_rtc_rx8130ce.h"

#include "esp_log.h"

using Rtc = cpp_bus_driver::Rx8130ce;

static const char *TAG = "board_rtc";

/* 0 = Sunday, by Sakamoto's method. The chip counts the weekday on its own and
 * the driver rejects a calendar without one, so it has to be written right. */
static int weekday_of(int year, int month, int day)
{
    static const int OFFSET[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    const int y = month < 3 ? year - 1 : year;
    return (y + y / 4 - y / 100 + y / 400 + OFFSET[month - 1] + day) % 7;
}

bool board_rx8130ce_read(Rtc &rtc, board_rtc_time_t *out)
{
    if (out == nullptr) {
        return false;
    }
    /* VLF: the oscillator stopped since the time was last set, so the calendar
     * means nothing. STOP: a write was cut short and the time stands still. */
    Rtc::Status status;
    if (!rtc.GetStatus(status)) {
        return false;
    }
    if (status.voltage_loss || status.clock_stopped) {
        ESP_LOGW(TAG, "RTC has not been set since it last lost power");
        return false;
    }
    Rtc::Time t;
    if (!rtc.GetTime(t)) {
        return false;
    }
    out->year = 2000 + t.year;
    out->month = t.month;
    out->day = t.day;
    out->hour = t.hour;
    out->minute = t.minute;
    out->second = t.second;
    return true;
}

bool board_rx8130ce_write(Rtc &rtc, const board_rtc_time_t *t)
{
    /* The driver checks its own narrow fields; these bounds keep the casts
     * from wrapping a bad value into a good one. */
    if (t == nullptr || t->year < 2000 || t->year > 2099 || t->month < 1 || t->month > 12 || t->day < 1 ||
        t->day > 31 || t->hour < 0 || t->hour > 23 || t->minute < 0 || t->minute > 59 || t->second < 0 ||
        t->second > 59) {
        return false;
    }
    Rtc::Time v;
    v.year = (uint8_t)(t->year - 2000);
    v.month = (uint8_t)t->month;
    v.day = (uint8_t)t->day;
    v.weekday = (Rtc::Weekday)weekday_of(t->year, t->month, t->day);
    v.hour = (uint8_t)t->hour;
    v.minute = (uint8_t)t->minute;
    v.second = (uint8_t)t->second;

    /* Unlike the PCF8563's, this chip's flag does not clear with the time. It
     * goes last: a write that failed must not leave the time trusted. */
    return rtc.SetTime(v) && rtc.ClearVoltageLossFlag();
}
