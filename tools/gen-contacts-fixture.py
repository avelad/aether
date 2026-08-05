#!/usr/bin/env python3
"""Write a .vcf onto the simulator's card, for exercising Contacts by hand.

Generated rather than downloaded: a real address book is somebody's personal
data and we have no licence to ship one. Every card here is invented, and each
carries one of the things that actually breaks a parser -- so what you see on
screen is what a phone's export would do to it.

    tools/gen-contacts-fixture.py [path]      default sim/sdcard/contacts.vcf
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def qp(s):
    """QUOTED-PRINTABLE, the way a 2.1 exporter writes an accent."""
    return "".join(c if ord(c) < 128 else
                   "".join("=%02X" % b for b in c.encode("utf-8")) for c in s)


CARDS = []

# 3.0, the ordinary one.
CARDS.append(
    "BEGIN:VCARD\r\nVERSION:3.0\r\n"
    "N:Ruiz;Elena;;;\r\nFN:Elena Ruiz\r\n"
    "ORG:Instituto Cartográfico\r\nTITLE:Geodesta\r\n"
    "TEL;TYPE=CELL:+34 600 11 22 33\r\n"
    "TEL;TYPE=WORK:+34 910 55 66 77\r\n"
    "EMAIL;TYPE=WORK:elena.ruiz@example.org\r\n"
    "BDAY:1984-03-12\r\n"
    "ADR;TYPE=HOME:;;Calle Mayor 3;Madrid;;28013;España\r\n"
    "URL:https://example.org/elena\r\n"
    "NOTE:Prefiere el correo al teléfono.\r\n"
    "END:VCARD\r\n")

# 2.1 with QUOTED-PRINTABLE and bare type params, and a soft line break.
CARDS.append(
    "BEGIN:VCARD\r\nVERSION:2.1\r\n"
    "N;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:%s;%s;;;\r\n"
    "TEL;CELL:600998877\r\n"
    "TITLE;CHARSET=UTF-8;ENCODING=QUOTED-PRINTABLE:%s=\r\n"
    " %s\r\n"
    "EMAIL;INTERNET:jose@example.org\r\n"
    "END:VCARD\r\n" % (qp("Muñoz"), qp("José"), qp("Señor de"), qp("sección")))

# iOS: group prefixes and an X-ABLabel that must not become a contact.
CARDS.append(
    "BEGIN:VCARD\r\nVERSION:3.0\r\nN:Okonkwo;Bruno;;;\r\nFN:Bruno Okonkwo\r\n"
    "item1.TEL;type=pref:+34911223344\r\n"
    "item1.X-ABLabel:_$!<Home>!$_\r\n"
    "item2.EMAIL;type=INTERNET:bruno@example.org\r\n"
    "item2.X-ABLabel:_$!<Work>!$_\r\n"
    "END:VCARD\r\n")

# A photo, which must be dropped and counted.
CARDS.append(
    "BEGIN:VCARD\r\nVERSION:3.0\r\nN:Nakamura;Carla;;;\r\nFN:Carla Nakamura\r\n"
    "ORG:Aether\r\n"
    "TEL;TYPE=CELL:+34600445566\r\n"
    "PHOTO;ENCODING=b;TYPE=JPEG:/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAgGBgcGBQgH\r\n"
    " BwcJCQgKDBQNDAsLDBkSEw8UHRofHh0aHBwgJC4nICIsIxwcKDcpLDAxNDQ0Hyc5PTgyPC4z\r\n"
    "END:VCARD\r\n")

# The same person as the first card, written by a phone that keeps no country
# code -- the duplicate test has to catch this one.
CARDS.append(
    "BEGIN:VCARD\r\nVERSION:3.0\r\nN:Ruiz;Elena;;;\r\nFN:Elena Ruiz\r\n"
    "TEL;TYPE=CELL:600112233\r\n"
    "END:VCARD\r\n")

# Nothing to file it under: counted as skipped, never imported.
CARDS.append("BEGIN:VCARD\r\nVERSION:3.0\r\nX-NOTHING:at all\r\nEND:VCARD\r\n")

# Escapes, and a name long enough to need eliding in the list.
CARDS.append(
    "BEGIN:VCARD\r\nVERSION:3.0\r\n"
    "N:Fernández de la Vega Sanz;María Encarnación;;;\r\n"
    "ORG:Instituto Nacional de Investigación Aeroespacial\r\n"
    "TEL;TYPE=WORK:+34 915 00 00 00\r\n"
    "NOTE:Primera línea\\nSegunda línea\\; con punto y coma\r\n"
    "END:VCARD\r\n")

# No name, only a number: has to show as the number.
CARDS.append(
    "BEGIN:VCARD\r\nVERSION:3.0\r\nTEL;TYPE=CELL:+34655443322\r\nEND:VCARD\r\n")


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        ROOT, "sim", "sdcard", "contacts.vcf")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "wb") as f:
        f.write("".join(CARDS).encode("utf-8"))
    print("%d cards -> %s" % (len(CARDS), os.path.relpath(out, ROOT)))
    print("  expect: 6 new, 1 already here, 1 without a name, 1 photo dropped")


if __name__ == "__main__":
    main()
