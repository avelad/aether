#!/usr/bin/env node
// Aether Designer: simple apps for the card, drawn in the browser.
//
//   npm run designer
//   npm run designer -- --port 8080 --no-open
//
// The page (public/) edits a design. This server keeps it in
// apps/<id>/design.json and writes the app beside it: manifest.json, the C, its
// texts and icon.png (public/generate.mjs). It also builds the app for the
// simulator and opens it there. Listens on 127.0.0.1 only. See docs/sdk/designer.md.

import { createHash } from "node:crypto";
import { copyFileSync, existsSync, mkdirSync, readdirSync, readFileSync, renameSync, rmSync, writeFileSync } from "node:fs";
import http from "node:http";
import { spawn } from "node:child_process";
import { platform } from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { generate, LANGS, problems } from "./public/generate.mjs";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const REPO = path.resolve(HERE, "../..");
const PAGE = {
  "/": [path.join(HERE, "public/index.html"), "text/html; charset=utf-8"],
  "/designer.js": [path.join(HERE, "public/designer.js"), "text/javascript; charset=utf-8"],
  "/generate.mjs": [path.join(HERE, "public/generate.mjs"), "text/javascript; charset=utf-8"],
  "/style.css": [path.join(HERE, "public/style.css"), "text/css; charset=utf-8"],
  "/top.css": [path.join(REPO, "tools/docs/public/top.css"), "text/css; charset=utf-8"],
  "/logo.svg": [path.join(REPO, "assets/logo/aether-logo.svg"), "image/svg+xml"],
};
const BODY_MAX = 1024 * 1024;
const ID = /^[a-z][a-z0-9_-]{1,18}$/;

/** What went wrong, for the person: the message is shown as it is. */
export class Refused extends Error {
  constructor(status, message) {
    super(message);
    this.status = status;
  }
}

// ------------------------------------------------------------------ the apps on disk

const sha = (files) => {
  const h = createHash("sha256");
  for (const name of Object.keys(files).sort()) h.update(name).update("\0").update(files[name]).update("\0");
  return h.digest("hex");
};
/** The code and the texts: what a person would edit by hand. The manifest is not
 *  here, because a release writes its version into it. */
const byHand = (files) => Object.fromEntries(Object.entries(files).filter(([f]) => f !== "manifest.json"));

function write(file, content) {
  mkdirSync(path.dirname(file), { recursive: true });
  writeFileSync(`${file}.tmp`, content);
  renameSync(`${file}.tmp`, file);
}

/** The system's own words: {English: OS_W_x}. */
export function sharedWords() {
  const table = JSON.parse(readFileSync(path.join(REPO, "components/os_words/i18n/OS_W/en.json"), "utf8"));
  return Object.fromEntries(Object.entries(table).map(([k, v]) => [v, k]));
}

/** The designs in a folder of apps. */
export function createStore(dir, words) {
  const at = (id) => {
    if (!ID.test(id ?? "")) throw new Refused(400, "That is not the identifier of an app.");
    return path.join(dir, id);
  };
  const read = (id) => {
    const file = path.join(at(id), "design.json");
    if (!existsSync(file)) throw new Refused(404, `${id} was not made with the designer.`);
    return JSON.parse(readFileSync(file, "utf8"));
  };
  /** Whether somebody edited what the designer wrote. */
  const edited = (id, stored) => {
    if (!stored.made) return false;
    const files = {};
    for (const f of [`src/${id}.c`, ...LANGS.map((l) => `i18n/T/${l}.json`)]) {
      const p = path.join(at(id), f);
      if (existsSync(p)) files[f] = readFileSync(p, "utf8");
    }
    return sha(files) !== stored.made;
  };

  return {
    list() {
      if (!existsSync(dir)) return [];
      return readdirSync(dir).filter((n) => ID.test(n) && existsSync(path.join(dir, n, "design.json"))).sort().flatMap((id) => {
        try {
          const d = read(id);
          return [{ id, name: d.name[d.lang], color: d.color, icon: d.icon, screens: d.screens.length, edited: edited(id, d) }];
        } catch {
          return []; // not a design this can read
        }
      });
    },
    open(id) {
      const d = read(id);
      if (edited(id, d)) throw new Refused(409, `The code or the texts of ${id} were edited by hand. The designer would undo that, so it leaves the app alone.`);
      delete d.made;
      return d;
    },
    /** Keeps the design, and writes the app when there is nothing wrong with it. */
    save(design, { icon, create } = {}) {
      const id = design?.id;
      const home = at(id);
      if (create && existsSync(home)) throw new Refused(409, `There is an app called ${id} already.`);
      if (!create) {
        if (edited(id, read(id))) throw new Refused(409, `The code or the texts of ${id} were edited by hand. Nothing was saved.`);
      }
      let wrong;
      try {
        wrong = problems(design);
      } catch {
        throw new Refused(400, "That is not a design.");
      }
      const d = { ...design };
      delete d.made;
      // A published app's version belongs to its releases.
      const version = path.join(home, "version.txt");
      if (existsSync(version)) d.version = readFileSync(version, "utf8").trim();
      if (wrong.length) {
        // A draft. What was made before stays, with what tells whether it is edited.
        if (!create) {
          const before = read(id).made;
          if (before) d.made = before;
        }
      } else {
        const files = generate(d, words);
        for (const [f, content] of Object.entries(files)) write(path.join(home, f), content);
        if (icon) write(path.join(home, "icon.png"), icon);
        d.made = sha(byHand(files));
      }
      write(path.join(home, "design.json"), `${JSON.stringify(d, null, 2)}\n`);
      return { problems: wrong };
    },
    home: at,
    read,
  };
}

