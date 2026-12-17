// Report page: reading progress, contents highlighting, mobile contents menu, folding appendices.
// AI-GENERATED CODE LABELLING: written by Claude Code (Anthropic, Claude Opus 5.5) on 2026-12-13.
(() => {
  const bar = document.querySelector('.progress span');
  const toc = document.getElementById('toc');
  const toggle = toc.querySelector('.toc-toggle');
  const current = toc.querySelector('.toc-current');
  const links = [...toc.querySelectorAll('nav a[href^="#"]')].filter(a => a.getAttribute('href').length > 1 &&
                                                                       a.getAttribute('href') !== '#top');
  const targets = links.map(a => document.getElementById(a.getAttribute('href').slice(1))).filter(Boolean);
  const byId = Object.fromEntries(links.map(a => [a.getAttribute('href').slice(1), a]));

  // Open a folded appendix when something inside it (or it) is the target.
  function reveal(id) {
    const el = id && document.getElementById(id);
    const d = el && (el.matches('details') ? el : el.closest('details'));
    if (d && !d.open) d.open = true;
  }
  addEventListener('hashchange', () => reveal(location.hash.slice(1)));
  reveal(location.hash.slice(1));
  if (location.hash) requestAnimationFrame(() => document.getElementById(location.hash.slice(1))?.scrollIntoView({ behavior: 'instant' }));
  addEventListener('beforeprint', () => document.querySelectorAll('details').forEach(d => d.open = true));

  toggle.addEventListener('click', () => {
    const open = toc.classList.toggle('expanded');
    toggle.setAttribute('aria-expanded', open);
  });
  toc.addEventListener('click', e => {
    const a = e.target.closest('a[href^="#"]');
    if (!a) return;
    reveal(a.getAttribute('href').slice(1));
    toc.classList.remove('expanded');
    toggle.setAttribute('aria-expanded', 'false');
  });

  let ticking = false;
  function update() {
    ticking = false;
    const h = document.documentElement;
    const max = h.scrollHeight - innerHeight;
    bar.style.width = (max > 0 ? Math.min(1, scrollY / max) * 100 : 0) + '%';

    // The current section is the last heading above a line 30% down the window.
    const line = innerHeight * 0.3;
    let active = null;
    for (const t of targets) {
      if (t.getBoundingClientRect().top <= line) active = t; else break;
    }
    links.forEach(a => a.classList.remove('active'));
    toc.querySelectorAll('li.ch').forEach(li => li.classList.remove('open'));
    if (!active) { current.textContent = ''; return; }
    const a = byId[active.id];
    a.classList.add('active');
    const ch = a.closest('li.ch');
    if (ch) { ch.classList.add('open'); ch.querySelector(':scope > a').classList.add('active'); }
    current.textContent = '· ' + a.textContent.replace(/^\s*(\d+|[A-F])\s*/, '');
    // Keep the active entry in view in a long contents list (scroll the list only, never the page).
    if (getComputedStyle(toggle).display === 'none' && toc.scrollHeight > toc.clientHeight) {
      const r = a.getBoundingClientRect(), tr = toc.getBoundingClientRect();
      if (r.top < tr.top + 40 || r.bottom > tr.bottom - 40) toc.scrollTop += r.top - tr.top - tr.height / 2;
    }
  }
  addEventListener('scroll', () => { if (!ticking) { ticking = true; requestAnimationFrame(update); } }, { passive: true });
  addEventListener('resize', update);
  update();
})();
