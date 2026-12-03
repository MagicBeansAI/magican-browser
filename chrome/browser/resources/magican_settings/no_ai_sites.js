// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

import {sendWithPromise} from 'chrome://resources/js/cr.js';

const form = document.querySelector('#add-site');
const input = document.querySelector('#site');
const sites = document.querySelector('#sites');
const empty = document.querySelector('#empty');
const error = document.querySelector('#error');

async function update(...args) {
  error.textContent = '';
  try {
    const response = await sendWithPromise('magicanNoAiSites', ...args);
    if (!response.ok) {
      error.textContent = response.error;
      return false;
    }
    sites.replaceChildren();
    empty.hidden = response.sites.length !== 0;
    for (const site of response.sites) {
      const row = document.createElement('li');
      const name = document.createElement('span');
      name.textContent = site;
      const remove = document.createElement('button');
      remove.textContent = 'Remove';
      remove.setAttribute('aria-label', `Remove ${site}`);
      remove.addEventListener('click', () => update(site, false));
      row.append(name, remove);
      sites.append(row);
    }
    return true;
  } catch {
    error.textContent = 'Could not load No AI site settings.';
    return false;
  }
}

form.addEventListener('submit', async event => {
  event.preventDefault();
  if (await update(input.value.trim(), true)) {
    input.value = '';
  }
});
update();
