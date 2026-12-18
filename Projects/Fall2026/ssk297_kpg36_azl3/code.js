(() => {
  const browser = document.querySelector('[data-code-browser]');
  const picker = browser.querySelector('.file-picker');
  const groups = [...picker.querySelectorAll('.file-group')];
  const fileLinks = [...picker.querySelectorAll('a[href^="#file-"]')];
  const panels = [...browser.querySelectorAll('[data-file]')];
  const files = new Map(panels.map(panel => [`#${panel.id}`, panel]));
  const search = picker.querySelector('[data-file-search]');
  const searchInput = search.querySelector('input');
  const empty = picker.querySelector('[data-no-files]');
  const wrapOptions = [...browser.querySelectorAll('[data-wrap]')];
  const narrow = matchMedia('(max-width: 760px)');
  const header = document.querySelector('.site-header');

  function selectFile(hash) {
    const active = files.get(hash);
    if (!active) return null;
    panels.forEach(panel => { panel.hidden = panel !== active; });
    fileLinks.forEach(link => {
      if (link.hash === hash) {
        link.setAttribute('aria-current', 'location');
        link.closest('.file-group').open = true;
      } else {
        link.removeAttribute('aria-current');
      }
    });
    return active;
  }

  function readLocation() {
    selectFile(location.hash) ?? selectFile(fileLinks[0].hash);
  }

  function filterFiles() {
    const query = searchInput.value.trim().toLowerCase();
    fileLinks.forEach(link => {
      link.closest('li').hidden = !link.textContent.toLowerCase().includes(query);
    });
    groups.forEach(group => {
      group.hidden = !group.querySelector('li:not([hidden])');
      if (query && !group.hidden) group.open = true;
    });
    empty.hidden = groups.some(group => !group.hidden);
  }

  async function copyFile(button) {
    const code = button.closest('.source-box').querySelector('code');
    const lines = [...code.querySelectorAll('.source-line')];
    const text = lines.map(line => line.textContent).join('\n') + (code.dataset.finalNewline === '1' ? '\n' : '');
    try {
      await navigator.clipboard.writeText(text);
      button.textContent = 'Copied';
    } catch {
      const range = document.createRange();
      range.selectNodeContents(code);
      const selection = window.getSelection();
      selection.removeAllRanges();
      selection.addRange(range);
      button.textContent = 'Text selected';
    }
    setTimeout(() => { button.textContent = 'Copy code'; }, 2300);
  }

  groups.forEach(group => { group.open = false; });
  readLocation();
  if (narrow.matches) picker.open = false;
  search.hidden = false;
  browser.querySelectorAll('[data-code-actions]').forEach(actions => { actions.hidden = false; });
  searchInput.addEventListener('input', filterFiles);
  window.addEventListener('hashchange', () => {
    if (!location.hash || files.has(location.hash)) readLocation();
  });

  document.addEventListener('click', event => {
    const copy = event.target.closest('[data-copy]');
    if (copy) {
      copyFile(copy);
      return;
    }

    const fileLink = event.target.closest('a[href^="#file-"]');
    if (!fileLink || event.metaKey || event.ctrlKey || event.shiftKey || event.altKey) return;
    const panel = selectFile(fileLink.hash);
    if (!panel) return;
    if (narrow.matches) picker.open = false;
    event.preventDefault();
    if (location.hash !== fileLink.hash) history.pushState(null, '', fileLink.hash);
    panel.querySelector('h2').focus({ preventScroll: true });
    if (narrow.matches || panel.getBoundingClientRect().top < header.getBoundingClientRect().bottom) {
      panel.scrollIntoView({ block: 'start' });
    }
  });

  wrapOptions.forEach(option => {
    option.addEventListener('change', () => {
      browser.classList.toggle('wrap-source', option.checked);
      wrapOptions.forEach(other => { other.checked = option.checked; });
    });
  });
})();
