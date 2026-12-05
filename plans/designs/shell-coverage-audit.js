#!/usr/bin/env node
/* Static gate against a Magician checkout. No build or running app required. */
"use strict";
const { execFileSync } = require("node:child_process");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const coverage = require("./shell-coverage-data.js");

const repo = process.argv[2];
if (!repo) {
  console.error("Usage: node plans/designs/shell-coverage-audit.js <path-to-magician-checkout>");
  process.exit(2);
}

const prefix = "ui/unified-ui/src/routes/";
const tracked = execFileSync("git", ["-C", repo, "ls-files", "-z", prefix], { encoding: "utf8" }).split("\0");
const routes = new Set(tracked
  .filter(path => /\/\+page\.(?:svelte|[jt]s)$/.test(path))
  .map(path => "/" + path.slice(prefix.length).split("/").slice(0, -1)
    .filter(part => !part.startsWith("(")).join("/")));

const source = path => readFileSync(join(repo, path), "utf8");
const accounts = [...source("ui/unified-ui/src/lib/settings/accountSections.ts").matchAll(/\bid: '([^']+)', label:/g)]
  .map(match => "account:" + match[1]);
function settings(file, path) {
  const index = source("ui/unified-ui/src/lib/settings/" + file);
  const cards = [...index.matchAll(/\bid: '([^']+)',\s*title:/g)].map(match => match[1]);
  const categories = [...index.matchAll(/\bid: '([^']+)',\s*label: '[^']+',\s*cards:/g)].map(match => match[1]);
  const aliases = [...index.matchAll(/\banchors: \[([^\]]+)\]/g)].flatMap(([, list]) =>
    [...list.matchAll(/'([^']+)'/g)].map(match => match[1]));
  return [
    ...cards.map(id => `setting:${path}#${id}`),
    ...categories.map(id => `setting-category:${path}#${id}`),
    ...aliases.filter(id => !cards.includes(id) && !accounts.includes(id.replace(/^account-/, "account:")))
      .map(id => `setting-alias:${path}#${id}`)
  ];
}
const skillsFile = prefix + "(app)/skills/skillsView.ts";
const tabLabels = source(skillsFile).match(/export const TAB_LABELS[^=]+ = \{([^}]+)}/)[1];
const skills = [...tabLabels.matchAll(/\b(\w+): '[^']+'/g)].map(match => "skills-tab:" + match[1]);
const routing = [...source(prefix + "(app)/settings/model-routing/+page.svelte").matchAll(/role="tab" id="rt-tab-([a-z-]+)"/g)]
  .map(match => "model-routing-" + match[1]);
const expected = new Set([...Array.from(routes, route => "route:" + route),
  ...settings("settingsIndex.ts", "/settings"), ...settings("thisMacIndex.ts", "/settings/this-mac"),
  ...accounts, ...skills, ...routing]);

const byId = new Map(coverage.rows.map(row => [row.id, row]));
const absent = [...expected].filter(id => !byId.has(id));
const stale = coverage.rows.filter(row => row.originFiles && !expected.has(row.id));
const misplaced = coverage.missing();
const duplicated = byId.size !== coverage.rows.length;
if (absent.length || stale.length || misplaced.length || duplicated) {
  console.error("BLOCKED: source inventory and shell coverage differ.");
  for (const id of absent) console.error("Missing row:", id);
  for (const row of stale) console.error("Stale source row:", row.id);
  for (const row of misplaced) console.error("Missing home or owner:", row.id);
  if (duplicated) console.error("Duplicate coverage IDs.");
  process.exitCode = 1;
} else {
  console.log(`PASS: ${routes.size} Svelte routes, ${expected.size - routes.size} settings/skills entries, ${coverage.rows.length} total rows with homes in all modes.`);
}
