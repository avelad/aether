#!/usr/bin/env node
// The website, on this computer: the same pages GitHub Pages has, at the same
// addresses, and a browser opened on it.
//
//   npm run web
//   npm run web -- --page device/#apps --apps <dir> --port 8080 --no-open
//
// The pages are rendered from the Markdown on each request (tools/docs/site.mjs)
// and reload themselves when their file changes; links into the code open a
// viewer of this checkout. The device page, at /device/, writes what `npm run
// build` left in dist/, and fetches a URL the user pastes through /fetch. The
// Store's catalogue is the .aeapp packages in --apps (default dist/apps/, where
// tools/apps/build-all-apps.py puts them), read again on every page load. On
// GitHub Pages it writes the newest release instead (tools/docs/build.mjs).
//
// node:http and the files on disk: no build step, and nothing comes from a CDN
// (esptool-js is served out of node_modules). Listens on 127.0.0.1 only. See
// docs/BUILD-AND-FLASH.md §2 and §3.

import { createReadStream, existsSync, readFileSync, statSync, watch } from "node:fs";
import { Readable } from "node:stream";
import http from "node:http";
import { spawn } from "node:child_process";
import { platform } from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { buildCatalog, catalogText } from "./catalog.mjs";
import { createSite, redirectPage, repoPath, REDIRECTS, PUBLIC as SITE_PUBLIC, TYPES as SITE_TYPES } from "../docs/site.mjs";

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

const TYPES = { ...SITE_TYPES, ".mjs": SITE_TYPES[".js"], ".ico": "image/x-icon", ".bin": "application/octet-stream" };

