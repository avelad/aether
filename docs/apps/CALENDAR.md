# Calendar

**Included with Aether**

**Needs:** Nothing

**Optional:** microSD

Your events and birthdays, by year, month or day.

![Calendar in portrait](../images/apps/calendar-portrait.png)
![Calendar in landscape](../images/apps/calendar-landscape.png)

## What it does

- Events with title, place, notes, repetition and a reminder that rings with
  the app closed.
- Shows the birthdays of your [Contacts](CONTACTS.md).
- Imports `.ics` files from the card, telling you what is new before writing,
  and exports every event.
- Saves an event from a QR code.

## Good to know

- One calendar, with no invitations, sync or time zone per event.
- A repetition it does not understand is kept as it came, and the event is
  shown on its first day only.

## What it needs

The microSD is only for importing and exporting.

## How it works

Status: [C4](../ROADMAP.md#c--codes-contacts-and-calendar).

- Events are a real iCalendar file, `/store/calendar.ics`, on the internal
  partition.
- Events repeat daily, weekly, monthly or yearly. Alerts are at the time, 5, 15
  or 30 minutes, 1 hour or 1 day before.
- The import summary counts new and repeated events, the rules kept as they
  came and the events with no date. The export is
  `aether-calendar-YYYY-MM-DD.ics`, in the root of the card.
- The first day of the week follows the language.
