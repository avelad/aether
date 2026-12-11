#!/usr/bin/env node
// Serves the device page — one connection to the device; System (versions,
// updates, the flasher), Apps and Files in tabs — and opens a browser at it.
//
//   npm run web
//   npm run web -- --tab apps --apps <dir> --port 8080 --no-open
//
// The flasher writes what `npm run build` left in dist/, and fetches a URL the
// user pastes through /fetch. The store's catalogue is the .aeapp packages in
// --apps (default dist/apps/, where tools/apps/build-all-apps.py puts them),
// read again on every page load. The page on GitHub Pages is the same files
// with the newest release instead (tools/docs/build.mjs).
//
// No dependencies of its own: node:http and the files on disk. esptool-js is
// served straight out of node_modules — its published bundle.js is a single
// self-contained ES module, so there is no build step and nothing is fetched
// from a CDN. See docs/BUILD-AND-FLASH.md § 2.1 and docs/FILE-SERVICE.md § 7.

import { createReadStream, existsSync, statSync } from "node:fs";
import { Readable } from "node:stream";
import http from "node:http";
import { spawn } from "node:child_process";
import { platform } from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { buildCatalog, catalogText } from "./catalog.mjs";

const HERE = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(HERE, "../..");
const PUBLIC = path.join(HERE, "public");
const DIST = path.join(ROOT, "dist");
const ESPTOOL = path.join(ROOT, "node_modules", "esptool-js", "bundle.js");
const SPARK_MD5 = path.join(ROOT, "node_modules", "spark-md5", "spark-md5.js");
// The project's one logo, served as is: favicon and header mark alike.
const LOGO = path.join(ROOT, "assets", "logo", "aether-logo.svg");

// A browser fetch to a release asset almost always dies on CORS, so Node
// downloads it and hands it over. The server listens on 127.0.0.1 only and the
// URL is one the user pasted, but keep the obvious rails on anyway.
const FETCH_MAX = 64 * 1024 * 1024;

async function proxyFetch(res, raw) {
  let target;
  try {
    target = new URL(raw);
  } catch {
    return send(res, 400, "Not a URL");
  }
  if (target.protocol !== "http:" && target.protocol !== "https:") {
    return send(res, 400, `Only http and https, not ${target.protocol}`);
  }
  let upstream;
  try {
    upstream = await fetch(target, { redirect: "follow" });
  } catch (e) {
    return send(res, 502, String(e.cause?.message ?? e.message ?? e));
  }
  if (!upstream.ok) return send(res, 502, `${upstream.status} ${upstream.statusText}`);

  const len = Number(upstream.headers.get("content-length") ?? 0);
  if (len > FETCH_MAX) return send(res, 502, `Too big: ${len} bytes`);

  res.writeHead(200, {
    "content-type": "application/octet-stream",
    "cache-control": "no-store",
    // The page uses this to tell a manifest from a firmware image.
    "x-upstream-type": upstream.headers.get("content-type") ?? "",
  });
  if (!upstream.body) return res.end();
  Readable.fromWeb(upstream.body).pipe(res);
}

const TYPES = {
  ".html": "text/html; charset=utf-8",
  ".css": "text/css; charset=utf-8",
  ".js": "text/javascript; charset=utf-8",
  ".mjs": "text/javascript; charset=utf-8",
  ".json": "application/json; charset=utf-8",
  ".svg": "image/svg+xml",
  ".png": "image/png",
  ".ico": "image/x-icon",
  ".bin": "application/octet-stream",
};

function parseArgs(argv) {
  const o = { port: Number(process.env.PORT) || 7331, open: true, tab: "system", apps: path.join(DIST, "apps") };
  for (let i = 0; i < argv.length; i++) {
    const [k, v] = argv[i].includes("=") ? argv[i].split(/=(.*)/s) : [argv[i], argv[i + 1]];
    const take = () => (argv[i].includes("=") ? v : (i++, v));
    if (k === "--port") o.port = Number(take());
    else if (k === "--tab") o.tab = take();
    else if (k === "--apps") o.apps = path.resolve(take());
    else if (k === "--no-open") o.open = false;
    else {
      console.error(`Unknown argument: ${argv[i]}`);
      process.exit(1);
    }
  }
  return o;
}

const opts = parseArgs(process.argv.slice(2));

/** Resolve a URL path inside a directory, refusing anything that escapes it. */
function safeJoin(base, rel) {
  const p = path.resolve(base, `.${path.posix.normalize(rel)}`);
  return p === base || p.startsWith(base + path.sep) ? p : null;
}

