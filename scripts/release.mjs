#!/usr/bin/env node
// One command release:  npm run release            (1.4.0 -> 1.4.1)
//                       npm run release -- minor   (1.4.0 -> 1.5.0)
//                       npm run release -- 2.0.0
// Bumps the versions, commits, tags and pushes. GitHub Actions then builds the firmware, the app
// UI and the Windows installer and publishes the release; every Deck app offers it as an update.
import { execSync } from "node:child_process";
import { createHash } from "node:crypto";
import { existsSync, readFileSync, writeFileSync, readdirSync, statSync, mkdirSync, rmSync } from "node:fs";
import { join, dirname } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const p = (...a) => join(root, ...a);
const sh = (cmd, quiet) => execSync(cmd, { cwd: root, encoding: "utf8", stdio: quiet ? "pipe" : "inherit" });
const out = (cmd) => {
  try {
    return execSync(cmd, { cwd: root, encoding: "utf8", stdio: "pipe" }).trim();
  } catch {
    return "";
  }
};
const fail = (m) => {
  console.error("\n✖ " + m + "\n");
  process.exit(1);
};
const read = (f) => readFileSync(p(f), "utf8");
const write = (f, s) => writeFileSync(p(f), s);

// ---------------------------------------------------------------- checks
if (!out("git --version")) fail("Git isn't installed. Get it from https://git-scm.com and run this again.");
if (!existsSync(p(".git"))) fail("This folder isn't a git repository yet. See README.md → Releases (one-time setup).");
const remote = out("git remote get-url origin");
const m = remote.match(/github\.com[:/]([^/]+)\/([^/.]+?)(\.git)?$/);
if (!m) fail(`No GitHub remote found (origin = "${remote}"). Run: git remote add origin https://github.com/<you>/<repo>.git`);
const repo = `${m[1]}/${m[2]}`;

// ---------------------------------------------------------------- versions
const parse = (v) => v.replace(/^v/, "").split(".").map((x) => parseInt(x) || 0);
const cmp = (a, b) => {
  const [x, y] = [parse(a), parse(b)];
  for (let i = 0; i < 3; i++) if (x[i] !== y[i]) return x[i] - y[i];
  return 0;
};
const appPkg = JSON.parse(read("app/package.json"));
const fwMatch = read("firmware/src/state.h").match(/#define FW_VERSION "([^"]+)"/);
const fwVersion = fwMatch ? fwMatch[1] : "0.0.0";
const lastTag = out("git describe --tags --abbrev=0 --match v*");
// one version line for everything: start from the highest of app / firmware / last release
let base = [appPkg.version, fwVersion, lastTag || "0.0.0"].sort(cmp).pop().replace(/^v/, "");
const arg = process.argv[2] || "patch";
let next;
if (/^\d+\.\d+\.\d+$/.test(arg)) next = arg;
else {
  const [a, b, c] = parse(base);
  next = arg === "major" ? `${a + 1}.0.0` : arg === "minor" ? `${a}.${b + 1}.0` : `${a}.${b}.${c + 1}`;
}
if (lastTag && cmp(next, lastTag) <= 0) fail(`${next} isn't newer than the last release ${lastTag}.`);
if (out(`git tag -l v${next}`)) fail(`Tag v${next} already exists.`);

// ---------------------------------------------------------------- what changed
const changed = (path) => !lastTag || out(`git diff --name-only ${lastTag} -- ${path}`) !== "" || out(`git status --porcelain -- ${path}`) !== "";
const fwChanged = changed("firmware");

// fingerprint of the native part (versions left out): decides UI-only update vs full installer
function files(dir) {
  if (!existsSync(dir)) return [];
  return readdirSync(dir).flatMap((n) => {
    const f = join(dir, n);
    return statSync(f).isDirectory() ? files(f) : [f];
  });
}
const h = createHash("sha256");
const tauri = p("app/src-tauri");
for (const f of [...files(join(tauri, "src")), ...files(join(tauri, "capabilities"))].sort()) h.update(f.slice(tauri.length)).update(readFileSync(f));
h.update(read("app/src-tauri/Cargo.toml").replace(/^version\s*=.*$/m, ""));
const conf = JSON.parse(read("app/src-tauri/tauri.conf.json"));
delete conf.version;
h.update(JSON.stringify(conf));
h.update(repo);
const core = h.digest("hex").slice(0, 12);

// ---------------------------------------------------------------- write
console.log(`\nDeck ${next}  (last release: ${lastTag || "none"})`);
appPkg.version = next;
write("app/package.json", JSON.stringify(appPkg, null, 2) + "\n");
write("app/src-tauri/tauri.conf.json", read("app/src-tauri/tauri.conf.json").replace(/"version":\s*"[^"]*"/, `"version": "${next}"`));
write("app/src-tauri/Cargo.toml", read("app/src-tauri/Cargo.toml").replace(/^version\s*=\s*"[^"]*"/m, `version = "${next}"`));
if (existsSync(p("app/src-tauri/Cargo.lock")))
  write("app/src-tauri/Cargo.lock", read("app/src-tauri/Cargo.lock").replace(/(name = "deck"\nversion = )"[^"]*"/, `$1"${next}"`));
write("app/src-tauri/update-repo.txt", repo);
write("app/src-tauri/core.txt", core);
if (fwChanged) write("firmware/src/state.h", read("firmware/src/state.h").replace(/#define FW_VERSION "[^"]*"/, `#define FW_VERSION "${next}"`));
console.log(`  app      ${next}`);
console.log(`  firmware ${fwChanged ? next : fwVersion + " (unchanged)"}`);
console.log(`  core     ${core}`);

// the workflow lives in scripts/ and is copied into place (keeps .github in sync)
mkdirSync(p(".github/workflows"), { recursive: true });
write(".github/workflows/release.yml", read("scripts/release-workflow.yml"));
if (existsSync(p("release.yml"))) rmSync(p("release.yml"));

// ---------------------------------------------------------------- publish
sh("git add -A");
sh(`git commit -q -m "Release v${next}"`);
sh(`git tag v${next}`);
sh("git push -q origin HEAD");
sh(`git push -q origin v${next}`);
console.log(`\n✔ Pushed v${next}. GitHub is building it now (about 10 min):`);
console.log(`  https://github.com/${repo}/actions`);
console.log(`  When it's done, the Deck app shows the update under Device.\n`);
