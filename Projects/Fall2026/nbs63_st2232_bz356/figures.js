// Interactive glove angle figure.
"use strict";

// Glove mapping: hand angle in, commanded speed or turn rate out. These are
// the constants in robot/config.h.
const DEADBAND_DEG = 15;
const FULL_DEG = 60;
const DRIVE_CPS = 1200;   // GLOVE_DRIVE_CPS
const TURN_CPS = 1500;    // GLOVE_TURN_CPS
const ACCEL_CPS2 = 1000;  // GLOVE_ACCEL_CPS2, the most the ramp allows.
const COUNTS_PER_M = 684 / (Math.PI * 0.065);

function command(angle, max) {
  const over = (Math.abs(angle) - DEADBAND_DEG) / (FULL_DEG - DEADBAND_DEG);
  return over > 0 ? Math.sign(angle) * Math.min(over, 1) * max : 0;
}

function startGloveChart() {
  const root = document.getElementById("glove-map");
  if (!root) return;
  const svg = root.querySelector("svg");
  const slider = root.querySelector("input[type=range]");
  const angleOut = root.querySelector("[data-out=angle]");
  const readout = root.querySelector("[data-out=readout]");
  const modes = root.querySelectorAll("input[name=glove-mode]");
  const NS = "http://www.w3.org/2000/svg";

  // Plot area inside a 600 x 300 viewBox.
  const L = 64, R = 584, T = 20, B = 260;
  const xOf = (deg) => L + ((deg + 75) / 150) * (R - L);
  const yOf = (v, max) => T + ((max * 1.1 - v) / (max * 2.2)) * (B - T);

  const el = (name, attrs, parent = svg) => {
    const node = document.createElementNS(NS, name);
    for (const [k, v] of Object.entries(attrs)) node.setAttribute(k, v);
    parent.appendChild(node);
    return node;
  };

  const zones = el("g", {});
  const grid = el("g", { class: "grid" });
  const curve = el("path", { class: "curve" });
  const guide = el("line", { class: "guide" });
  const marker = el("circle", { class: "marker", r: 7 });
  const yLabels = el("g", { class: "tick-labels" });

  // Shaded dead zone and saturation zones; these don't change with mode.
  el("rect", { class: "zone-dead", x: xOf(-DEADBAND_DEG), y: T, width: xOf(DEADBAND_DEG) - xOf(-DEADBAND_DEG), height: B - T }, zones);
  el("rect", { class: "zone-cap", x: L, y: T, width: xOf(-FULL_DEG) - L, height: B - T }, zones);
  el("rect", { class: "zone-cap", x: xOf(FULL_DEG), y: T, width: R - xOf(FULL_DEG), height: B - T }, zones);
  const zoneText = (x, text) => el("text", { class: "zone-label", x, y: B - 10, "text-anchor": "middle" }, zones).textContent = text;
  zoneText(xOf(0), "dead zone");
  zoneText((L + xOf(-FULL_DEG)) / 2, "capped");
  zoneText((xOf(FULL_DEG) + R) / 2, "capped");

  for (const deg of [-60, -30, -15, 0, 15, 30, 60]) {
    el("line", { x1: xOf(deg), x2: xOf(deg), y1: T, y2: B }, grid);
    el("text", { class: "tick", x: xOf(deg), y: B + 20, "text-anchor": "middle" }, grid).textContent = `${deg}°`;
  }
  const xTitle = el("text", { class: "axis-title", x: (L + R) / 2, y: B + 38, "text-anchor": "middle" });

  function render() {
    const turn = root.querySelector("input[name=glove-mode]:checked").value === "turn";
    const max = turn ? TURN_CPS : DRIVE_CPS;
    xTitle.textContent = turn ? "hand roll (degrees)" : "hand pitch, fingers down is positive (degrees)";

    yLabels.replaceChildren();
    for (const v of [-max, 0, max]) {
      el("line", { class: v === 0 ? "axis" : "", x1: L, x2: R, y1: yOf(v, max), y2: yOf(v, max) }, yLabels);
      el("text", { class: "tick", x: L - 8, y: yOf(v, max) + 4, "text-anchor": "end" }, yLabels).textContent = v.toLocaleString("en-US");
    }

    let d = "";
    for (let deg = -75; deg <= 75; deg += 0.5) {
      d += `${d ? "L" : "M"}${xOf(deg).toFixed(1)},${yOf(command(deg, max), max).toFixed(1)}`;
    }
    curve.setAttribute("d", d);

    const angle = Number(slider.value);
    const value = command(angle, max);
    marker.setAttribute("cx", xOf(angle));
    marker.setAttribute("cy", yOf(value, max));
    guide.setAttribute("x1", xOf(angle));
    guide.setAttribute("x2", xOf(angle));
    guide.setAttribute("y1", B);
    guide.setAttribute("y2", yOf(value, max));
    angleOut.textContent = `${angle > 0 ? "+" : ""}${angle}°`;

    const cps = Math.round(Math.abs(value));
    if (cps === 0) {
      readout.innerHTML = Math.abs(angle) <= DEADBAND_DEG
        ? "Inside the dead zone: the robot balances in place."
        : "No command.";
    } else if (turn) {
      readout.innerHTML = `Turn target: <b>${cps.toLocaleString("en-US")} counts/s</b> of left–right wheel difference, toward the roll.`;
    } else {
      const cm = (cps / COUNTS_PER_M) * 100;
      readout.innerHTML = `${value > 0 ? "Forward" : "Backward"} at <b>${cps.toLocaleString("en-US")} counts/s</b> (about ${cm.toFixed(0)} cm/s). The robot ramps toward it at up to ${ACCEL_CPS2.toLocaleString("en-US")} counts/s².`;
    }
  }

  slider.addEventListener("input", render);
  modes.forEach((m) => m.addEventListener("change", render));
  render();
}