function parseArgs(argv) {
  const o = { port: Number(process.env.PORT) || 7331, open: true, page: "", apps: path.join(DIST, "apps") };
  for (let i = 0; i < argv.length; i++) {
    const [k, v] = argv[i].includes("=") ? argv[i].split(/=(.*)/s) : [argv[i], argv[i + 1]];
    const take = () => (argv[i].includes("=") ? v : (i++, v));
    if (k === "--port") o.port = Number(take());
    else if (k === "--page") o.page = take();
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

const site = createSite({ base: "/", repoUrl: process.env.AETHER_REPO_URL ?? "https://github.com/avelad/aether", live: true });
const html = (res, body, status = 200) => send(res, status, body, TYPES[".html"]);

// ------------------------------------------------------------------ the device page, at /device/

function device(res, p) {
  if (p === "/" || p === "/index.html") return html(res, site.devicePage(readFileSync(path.join(PUBLIC, "index.html"), "utf8")));
  if (p === "/flasher/vendor/esptool-js.js") return sendFile(res, ESPTOOL);
  if (p === "/flasher/vendor/spark-md5.js") return sendFile(res, SPARK_MD5);
  // The store's catalogue, made from --apps on every request.
  if (p === "/catalog.json" || p === "/catalog.txt" || p.startsWith("/apps/")) {
    const { catalog, files } = buildCatalog(opts.apps);
    if (p === "/catalog.json") return send(res, 200, JSON.stringify(catalog), TYPES[".json"]);
    if (p === "/catalog.txt") return send(res, 200, catalogText(catalog));
    const file = files[p.slice(1)];
    return file ? send(res, 200, file, TYPES[path.extname(p)] ?? "application/octet-stream") : send(res, 404, "Not found");
  }
  if (p.startsWith("/dist/")) {
    const f = safeJoin(DIST, p.slice(5));
    return f ? sendFile(res, f) : send(res, 403, "Forbidden");
  }
  const f = safeJoin(PUBLIC, p);
  return f ? sendFile(res, f) : send(res, 403, "Forbidden");
}

// ------------------------------------------------------------------ pages that reload when their file changes

const listeners = new Set();
function changed(rel) {
  for (const res of listeners) res.write(`data: ${JSON.stringify({ path: rel })}\n\n`);
}
function watchTree(dir) {
  try {
    watch(path.join(ROOT, dir), { recursive: true }, (_e, f) => {
      if (f?.endsWith(".md")) changed(path.posix.join(dir, f.split(path.sep).join("/")));
    });
  } catch {} // no recursive watch on this system: reload by hand
}

// ------------------------------------------------------------------ http

function handle(req, res) {
  const url = new URL(req.url, "http://localhost");
  let p;
  try {
    p = decodeURIComponent(url.pathname);
  } catch {
    return send(res, 400, "Bad path");
  }
  if (p === "/fetch") {
    const target = url.searchParams.get("url");
    if (!target) return send(res, 400, "Missing url");
    return void proxyFetch(res, target);
  }
  if (p === "/device") {
    res.writeHead(302, { location: "/device/" });
    return res.end();
  }
  if (p.startsWith("/device/")) return device(res, p.slice(7));

  try {
    if (p === "/" || p === "/index.html") return html(res, site.home().html);
    if (REDIRECTS[p.slice(1)]) return html(res, redirectPage(`/${REDIRECTS[p.slice(1)]}`));
    if (p.endsWith(".html")) {
      const rel = repoPath(p.slice(1).replace(/\.html$/, ".md"));
      if (!rel || rel.startsWith("docs/internal/") || !existsSync(path.join(ROOT, rel))) return html(res, site.notFound(p.slice(1)), 404);
      return html(res, site.page(rel).html);
    }
    if (p === "/search-index.json") return send(res, 200, JSON.stringify(site.searchIndex()), TYPES[".json"]);
  } catch (e) {
    return send(res, 500, String(e.stack ?? e));
  }
  if (p === "/logo.svg" || p === "/favicon.ico") return sendFile(res, LOGO);
  if (p === "/api/events") {
    res.writeHead(200, { "content-type": "text/event-stream", "cache-control": "no-store", connection: "keep-alive" });
    res.write(": connected\n\n");
    listeners.add(res);
    req.on("close", () => listeners.delete(res));
    return;
  }
  if (p.startsWith("/static/")) {
    const f = safeJoin(SITE_PUBLIC, p.slice(7));
    return f ? sendFile(res, f) : send(res, 403, "Forbidden");
  }
  // This checkout's files: a source in the viewer, a file as it is, and the
  // images the pages reference at their repository path.
  const [, kind, rest] = /^\/(src|raw)\/(.*)$/.exec(p) ?? [null, null, p.slice(1)];
  const rel = repoPath(rest);
  const there = rel && existsSync(path.join(ROOT, rel)) && statSync(path.join(ROOT, rel)).isFile();
  if (there && kind === "src") return html(res, site.sourcePage(rel));
  if (there && kind === "raw") return send(res, 200, readFileSync(path.join(ROOT, rel)), TYPES[path.extname(rel).toLowerCase()] ?? "text/plain; charset=utf-8");
  if (there && TYPES[path.extname(rel).toLowerCase()]) return sendFile(res, path.join(ROOT, rel));
  return html(res, site.notFound(rest), 404);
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
  const { port, open, page } = opts;

  if (!existsSync(ESPTOOL) || !existsSync(SPARK_MD5)) {
    console.error(
      "\nFlasher dependencies are missing (esptool-js / spark-md5).\n" +
        "\n  npm install\n",
    );
    process.exit(1);
  }
  if (!existsSync(path.join(DIST, "manifest.json"))) {
    console.log("dist/manifest.json is missing: the device page will say so. Run `npm run build`.");
  }

  for (const d of ["docs", "sim", "coproc", "hardware", "tools"]) watchTree(d);
  const server = http.createServer(handle);
  const actual = await listen(server, port);
  const url = `http://localhost:${actual}/${page.replace(/^\//, "")}`;
  const apps = buildCatalog(opts.apps).catalog.apps.length;

  console.log(`\nAether: ${url}`);
  console.log(`The device page writes dist/: http://localhost:${actual}/device/`);
  console.log(`Store catalogue: ${apps} app(s) from ${path.relative(ROOT, opts.apps) || "."}/` +
    (apps ? "" : " — build them with tools/apps/build-all-apps.py, or install a file from the page"));
  console.log("Connecting a device needs a Chromium desktop browser (Chrome, Edge, Opera, Brave).");
  console.log("Ctrl-C to stop.\n");
  if (open) openBrowser(url);
}

main();
