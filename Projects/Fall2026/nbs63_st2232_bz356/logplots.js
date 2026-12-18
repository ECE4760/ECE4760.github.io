// Plots of the robot's console logs (data/logs.js). Each figure is a set of
// small line panels; panels in one group share a hover crosshair and tooltip.

const SVG_NS = "http://www.w3.org/2000/svg";

function svgEl(tag, attrs, parent) {
  const el = document.createElementNS(SVG_NS, tag);
  for (const [k, v] of Object.entries(attrs)) el.setAttribute(k, v);
  if (parent) parent.appendChild(el);
  return el;
}

function nearestIndex(t, x) {
  let lo = 0;
  let hi = t.length - 1;
  while (hi - lo > 1) {
    const mid = (lo + hi) >> 1;
    if (t[mid] < x) lo = mid; else hi = mid;
  }
  return x - t[lo] < t[hi] - x ? lo : hi;
}

// One panel: a title, a y scale, a time axis and one or more lines.
function makePanel(host, opt) {
  const W = opt.width;
  const H = opt.height;
  const L = 48;
  const R = 12;
  const T = 26;
  const B = opt.xAxis ? 34 : 10;
  const x = (v) => L + ((v - opt.x[0]) / (opt.x[1] - opt.x[0])) * (W - L - R);
  const y = (v) => T + ((opt.y[1] - v) / (opt.y[1] - opt.y[0])) * (H - T - B);

  const svg = svgEl("svg", { viewBox: `0 0 ${W} ${H}`, class: "logplot", role: "img", "aria-label": opt.aria }, host);
  svgEl("text", { x: 0, y: 14, class: "panel-title" }, svg).textContent = opt.title;

  for (const v of opt.yTicks) {
    svgEl("line", { x1: L, x2: W - R, y1: y(v), y2: y(v), class: v === 0 ? "zero" : "grid" }, svg);
    svgEl("text", { x: L - 6, y: y(v) + 4, class: "tick", "text-anchor": "end" }, svg).textContent = v.toLocaleString("en-US");
  }
  if (opt.xAxis) {
    for (const v of opt.xTicks) {
      svgEl("line", { x1: x(v), x2: x(v), y1: H - B, y2: H - B + 4, class: "axis" }, svg);
      svgEl("text", { x: x(v), y: H - B + 16, class: "tick", "text-anchor": "middle" }, svg).textContent = v;
    }
    svgEl("text", { x: W - R, y: H - 2, class: "tick", "text-anchor": "end" }, svg).textContent = opt.xLabel;
  }
  if (opt.marker !== undefined) {
    svgEl("line", { x1: x(opt.marker), x2: x(opt.marker), y1: T, y2: H - B, class: "event" }, svg);
  }

  const data = opt.data;
  const keep = data.t.map((v) => v >= opt.x[0] && v <= opt.x[1]);
  for (const s of opt.series) {
    const pts = data.t.map((v, i) => (keep[i] ? `${x(v).toFixed(1)},${y(data[s.key][i]).toFixed(1)}` : null)).filter(Boolean);
    svgEl("polyline", { points: pts.join(" "), class: `line ${s.cls}` }, svg);
  }
  for (const lab of opt.labels || []) {
    svgEl("text", { x: x(lab.t), y: y(lab.v), class: "direct-label", "text-anchor": "start" }, svg).textContent = lab.text;
  }

  const hair = svgEl("line", { y1: T, y2: H - B, class: "hair", visibility: "hidden" }, svg);
  const dots = opt.series.map((s) => svgEl("circle", { r: 4, class: `dot ${s.cls}`, visibility: "hidden" }, svg));
  const hit = svgEl("rect", { x: L, y: 0, width: W - L - R, height: H, class: "hit" }, svg);

  return {
    svg,
    hit,
    timeAt(clientX) {
      const box = svg.getBoundingClientRect();
      const px = ((clientX - box.left) / box.width) * W;
      return opt.x[0] + ((px - L) / (W - L - R)) * (opt.x[1] - opt.x[0]);
    },
    show(i) {
      const vis = i === null ? "hidden" : "visible";
      hair.setAttribute("visibility", vis);
      dots.forEach((d) => d.setAttribute("visibility", vis));
      if (i === null) return;
      hair.setAttribute("x1", x(data.t[i]));
      hair.setAttribute("x2", x(data.t[i]));
      opt.series.forEach((s, k) => {
        dots[k].setAttribute("cx", x(data.t[i]));
        dots[k].setAttribute("cy", y(data[s.key][i]));
      });
    },
    xPercent(i) {
      return (x(data.t[i]) / W) * 100;
    },
  };
}

