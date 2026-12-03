#!/usr/bin/env node
/**
 * export-theme-tokens.mjs
 *
 * Extracts and resolves CSS custom property design tokens for all 12 Magican theme families
 * (24 theme variants: light and dark) from app.css and themeStore.ts.
 * Emits plans/work/out/theme-tokens.json for the Chromium ColorProvider mixer.
 *
 * Usage:
 *   node plans/work/tools/export-theme-tokens.mjs
 */

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);

// Paths
const MAG_ROOT = process.env.MAG || '/Users/gouravd/Development/magicbeanbs100x/magician';
const FORK_ROOT = process.env.FORK || '/Volumes/SSD1/magican-browser/src';
const WORKTREE_ROOT = path.resolve(__dirname, '../../..');

const APP_CSS_PATH = path.resolve(MAG_ROOT, 'ui/unified-ui/src/app.css');
const THEME_STORE_PATH = path.resolve(MAG_ROOT, 'ui/unified-ui/src/lib/shared/stores/themeStore.ts');

if (!fs.existsSync(APP_CSS_PATH)) {
  console.error(`Error: app.css not found at ${APP_CSS_PATH}`);
  process.exit(1);
}
if (!fs.existsSync(THEME_STORE_PATH)) {
  console.error(`Error: themeStore.ts not found at ${THEME_STORE_PATH}`);
  process.exit(1);
}

// 1. Read VALID_THEMES from themeStore.ts
const themeStoreContent = fs.readFileSync(THEME_STORE_PATH, 'utf8');
const validThemesMatch = themeStoreContent.match(/export const VALID_THEMES = \[([\s\S]*?)\] as const;/);
if (!validThemesMatch) {
  console.error('Error: Could not extract VALID_THEMES from themeStore.ts');
  process.exit(1);
}

