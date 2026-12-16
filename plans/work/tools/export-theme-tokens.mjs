#!/usr/bin/env node
/**
 * export-theme-tokens.mjs
 *
 * Resolves design tokens from app.css and tokens.css for the 24 variants in
 * themePreference.ts.
 * Emits plans/work/out/theme-tokens.json for the Chromium ColorProvider mixer.
 *
 * Usage:
 *   node plans/work/tools/export-theme-tokens.mjs [output.json]
 */

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);

// Paths
const MAG_ROOT = process.env.MAG || '/Users/gouravd/Development/magicbeanbs100x/magician';
const WORKTREE_ROOT = path.resolve(__dirname, '../../..');

const CSS_PATHS = ['ui/unified-ui/src/app.css',
  'ui/unified-ui/src/lib/design/tokens.css'];
const THEME_REGISTRY_PATH = path.resolve(MAG_ROOT, 'ui/unified-ui/src/lib/shared/themePreference.ts');

if (!fs.existsSync(THEME_REGISTRY_PATH)) {
  console.error(`Error: themePreference.ts not found at ${THEME_REGISTRY_PATH}`);
  process.exit(1);
}

// 1. Read VALID_THEMES from themePreference.ts
const themeRegistryContent = fs.readFileSync(THEME_REGISTRY_PATH, 'utf8');
const validThemesMatch = themeRegistryContent.match(/export const VALID_THEMES = \[([\s\S]*?)\] as const;/);
if (!validThemesMatch) {
  console.error('Error: Could not extract VALID_THEMES from themePreference.ts');
  process.exit(1);
}

const VALID_THEMES = validThemesMatch[1]
  .split('\n')
  .map(line => line.replace(/\/\/.*/, '').trim())
  .filter(line => line.startsWith("'") || line.startsWith('"'))
  .map(line => line.replace(/['",]/g, '').trim());

console.log(`Loaded ${VALID_THEMES.length} themes from themePreference.ts`);

// Theme family metadata
const THEME_FAMILIES = [
  'sorbet',
  'sky',
  'candy',
  // Aurora Night (AU3.em.35): one night palette, no light sibling.
  'aurora',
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
  } else if (['arcane-terminal', 'retro-16bit', 'jarvis', 'aurora'].includes(themeName)) {
    // These themes are dark by default, with an explicit -light counterpart.
    // Aurora has none: it is the night palette on both sides.
    mode = 'dark';
  } else {
    // Default variants (sorbet, sky, candy, longhand, mario-8bit, risograph, mixtape, mono, cartoon) are light
    mode = 'light';
  }

  return { family: family || themeName, mode };
}

// 2. Parse app.css rules
const cssContent = CSS_PATHS.map(file =>
  fs.readFileSync(path.resolve(MAG_ROOT, file), 'utf8')).join('\n');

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

const allRules = parseCssRules(cssContent).map(({selector, body}) => ({
  selectors: selector.split(',').map(part => part.trim()),
  declarations: extractDeclarations(body),
}));

function themeTokens(theme) {
  // Match selectors on the themed HTML root. A doubled theme attribute
  // overrides single-attribute roles regardless of their source order.
  const attribute = `[data-theme="${theme}"]`;
  const matched = allRules.flatMap(({selectors, declarations}) => {
    const specificity = Math.max(...selectors.map(selector => {
      if (selector === attribute + '[data-theme]') return 2;
      if ([':root', '[data-theme]', attribute].includes(selector)) return 1;
      return 0;
    }));
    return specificity ? [{specificity, declarations}] : [];
  });
  matched.sort((a, b) => a.specificity - b.specificity);
  return Object.assign({}, ...matched.map(match => match.declarations));
}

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
    source: CSS_PATHS.join(', '),
    totalThemes: VALID_THEMES.length,
    themeFamilies: THEME_FAMILIES.length,
    exportedAt: new Date().toISOString()
  },
  themes: {}
};

for (const theme of VALID_THEMES) {
  const { family, mode } = getThemeMetadata(theme);
  const combinedRaw = themeTokens(theme);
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

// 5. Write only inside the worktree unless an output path is given.
const target = process.argv[2] ??
  path.resolve(WORKTREE_ROOT, 'plans/work/out/theme-tokens.json');
fs.mkdirSync(path.dirname(target), {recursive: true});
fs.writeFileSync(target, JSON.stringify(output, null, 2), 'utf8');
console.log(`Wrote theme tokens to: ${target}`);
