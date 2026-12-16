// Synthetic local page. The harness controls completion and replacement
// explicitly, without timers, external services or a production profile.
'use strict';
const search = document.querySelector('input');
const results = document.querySelector('section');
const updates = document.querySelector('aside');
let generation = 1;
let activations = 0;
search.addEventListener('input', () => {
  ++generation;
  search.setAttribute('aria-description', 'Query generation ' + generation);
  results.replaceChildren();
  results.setAttribute('aria-label', 'Results generation ' + generation + ' pending');
  results.setAttribute('aria-busy', 'true');
});

function report(id) {
  const button = document.createElement('button');
  button.type = 'button';
  button.id = 'open-q' + id;
  button.textContent = 'Open Q4 report ' + id;
  button.addEventListener('click', () => {
    ++activations;
    ++generation;
    location.hash = 'report-' + id;
    document.querySelector('h1').textContent = 'Q4 report ' + id;
    results.replaceChildren();
  });
  return button;
}

window.reportFixture = Object.freeze({
  get generation() { return generation; },
  get activations() { return activations; },
  complete(request, ids = [3, 4]) {
    if (request !== generation || search.value !== 'Q4') {
      return false;
    }
    results.replaceChildren(...ids.map(report));
    results.setAttribute('aria-label', 'Results generation ' + generation + ' complete');
    results.setAttribute('aria-busy', 'false');
    return true;
  },
  replace() {
    if (!activations && results.childElementCount) {
      results.replaceChildren(report(3), report(4));
    }
  },
  unrelated() {
    updates.firstChild.data = String(Number(updates.firstChild.data) + 1);
  },
});