const VALID_THEMES = validThemesMatch[1]
  .split('\n')
  .map(line => line.replace(/\/\/.*/, '').trim())
  .filter(line => line.startsWith("'") || line.startsWith('"'))
  .map(line => line.replace(/['",]/g, '').trim());

console.log(`Loaded ${VALID_THEMES.length} themes from themeStore.ts`);

// Theme family metadata
const THEME_FAMILIES = [
  'sorbet',
  'sky',
  'candy',
  'longhand',
  'arcane-terminal',
  'retro-16bit',
  'mario-8bit',
  'risograph',
  'mixtape',
  'mono',
  'cartoon',
  'jarvis'
];

function getThemeMetadata(themeName) {
  let family = null;
  let mode = null;

  for (const f of THEME_FAMILIES) {
    if (themeName === f || themeName === `${f}-dark` || themeName === `${f}-light`) {
      family = f;
      break;
    }
  }

  // Determine light vs dark
  if (themeName.endsWith('-dark')) {
    mode = 'dark';
  } else if (themeName.endsWith('-light')) {
    mode = 'light';
  } else if (['arcane-terminal', 'retro-16bit', 'jarvis'].includes(themeName)) {
    // These themes are dark by default, with an explicit -light counterpart
    mode = 'dark';
  } else {
    // Default variants (sorbet, sky, candy, longhand, mario-8bit, risograph, mixtape, mono, cartoon) are light
    mode = 'light';
  }

  return { family: family || themeName, mode };
}

// 2. Parse app.css rules
const cssContent = fs.readFileSync(APP_CSS_PATH, 'utf8');

function parseCssRules(cssText) {
  const stripped = cssText.replace(/\/\*[\s\S]*?\*\//g, '');
  const rules = [];
  let i = 0;
  while (i < stripped.length) {
    const braceIdx = stripped.indexOf('{', i);
    if (braceIdx === -1) break;
    // Statement at-rules (`@tailwind base;`, `@import ...;`) end with `;` and
    // have no block: the selector is what follows the last one.
    const prelude = stripped.substring(i, braceIdx);
    const selector = prelude.substring(prelude.lastIndexOf(';') + 1).trim();
    let depth = 1;
    let j = braceIdx + 1;
    while (j < stripped.length && depth > 0) {
      if (stripped[j] === '{') depth++;
      else if (stripped[j] === '}') depth--;
      j++;
    }
    const body = stripped.substring(braceIdx + 1, j - 1);
    if (selector.startsWith('@layer')) {
      // Cascade layers are unconditional: their rules always apply.
      rules.push(...parseCssRules(body));
    } else if (selector.startsWith('@')) {
      // Conditional or non-style blocks (@media, @supports, @container,
      // @keyframes, @font-face) do not define a theme's default tokens.
      // Flattening them leaked e.g. the prefers-reduced-motion overrides
      // (--dur-*: 0ms) into every theme.
    } else {
      rules.push({ selector, body });
    }
    i = j;
  }
  return rules;
}

function extractDeclarations(body) {
  const decls = {};
  const lines = body.split(';');
  for (const line of lines) {
    const colonIdx = line.indexOf(':');
    if (colonIdx === -1) continue;
    const prop = line.substring(0, colonIdx).trim();
    const val = line.substring(colonIdx + 1).trim();
    if (prop.startsWith('--')) {
      decls[prop] = val;
    }
  }
  return decls;
}

const allRules = parseCssRules(cssContent);

// Collect base variables (:root, [data-theme])
const baseTokens = {};
const themeOverrides = {};
for (const theme of VALID_THEMES) {
  themeOverrides[theme] = {};
}

for (const rule of allRules) {
  const decls = extractDeclarations(rule.body);
  const keys = Object.keys(decls);
  if (keys.length === 0) continue;

  const selectors = rule.selector.split(',').map(s => s.trim());
  let isBase = false;

  for (const sel of selectors) {
    if (sel === ':root' || sel === '[data-theme]' || sel === ':root, [data-theme]') {
      isBase = true;
    }

    const match = sel.match(/^\[data-theme="([^"]+)"\]$/);
    if (match) {
      const themeName = match[1];
      if (themeOverrides[themeName]) {
        Object.assign(themeOverrides[themeName], decls);
      }
    }
  }

  if (isBase) {
    Object.assign(baseTokens, decls);
  }
}

console.log(`Base tokens extracted: ${Object.keys(baseTokens).length}`);

// 3. Resolve var() expressions
function resolveValue(val, tokens, visited = new Set()) {
  if (typeof val !== 'string' || !val.includes('var(')) {
    return val;
  }

  let result = '';
  let i = 0;
  while (i < val.length) {
    const varIdx = val.indexOf('var(', i);
    if (varIdx === -1) {
      result += val.substring(i);
      break;
    }
    result += val.substring(i, varIdx);

    let depth = 1;
    let j = varIdx + 4;
    while (j < val.length && depth > 0) {
      if (val[j] === '(') depth++;
      else if (val[j] === ')') depth--;
      j++;
    }

    if (depth !== 0) {
      result += val.substring(varIdx);
      break;
    }

    const inner = val.substring(varIdx + 4, j - 1).trim();
    let commaIdx = -1;
    let parenDepth = 0;
    for (let k = 0; k < inner.length; k++) {
      if (inner[k] === '(') parenDepth++;
      else if (inner[k] === ')') parenDepth--;
      else if (inner[k] === ',' && parenDepth === 0) {
        commaIdx = k;
        break;
      }
    }

    let varName;
    let fallback;
    if (commaIdx !== -1) {
      varName = inner.substring(0, commaIdx).trim();
      fallback = inner.substring(commaIdx + 1).trim();
    } else {
      varName = inner;
      fallback = undefined;
    }

    if (visited.has(varName)) {
      result += fallback !== undefined ? resolveValue(fallback, tokens, visited) : `var(${inner})`;
    } else if (tokens[varName] !== undefined && tokens[varName] !== 'initial') {
      visited.add(varName);
      result += resolveValue(tokens[varName], tokens, visited);
      visited.delete(varName);
    } else if (fallback !== undefined) {
      result += resolveValue(fallback, tokens, visited);
    } else {
      result += `var(${inner})`;
    }

    i = j;
  }
  return result;
}

// 4. Assemble output per theme and mode
const output = {
  meta: {
    description: 'Magican theme tokens export for Chromium ColorProvider mixer',
    source: 'ui/unified-ui/src/app.css',
    totalThemes: VALID_THEMES.length,
    themeFamilies: THEME_FAMILIES.length,
    exportedAt: new Date().toISOString()
  },
  themes: {}
};

for (const theme of VALID_THEMES) {
  const { family, mode } = getThemeMetadata(theme);
  const combinedRaw = { ...baseTokens, ...themeOverrides[theme] };
  const resolvedTokens = {};

  for (const [prop, val] of Object.entries(combinedRaw)) {
    resolvedTokens[prop] = resolveValue(val, combinedRaw);
  }

  output.themes[theme] = {
    name: theme,
    family,
    mode,
    tokens: resolvedTokens,
    rawTokens: combinedRaw
  };
}

// 5. Write output to plans/work/out/theme-tokens.json
const targets = [
  path.resolve(FORK_ROOT, 'plans/work/out/theme-tokens.json'),
  path.resolve(WORKTREE_ROOT, 'plans/work/out/theme-tokens.json')
];

const jsonString = JSON.stringify(output, null, 2);

for (const target of targets) {
  try {
    fs.mkdirSync(path.dirname(target), { recursive: true });
    fs.writeFileSync(target, jsonString, 'utf8');
    console.log(`Wrote theme tokens to: ${target}`);
  } catch (err) {
    console.warn(`Could not write to ${target}: ${err.message}`);
  }
}

console.log('Theme tokens export completed successfully.');
