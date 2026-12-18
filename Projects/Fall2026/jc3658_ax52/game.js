"use strict";

const sections = [...document.querySelectorAll("main > section")];
const links = document.querySelectorAll(".tabs a");
const header = document.querySelector("header");

function markSection() {
  const guide = Math.max(header.offsetHeight + 32, innerHeight * 0.34);
  let current = sections[0];
  for (const section of sections) {
    if (section.getBoundingClientRect().top <= guide) current = section;
  }
  for (const link of links) {
    if (link.hash === "#" + current.id) link.setAttribute("aria-current", "location");
    else link.removeAttribute("aria-current");
  }
}
window.addEventListener("scroll", markSection, { passive: true });
window.addEventListener("resize", markSection);
window.addEventListener("pageshow", markSection);
markSection();

// Only enhance The Lore. Without JavaScript and in print, every article is readable.
function enableLore() {
  const lore = document.querySelector("#lore");
  const pages = lore.querySelector(".lore-pages");
  const slides = [...pages.querySelectorAll("article")];
  const count = lore.querySelector(".lore-count");
  const previous = lore.querySelector(".lore-prev");
  const next = lore.querySelector(".lore-next");
  const dots = slides.map((slide, i) => {
    const dot = document.createElement("button");
    dot.type = "button";
    const heading = slide.querySelector("h2, h3").textContent.trim();
    dot.setAttribute("aria-label", "Slide " + (i + 1) + ", " + heading);
    dot.addEventListener("click", () => showSlide(i));
    lore.querySelector(".lore-dots").append(dot);
    return dot;
  });
  let current = 0;

  function setLink(link, target, label) {
    link.href = "#" + target;
    link.setAttribute("aria-label", label);
  }

  function showSlide(index, align = true) {
    if (index < 0 || index >= slides.length) return;
    current = index;
    slides.forEach((slide, i) => {
      slide.classList.toggle("active", i === current);
      if (i === current) dots[i].setAttribute("aria-current", "step");
      else dots[i].removeAttribute("aria-current");
    });
    const number = (n) => String(n).padStart(2, "0");
    count.textContent = number(current + 1) + " of " + number(slides.length);
    setLink(
      previous,
      current ? slides[current - 1].id || "lore" : "home",
      current ? "Previous slide" : "Home",
    );
    setLink(next, slides[current + 1]?.id || "report", slides[current + 1] ? "Next slide" : "The Report");

    // Bring the new heading back into view after a long slide on a small screen.
    if (align && lore.getBoundingClientRect().top < header.offsetHeight - 3) {
      lore.scrollIntoView({ behavior: "instant" });
    }
  }

  // At the ends, keep the normal page links to Home and The Report.
  for (const [link, step] of [
    [previous, -1],
    [next, 1],
  ]) {
    link.addEventListener("click", (event) => {
      if (!slides[current + step] || event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) return;
      event.preventDefault();
      showSlide(current + step);
    });
  }
  document.addEventListener("keydown", (event) => {
    if (event.altKey || event.ctrlKey || event.metaKey || event.shiftKey) return;
    if (event.target.matches('input[type="range"]')) return;
    if (!document.querySelector('.tabs [href="#lore"][aria-current]')) return;
    if (event.key !== "ArrowLeft" && event.key !== "ArrowRight") return;
    event.preventDefault();
    showSlide(current + (event.key === "ArrowRight" ? 1 : -1));
  });

  // Let the browser handle vertical scrolling and pinch zoom.
  let start;
  pages.addEventListener(
    "touchstart",
    (event) => {
      start = event.touches.length === 1 ? event.touches[0] : null;
    },
    { passive: true },
  );
  pages.addEventListener("touchcancel", () => {
    start = null;
  });
  pages.addEventListener(
    "touchend",
    (event) => {
      if (!start) return;
      const dx = event.changedTouches[0].clientX - start.clientX;
      const dy = event.changedTouches[0].clientY - start.clientY;
      start = null;
      if (Math.abs(dx) > Math.max(44, Math.abs(dy) * 1.6)) showSlide(current + (dx < 0 ? 1 : -1));
    },
    { passive: true },
  );

  function followLink() {
    const index = slides.findIndex((slide) => location.hash === "#" + (slide.id || "lore"));
    if (index >= 0) showSlide(index, false);
  }
  lore.classList.add("slideshow");
  lore.setAttribute("aria-roledescription", "carousel");
  showSlide(0, false);
  followLink();
  window.addEventListener("hashchange", followLink);
  document.querySelector('.tabs [href="#lore"]').addEventListener("click", () => showSlide(0, false));
}
enableLore();

