(() => {
  const modes = ['light', 'dark'];
  const storageKey = 'sensleeve-color-mode';
  const currentUrl = new URL(window.location.href);
  const requestedMode = currentUrl.searchParams.get('mode');
  let savedMode;
  try {
    savedMode = localStorage.getItem(storageKey);
  } catch {
    // Page links carry the selected mode when storage is unavailable.
  }

  let mode = [requestedMode, savedMode].find(value => modes.includes(value)) ?? 'light';
  document.documentElement.dataset.mode = mode;

  function drawNetwork(canvas) {
    const context = canvas.getContext('2d');
    const { width, height } = canvas.getBoundingClientRect();
    if (!context || !width || !height) return;
    const density = window.devicePixelRatio || 1;
    canvas.width = Math.round(width * density);
    canvas.height = Math.round(height * density);
    context.scale(density, density);

    const colors = getComputedStyle(canvas);
    const ink = colors.getPropertyValue('--accent-ink').trim();
    const accent = colors.getPropertyValue('--accent').trim();
    const nodes = (count, position) => Array.from({ length: count }, (_, index) => ({
      x: width * position,
      y: count === 1 ? height / 2 : 7 + index * (height - 14) / (count - 1),
    }));
    const inputs = nodes(18, 1 / 6);
    const hidden = nodes(6, 1 / 2);
    const output = nodes(1, 5 / 6);

    context.strokeStyle = ink;
    context.globalAlpha = 0.32;
    context.lineWidth = 0.6;
    context.beginPath();
    for (const [from, to] of [[inputs, hidden], [hidden, output]]) {
      for (const start of from) {
        for (const end of to) {
          context.moveTo(start.x, start.y);
          context.lineTo(end.x, end.y);
        }
      }
    }
    context.stroke();

    context.globalAlpha = 1;
    context.lineWidth = 1.25;
    for (const [layer, radius, fill] of [[inputs, 2.2, ink], [hidden, 4.4, accent], [output, 7, accent]]) {
      context.fillStyle = fill;
      for (const node of layer) {
        context.beginPath();
        context.arc(node.x, node.y, radius, 0, 2 * Math.PI);
        context.fill();
        context.stroke();
      }
    }
  }

  function setupMotion() {
    if (typeof IntersectionObserver !== 'function') return;
    const reducedMotion = matchMedia('(prefers-reduced-motion: reduce)');
    const reveal = new IntersectionObserver((entries, observer) => {
      for (const entry of entries) {
        if (!entry.isIntersecting) continue;
        if (!reducedMotion.matches) entry.target.classList.add('reveal-enter');
        observer.unobserve(entry.target);
      }
    }, { threshold: 0.12 });
    document.querySelectorAll('[data-reveal]').forEach(element => reveal.observe(element));

    const grid = document.querySelector('[data-gallery-grid]');
    if (!grid) return;
    const controls = document.querySelector('[data-gallery-controls]');
    const next = controls.querySelector('[data-gallery-next]');
    const toggle = controls.querySelector('[data-gallery-motion]');
    const photos = [...grid.querySelectorAll('figure')];
    const bandTracks = ['--tile-one', '--tile-two', '--tile-three', '--tile-four'];
    const pairTracks = ['--photo-first', '--photo-second'];
    let highlighted = photos.filter(photo => photo.hasAttribute('data-spotlight'));
    let remaining = shuffle(photos.filter(photo => !highlighted.includes(photo)));

    function shuffle(items) {
      const order = [...items];
      for (let index = order.length - 1; index > 0; index--) {
        const other = Math.floor(Math.random() * (index + 1));
        [order[index], order[other]] = [order[other], order[index]];
      }
      return order;
    }

    let visible = false;
    let paused = false;
    let timer;

    function setSpotlight(photo, active) {
      const pair = photo.parentElement;
      const band = pair.parentElement;
      const photoIndex = Number(photo !== pair.firstElementChild);
      const pairIndex = Number(pair !== band.firstElementChild);
      const desktopTrack = bandTracks[pairIndex * 2 + photoIndex];
      const mobileTrack = pairTracks[photoIndex];

      if (!active) {
        photo.removeAttribute('data-spotlight');
        photo.style.removeProperty('--spotlight-height');
        band.style.removeProperty(desktopTrack);
        pair.style.removeProperty(mobileTrack);
        return;
      }

      const width = Math.random();
      const height = 90 + Math.random() * 10;
      band.style.setProperty(desktopTrack, `${(3 + 1.1 * width).toFixed(2)}fr`);
      pair.style.setProperty(mobileTrack, `${(1.83 + 0.29 * width).toFixed(2)}fr`);
      photo.style.setProperty('--spotlight-height', `${height.toFixed(1)}%`);
      photo.setAttribute('data-spotlight', '');
    }

    function advanceGallery() {
      if (!remaining.length) {
        // Start the next pass with different photos, while keeping recently shown photos eligible later in the pass.
        remaining = shuffle(photos.filter(photo => !highlighted.includes(photo))).concat(shuffle(highlighted));
      }
      const size = remaining.length > 1 && Math.random() < 0.28 ? 2 : 1;
      highlighted.forEach(photo => setSpotlight(photo, false));
      highlighted = remaining.splice(0, size);
      highlighted.forEach(photo => setSpotlight(photo, true));
      schedule();
    }

    function schedule() {
      clearTimeout(timer);
      if (!visible || paused || reducedMotion.matches || document.hidden) return;
      timer = setTimeout(advanceGallery, 3800);
    }

    function updatePreference() {
      toggle.hidden = reducedMotion.matches;
      schedule();
    }

    toggle.addEventListener('click', () => {
      paused = !paused;
      toggle.textContent = paused ? 'Resume gallery motion' : 'Pause gallery motion';
      schedule();
    });
    next.addEventListener('click', advanceGallery);
    const galleryView = new IntersectionObserver(([entry]) => {
      visible = entry.isIntersecting && entry.intersectionRatio >= 0.25;
      schedule();
    }, { threshold: 0.25 });
    galleryView.observe(grid);
    document.addEventListener('visibilitychange', schedule);
    reducedMotion.addEventListener('change', updatePreference);
    controls.hidden = false;
    updatePreference();
  }

  document.addEventListener('DOMContentLoaded', () => {
    const colorMode = document.querySelector('[data-color-mode]');
    const pageLinks = [...document.querySelectorAll('a[href^="index.html"], a[href^="report.html"], a[href^="code.html"]')];
    const network = document.querySelector('[data-network-diagram]');

    function setMode(nextMode) {
      mode = nextMode;
      document.documentElement.dataset.mode = mode;
      colorMode.setAttribute('aria-pressed', String(mode === 'dark'));
      pageLinks.forEach(link => {
        const target = new URL(link.getAttribute('href'), currentUrl);
        target.searchParams.set('mode', mode);
        link.setAttribute('href', `${target.pathname.split('/').pop()}${target.search}${target.hash}`);
      });
      if (network) drawNetwork(network);
    }

    setMode(mode);
    colorMode.hidden = false;
    if (network) new ResizeObserver(() => drawNetwork(network)).observe(network);

    colorMode.addEventListener('click', () => {
      setMode(mode === 'dark' ? 'light' : 'dark');
      try {
        localStorage.setItem(storageKey, mode);
      } catch {
        // Page links still carry the selected mode.
      }
      try {
        const updatedUrl = new URL(window.location.href);
        updatedUrl.searchParams.set('mode', mode);
        history.replaceState(null, '', updatedUrl);
      } catch {
        // Some browsers restrict replacing file URLs.
      }
    });

    const demo = document.querySelector('[data-demo]');
    if (demo && ['http:', 'https:'].includes(currentUrl.protocol)) {
      const player = demo.querySelector('[data-demo-player]');
      demo.querySelector('[data-demo-fallback]').replaceWith(player.content.cloneNode(true));
    }

    const requestedSection = currentUrl.hash.slice(1) || currentUrl.searchParams.get('section');
    const results = requestedSection === 'results' && document.querySelector('.report-content #results');
    if (results) {
      const alignResults = () => results.scrollIntoView({ block: 'start', behavior: 'instant' });
      if (document.readyState === 'complete') alignResults();
      else window.addEventListener('load', alignResults, { once: true });
    }

    setupMotion();
  });
})();
