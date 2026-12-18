(() => {
  let highlighted, timer;
  document.addEventListener("click", (event) => {
    if (event.defaultPrevented || event.button !== 0 || event.altKey ||
        event.ctrlKey || event.metaKey || event.shiftKey) return;
    const link = event.target.closest('main a[href^="#"]');
    if (!link || !link.closest("p, li, td, th, figcaption") ||
        link.closest("nav, .story-groups, .source-tree")) return;
    const href = link.getAttribute("href");
    const target = document.getElementById(href.slice(1));
    if (!target || target.matches("figure")) return;
    const focus = target.matches("section, details, .table")
      ? (target.querySelector("h2, h3, h4, h5, h6, summary, caption") || target)
      : target;
    event.preventDefault();
    if (location.hash !== href) {
      try { history.pushState(null, "", href); }
      catch { location.hash = href; }
    }
    highlighted?.classList.remove("reference-highlight");
    clearTimeout(timer);
    highlighted = focus;
    focus.classList.add("reference-highlight");
    if (!focus.hasAttribute("tabindex")) focus.setAttribute("tabindex", "-1");
    focus.focus({preventScroll: true});
    requestAnimationFrame(() => focus.scrollIntoView({block: "center", inline: "nearest", behavior: "instant"}));
    timer = setTimeout(() => focus.classList.remove("reference-highlight"), 2800);
  });
})();