/** The bytes of a PNG the page drew, up to 96 x 96, or an error. */
export function pngOf(text) {
  const m = /^data:image\/png;base64,([A-Za-z0-9+/=]+)$/.exec(text ?? "");
  const b = m ? Buffer.from(m[1], "base64") : Buffer.alloc(0);
  const good = b.length > 24 && b.subarray(0, 8).equals(Buffer.from([137, 80, 78, 71, 13, 10, 26, 10])) && b.readUInt32BE(16) <= 96 && b.readUInt32BE(20) <= 96;
  if (!good) throw new Refused(400, "That is not an icon.");
  return b;
}

// ------------------------------------------------------------------ the simulator

const SIM_BUILD = path.join(REPO, "sim/build");
const SIM = path.join(SIM_BUILD, "aether_sim");
const WORK = path.join(SIM_BUILD, "designer"); // not in Git, like the rest of sim/build

function run(cmd, args, options = {}) {
  return new Promise((resolve) => {
    const child = spawn(cmd, args, { stdio: ["ignore", "pipe", "pipe"], timeout: 120000, ...options });
    let log = "";
    const keep = (b) => { log = (log + b).slice(-20000); };
    child.stdout.on("data", keep);
    child.stderr.on("data", keep);
    child.on("error", (e) => resolve({ code: -1, log: String(e.message) }));
    child.on("close", (code) => resolve({ code, log }));
  });
}

/** Builds the app and puts it on a card of the designer's. */
async function build(store, id, card) {
  if (!existsSync(SIM)) throw new Refused(503, "The simulator is not built yet. Run ./sim/run.sh once, and try again.");
  const wrong = problems(store.read(id));
  if (wrong.length) throw new Refused(422, wrong[0]);
  const home = store.home(id);
  const out = path.join(WORK, "out", id, `${Date.now()}`, "app.so");
  const r = await run("python3", [path.join(REPO, "tools/apps/build-app.py"), SIM_BUILD, out, path.join(home, `src/${id}.c`), "--i18n", path.join(home, "i18n"), "--api", "2.0"], { cwd: REPO });
  if (r.code) {
    const said = r.log.split("\n").filter((l) => /error|imports|Error/.test(l)).slice(0, 8).join("\n").slice(0, 2000);
    throw new Refused(500, `It did not build.\n${said}`);
  }
  const to = path.join(card, "apps", id);
  mkdirSync(to, { recursive: true });
  copyFileSync(out, path.join(to, "app.so"));
  for (const f of ["manifest.json", "icon.png"]) if (existsSync(path.join(home, f))) copyFileSync(path.join(home, f), path.join(to, f));
  rmSync(path.dirname(out), { recursive: true, force: true });
}

/** A folder to run the simulator in: its preferences are a file there. */
function place(name, lang, fresh) {
  const cwd = path.join(WORK, name);
  mkdirSync(path.join(cwd, "store"), { recursive: true });
  const nvs = path.join(cwd, "sim_nvs.txt");
  // Set up, without a lock screen, in the language of the design.
  if (fresh || !existsSync(nvs)) writeFileSync(nvs, `setup\tdone\ti\t1\nlock\ten\ti\t0\ni18n\tlang\ti\t${Math.max(0, LANGS.indexOf(lang))}\n`);
  return { cwd, env: (card) => ({ ...process.env, AETHER_SIM_SD: card, AETHER_SIM_STORE: path.join(cwd, "store") }) };
}

/** What the app really looks like, upright and sideways, as BMP data URLs. */
async function pictures(store, id, lang) {
  const card = path.join(WORK, "shots/card");
  rmSync(card, { recursive: true, force: true }); // the first time it is opened
  await build(store, id, card);
  return Promise.all([["upright", []], ["sideways", ["--landscape"]]].map(async ([name, args]) => {
    const p = place(`shots/${name}`, lang, true);
    const file = path.join(p.cwd, "shot.bmp");
    rmSync(file, { force: true });
    const r = await run(SIM, ["--shot", id, file, ...args], { cwd: p.cwd, env: { ...p.env(card), SDL_VIDEODRIVER: "dummy", SDL_AUDIODRIVER: "dummy" }, timeout: 60000 });
    if (!existsSync(file)) throw new Refused(500, `The simulator took no picture.\n${r.log.slice(-800)}`);
    return `data:image/bmp;base64,${readFileSync(file).toString("base64")}`;
  }));
}

