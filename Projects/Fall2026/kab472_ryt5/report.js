// Progressive enhancement: section links and all report content work without JS.
const links = [...document.querySelectorAll('.contents nav a')];
if ('IntersectionObserver' in window) {
  const visible = new Set();
  const observer = new IntersectionObserver(entries => {
    for (const entry of entries) {
      if (entry.isIntersecting) visible.add(entry.target.id);
      else visible.delete(entry.target.id);
    }
    const current = links.find(link => visible.has(link.hash.slice(1)));
    for (const link of links) {
      if (link === current) link.setAttribute('aria-current', 'location');
      else link.removeAttribute('aria-current');
    }
  }, { rootMargin: '-5% 0px -35% 0px' });
  for (const section of document.querySelectorAll('.report-section')) observer.observe(section);
}
