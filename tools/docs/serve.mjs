#!/usr/bin/env node
// Serves the documentation site locally, rendered from the Markdown.
//
//   npm run docs
//   npm run docs -- --port 8080 --no-open
//
// The same pages `npm run docs:build` publishes (site.mjs renders both), plus
// what only makes sense on this machine: a source viewer for links into the
// code, and pages that reload themselves when their file changes on disk.
// Read-only; listens on 127.0.0.1 only. See docs/BUILD-AND-FLASH.md §3.

import { existsSync, readFileSync, statSync, watch } from "node:fs";
import http from "node:http";
import { spawn } from "node:child_process";
import { platform } from "node:os";
import path from "node:path";
import { createSite, repoPath, ROOT, PUBLIC, LOGO, TYPES } from "./site.mjs";

function parseArgs(argv) {
  let port = Number(process.env.PORT) || 7340;
  let open = true;
  for (let i = 0; i < argv.length; i++) {
    if (argv[i] === "--port") port = Number(argv[++i]);
    else if (argv[i].startsWith("--port=")) port = Number(argv[i].slice(7));
    else if (argv[i] === "--no-open") open = false;
    else {
      console.error(`Unknown argument: ${argv[i]}`);
      process.exit(1);
    }
  }
  return { port, open };
}

const site = createSite({ base: "/", repoUrl: process.env.AETHER_REPO_URL ?? "https://github.com/avelad/aether", live: true });

// ------------------------------------------------------------------ live reload

const listeners = new Set();
function broadcast(rel) {
  for (const res of listeners) res.write(`data: ${JSON.stringify({ path: rel })}\n\n`);
}
function watchTree(dir) {
  try {
    watch(path.join(ROOT, dir), { recursive: true }, (_e, f) => {
      if (f && f.endsWith(".md")) broadcast(path.posix.join(dir, f.split(path.sep).join("/")));
    });
  } catch {}
}

// ------------------------------------------------------------------ http

function send(res, status, body, type = "text/plain; charset=utf-8") {
  res.writeHead(status, { "content-type": type, "cache-control": "no-store" });
  res.end(body);
}

function sendFile(res, abs, type) {
  if (!existsSync(abs) || !statSync(abs).isFile()) return send(res, 404, site.notFound(""), TYPES[".html"]);
  res.writeHead(200, { "content-type": type ?? TYPES[path.extname(abs).toLowerCase()] ?? "text/plain; charset=utf-8", "cache-control": "no-store" });
  res.end(readFileSync(abs));
}

function handle(req, res) {
  const url = new URL(req.url, "http://localhost");
  let p;
  try {
    p = decodeURIComponent(url.pathname);
  } catch {
    return send(res, 400, "Bad path");
  }
  try {
    if (p === "/" || p === "/index.html") return send(res, 200, site.home().html, TYPES[".html"]);
    if (p.endsWith(".html")) {
      const rel = repoPath(p.slice(1).replace(/\.html$/, ".md"));
      if (!rel || !existsSync(path.join(ROOT, rel))) return send(res, 404, site.notFound(p.slice(1)), TYPES[".html"]);
      return send(res, 200, site.page(rel).html, TYPES[".html"]);
    }
  } catch (e) {
    return send(res, 500, String(e.stack ?? e));
  }
  if (p.startsWith("/raw/")) {
    const rel = repoPath(p.slice(5));
    if (!rel) return send(res, 403, "Forbidden");
    return sendFile(res, path.join(ROOT, rel));
  }
  if (p.startsWith("/src/")) {
    const rel = repoPath(p.slice(5));
    if (!rel || !existsSync(path.join(ROOT, rel)) || !statSync(path.join(ROOT, rel)).isFile())
      return send(res, 404, site.notFound(p.slice(5)), TYPES[".html"]);
    return send(res, 200, site.sourcePage(rel), TYPES[".html"]);
  }
  if (p === "/logo.svg" || p === "/favicon.ico") return sendFile(res, LOGO, TYPES[".svg"]);
  if (p === "/search-index.json") return send(res, 200, JSON.stringify(site.searchIndex()), TYPES[".json"]);
  if (p === "/api/events") {
    res.writeHead(200, { "content-type": "text/event-stream", "cache-control": "no-store", connection: "keep-alive" });
    res.write(": connected\n\n");
    listeners.add(res);
    req.on("close", () => listeners.delete(res));
    return;
  }
  if (p.startsWith("/static/")) {
    const f = path.resolve(PUBLIC, `.${path.posix.normalize(p.slice(7))}`);
    if (!f.startsWith(PUBLIC + path.sep)) return send(res, 403, "Forbidden");
    return sendFile(res, f);
  }
  // Images and other files the pages reference, at their repository path.
  const rel = repoPath(p.slice(1));
  if (rel && TYPES[path.extname(rel).toLowerCase()] && !rel.endsWith(".html")) return sendFile(res, path.join(ROOT, rel));
  return send(res, 404, site.notFound(p.slice(1)), TYPES[".html"]);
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
      if (e.code === "EADDRINUSE" && attemptsLeft > 0) resolve(listen(server, port + 1, attemptsLeft - 1));
      else reject(e);
    });
    server.listen(port, "127.0.0.1", () => resolve(port));
  });
}

async function main() {
  const { port, open } = parseArgs(process.argv.slice(2));
  for (const d of ["docs", "sim", "coproc", "hardware", "tools"]) watchTree(d);
  try {
    watch(ROOT, (_e, f) => f && f.endsWith(".md") && broadcast(f));
  } catch {}

  const server = http.createServer(handle);
  const actual = await listen(server, port);
  const url = `http://localhost:${actual}/`;
  console.log(`\nAether docs: ${url}`);
  console.log("Rendered from the Markdown on every request; nothing is written. Ctrl-C to stop.\n");
  if (open) openBrowser(url);
}

main();