function send(res, status, body, type = "text/plain; charset=utf-8") {
  res.writeHead(status, { "content-type": type, "cache-control": "no-store" });
  res.end(body);
}

function sendFile(res, file) {
  if (!existsSync(file) || !statSync(file).isFile()) return send(res, 404, "Not found");
  res.writeHead(200, {
    "content-type": TYPES[path.extname(file)] ?? "application/octet-stream",
    "content-length": statSync(file).size,
    // Firmware changes under the same URL on every build; never cache it.
    "cache-control": "no-store",
  });
  createReadStream(file).pipe(res);
}

function handle(req, res) {
  const url = new URL(req.url, "http://localhost");
  let p = decodeURIComponent(url.pathname);
  if (p === "/") p = "/index.html";

  if (p === "/flasher/vendor/esptool-js.js") return sendFile(res, ESPTOOL);
  if (p === "/flasher/vendor/spark-md5.js") return sendFile(res, SPARK_MD5);

  // The store's catalogue, made from --apps on every request.
  if (p === "/catalog.json" || p === "/catalog.txt" || p.startsWith("/apps/")) {
    const { catalog, files } = buildCatalog(opts.apps);
    if (p === "/catalog.json") return send(res, 200, JSON.stringify(catalog), TYPES[".json"]);
    if (p === "/catalog.txt") return send(res, 200, catalogText(catalog), "text/plain; charset=utf-8");
    const file = files[p.slice(1)];
    return file ? send(res, 200, file, TYPES[path.extname(p)] ?? "application/octet-stream") : send(res, 404, "Not found");
  }
  if (p === "/logo.svg" || p === "/favicon.ico") return sendFile(res, LOGO);

  if (p === "/fetch") {
    const target = url.searchParams.get("url");
    if (!target) return send(res, 400, "Missing url");
    return void proxyFetch(res, target);
  }

  // The one repository document the page links to, rather than restating the
  // download-mode procedure in a card that would go stale.
  if (p === "/doc/coproc") {
    res.writeHead(200, { "content-type": "text/plain; charset=utf-8", "cache-control": "no-store" });
    return createReadStream(path.join(ROOT, "coproc", "README.md")).pipe(res);
  }

  if (p.startsWith("/dist/")) {
    const f = safeJoin(DIST, p.slice(5));
    return f ? sendFile(res, f) : send(res, 403, "Forbidden");
  }

  const f = safeJoin(PUBLIC, p);
  return f ? sendFile(res, f) : send(res, 403, "Forbidden");
}

function openBrowser(url) {
  const cmd = { darwin: "open", win32: "start" }[platform()] ?? "xdg-open";
  const child = spawn(cmd, [url], { stdio: "ignore", detached: true, shell: platform() === "win32" });
  child.on("error", () => console.log(`(could not open a browser — go to ${url})`));
  child.unref();
}

/** Listen on `port`, or the next free one if it is taken. */
function listen(server, port, attemptsLeft = 20) {
  return new Promise((resolve, reject) => {
    server.once("error", (e) => {
      if (e.code === "EADDRINUSE" && attemptsLeft > 0) {
        resolve(listen(server, port + 1, attemptsLeft - 1));
      } else reject(e);
    });
    server.listen(port, "127.0.0.1", () => resolve(port));
  });
}

async function main() {
  const { port, open, tab } = opts;

  if (!existsSync(ESPTOOL) || !existsSync(SPARK_MD5)) {
    console.error(
      "\nFlasher dependencies are missing (esptool-js / spark-md5).\n" +
        "\n  npm install\n",
    );
    process.exit(1);
  }
  if (!existsSync(path.join(DIST, "manifest.json"))) {
    console.log("dist/manifest.json is missing — the page will say so. Run `npm run build`.");
  }

  const server = http.createServer(handle);
  const actual = await listen(server, port);
  const url = `http://localhost:${actual}/#${tab}`;
  const apps = buildCatalog(opts.apps).catalog.apps.length;

  console.log(`\nAether flasher, app store and files: ${url}`);
  console.log(`Store catalogue: ${apps} app(s) from ${path.relative(ROOT, opts.apps) || "."}/` +
    (apps ? "" : " — build them with tools/apps/build-all-apps.py, or install a file from the page"));
  console.log("WebSerial needs a Chromium desktop browser (Chrome, Edge, Opera, Brave).");
  console.log("Ctrl-C to stop.\n");
  if (open) openBrowser(url);
}

main();
