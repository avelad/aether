// catalog.txt, the device's copy of the catalogue (components/store_catalog),
// against text written out by hand.
import assert from "node:assert/strict";
import test from "node:test";
import { catalogText } from "../../tools/web/catalog.mjs";

test("catalogText writes one key=value a line, each app's prefixed with its id", () => {
  const catalog = {
    format: 1,
    trusted: [],
    categories: ["games", "radio"],
    apps: [
      {
        id: "walkie", version: "1.1.0", api: "1.0",
        name: "Walkie", description: { en: "Two\nlines", es: "Dos" },
        color: "#31d35a", category: "radio", requires: ["lr2021", "audio"], uses: ["gps", "internet"],
        file: "apps/walkie.aeapp", icon: "apps/walkie.png", size: 10, sha256: "ab".repeat(32),
        iconSize: 5, iconSha256: "cd".repeat(32), signer: "00",
      },
      {
        id: "snake", version: "0.1.0", api: "1.0", name: { en: "Snake" }, description: null,
        color: null, category: null, requires: [], uses: [], file: "apps/snake.aeapp", icon: null,
        size: 3, sha256: "ef".repeat(32), iconSize: null, iconSha256: null, signer: "00",
      },
    ],
  };
  assert.equal(catalogText(catalog), [
    "format=1",
    "categories=games,radio",
    "walkie.version=1.1.0",
    "walkie.api=1.0",
    "walkie.name=Walkie",
    "walkie.desc.en=Two lines",
    "walkie.desc.es=Dos",
    "walkie.color=#31d35a",
    "walkie.category=radio",
    "walkie.requires=lr2021,audio",
    "walkie.uses=gps,internet",
    "walkie.file=apps/walkie.aeapp",
    "walkie.size=10",
    `walkie.sha256=${"ab".repeat(32)}`,
    "walkie.icon=apps/walkie.png",
    "walkie.icon_size=5",
    `walkie.icon_sha256=${"cd".repeat(32)}`,
    "snake.version=0.1.0",
    "snake.api=1.0",
    "snake.name.en=Snake",
    "snake.file=apps/snake.aeapp",
    "snake.size=3",
    `snake.sha256=${"ef".repeat(32)}`,
    "",
  ].join("\n"));
});
