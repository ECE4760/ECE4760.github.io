(() => {
  const outline = document.getElementById("report-outline");
  const main = document.getElementById("main");
  if (!outline || !main) return;

  const title = document.createElement("p");
  title.className = "outline-title";
  title.textContent = "On this page";
  const list = document.createElement("ul");
  const entries = [];

  function add(parentList, target, label, parent) {
    const item = document.createElement("li");
    const link = document.createElement("a");
    link.href = "#" + target.id;
    link.textContent = label;
    item.append(link);
    parentList.append(item);
    const entry = { target, item, link, parent };
    entries.push(entry);
    return entry;
  }

  function children(entry) {
    if (!entry.children) {
      entry.children = document.createElement("ul");
      entry.item.classList.add("outline-branch");
      entry.item.append(entry.children);
    }
    return entry.children;
  }

  function anchor(heading, chapter) {
    if (heading.id) return heading;
    if (heading.parentElement.matches("section[id]") &&
        heading.parentElement !== chapter) return heading.parentElement;
    const slug = chapter.id + "-" + heading.textContent.trim().toLowerCase()
      .replace(/[^a-z0-9]+/g, "-").replace(/-$/, "");
    let id = slug;
    for (let i = 2; document.getElementById(id); i++) id = slug + "-" + i;
    heading.id = id;
    return heading;
  }

  for (const chapter of main.querySelectorAll(":scope > .chapter[id]")) {
    const heading = chapter.querySelector("h2");
    if (!heading) continue;
    const label = heading.cloneNode(true);
    label.querySelectorAll('[aria-hidden="true"]').forEach(node => node.remove());
    const top = add(list, chapter, label.textContent.trim(), null);
    const colors = getComputedStyle(chapter);
    top.item.style.setProperty("--outline-active-color", colors.getPropertyValue("--band-color").trim());
    const ink = colors.getPropertyValue("--band-ink").trim();
    if (ink) top.item.style.setProperty("--outline-active-ink", ink);
    let group = top;
    for (const sub of chapter.querySelectorAll("h3.heading-band, h4.program-subhead")) {
      const label = sub.textContent.trim();
      if (sub.matches("h3")) {
        group = add(children(top), anchor(sub, chapter), label, top);
      } else {
        add(children(group), anchor(sub, chapter), label, group);
      }
    }
  }

  if (!entries.length) return;
  outline.append(title, list);
  outline.hidden = false;
  let active, pending = false;

  function update() {
    pending = false;
    if (!outline.getClientRects().length) return;
    const line = Math.min(128, window.innerHeight * .22);
    let next = entries[0];
    for (const entry of entries) {
      if (entry.target.getBoundingClientRect().top > line) break;
      next = entry;
    }
    if (next === active) return;
    active?.link.removeAttribute("aria-current");
    outline.querySelectorAll(".outline-open").forEach(item => item.classList.remove("outline-open"));
    active = next;
    active.link.setAttribute("aria-current", "location");
    for (let entry = active; entry; entry = entry.parent) {
      if (entry.children) entry.item.classList.add("outline-open");
    }
    const row = active.link.getBoundingClientRect();
    const frame = outline.getBoundingClientRect();
    if (row.top < frame.top + 6) outline.scrollTop += row.top - frame.top - 6;
    if (row.bottom > frame.bottom - 6) outline.scrollTop += row.bottom - frame.bottom + 6;
  }

  function schedule() {
    if (pending) return;
    pending = true;
    requestAnimationFrame(update);
  }

  window.addEventListener("scroll", schedule, { passive: true });
  window.addEventListener("resize", schedule);
  window.addEventListener("hashchange", schedule);
  window.addEventListener("load", schedule);
  if ("ResizeObserver" in window) new ResizeObserver(schedule).observe(main);
  schedule();
})();
