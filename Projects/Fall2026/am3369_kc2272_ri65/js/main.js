/* Bomb Defusal Manual — site scripts
   1. Mobile menu + Modules dropdown
   2. Home page: fuse flip + draggable RFID tags
   3. Manual page viewer
   4. Click-to-enlarge photos */

(function () {
  "use strict";

  /* ---------- 1. Navigation ---------- */
  var toggle = document.querySelector(".menu-toggle");
  var nav = document.querySelector(".main-nav");
  if (toggle && nav) {
    toggle.addEventListener("click", function () {
      var open = nav.classList.toggle("open");
      toggle.setAttribute("aria-expanded", open ? "true" : "false");
    });
  }
  document.querySelectorAll(".submenu-btn").forEach(function (btn) {
    btn.addEventListener("click", function () {
      var li = btn.parentElement;
      var open = li.classList.toggle("open");
      btn.setAttribute("aria-expanded", open ? "true" : "false");
    });
  });
  // Close the menu when clicking outside it or pressing Escape
  function closeMenu() {
    if (!nav) return;
    nav.classList.remove("open");
    if (toggle) toggle.setAttribute("aria-expanded", "false");
  }
  document.addEventListener("click", function (e) {
    if (nav && nav.classList.contains("open") && !nav.contains(e.target) && !toggle.contains(e.target)) closeMenu();
  });
  document.addEventListener("keydown", function (e) { if (e.key === "Escape") closeMenu(); });
  // Open the Modules list automatically when you are on a module page
  document.querySelectorAll(".has-menu.current").forEach(function (li) { li.classList.add("open"); });

  var reduceMotion = window.matchMedia("(prefers-reduced-motion: reduce)").matches;

  /* ---------- 2a. Fuse: flip the box, then go to the fuse page ---------- */
  var flipper = document.querySelector(".flipper");
  var fuse = document.querySelector(".hotspot.fuse");
  if (flipper && fuse) {
    fuse.addEventListener("click", function (e) {
      if (reduceMotion) return; // just follow the link
      e.preventDefault();
      flipper.classList.add("flipped");
      setTimeout(function () { window.location.href = fuse.getAttribute("href"); }, 1300);
    });
    // Coming back with the browser's back button: show the front again
    window.addEventListener("pageshow", function () { flipper.classList.remove("flipped"); });
  }

  /* ---------- 2b. Tags: click to open, or drag onto the RFID module ---------- */
  var reader = document.querySelector(".hotspot.rfid");
  document.querySelectorAll(".tag").forEach(function (tag) {
    var startX = 0, startY = 0, dragging = false, moved = false, pid = null;

    tag.addEventListener("dragstart", function (e) { e.preventDefault(); });

    tag.addEventListener("pointerdown", function (e) {
      if (e.button !== 0) return;
      pid = e.pointerId;
      startX = e.clientX; startY = e.clientY;
      dragging = true; moved = false;
      tag.setPointerCapture(pid);
    });

    tag.addEventListener("pointermove", function (e) {
      if (!dragging || e.pointerId !== pid) return;
      var dx = e.clientX - startX, dy = e.clientY - startY;
      if (!moved && Math.hypot(dx, dy) < 6) return;
      moved = true;
      tag.classList.add("dragging");
      tag.style.transform = "translate(" + dx + "px," + dy + "px) rotate(0deg) scale(1.08)";
      if (reader) reader.classList.toggle("drop-ready", overReader(e));
    });

    function end(e) {
      if (!dragging || e.pointerId !== pid) return;
      dragging = false;
      tag.classList.remove("dragging");
      if (!moved) { tag.style.transform = ""; return; } // a normal click
      var hit = e.type === "pointerup" && overReader(e);
      if (reader) reader.classList.remove("drop-ready");
      if (hit) {
        tag.classList.add("scanned");
        if (reader) reader.classList.add("drop-ready");
        setTimeout(function () { window.location.href = tag.getAttribute("href"); }, 650);
      } else {
        tag.classList.add("returning");
        tag.style.transform = "";
        setTimeout(function () { tag.classList.remove("returning"); }, 400);
      }
    }
    tag.addEventListener("pointerup", end);
    tag.addEventListener("pointercancel", end);

    // A drag must not also count as a click
    tag.addEventListener("click", function (e) {
      if (moved) { e.preventDefault(); moved = false; }
    });
  });

  function overReader(e) {
    if (!reader || (flipper && flipper.classList.contains("flipped"))) return false;
    var r = reader.getBoundingClientRect();
    return e.clientX >= r.left && e.clientX <= r.right && e.clientY >= r.top && e.clientY <= r.bottom;
  }

  window.addEventListener("pageshow", function () {
    document.querySelectorAll(".tag").forEach(function (t) {
      t.classList.remove("scanned", "dragging");
      t.style.transform = "";
    });
    if (reader) reader.classList.remove("drop-ready");
  });

  /* ---------- 3. Manual viewer ---------- */
  var viewer = document.querySelector("[data-manual]");
  if (viewer) {
    var pages = JSON.parse(viewer.getAttribute("data-manual"));
    var img = viewer.querySelector(".viewer-page");
    var counter = viewer.querySelector(".counter");
    var prev = viewer.querySelector(".prev");
    var next = viewer.querySelector(".next");
    var thumbs = viewer.querySelectorAll(".thumbs button");
    var idx = 0;

    function show(i) {
      idx = Math.max(0, Math.min(pages.length - 1, i));
      img.src = pages[idx];
      img.alt = "Bomb Defusal Manual, page " + (idx + 1);
      counter.textContent = "PAGE " + (idx + 1) + " / " + pages.length;
      prev.disabled = idx === 0;
      next.disabled = idx === pages.length - 1;
      thumbs.forEach(function (t, j) { t.setAttribute("aria-current", j === idx ? "true" : "false"); });
      history.replaceState(null, "", "#page-" + (idx + 1));
    }
    prev.addEventListener("click", function () { show(idx - 1); });
    next.addEventListener("click", function () { show(idx + 1); });
    thumbs.forEach(function (t, j) { t.addEventListener("click", function () { show(j); }); });
    document.addEventListener("keydown", function (e) {
      if (e.key === "ArrowLeft") show(idx - 1);
      if (e.key === "ArrowRight") show(idx + 1);
    });
    var m = location.hash.match(/page-(\d+)/);
    show(m ? parseInt(m[1], 10) - 1 : 0);
  }

  /* ---------- 4. Lightbox for photos ---------- */
  var box = document.createElement("div");
  box.className = "lightbox";
  box.innerHTML = '<img alt="">';
  document.body.appendChild(box);
  box.addEventListener("click", function () { box.classList.remove("open"); });
  document.addEventListener("keydown", function (e) { if (e.key === "Escape") box.classList.remove("open"); });
  document.querySelectorAll(".photo img, .zoomable").forEach(function (im) {
    im.addEventListener("click", function () {
      box.querySelector("img").src = im.getAttribute("data-full") || im.src;
      box.querySelector("img").alt = im.alt;
      box.classList.add("open");
    });
  });
})();
