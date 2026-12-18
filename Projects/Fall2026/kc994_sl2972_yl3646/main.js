const menu = document.querySelector('.menu');

menu.hidden = false;
menu.addEventListener('click', () => {
  const open = menu.getAttribute('aria-expanded') === 'true';
  menu.setAttribute('aria-expanded', String(!open));
});
document.addEventListener('keydown', (event) => {
  if (event.key === 'Escape' && menu.getAttribute('aria-expanded') === 'true') {
    menu.setAttribute('aria-expanded', 'false');
    menu.focus();
  }
});
if ('IntersectionObserver' in window && !matchMedia('(prefers-reduced-motion: reduce)').matches) {
  const observer = new IntersectionObserver((entries) => {
    for (const entry of entries) {
      if (!entry.isIntersecting) continue;
      entry.target.animate([{ opacity: .78, translate: '0 8px' }, { opacity: 1, translate: '0 0' }], { duration: 450, easing: 'ease-out' });
      observer.unobserve(entry.target);
    }
  });
  document.querySelectorAll('article section, .home-details section').forEach(section => observer.observe(section));
}

const demoPlayer = document.querySelector('#demo-player');
if (demoPlayer && (location.protocol === 'https:' || location.protocol === 'http:')) {
  demoPlayer.replaceWith(demoPlayer.content);
}

const galleryLinks = document.querySelectorAll('.report-gallery .cj-figure a');
if (galleryLinks.length && typeof HTMLDialogElement !== 'undefined') {
  const viewer = document.createElement('dialog');
  viewer.className = 'photo-viewer';
  viewer.setAttribute('aria-label', 'Enlarged robot photograph');

  const closeButton = document.createElement('button');
  closeButton.type = 'button';
  closeButton.className = 'photo-viewer-close';
  closeButton.textContent = 'Close ×';
  closeButton.autofocus = true;

  const photo = document.createElement('img');
  const caption = document.createElement('p');
  caption.id = 'photo-viewer-caption';
  viewer.setAttribute('aria-describedby', caption.id);
  viewer.append(closeButton, photo, caption);
  document.body.append(viewer);

  let opener;
  closeButton.addEventListener('click', () => viewer.close());
  viewer.addEventListener('click', (event) => {
    if (event.target === viewer) viewer.close();
  });
  viewer.addEventListener('close', () => {
    document.body.classList.remove('photo-viewer-open');
    opener?.focus();
    photo.removeAttribute('src');
  });

  galleryLinks.forEach((link) => {
    link.setAttribute('aria-haspopup', 'dialog');
    link.addEventListener('click', (event) => {
      if (event.button !== 0 || event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) return;
      event.preventDefault();
      opener = link;
      photo.src = link.href;
      photo.alt = link.querySelector('img').alt;
      caption.textContent = link.closest('figure').querySelector('figcaption').textContent;
      viewer.showModal();
      document.body.classList.add('photo-viewer-open');
    });
  });
}