let window_ = null; // the simulator this server opened
async function simulator(store, id, lang) {
  const card = path.join(WORK, "window/card");
  await build(store, id, card);
  window_?.kill();
  const p = place("window", lang, false);
  const child = spawn(SIM, [], { cwd: p.cwd, env: p.env(card), stdio: "ignore" });
  window_ = child;
  child.on("error", () => {});
  child.on("exit", () => { if (window_ === child) window_ = null; });
}

// ------------------------------------------------------------------ http

function send(res, status, body, type = "application/json; charset=utf-8") {
  res.writeHead(status, {
    "content-type": type, "cache-control": "no-store", "x-content-type-options": "nosniff",
    "content-security-policy": "default-src 'self'; img-src 'self' data:; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'",
  });
  res.end(body);
}

async function bodyOf(req) {
  const parts = [];
  let size = 0;
  for await (const b of req) {
    size += b.length;
    if (size > BODY_MAX) throw new Refused(413, "Too big.");
    parts.push(b);
  }
  try {
    return JSON.parse(Buffer.concat(parts).toString("utf8"));
  } catch {
    throw new Refused(400, "Not JSON.");
  }
}

export function createServer({ apps, words = sharedWords() }) {
  const store = createStore(apps, words);
  let queue = Promise.resolve(); // builds share folders, so one at a time
  const next = (job) => {
    const mine = queue.then(job);
    queue = mine.catch(() => {});
    return mine;
  };
  const api = {
    "GET /api/apps": () => ({ apps: store.list(), words }),
    "GET /api/app": (_b, url) => store.open(url.searchParams.get("id")),
    "POST /api/save": (b) => store.save(b.design, { create: !!b.create, icon: b.icon ? pngOf(b.icon) : undefined }),
    "POST /api/pictures": (b) => next(async () => ({ pictures: await pictures(store, b.id, b.lang) })),
    "POST /api/simulator": (b) => next(async () => { await simulator(store, b.id, b.lang); return {}; }),
  };
  return http.createServer(async (req, res) => {
    try {
      // A page from elsewhere may reach this port, by its number or through a
      // name that points here. It may not write files or start programs.
      const host = req.headers.host ?? "";
      if (!/^(localhost|127\.0\.0\.1):\d+$/.test(host)) throw new Refused(403, "Only from this computer.");
      if (req.headers.origin && req.headers.origin !== `http://${host}`) throw new Refused(403, "Only from the designer's own page.");
      if (req.method === "POST" && !/^application\/json\b/.test(req.headers["content-type"] ?? "")) throw new Refused(415, "Not JSON.");
      const url = new URL(req.url, `http://${host}`);
      if (req.method === "GET" && Object.hasOwn(PAGE, url.pathname)) {
        const [file, type] = PAGE[url.pathname];
        return send(res, 200, readFileSync(file), type);
      }
      const call = `${req.method} ${url.pathname}`;
      if (!Object.hasOwn(api, call)) throw new Refused(404, "Not found.");
      const answer = await api[call](req.method === "POST" ? await bodyOf(req) : null, url);
      send(res, 200, JSON.stringify(answer));
    } catch (e) {
      if (!(e instanceof Refused)) console.error(e);
      send(res, e.status ?? 500, JSON.stringify({ error: e instanceof Refused ? e.message : "Something failed. The terminal says what." }));
    }
  });
}

function listen(server, port, left = 20) {
  return new Promise((resolve, reject) => {
    const failed = (e) => (e.code === "EADDRINUSE" && left > 0 ? resolve(listen(server, port + 1, left - 1)) : reject(e));
    server.once("error", failed);
    server.listen(port, "127.0.0.1", () => {
      server.off("error", failed);
      resolve(port);
    });
  });
}

async function main() {
  const args = process.argv.slice(2);
  let port = Number(process.env.PORT) || 7341;
  let apps = path.join(REPO, "apps");
  let open = true;
  while (args.length) {
    const a = args.shift();
    if (a === "--port") port = Number(args.shift());
    else if (a === "--apps") apps = path.resolve(args.shift());
    else if (a === "--no-open") open = false;
    else {
      console.error(`Unknown argument: ${a}`);
      process.exit(1);
    }
  }
  const url = `http://localhost:${await listen(createServer({ apps }), port)}/`;
  console.log(`\nAether Designer: ${url}`);
  console.log(`Apps are kept in ${path.relative(process.cwd(), apps) || "."}/`);
  if (!existsSync(SIM)) console.log("The simulator is not built: run ./sim/run.sh once to try the apps.");
  console.log("Ctrl-C to stop.\n");
  process.on("exit", () => window_?.kill());
  for (const s of ["SIGINT", "SIGTERM"]) process.on(s, () => process.exit(0));
  if (open) {
    const cmd = { darwin: "open", win32: "start" }[platform()] ?? "xdg-open";
    const child = spawn(cmd, [url], { stdio: "ignore", detached: true, shell: platform() === "win32" });
    child.on("error", () => console.log(`(could not open a browser: go to ${url})`));
    child.unref();
  }
}

if (process.argv[1] === fileURLToPath(import.meta.url)) main();