// The demo adapts the two-wave path from fishing_game.c for continuous movement.
// Five uninterrupted seconds in either direction takes it from halfway to an end.
// A held key or button supplies full lift in place of a load cell sample.
const practice = document.querySelector("#practice");
const noot = practice.querySelector("#noot");
const reel = document.querySelector("#reel");
const reset = document.querySelector("#restart");
const board = practice.querySelector(".interactive");
const statusLine = practice.querySelector(".status");
const art = practice.querySelector(".playart");
const playPanel = practice.querySelector(".playtext");
const clips = [...art.querySelectorAll("[data-action]")];
const catchMeter = board.querySelector(".catch");
const pointsPerSecond = 10;
const zoneHeights = [0.36, 0.32, 0.288]; // Easy, Medium, Hard
const baseReelSpeed = 0.765;
const fishRadius = 0.03;
let round, frame, previousTime, held;

// Keep the selected level across casts and resets. Each step speeds up
// the fish and reduces lift by 15% of the original speeds.
const difficulty = practice.querySelector("#difficulty");
const levels = practice.querySelectorAll(".levels span");
let fishSpeed, reelSpeed, halfBar;
function clampBar(center) {
  return Math.min(1 - halfBar, Math.max(halfBar, center));
}
function setDifficulty() {
  const index = difficulty.valueAsNumber;
  const change = 0.15 * index;
  fishSpeed = 1 + change;
  reelSpeed = baseReelSpeed * (1 - change);
  const zoneHeight = zoneHeights[index];
  halfBar = zoneHeight / 2;
  board.style.setProperty("--zone", zoneHeight * 100 + "%");
  // A larger zone may need to move inward at either end of the track.
  if (round) {
    round.bar = clampBar(round.bar);
    display();
  }
  difficulty.setAttribute("aria-valuetext", levels[index].textContent);
  levels.forEach((label, i) => label.classList.toggle("selected", i === index));
}
difficulty.addEventListener("input", setDifficulty);
levels.forEach((label, i) =>
  label.addEventListener("click", () => {
    difficulty.valueAsNumber = i;
    setDifficulty();
    difficulty.focus({ preventScroll: true });
  }),
);
setDifficulty();

