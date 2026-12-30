# Contacts

**Included with Aether**

**Needs:** Nothing

**Optional:** microSD

Your address book. It stays on the device, so it survives a missing card and an
update.

![Contacts in portrait](../images/apps/contacts-portrait.png)
![Contacts in landscape](../images/apps/contacts-landscape.png)

## What it does

- Several phones and emails per person, with organisation, job, birthday and a
  note.
- Searches names, organisations, phones and emails, ignoring accents.
- Imports `.vcf` files from any phone or computer, and tells you what is new
  and what is repeated before writing.
- Exports the whole book to the card.
- Saves a contact from a QR code, and shares one as a code.
- Puts birthdays in the [Calendar](CALENDAR.md).

## Good to know

- No photos, groups, favourites or sync.
- Repeated contacts are not merged by themselves.

## What it needs

The microSD is only for importing and exporting.

## How it works

Status: [C3](../ROADMAP.md#c--codes-contacts-and-calendar).

- The book is a real vCard file, `/store/contacts.vcf`, on the internal
  partition. Properties the app does not know are kept and written back
  untouched.
- It imports vCard 2.1, 3.0 and 4.0. Photos are dropped, and the summary counts
  them. It exports vCard 3.0 to `aether-contacts-YYYY-MM-DD.vcf`, never over an
  earlier one.
- A scanned MECARD or vCard opens the editor filled in; nothing is kept until
  Save. Someone with the same name and a shared phone or email is pointed out.
- Search folds Latin-1 case and accents and ignores the spaces and separators
  of phones. Filtered rows keep the index of the original book.