// Panels that share one log: one crosshair, one tooltip listing every line.
function linkPanels(group, panels, data, rows, range) {
  const tip = document.createElement("div");
  tip.className = "plot-tip";
  tip.hidden = true;
  group.appendChild(tip);
  let current = null;

  function show(i) {
    current = i;
    panels.forEach((p) => p.show(i));
    if (i === null) { tip.hidden = true; return; }
    tip.replaceChildren();
    const time = document.createElement("div");
    time.className = "tip-time";
    time.textContent = `${data.t[i].toFixed(2)} s`;
    tip.appendChild(time);
    for (const r of rows) {
      const line = document.createElement("div");
      const key = document.createElement("span");
      key.className = `tip-key ${r.cls}`;
      const val = document.createElement("b");
      val.textContent = r.format(data[r.key][i]);
      const name = document.createElement("span");
      name.textContent = ` ${r.name}`;
      line.append(key, val, name);
      tip.appendChild(line);
    }
    tip.hidden = false;
    const pct = panels[0].xPercent(i);
    tip.style.left = `${pct}%`;
    tip.style.transform = pct > 60 ? "translateX(calc(-100% - 10px))" : "translateX(10px)";
  }

  function inRange(i) {
    const t = data.t[i];
    return t >= range[0] && t <= range[1];
  }

  for (const p of panels) {
    p.hit.addEventListener("pointermove", (e) => {
      const i = nearestIndex(data.t, p.timeAt(e.clientX));
      show(inRange(i) ? i : null);
    });
    p.hit.addEventListener("pointerleave", () => show(null));
  }

  // Keyboard: focus the group, then arrow keys step through the samples.
  group.tabIndex = 0;
  group.addEventListener("keydown", (e) => {
    if (e.key !== "ArrowLeft" && e.key !== "ArrowRight") return;
    e.preventDefault();
    let i = current === null ? nearestIndex(data.t, range[0]) : current + (e.key === "ArrowRight" ? 1 : -1);
    i = Math.max(0, Math.min(data.t.length - 1, i));
    if (inRange(i)) show(i);
  });
  group.addEventListener("blur", () => show(null));
}

const fmtSpeed = (v) => `${Math.round(v).toLocaleString("en-US")} counts/s`;
const fmtDeg = (v) => `${v.toFixed(1)}°`;

function startSkpPlot() {
  const fig = document.getElementById("skp-plot");
  if (!fig || !window.ROBOT_LOGS) return;
  const logs = window.ROBOT_LOGS.skp;
  logs.forEach((data, k) => {
    const group = document.createElement("div");
    group.className = "plot-group";
    group.setAttribute("aria-label", `${data.label}: wheel speed log. Use the arrow keys to read values.`);
    fig.querySelector(".plots").appendChild(group);
    const last = k === logs.length - 1;
    const panel = makePanel(group, {
      data, width: 640, height: last ? 150 : 124,
      title: `${data.label}: wheel speed (counts/s)`,
      aria: `Wheel speed with ${data.label}, 0 to 3 seconds, between ${Math.min(...data.v)} and ${Math.max(...data.v)} counts/s.`,
      x: [0, 3], xTicks: [0, 0.5, 1, 1.5, 2, 2.5, 3], xAxis: last, xLabel: "Time after setting the gain (s)",
      y: [-350, 350], yTicks: [-300, 0, 300],
      series: [{ key: "v", cls: "measured" }],
    });
    linkPanels(group, [panel], data, [{ key: "v", cls: "measured", name: "wheel speed", format: fmtSpeed }], [0, 3]);
  });
}

function startPushPlot() {
  const fig = document.getElementById("push-plot");
  if (!fig || !window.ROBOT_LOGS) return;
  window.ROBOT_LOGS.push.forEach((data, k) => {
    const group = document.createElement("div");
    group.className = "plot-group";
    group.setAttribute("aria-label", `${data.label}: forward push log. Use the arrow keys to read values.`);
    fig.querySelector(".plots").appendChild(group);
    const common = { data, width: 330, x: [-0.5, 2.5], xTicks: [0, 1, 2], marker: 0 };
    const speed = makePanel(group, {
      ...common, height: 150, xAxis: false,
      title: `${data.label}: wheel speed (counts/s)`,
      aria: `${data.label}: wheel speed after a forward push, peaking at ${Math.max(...data.v).toLocaleString("en-US")} counts/s.`,
      y: [-500, 2500], yTicks: [0, 1000, 2000],
      series: [{ key: "v", cls: "measured" }],
    });
    const tilt = makePanel(group, {
      ...common, height: 170, xAxis: true, xLabel: "Time from push (s)",
      title: "Tilt and target tilt (°)",
      aria: `${data.label}: measured tilt and target tilt after a forward push.`,
      y: [-11, 1], yTicks: [-10, -5, 0],
      series: [{ key: "target", cls: "target" }, { key: "pitch", cls: "measured" }],
      labels: k === 0 ? [{ t: 0.35, v: -9.2, text: "target" }, { t: 0.35, v: -2.6, text: "measured" }] : [],
    });
    linkPanels(group, [speed, tilt], data, [
      { key: "v", cls: "measured", name: "wheel speed", format: fmtSpeed },
      { key: "pitch", cls: "measured", name: "tilt", format: fmtDeg },
      { key: "target", cls: "target", name: "target tilt", format: fmtDeg },
    ], [-0.5, 2.5]);
  });
}

window.addEventListener("DOMContentLoaded", () => {
  startSkpPlot();
  startPushPlot();
});