// Match fishing_scene.h. Each strip's duration is its frame count × frame time.
const phases = {
  ready: { clip: "start", button: "Cast", label: "Pingu ready to cast" },
  casting: { clip: "cast", button: "Cast", label: "Pingu casting", message: "Casting…" },
  waiting: { clip: "idle", button: "Cast", label: "Pingu waiting", message: "Waiting for a bite…" },
  bite: { clip: "alert", button: "Hold to reel", label: "Pingu feels a bite", message: "Bite! Reel it in!" },
  running: { clip: "reel", button: "Hold to reel", label: "Pingu reeling" },
  caught: { clip: "win", button: "Cast again", label: "Pingu with a catch", message: "Fish caught!" },
  escaped: { clip: "reel", button: "Cast again", label: "Pingu fishing", message: "Fish escaped!" },
};
function showPhase() {
  const { state, paused } = round;
  const phase = phases[state];
  const waiting = state === "casting" || state === "waiting";
  for (const clip of clips) clip.hidden = clip.dataset.action !== phase.clip;
  art.setAttribute("aria-label", phase.label);
  art.classList.toggle("paused", paused || state === "escaped");
  playPanel.classList.toggle("show-meters", state !== "ready");
  reel.setAttribute("aria-disabled", String(waiting && !paused));
  reel.textContent = paused ? "Resume" : phase.button;
  statusLine.textContent = paused ? "Paused." : phase.message || "";
}
function playNoot() {
  noot.currentTime = 0;
  noot.play().catch(() => {
    // Browser audio restrictions shouldn't interrupt the round.
  });
}
function enterPhase(state) {
  round.state = state;
  round.elapsed = 0;
  showPhase();
  if (state === "casting" || state === "caught") playNoot();
}
function display() {
  board.style.setProperty("--pos", round.bar * 100 + "%");
  board.style.setProperty("--fish", round.fish * 100 + "%");
  board.style.setProperty("--catch", round.progress + "%");
  const percent = String(Math.round(round.progress));
  if (catchMeter.getAttribute("aria-valuenow") !== percent) catchMeter.setAttribute("aria-valuenow", percent);
}
function release() {
  held = false;
  reel.classList.remove("down");
}
function clearRound() {
  noot.pause();
  cancelAnimationFrame(frame);
  frame = null;
  release();
  round = {
    state: "ready",
    paused: false,
    elapsed: 0,
    time: 0,
    fishTime: 0,
    progress: 50,
    fish: 0.5,
    bar: 0.5,
    waitMs: 1000 + Math.floor(Math.random() * 2001),
    direction: Math.random() < 0.5 ? -1 : 1,
    dartRate: 2.3 + Math.random() * 0.7,
  };
  showPhase();
  display();
}
function inView() {
  const bounds = playPanel.getBoundingClientRect();
  return !document.hidden && bounds.bottom > header.offsetHeight && bounds.top < innerHeight - 24;
}
function pause() {
  noot.pause();
  release();
  if (!["casting", "waiting", "bite", "running"].includes(round.state)) return;
  cancelAnimationFrame(frame);
  frame = null;
  round.paused = true;
  showPhase();
}
function update(now) {
  if (!inView()) return pause();
  const elapsedMs = Math.max(0, now - previousTime);
  previousTime = now;

  // No lift, fish movement or scoring until the two bite frames finish.
  if (round.state !== "running") {
    round.elapsed += elapsedMs;
    if (round.state === "casting" && round.elapsed >= 500) enterPhase("waiting");
    else if (round.state === "waiting" && round.elapsed >= round.waitMs) enterPhase("bite");
    else if (round.state === "bite" && round.elapsed >= 320) {
      enterPhase("running");
      // Keep the cue readable beyond the short alert animation.
      statusLine.textContent = phases.bite.message;
    }
    frame = requestAnimationFrame(update);
    return;
  }
  const dt = Math.min(0.1, elapsedMs / 1000);
  if (round.time < 1 && round.time + dt >= 1) statusLine.textContent = "";
  round.time += dt;
  round.bar = clampBar(round.bar + (held ? reelSpeed : -0.18) * dt);

  // Advance the path from its current position even if the slider moves mid-catch.
  round.fishTime += dt * fishSpeed;
  const sweep = 0.28 * Math.sin(0.9 * round.fishTime);
  const dart = 0.12 * Math.sin(round.dartRate * round.fishTime);
  round.fish = 0.5 + round.direction * (sweep + dart);
  const inside = Math.abs(round.fish - round.bar) <= halfBar - fishRadius;
  const delta = pointsPerSecond * dt * (inside ? 1 : -1);
  round.progress = Math.max(0, Math.min(100, round.progress + delta));
  display();
  if (round.progress > 0 && round.progress < 100) {
    frame = requestAnimationFrame(update);
    return;
  }
  release();
  frame = null;
  enterPhase(round.progress === 100 ? "caught" : "escaped");
}
function press() {
  if (round.state === "caught" || round.state === "escaped") clearRound();
  if (round.state === "ready") {
    enterPhase("casting");
  } else if (round.paused) {
    round.paused = false;
    showPhase();
  } else if (round.state !== "running" && round.state !== "bite") {
    return;
  }
  if (round.state === "running" || round.state === "bite") {
    held = true;
    reel.classList.add("down");
  }
  if (frame == null) {
    previousTime = performance.now();
    frame = requestAnimationFrame(update);
  }
}
reel.addEventListener("pointerdown", (event) => {
  if (!event.isPrimary || event.button !== 0 || reel.getAttribute("aria-disabled") === "true") return;
  reel.setPointerCapture(event.pointerId);
  press();
});
for (const type of ["pointerup", "pointercancel", "lostpointercapture"]) reel.addEventListener(type, release);
// Some touch browsers allow audio only once the initial tap completes.
reel.addEventListener("click", () => {
  if (round.state === "casting" && !round.paused && noot.paused) playNoot();
});
reset.addEventListener("click", () => {
  clearRound();
  reel.focus({ preventScroll: true });
});
window.addEventListener("blur", pause);
document.addEventListener("visibilitychange", () => {
  if (document.hidden) pause();
});
document.addEventListener("keydown", (event) => {
  if (event.altKey || event.metaKey || event.ctrlKey || !inView()) return;
  const onReel = event.target === reel;
  // Space still casts and reels after the player adjusts the slider with arrow keys.
  if (!onReel && event.target !== difficulty && event.target.closest("summary,button,input,textarea")) return;
  if (event.code === "Space" || (event.code === "Enter" && onReel)) {
    event.preventDefault();
    if (!event.repeat) press();
  }
});
document.addEventListener("keyup", (event) => {
  if (event.code === "Space" || (event.code === "Enter" && event.target === reel)) release();
});
clearRound();
document.body.classList.add("enabled");

// Include all engineering notes when a reader prints the report.
let toClose = [];
window.addEventListener("beforeprint", () => {
  toClose = [...document.querySelectorAll("details:not([open])")];
  toClose.forEach((item) => (item.open = true));
});
window.addEventListener("afterprint", () => toClose.forEach((item) => (item.open = false)));

// Open the corresponding section before the browser follows a diagram or appendix link.
function revealSection(hash) {
  const target = document.getElementById(hash.slice(1));
  // A link to a source file opens both the file and Appendix B.
  for (
    let section = target?.closest("details");
    section;
    section = section.parentElement.closest("details")
  ) {
    section.open = true;
  }
}
document.addEventListener("click", (event) => {
  const link = event.target.closest('a[href^="#"]');
  if (!link || event.defaultPrevented || event.ctrlKey || event.metaKey || event.shiftKey || event.altKey)
    return;
  revealSection(link.hash);
});
window.addEventListener("hashchange", () => revealSection(location.hash));
if (location.hash === "#motor") {
  // Browsers expand a closed ancestor when locating a fragment. Keep a saved
  // motor link at the collapsed row until a reader selects the diagram.
  window.addEventListener(
    "pageshow",
    () => {
      if (location.hash !== "#motor") return;
      const section = document.getElementById("motor").closest("details");
      section.open = false;
      section.scrollIntoView({ behavior: "instant" });
    },
    { once: true },
  );
} else {
  revealSection(location.hash);
}
