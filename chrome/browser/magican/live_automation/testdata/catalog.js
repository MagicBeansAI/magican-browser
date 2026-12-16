(() => {
  const search = document.querySelector('input[type="text"]');
  const includeArchived = document.querySelector('input[type="checkbox"]');
  const results = document.querySelector('section[aria-label="Catalog results"]');
  const status = results.querySelector('p');
  const rows = [...results.querySelectorAll('li')];
  const buttons = rows.map((row) => row.querySelector('button'));
  const preview = document.querySelector('aside[role="dialog"]');
  const [details, close] = preview.querySelectorAll('button');
  let timer;

  const showResults = () => {
    const matches = search.value.trim() === 'Atlas';
    buttons[0].textContent = matches ? 'Atlas notebook' : 'Field journal';
    buttons[1].textContent = matches ? 'Atlas field guide' : 'Pocket sketchbook';
    buttons[2].textContent = 'Atlas notebook';
    rows[0].hidden = false;
    rows[1].hidden = false;
    rows[2].hidden = !matches || !includeArchived.checked;
    status.textContent = matches
      ? includeArchived.checked ? '3 titles found.' : '2 titles found.'
      : 'Browse stationery and field journals.';
    results.setAttribute('aria-busy', 'false');
  };

  const startSearch = () => {
    window.clearTimeout(timer);
    preview.hidden = true;
    if (search.value.trim() !== 'Atlas') {
      showResults();
      return;
    }
    rows.forEach((row) => { row.hidden = true; });
    status.textContent = 'Searching the catalog…';
    results.setAttribute('aria-busy', 'true');
    timer = window.setTimeout(showResults, 900);
  };

  search.addEventListener('input', startSearch);
  includeArchived.addEventListener('change', () => {
    if (results.getAttribute('aria-busy') !== 'true') showResults();
  });
  results.addEventListener('click', (event) => {
    const button = event.target.closest('button');
    if (button && button.textContent.trim() === 'Atlas notebook') {
      preview.hidden = false;
      close.focus();
    }
  });
  close.addEventListener('click', () => {
    preview.hidden = true;
    search.focus();
  });
  details.addEventListener('click', () => {
    window.location.assign('/detail.html');
  });

  const params = new URLSearchParams(window.location.search);
  if (params.has('ambiguous')) {
    search.value = 'Atlas';
    includeArchived.checked = true;
    showResults();
  } else if (params.has('preview')) {
    search.value = 'Atlas';
    showResults();
    preview.hidden = false;
    close.focus();
  }
})();