window.addEventListener("DOMContentLoaded", () => {
  startGloveChart();
});

// YouTube refuses to play embeds on pages opened from disk (file://), because
// no page address is sent (error 153). There, show the thumbnail as a link
// instead. On the hosted site the player loads normally.
window.addEventListener("DOMContentLoaded", () => {
  const player = document.getElementById("demo-video");
  if (!player || location.protocol !== "file:") return;
  const id = new URL(player.src).pathname.split("/").pop();
  const link = document.createElement("a");
  link.className = "video-fallback";
  link.href = `https://www.youtube.com/watch?v=${id}`;
  const img = document.createElement("img");
  img.src = `https://img.youtube.com/vi/${id}/hqdefault.jpg`;
  img.alt = "Demonstration video thumbnail. Opens on YouTube.";
  const play = document.createElement("span");
  play.textContent = "▶ Watch on YouTube";
  link.append(img, play);
  player.replaceWith(link);
});

// Highlight the nav link for the section being read.
window.addEventListener("DOMContentLoaded", () => {
  const links = [...document.querySelectorAll("nav a[href^='#']")];
  const sections = links.map((a) => document.querySelector(a.getAttribute("href")));
  let ticking = false;
  function update() {
    ticking = false;
    const line = window.innerHeight * 0.3;
    let current = 0;
    sections.forEach((s, i) => { if (s && s.getBoundingClientRect().top <= line) current = i; });
    // At the very bottom, the last section is the one being read.
    if (window.innerHeight + window.scrollY >= document.documentElement.scrollHeight - 2) current = sections.length - 1;
    links.forEach((a, i) => {
      a.classList.toggle("current", i === current);
      if (i === current) a.setAttribute("aria-current", "location"); else a.removeAttribute("aria-current");
    });
  }
  window.addEventListener("scroll", () => {
    if (!ticking) { ticking = true; requestAnimationFrame(update); }
  }, { passive: true });
  window.addEventListener("resize", update);
  update();
});
