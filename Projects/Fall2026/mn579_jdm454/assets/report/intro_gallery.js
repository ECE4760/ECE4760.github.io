(() => {
  const preview = document.getElementById("intro-figure-dialog");
  if (!preview || typeof preview.showModal !== "function") return;

  const image = preview.querySelector("img");
  const caption = document.getElementById("intro-figure-caption");
  let opener;

  function figureForLink(link) {
    const href = link.getAttribute("href");
    if (href?.startsWith("#")) {
      const target = document.getElementById(href.slice(1));
      return target?.matches("figure") && target.querySelector("img") ? target : null;
    }
    const parentFigure = link.closest("figure");
    return href && parentFigure?.querySelector("img")?.getAttribute("src") === href ? parentFigure : null;
  }

  for (const link of document.querySelectorAll("a[href]")) {
    if (figureForLink(link)) link.setAttribute("aria-haspopup", "dialog");
  }

  document.addEventListener("click", (event) => {
    if (event.defaultPrevented || event.button !== 0 || event.altKey ||
        event.ctrlKey || event.metaKey || event.shiftKey || preview.open) return;
    const button = event.target.closest(".intro-figure-preview");
    const link = event.target.closest("a[href]");
    const figure = button ? button.closest("figure") : link && figureForLink(link);
    const thumbnail = figure?.querySelector("img");
    if (!thumbnail) return;

    event.preventDefault();
    const src = thumbnail.getAttribute("src");
    image.src = src;
    image.alt = thumbnail.alt;
    const figureCaption = figure.querySelector("figcaption")?.cloneNode(true);
    figureCaption?.querySelectorAll("a[href]").forEach((anchor) => {
      if (anchor.getAttribute("href") === src) anchor.remove();
    });
    caption.textContent = figureCaption?.textContent.trim().replace(/\.\s+\.$/, ".") || thumbnail.alt;
    opener = button || link;
    preview.showModal();
    document.documentElement.classList.add("intro-figure-open");
  });

  preview.addEventListener("click", (event) => {
    if (event.target === preview) preview.close();
  });

  preview.addEventListener("close", () => {
    document.documentElement.classList.remove("intro-figure-open");
    opener?.focus({ preventScroll: true });
  });
})();
