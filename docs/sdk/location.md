# Position, maps and time

## Where the device is

The manifest names `gps`: in `requires` if the app is nothing without a position, or
in `uses` if it opens without one.

```c
#include "os_location.h"

os_location_start();   /* in on_create */

static void tick(lv_timer_t *t)   /* once a second */
{
    os_location_t at = {.size = sizeof at};
    if (os_location_get(&at)) {
        show(at.lat, at.lon, at.accuracy_m);
    } else if (at.state == OS_LOCATION_OFF) {
        say(T(T_TURN_ON_GPS));
    }
}
```

The first position takes from half a minute to several, and needs the sky. The
receiver uses battery: call `os_location_stop()` when the screen no longer needs it.

## Points on Maps

An app gives up to 512 points, and Maps shows them as a layer with the app's name and
colour. The layer stays after the app closes.

```c
#include "os_map.h"

os_map_point_t p = {.lat = 40.4168, .lon = -3.7038, .symbol = OS_MAP_WEATHER, .heard = os_time_now()};
snprintf(p.id, sizeof p.id, "garden");
snprintf(p.name, sizeof p.name, "Garden sensor");

os_map_put(&p, 1, sizeof p);   /* the whole layer */
os_map_open("garden");         /* closes the app and opens Maps on it */
```

The card of a point has a button that goes back to the app. `os_map_opened()`, in
`on_create`, says which one it was.

## The clock

```c
#include "os_time.h"

if (os_time_is_set()) {
    char text[40];
    os_time_stamp(os_time_now(), text, sizeof text);   /* as the person reads it */
}
```

`os_time_now()` is Unix time. Ask `os_time_is_set()` first: a device that has had
neither a network nor satellites has no date. To measure how long something takes,
use `esp_timer_get_time()`, which always goes forward.

For *5 min ago*, use [`os_fmt_ago()`](../components/figures.md).

## API

[os_location.h](../../components/os_appload/include/os_location.h)

[os_map.h](../../components/os_appload/include/os_map.h)

[os_time.h](../../components/os_time/include/os_time.h): `os_time_now`, `os_time_is_set`, `os_time_stamp`
