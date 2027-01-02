#!/usr/bin/env node
// The size of every firmware image and what is left of the slot it goes in, as
// a Markdown table: the CI's summary and its comment on a pull request
// (.github/workflows/ci.yml, docs/RELEASES.md §2).
//
// The slot comes from the partition table built beside the image, not from
// partitions.csv, so a change to the table shows with the sizes it is for.
//
//   node tools/ci/firmware-size.mjs <dir> [commit]
//
// <dir> holds one dist/ or several (the CI's artifacts), at any depth.

import { readdirSync, readFileSync, statSync } from "node:fs";
import path from "node:path";
import { pathToFileURL } from "node:url";

// The comment's first line, by which the CI finds the one to update.
export const MARKER = "<!-- firmware-size -->";

// ESP-IDF warns under 5 % free, and a warning fails the build: say so before.
export const LOW_PERCENT = 6;

const IMAGES = [
  { name: "V1", dir: "t_display_p4", file: "aether.bin" },
  { name: "V2", dir: "t_display_p4_v2", file: "aether.bin" },
  { name: "AIR", dir: "t_display_p4_air", file: "aether.bin" },
  { name: "C6", dir: "coproc_c6", file: "aether_coproc.bin" },
  { name: "C5", dir: "coproc_c5", file: "aether_coproc.bin" },
];

// The smallest app partition of a binary partition table: an update has to fit
// whichever slot is free. Entries are 32 bytes: magic AA 50, type, subtype,
// offset, size (little-endian), label, flags.
export function slotSize(table) {
  const sizes = [];
  for (let at = 0; at + 32 <= table.length && table.readUInt16LE(at) === 0x50aa; at += 32) {
    if (table[at + 2] === 0) sizes.push(table.readUInt32LE(at + 8));
  }
  if (!sizes.length) throw new Error("no app partition in the partition table");
  return Math.min(...sizes);
}

const mib = (n) => `${(n / 1048576).toFixed(2)} MiB`;
const kib = (n) => `${Math.round(n / 1024)} KiB`;

// rows: { name, size, slot }, without size when the image was not built.
export function report(rows, commit = "") {
  const lines = [
    MARKER,
    `**Firmware size**${commit ? ` · ${commit.slice(0, 8)}` : ""}`,
    "",
    "| Image | Size | Slot | Free |",
    "|---|--:|--:|--:|",
  ];
  let low = false;
  for (const { name, size, slot } of rows) {
    if (size === undefined) {
      lines.push(`| ${name} | not built | | |`);
      continue;
    }
    const free = slot - size;
    const percent = (100 * free) / slot;
    const warn = percent < LOW_PERCENT;
    low ||= warn;
    lines.push(`| ${name} | ${mib(size)} | ${mib(slot)} | ${warn ? "⚠️ " : ""}${kib(free)} (${percent.toFixed(1)} %) |`);
  }
  if (low) lines.push("", `⚠️ Under ${LOW_PERCENT} % free: below 5 % ESP-IDF warns and the build fails.`);
  return `${lines.join("\n")}\n`;
}

export function measure(root) {
  const files = readdirSync(root, { recursive: true }).map((f) => path.join(root, f));
  return IMAGES.map(({ name, dir, file }) => {
    const image = files.find((f) => f.endsWith(path.join(path.sep, dir, file)));
    if (!image) return { name };
    const table = readFileSync(path.join(path.dirname(image), "partition-table.bin"));
    return { name, size: statSync(image).size, slot: slotSize(table) };
  });
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const [root, commit] = process.argv.slice(2);
  if (!root) {
    console.error("usage: firmware-size.mjs <dir> [commit]");
    process.exit(2);
  }
  process.stdout.write(report(measure(root), commit));
}
