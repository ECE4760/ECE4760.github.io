/* Pico(l)-ball report: scroll-driven 2D stories (pattern from zkarim28.github.io
   docs/scroll-driven-design.md). Each .story is a tall section with a sticky stage;
   scroll progress p (0..1) drives its SVG drawing, caption, pills and progress bar.
   No WebGL, so it stays light on phones. Without html.sy (reduced motion) every
   story shows its final state. */
(function () {
  "use strict";
  var SY = document.documentElement.classList.contains("sy");
  var D = window.PICOL_STROKES;
  function clamp(x, a, b) { return Math.min(b, Math.max(a, x)); }
  function seg(p, a, b) { return clamp((p - a) / (b - a), 0, 1); }
  function ease(t) { return t * t * (3 - 2 * t); }
  function lerp(a, b, t) { return a + (b - a) * t; }
  function lerp3(a, b, t) { return [lerp(a[0], b[0], t), lerp(a[1], b[1], t), lerp(a[2], b[2], t)]; }
  function $(s, r) { return (r || document).querySelector(s); }
  function $$(s, r) { return Array.prototype.slice.call((r || document).querySelectorAll(s)); }

  // ---------- story registry ----------
  var stories = [];
  function story(id, o) {
    var sec = document.getElementById(id);
    if (!sec) return;
    stories.push({ id: id, sec: sec, o: o, last: -1, scene: null, parts: null,
      pills: $$(".pills li", sec), caption: $(".caption", sec), bar: $(".bar i", sec), hint: $(".hint", sec) });
  }
  function progress(s) {
    var forced = window.__forceP; // test hook: {storyId: p}
    if (forced && s.id in forced) return forced[s.id];
    if (!SY || !s.pills.length) return 1;
    var r = s.sec.getBoundingClientRect(), total = s.sec.offsetHeight - innerHeight;
    return total > 0 ? clamp(-r.top / total, 0, 1) : 1;
  }
  function tick() {
    ticking = false;
    stories.forEach(function (s) {
      var p = progress(s);
      if (Math.abs(p - s.last) < 1e-4) return;
      s.last = p;
      var on = 0;
      s.pills.forEach(function (li, i) { if (p >= parseFloat(li.dataset.at)) on = i; });
      s.pills.forEach(function (li, i) { li.className = i === on ? "on" : i < on ? "done" : ""; });
      if (s.caption && s.pills[on]) s.caption.innerHTML = s.pills[on].dataset.caption;
      if (s.bar) s.bar.style.width = (p * 100).toFixed(1) + "%";
      if (s.hint) s.hint.style.opacity = p > 0.9 ? 0 : 1;
      if (s.o.update) s.o.update(p, s.scene, s.parts, s);
    });
    var max = document.documentElement.scrollHeight - innerHeight;
    $("#progress").style.width = (max > 0 ? scrollY / max * 100 : 0) + "%";
    var current = null;
    $$("main [data-nav]").forEach(function (sec) { if (sec.getBoundingClientRect().top < innerHeight * 0.4) current = sec.dataset.nav; });
    $$("#nav a").forEach(function (a) { a.classList.toggle("on", a.getAttribute("href") === "#" + current); });
  }
  var ticking = false;
  function onScroll() { if (!ticking) { ticking = true; requestAnimationFrame(tick); } }

  // ---------- hero: full-screen lab photo; scroll pushes in and lifts the title ----------
  story("hero", {
    update: function (p) {
      var media = $("#hero .hero-media");
      media.style.setProperty("--zoom", (1 + 0.14 * p).toFixed(4));
      $("#hero .hero-copy").style.setProperty("--lift", ease(seg(p, 0.78, 1)).toFixed(3));
    }
  });

  // ---------- swing: a 2D sketch plays each stroke and the ball flies ----------
  // Paddle angles: 0 = pointing up, clockwise positive. Top views have the net on the right.
  var STROKES = [
    { name: "a forehand", view: "top", hand: [178, 204], a0: 225, a1: 60, ac: 115, c: [390, 228], e: [600, 238], col: "#65a30d" },
    { name: "a backhand", view: "top", hand: [178, 136], a0: -45, a1: 120, ac: 65, c: [390, 112], e: [600, 102], col: "#0284c7" },
    { name: "a smash", view: "side", hand: [188, 92], a0: -40, a1: 150, ac: 55, c: [420, 95], e: [590, 300], col: "#ea580c" },
    { name: "a dink", view: "side", hand: [192, 236], a0: 205, a1: 70, ac: 130, c: [440, 20], e: [580, 300], col: "#7c3aed" }];
  var SW_R = 57;
  function swHead(st, a) { var r = a * Math.PI / 180; return [st.hand[0] + SW_R * Math.sin(r), st.hand[1] - SW_R * Math.cos(r)]; }
  function quad(s, c, e, t) { var u = 1 - t; return [u * u * s[0] + 2 * u * t * c[0] + t * t * e[0], u * u * s[1] + 2 * u * t * c[1] + t * t * e[1]]; }
  var sw = null;
  function buildSwing(box) {
    box.innerHTML = "";
    var svg = el("svg", { viewBox: "0 -30 640 360", "class": "sw-svg" }, box), o = { svg: svg };
    o.top = el("g", {}, svg);
    el("rect", { x: 240, y: 30, width: 390, height: 280, rx: 6, "class": "sw-court" }, o.top);
    el("rect", { x: 400, y: 30, width: 140, height: 280, "class": "sw-kitchen" }, o.top);
    el("line", { x1: 240, y1: 170, x2: 400, y2: 170, "class": "sw-line" }, o.top);
    el("line", { x1: 470, y1: 22, x2: 470, y2: 318, "class": "sw-net" }, o.top);
    el("ellipse", { cx: 150, cy: 170, rx: 15, ry: 32, "class": "sw-body" }, o.top);
    el("circle", { cx: 150, cy: 170, r: 13, "class": "sw-headc" }, o.top);
    o.side = el("g", {}, svg);
    el("line", { x1: 30, y1: 300, x2: 630, y2: 300, "class": "sw-ground" }, o.side);
    el("rect", { x: 240, y: 300, width: 390, height: 10, "class": "sw-court" }, o.side);
    el("rect", { x: 466, y: 201, width: 8, height: 99, rx: 2, "class": "sw-netside" }, o.side);
    el("circle", { cx: 150, cy: 118, r: 17, "class": "sw-headc" }, o.side);
    el("path", { d: "M150 135 V215 M150 215 L132 300 M150 215 L168 300", "class": "sw-limb" }, o.side);
    o.arm = el("path", { "class": "sw-limb" }, svg);
    o.arc = el("path", { "class": "sw-arc" }, svg);
    o.pad = el("g", {}, svg);
    var pg = el("g", { transform: "scale(0.6)" }, o.pad);
    el("rect", { x: -5, y: -52, width: 10, height: 52, rx: 4, "class": "p-handle" }, pg);
    el("ellipse", { cx: 0, cy: -95, rx: 28, ry: 40, "class": "p-head" }, pg);
    o.trail = el("path", { "class": "sw-trail" }, svg);
    o.ball = el("circle", { r: 9, "class": "g-ball" }, svg);
    o.view = el("text", { x: 30, y: -8, "class": "sw-view" }, svg);
    return o;
  }
  story("swing", {
    update: function (p) {
      if (!sw) sw = buildSwing($("#swingSvg"));
      var f = seg(p, 0, 0.8) * 4, i = Math.min(3, Math.floor(f)), u = p >= 0.8 ? 1 : f - i, st = STROKES[i];
      $("#swingVerb").innerHTML = "Swing <span>" + st.name + "</span>.";
      var top = st.view === "top", k = ease(seg(u, 0, 0.7)), ang = lerp(st.a0, st.a1, k);
      sw.top.style.display = top ? "" : "none"; sw.side.style.display = top ? "none" : "";
      sw.view.textContent = top ? "seen from above · net on the right" : "seen from the side · net on the right";
      var sh = top ? [150, st.hand[1] > 170 ? 192 : 148] : [150, 150];
      sw.arm.setAttribute("d", "M" + sh[0] + " " + sh[1] + " L" + st.hand[0] + " " + st.hand[1]);
      sw.pad.setAttribute("transform", "translate(" + st.hand[0] + " " + st.hand[1] + ") rotate(" + ang.toFixed(1) + ")");
      sw.pad.style.color = st.col;
      // swing arc behind the paddle head
      var pts = [];
      for (var q = 0; q <= 24; q++) { var h = swHead(st, lerp(st.a0, ang, q / 24)); pts.push(h[0].toFixed(1) + " " + h[1].toFixed(1)); }
      sw.arc.setAttribute("d", "M" + pts.join(" L")); sw.arc.style.stroke = st.col;
      // the ball waits at the contact point, then flies once the paddle passes it
      var kc = (st.ac - st.a0) / (st.a1 - st.a0), uc = 0;
      while (uc < 0.7 && ease(seg(uc, 0, 0.7)) < kc) uc += 0.005;
      var s0 = swHead(st, st.ac), t = seg(u, uc, Math.min(1, uc + 0.45)), b = quad(s0, st.c, st.e, ease(t));
      sw.ball.setAttribute("cx", b[0].toFixed(1)); sw.ball.setAttribute("cy", b[1].toFixed(1));
      var tr = [];
      for (var m = 0; m <= 30; m++) { var bp = quad(s0, st.c, st.e, ease(t) * m / 30); tr.push(bp[0].toFixed(1) + " " + bp[1].toFixed(1)); }
      sw.trail.setAttribute("d", t > 0.01 ? "M" + tr.join(" L") : "");
    }
  });

  // ---------- pipeline: 2D block diagram; scroll walks one sample through it ----------
  var SVGNS = "http://www.w3.org/2000/svg";
  function el(tag, attrs, parent, text) {
    var e = document.createElementNS(SVGNS, tag);
    for (var k in attrs) e.setAttribute(k, attrs[k]);
    if (text != null) e.textContent = text;
    if (parent) parent.appendChild(e);
    return e;
  }
  function along(pts, t) {
    var lens = [], total = 0, i;
    for (i = 1; i < pts.length; i++) { var l = Math.hypot(pts[i][0] - pts[i - 1][0], pts[i][1] - pts[i - 1][1]); lens.push(l); total += l; }
    var d = clamp(t, 0, 1) * total;
    for (i = 0; i < lens.length; i++) {
      if (d <= lens[i] || i === lens.length - 1) { var u = lens[i] ? d / lens[i] : 0; return lerp3(pts[i].concat(0), pts[i + 1].concat(0), clamp(u, 0, 1)); }
      d -= lens[i];
    }
  }
  function phase(p, s) {
    var ats = s.pills.map(function (li) { return parseFloat(li.dataset.at); }), cur = 0;
    ats.forEach(function (a, i) { if (p >= a) cur = i; });
    return { cur: cur, frac: seg(p, ats[cur], cur + 1 < ats.length ? ats[cur + 1] : 1) };
  }
  var FLOW_NODES = [
    ["Sense", "MPU-6050 · 200 Hz", "pico", "Accelerometer and gyro, read 200 times a second over I²C."],
    ["Fuse", "orientation", "pico", "The gyro tracks rotation every 5 ms. Gravity corrects tilt while the paddle is calm."],
    ["Detect", "forward swing", "pico", "Opens at 150 °/s, needs a 250 °/s peak, closes at half the peak. Small waggles are ignored."],
    ["Hit", "timing · force", "pico", "Timing against the ball picks the grade, force sets the pace, and direction picks forehand, backhand, smash or dink."],
    ["Play", "physics · rules · CPU", "pico", "Ball flight, bounces, net, outs, CPU players and score, 100 times a second."],
    ["Render", "court · crowd · sound", "pc", "20 snapshots a second arrive over USB. The PC draws the court, crowd and players and plays the hit sounds."],
    ["Two paddles", "swing relay", "pc", "Paddle 2's swings are relayed to paddle 1, which runs the shared match: versus or 2v2."],
    ["Match", "Dynamic Time Warping", "pico", "Each swing is compared with recorded swings using Dynamic Time Warping, which lines them up in time so a slightly faster or slower swing still matches."],
    ["Motion Lab", "record · validate", "pc", "Record and check labelled swings. They become the recordings in the next firmware build."]];
  // One small pictogram per node (24 x 24 grid), drawn in the node's colour.
  var BALL = { fill: "#d9f24a", stroke: "#4d7c0f", "stroke-width": 1.4 };
  var FLOW_ICONS = [
    [["rect", { x: 6, y: 6, width: 12, height: 12, rx: 2 }], ["path", { d: "M9 3v3M15 3v3M9 18v3M15 18v3M3 9h3M3 15h3M18 9h3M18 15h3" }], ["circle", { cx: 12, cy: 12, r: 1.6 }]],
    [["path", { d: "M12 13V3M12 13l8 5M12 13l-8 5" }], ["path", { d: "M17 4.5a9 9 0 0 1 4 6" }], ["path", { d: "M21.5 7.5l-.5 3-2.8-1.2" }]],
    [["path", { d: "M2 11h20", "stroke-dasharray": "2 2.5", "stroke-width": 1.3 }], ["path", { d: "M2 20h5l3-2 3-15 3 15 2 2h4" }]],
    [["ellipse", { cx: 9, cy: 9, rx: 5, ry: 6.5, transform: "rotate(-35 9 9)" }], ["path", { d: "M12.5 14l5 6" }], ["circle", Object.assign({ cx: 19.5, cy: 5, r: 2.6 }, BALL)]],
    [["path", { d: "M2 21h20M12 21v-6" }], ["path", { d: "M4 20Q11 1 19 20", "stroke-dasharray": "2 2.5", "stroke-width": 1.3 }], ["circle", Object.assign({ cx: 9, cy: 9.5, r: 2.6 }, BALL)]],
    [["rect", { x: 3, y: 4, width: 18, height: 12, rx: 2 }], ["path", { d: "M9 20h6M12 16v4" }], ["path", { d: "M8 13.5l2-6.5h4l2 6.5z", "stroke-width": 1.3 }]],
    [["ellipse", { cx: 7.5, cy: 8, rx: 4, ry: 5 }], ["path", { d: "M7.5 13v8" }], ["ellipse", { cx: 16.5, cy: 8, rx: 4, ry: 5 }], ["path", { d: "M16.5 13v8" }]],
    [["path", { d: "M2 8q4-6 8 0t8 0 4 0" }], ["path", { d: "M2 18q5-6 10 0t10 0" }], ["path", { d: "M6 5.5v9M14 8v8.5", "stroke-dasharray": "1.5 2", "stroke-width": 1.2 }]],
    [["circle", { cx: 12, cy: 12, r: 9 }], ["circle", { cx: 12, cy: 12, r: 3.6, fill: "#ef4444", stroke: "none" }]]];
  var FLOW_LAYOUTS = {
    wide: { vb: [1000, 500], r: 9, lanes: [[10, 10, 980, 290, "Pico · inside the paddle"], [10, 320, 980, 170, "PC · next to the screen"]],
      nodes: [[20, 56, 150, 84], [216, 56, 150, 84], [412, 56, 150, 84], [608, 56, 150, 84], [804, 56, 150, 84],
        [804, 372, 150, 84], [608, 372, 150, 84], [314, 188, 150, 84], [216, 372, 150, 84]],
      edges: [[[170, 98], [216, 98]], [[366, 98], [412, 98]], [[562, 98], [608, 98]], [[758, 98], [804, 98]],
        [[879, 140], [879, 372]], [[487, 140], [487, 164], [430, 164], [430, 188]], [[683, 372], [683, 140]], [[340, 372], [340, 272]]],
      labels: [[4, 889, 262, "USB · 20 / s"], [6, 693, 262, "relay"], [7, 350, 330, "recordings"]] },
    tall: { vb: [400, 800], r: 7, lanes: [[6, 6, 388, 500, "Pico · inside the paddle"], [6, 520, 388, 274, "PC · next to the screen"]],
      nodes: [[20, 44, 180, 70], [20, 134, 180, 70], [20, 224, 180, 70], [20, 314, 180, 70], [20, 404, 180, 70],
        [20, 566, 180, 70], [214, 566, 172, 70], [214, 224, 172, 70], [214, 680, 172, 70]],
      edges: [[[110, 114], [110, 134]], [[110, 204], [110, 224]], [[110, 294], [110, 314]], [[110, 384], [110, 404]],
        [[110, 474], [110, 566]], [[200, 259], [214, 259]], [[214, 601], [207, 601], [207, 349], [200, 349]], [[386, 715], [392, 715], [392, 259], [386, 259]]],
      labels: [[4, 118, 528, "USB"]] }
  };
  function buildFlow(box, name) {
    var L = FLOW_LAYOUTS[name], parts = { name: name, L: L, nodes: [], edges: [] };
    box.innerHTML = "";
    var svg = el("svg", { viewBox: "0 0 " + L.vb[0] + " " + L.vb[1], "class": "flow-svg " + name }, box);
    var defs = el("defs", {}, svg);
    ["fa", "fa-on"].forEach(function (id) {
      var m = el("marker", { id: id, viewBox: "0 0 10 10", refX: 9, refY: 5, markerWidth: 7, markerHeight: 7, orient: "auto-start-reverse" }, defs);
      el("path", { d: "M0 0 L10 5 L0 10 z", "class": id }, m);
    });
    L.lanes.forEach(function (ln) {
      el("rect", { x: ln[0], y: ln[1], width: ln[2], height: ln[3], rx: 14, "class": "lane" }, svg);
      el("text", { x: ln[0] + 14, y: ln[1] + 24, "class": "lane-t" }, svg, ln[4]);
    });
    L.edges.forEach(function (pts, i) {
      parts.edges.push(el("path", { d: "M" + pts.map(function (q) { return q.join(" "); }).join(" L"), "class": "edge" + (i === 5 || i === 7 ? " dash" : ""), "marker-end": "url(#fa)" }, svg));
    });
    (L.labels || []).forEach(function (lb) { el("text", { x: lb[1], y: lb[2], "class": "edge-t" }, svg, lb[3]); });
    parts.room = [];
    L.nodes.forEach(function (b, i) {
      var n = FLOW_NODES[i], g = el("g", { "class": "fn " + n[2] }, svg), tall = name === "tall";
      el("rect", { x: b[0], y: b[1], width: b[2], height: b[3], rx: 12 }, g);
      // wide: pictogram on top, text below; tall: pictogram on the left, text beside it
      var size = tall ? 32 : 28, ix = tall ? b[0] + 8 : b[0] + b[2] / 2 - size / 2, iy = tall ? b[1] + b[3] / 2 - size / 2 : b[1] + 6;
      var ico = el("g", { transform: "translate(" + ix + " " + iy + ") scale(" + size / 24 + ")", "class": "fn-ico" }, g);
      FLOW_ICONS[i].forEach(function (sh) { el(sh[0], sh[1], ico); });
      var cx = tall ? b[0] + 22 + b[2] / 2 : b[0] + b[2] / 2, ty = tall ? b[1] + b[3] / 2 - 4 : b[1] + 54;
      el("text", { x: cx, y: ty, "class": "fn-t" }, g, n[0]);
      el("text", { x: cx, y: ty + (tall ? 20 : 18), "class": "fn-s" }, g, n[1]);
      parts.room.push(b[2] - (tall ? 58 : 20));
      parts.nodes.push(g);
    });
    fitFlow(parts);
    parts.packet = el("circle", { r: L.r, "class": "packet" }, svg);
    box.dataset.layout = name;
    return parts;
  }
  // Shrink any node label wider than its box (keeps 10 px padding each side).
  // Sizes come from fixed bases, not getComputedStyle: with page zoom Chrome reports
  // a zoomed size for SVG text, which made shrunk labels 1.33x too wide at 133%.
  function fitFlow(parts) {
    var tall = parts.name === "tall", base = { "fn-t": tall ? 17 : 19, "fn-s": tall ? 11 : 12.5 };
    parts.nodes.forEach(function (g, i) {
      var w = parts.room[i];
      g.querySelectorAll("text").forEach(function (t) {
        var b = base[t.getAttribute("class")];
        t.style.fontSize = b + "px";
        var len = t.getComputedTextLength();
        if (len > w) t.style.fontSize = (b * w / len).toFixed(2) + "px";
      });
    });
  }
  var flow = null;
  if (document.fonts && document.fonts.ready) document.fonts.ready.then(function () { if (flow) fitFlow(flow); });
  story("pipeline", {
    update: function (p, sc, parts, s) {
      var box = $("#flow"), name = box.clientWidth < 620 ? "tall" : "wide";
      if (!flow || box.dataset.layout !== name) flow = buildFlow(box, name);
      var ph = phase(p, s), cur = ph.cur, f = ph.frac, L = flow.L, n = FLOW_NODES[cur];
      flow.nodes.forEach(function (g, i) { g.setAttribute("class", "fn " + FLOW_NODES[i][2] + (i === cur ? " on" : i < cur ? " done" : "")); });
      var lit = [cur > 0 || f > 0.5, cur > 1 || (cur === 1 && f > 0.5), cur > 2 || (cur === 2 && f > 0.5), cur > 3 || (cur === 3 && f > 0.5),
        cur > 4 || (cur === 4 && f > 0.5), cur >= 7, cur >= 6, cur >= 8];
      flow.edges.forEach(function (e, i) {
        e.setAttribute("class", "edge" + (i === 5 || i === 7 ? " dash" : "") + (lit[i] ? " lit" : ""));
        e.setAttribute("marker-end", lit[i] ? "url(#fa-on)" : "url(#fa)");
      });
      // The packet is drawn only while it travels an edge; the lit node shows where it rests.
      var edge = cur <= 4 ? cur : cur === 6 ? 6 : cur === 7 ? 5 : cur === 8 ? 7 : -1;
      var t = cur <= 4 ? (f - 0.5) / 0.5 : seg(f, 0.1, 0.8), moving = edge >= 0 && t > 0 && t < 1;
      flow.packet.style.opacity = moving ? 1 : 0;
      if (moving) { var at = along(L.edges[edge], ease(t)); flow.packet.setAttribute("cx", at[0].toFixed(1)); flow.packet.setAttribute("cy", at[1].toFixed(1)); }
      $("#pipeCard").innerHTML = "<span class='where " + n[2] + "'>" + (n[2] === "pico" ? "Pico" : "PC") + "</span><b>" + n[0] + "</b>" + n[3];
    }
  });

  // ---------- rally: one simulated point, stepped by scroll ----------
  // Physics is a port of firmware/sdk/game.c ball_step / solve_launch with desktop/config.py values.
  var RC = { G: 9.81 * 0.7 * 0.7, R: 0.037, REST: 0.62, FRIC: 0.85, DT: 1 / 240, NET_SIDE: 0.914, NET_MID: 0.864,
    W: 6.10, HALF_L: 6.705, KITCHEN: 2.13, CZ: 0.9, PLAYER_Y: -6.2, AI_Y: 6.0, PADDLE_V: 5.0, AI_V: 3.6 };
  function rSolve(pos, target, apex) {
    apex = Math.max(apex, pos[2] + 0.05);
    var vz = Math.sqrt(2 * RC.G * (apex - pos[2])), flight = vz / RC.G + Math.sqrt(2 * Math.max(0, apex - RC.R) / RC.G);
    return [(target[0] - pos[0]) / flight, (target[1] - pos[1]) / flight, vz];
  }
  function rNet(x) { return RC.NET_MID + (RC.NET_SIDE - RC.NET_MID) * Math.min(1, Math.abs(x) / (RC.W / 2)); }
  // Fly a ball until it falls through contact height after one bounce; returns samples and events.
  function rFly(pos, vel, t0, path) {
    var p = pos.slice(), v = vel.slice(), t = t0, bounced = null, net = null;
    for (var i = 0; i < 2400; i++) {
      path.push({ t: t, p: p.slice() });
      v[2] -= RC.G * RC.DT;
      var n = [p[0] + v[0] * RC.DT, p[1] + v[1] * RC.DT, p[2] + v[2] * RC.DT];
      if ((p[1] < 0) !== (n[1] < 0) && !net) { var f = Math.abs(p[1]) / Math.abs(n[1] - p[1]); net = { t: t, z: p[2] + (n[2] - p[2]) * f, x: p[0] }; }
      if (n[2] < RC.R && v[2] < 0) { n[2] = RC.R; v = [v[0] * RC.FRIC, v[1] * RC.FRIC, -v[2] * RC.REST]; if (!bounced) bounced = { t: t + RC.DT, p: n.slice() }; }
      p = n; t += RC.DT;
      if (bounced && v[2] <= 0 && p[2] <= RC.CZ) { path.push({ t: t, p: p.slice() }); return { end: t, at: p, bounce: bounced, net: net }; }
    }
    return { end: t, at: p, bounce: bounced, net: net };
  }
  function rToward(a, b, step) { return Math.abs(b - a) <= step ? b : a + (b > a ? step : -step); }
  var RALLY = (function () {
    var path = [], cpuAt = [0.8, RC.AI_Y, RC.CZ];
    var s1 = rFly(cpuAt, rSolve(cpuAt, [-0.9, -3.2], 2.0), 0, path);           // CPU shot to you
    var hit = s1.at.slice(), n1 = path.length;
    var s2 = rFly(hit, rSolve(hit, [1.7, 3.0], 2.3), s1.end, path);            // your return
    // Paddle and CPU move toward their predicted contact points, per axis, like toward() in game.c.
    var pad = [0, RC.PLAYER_Y], cpu = [0.8, RC.AI_Y], padAt = [], cpuAt2 = [];
    var padGoal = [hit[0], hit[1] - 0.06];
    path.forEach(function (s) {
      var home = s.t > s1.end + 0.25;
      var g = home ? [pad[0] * 0.98, RC.PLAYER_Y] : padGoal, step = RC.PADDLE_V * RC.DT;
      pad = [rToward(pad[0], g[0], step), rToward(pad[1], g[1], step)];
      var cg = s.t >= s1.end ? [s2.at[0], s2.at[1]] : [0.8, RC.AI_Y];
      cpu = [rToward(cpu[0], cg[0], RC.AI_V * RC.DT), rToward(cpu[1], cg[1], RC.AI_V * RC.DT)];
      padAt.push(pad.slice()); cpuAt2.push(cpu.slice());
    });
    return { path: path, n1: n1, s1: s1, s2: s2, hit: hit, pad: padAt, cpu: cpuAt2 };
  })();
  function rIndex(t) {
    var P = RALLY.path, lo = 0, hi = P.length - 1;
    while (lo < hi) { var m = (lo + hi + 1) >> 1; if (P[m].t <= t) lo = m; else hi = m - 1; }
    return lo;
  }
  var RSTEPS = [
    { k: ["imu", "fuse", "physics", "send", "recv", "draw"], c: [0, 1, 2] },
    { k: ["cpu", "physics"], c: [1] },
    { k: ["predict"], c: [1] },
    { k: ["move", "physics"], c: [1] },
    { k: ["physics", "rules", "move"], c: [1] },
    { k: ["physics", "rules"], c: [1] },
    { k: ["imu", "fuse", "detect"], c: [0] },
    { k: ["rules", "physics"], c: [1] },
    { k: ["send", "recv", "interp", "draw", "sound"], c: [2] },
    { k: ["cpu", "predict", "move", "physics"], c: [1] }];
  // Simulated-time range [from, to] covered by each step.
  function rTimes() {
    var b = RALLY.s1.bounce.t, c = RALLY.s1.end, e = RALLY.s2.end;
    return [[0, 0], [0, 0], [0, 0], [0, 0.45 * b], [0.45 * b, b - 0.03], [b - 0.03, b + 0.12], [b + 0.12, c],
      [c, c + 0.35], [c + 0.35, c + 0.75], [c + 0.75, e]];
  }
  function SXr(y) { return 500 + y * 62; } function SZr(z) { return 250 - z * 62; } function TYr(x) { return 410 + x * 32; }
  var rv = null;
  function buildRally(box) {
    box.innerHTML = "";
    var svg = el("svg", { viewBox: "0 0 1000 540", "class": "rally-svg" }, box), o = {};
    el("text", { x: 24, y: 28, "class": "rv-t" }, svg, "SIDE VIEW · height");
    el("text", { x: 24, y: 292, "class": "rv-t" }, svg, "TOP VIEW · where on court");
    // side view
    el("line", { x1: 20, y1: 250, x2: 980, y2: 250, "class": "ground" }, svg);
    [-RC.HALF_L, -RC.KITCHEN, RC.KITCHEN, RC.HALF_L].forEach(function (y) { el("line", { x1: SXr(y), y1: 250, x2: SXr(y), y2: 258, "class": "tick" }, svg); });
    o.netS = el("rect", { x: SXr(0) - 2.5, y: SZr(RC.NET_SIDE), width: 5, height: RC.NET_SIDE * 62, "class": "rnet" }, svg);
    el("text", { x: SXr(-5.6), y: 272, "class": "rv-l" }, svg, "your side");
    el("text", { x: SXr(5.6), y: 272, "class": "rv-l" }, svg, "CPU side");
    // top view
    el("rect", { x: SXr(-RC.HALF_L), y: TYr(-RC.W / 2), width: SXr(RC.HALF_L) - SXr(-RC.HALF_L), height: TYr(RC.W / 2) - TYr(-RC.W / 2), "class": "tcourt" }, svg);
    el("rect", { x: SXr(-RC.KITCHEN), y: TYr(-RC.W / 2), width: SXr(RC.KITCHEN) - SXr(-RC.KITCHEN), height: TYr(RC.W / 2) - TYr(-RC.W / 2), "class": "tkitchen" }, svg);
    el("path", { d: "M" + SXr(-RC.HALF_L) + " 410 H" + SXr(-RC.KITCHEN) + " M" + SXr(RC.KITCHEN) + " 410 H" + SXr(RC.HALF_L), "class": "tline" }, svg);
    o.netT = el("line", { x1: SXr(0), y1: TYr(-RC.W / 2) - 8, x2: SXr(0), y2: TYr(RC.W / 2) + 8, "class": "tnet" }, svg);
    // predicted paths, trails, markers
    function pts(a, b) { return RALLY.path.slice(a, b).map(function (s) { return s.p; }); }
    function line(list, side) { return list.map(function (q) { return SXr(q[1]).toFixed(1) + "," + (side ? SZr(q[2]) : TYr(q[0])).toFixed(1); }).join(" "); }
    var b1 = rIndex(RALLY.s1.bounce.t), n1 = RALLY.n1;
    o.g1 = [el("polyline", { points: line(pts(0, b1 + 1), 1), "class": "ghost" }, svg), el("polyline", { points: line(pts(0, b1 + 1), 0), "class": "ghost" }, svg)];
    o.g2 = [el("polyline", { points: line(pts(b1, n1), 1), "class": "ghost" }, svg), el("polyline", { points: line(pts(b1, n1), 0), "class": "ghost" }, svg)];
    o.g3 = [el("polyline", { points: line(pts(n1, RALLY.path.length), 1), "class": "ghost" }, svg), el("polyline", { points: line(pts(n1, RALLY.path.length), 0), "class": "ghost" }, svg)];
    o.trail = [el("polyline", { "class": "rtrail" }, svg), el("polyline", { "class": "rtrail" }, svg)];
    o.snaps = el("g", { "class": "snaps" }, svg);
    function mark(q, cls, label) {
      var g = el("g", { "class": "mark " + cls }, svg);
      [[SXr(q[1]), SZr(q[2])], [SXr(q[1]), TYr(q[0])]].forEach(function (c) {
        el("path", { d: "M" + (c[0] - 7) + " " + (c[1] - 7) + " l14 14 M" + (c[0] + 7) + " " + (c[1] - 7) + " l-14 14", "class": "x" }, g);
      });
      el("text", { x: SXr(q[1]), y: SZr(q[2]) - 14, "class": "mark-t" }, g, label);
      return g;
    }
    o.m1 = mark(RALLY.hit, "", "predicted contact");
    o.m2 = mark(RALLY.s2.at, "cpu", "CPU's contact");
    var bp = RALLY.s1.bounce.p;
    o.burst = el("g", { "class": "burst" }, svg);
    el("circle", { cx: SXr(bp[1]), cy: 250, r: 16 }, o.burst);
    el("text", { x: SXr(bp[1]), y: 236, "class": "mark-t" }, o.burst, "vz × 0.62 · vxy × 0.85");
    o.netT2 = el("text", { x: SXr(0) + 8, y: SZr(RC.NET_SIDE) - 8, "class": "mark-t start" }, svg, "");
    // players
    o.padS = el("rect", { width: 7, height: 30, rx: 3, "class": "rpad" }, svg);
    o.padT = el("rect", { width: 9, height: 22, rx: 3, "class": "rpad" }, svg);
    o.cpuS = el("rect", { width: 7, height: 30, rx: 3, "class": "rcpu" }, svg);
    o.cpuT = el("circle", { r: 9, "class": "rcpu" }, svg);
    // ball (PC's late copy first, so the real ball draws on top)
    o.lateS = el("circle", { r: 7, "class": "rlate" }, svg); o.lateT = el("circle", { r: 6, "class": "rlate" }, svg);
    o.lateL = el("text", { "class": "mark-t late" }, svg, "PC draws here (50 ms late)");
    o.shadow = el("ellipse", { rx: 7, ry: 2.5, cy: 251, "class": "rshadow" }, svg);
    o.ballS = el("circle", { r: 7, "class": "rball" }, svg); o.ballT = el("circle", { r: 6, "class": "rball" }, svg);
    o.vel = el("line", { "class": "vec" }, svg); o.grav = el("line", { "class": "vec g" }, svg);
    o.gravL = el("text", { "class": "mark-t start" }, svg, "g");
    // swing inset (step 7)
    o.inset = el("g", { "class": "inset", transform: "translate(625 -6)" }, svg);
    el("rect", { x: 30, y: 40, width: 300, height: 150, rx: 10, "class": "inset-bg" }, o.inset);
    el("text", { x: 42, y: 58, "class": "rv-t" }, o.inset, "GYRO · turn speed");
    var th = function (d) { return 178 - d / 1000 * 110; };
    el("line", { x1: 40, y1: th(150), x2: 320, y2: th(150), "class": "ith" }, o.inset);
    el("text", { x: 318, y: th(150) - 4, "class": "itx end" }, o.inset, "opens 150 °/s");
    el("line", { x1: 40, y1: th(250), x2: 320, y2: th(250), "class": "ith hi" }, o.inset);
    el("text", { x: 318, y: th(250) - 4, "class": "itx end" }, o.inset, "needs 250 °/s");
    o.icurve = el("polyline", { "class": "icurve" }, o.inset);
    o.ipeak = el("circle", { r: 5, "class": "ipeak" }, o.inset);
    o.ievent = el("text", { x: 42, y: 76, "class": "itx ev" }, o.inset, "");
    o.th = th;
    o.readout = el("text", { x: 976, y: 28, "class": "rv-r" }, svg, "");
    return o;
  }
  // Synthetic gyro curve around contact: takeaway, then the forward swing peaking 120 ms early.
  function rGyro(dt) { return 20 + 430 * Math.exp(-Math.pow((dt + 0.37) / 0.06, 2)) + 700 * Math.exp(-Math.pow((dt + 0.07) / 0.05, 2)); }
  story("rally", {
    update: function (p, sc, parts, s) {
      if (!rv) rv = buildRally($("#rcourt"));
      var ph = phase(p, s), cur = ph.cur, T = rTimes()[cur], t = lerp(T[0], T[1], ph.frac), st = RSTEPS[cur];
      var i = rIndex(t), b = RALLY.path[i].p, P = RALLY.path, c = RALLY.s1.end;
      function show(e, on) { (e.length ? e : [e]).forEach(function (x) { x.style.opacity = on ? 1 : 0; }); }
      show(rv.g1, cur >= 1 && cur <= 4); show(rv.g2, cur >= 2 && cur <= 6); show(rv.g3, cur >= 7);
      show(rv.m1, cur >= 2 && cur <= 7); show(rv.m2, cur >= 9);
      show(rv.burst, cur === 5);
      // ball, its shadow and trail
      rv.ballS.setAttribute("cx", SXr(b[1])); rv.ballS.setAttribute("cy", SZr(b[2]));
      rv.ballT.setAttribute("cx", SXr(b[1])); rv.ballT.setAttribute("cy", TYr(b[0]));
      rv.shadow.setAttribute("cx", SXr(b[1]));
      var from = t >= c ? RALLY.n1 : 0, tr = P.slice(from, i + 1).map(function (q) { return q.p; });
      rv.trail[0].setAttribute("points", tr.map(function (q) { return SXr(q[1]).toFixed(1) + "," + SZr(q[2]).toFixed(1); }).join(" "));
      rv.trail[1].setAttribute("points", tr.map(function (q) { return SXr(q[1]).toFixed(1) + "," + TYr(q[0]).toFixed(1); }).join(" "));
      // vectors during flight
      var nb = P[Math.min(P.length - 1, i + 1)].p, vy = (nb[1] - b[1]) / RC.DT, vz = (nb[2] - b[2]) / RC.DT;
      var flying = cur === 4;
      show([rv.vel, rv.grav, rv.gravL], flying);
      rv.vel.setAttribute("x1", SXr(b[1])); rv.vel.setAttribute("y1", SZr(b[2]));
      rv.vel.setAttribute("x2", SXr(b[1]) + vy * 8); rv.vel.setAttribute("y2", SZr(b[2]) - vz * 8);
      rv.grav.setAttribute("x1", SXr(b[1])); rv.grav.setAttribute("y1", SZr(b[2]));
      rv.grav.setAttribute("x2", SXr(b[1])); rv.grav.setAttribute("y2", SZr(b[2]) + 34);
      rv.gravL.setAttribute("x", SXr(b[1]) + 6); rv.gravL.setAttribute("y", SZr(b[2]) + 34);
      var net = RALLY.s1.net, crossing = flying && Math.abs(b[1]) < 1.2;
      rv.netS.setAttribute("class", "rnet" + (crossing ? " check" : ""));
      rv.netT2.textContent = crossing ? "clears the net by " + Math.round((net.z - RC.R - rNet(net.x)) * 100) + " cm" : "";
      // players
      var pd = RALLY.pad[i], cp = RALLY.cpu[i];
      rv.padS.setAttribute("x", SXr(pd[1]) - 3.5); rv.padS.setAttribute("y", SZr(RC.CZ) - 15);
      rv.padT.setAttribute("x", SXr(pd[1]) - 4.5); rv.padT.setAttribute("y", TYr(pd[0]) - 11);
      rv.cpuS.setAttribute("x", SXr(cp[1]) - 3.5); rv.cpuS.setAttribute("y", SZr(RC.CZ) - 15);
      rv.cpuT.setAttribute("cx", SXr(cp[1])); rv.cpuT.setAttribute("cy", TYr(cp[0]));
      rv.padS.setAttribute("class", "rpad" + (cur === 3 ? " hot" : "")); rv.padT.setAttribute("class", "rpad" + (cur === 3 ? " hot" : ""));
      rv.cpuT.setAttribute("class", "rcpu" + (cur === 9 || cur === 1 ? " hot" : ""));
      // step 9: the PC's copy of the ball, 50 ms behind, and 20 Hz snapshot ticks
      var toScreen = cur === 8, lb = P[rIndex(t - 0.05)].p;
      show([rv.lateS, rv.lateT, rv.lateL], toScreen);
      rv.lateS.setAttribute("cx", SXr(lb[1])); rv.lateS.setAttribute("cy", SZr(lb[2]));
      rv.lateT.setAttribute("cx", SXr(lb[1])); rv.lateT.setAttribute("cy", TYr(lb[0]));
      rv.lateL.setAttribute("x", SXr(lb[1])); rv.lateL.setAttribute("y", SZr(lb[2]) + 24);
      rv.snaps.innerHTML = "";
      if (toScreen) for (var k = Math.ceil(c / 0.05) * 0.05; k <= t; k += 0.05) {
        var q = P[rIndex(k)].p;
        el("circle", { cx: SXr(q[1]), cy: SZr(q[2]), r: 3 }, rv.snaps); el("circle", { cx: SXr(q[1]), cy: TYr(q[0]), r: 3 }, rv.snaps);
      }
      // step 7: gyro inset fills as the swing happens
      var swingOn = cur === 6 || cur === 7;
      show(rv.inset, swingOn);
      if (swingOn) {
        var pts = [], now = Math.min(t, c), gx = function (d) { return 40 + (d + 0.55) / 0.6 * 280; };
        for (var d = -0.55; d <= now - c + 1e-6; d += 0.005) pts.push(gx(d).toFixed(1) + "," + rv.th(rGyro(d)).toFixed(1));
        rv.icurve.setAttribute("points", pts.join(" "));
        var fired = now - c >= -0.035;
        rv.ipeak.setAttribute("cx", gx(-0.07)); rv.ipeak.setAttribute("cy", rv.th(rGyro(-0.07)));
        show(rv.ipeak, fired);
        rv.ievent.textContent = fired ? "forehand · 720 °/s · 1.4 g → power 0.41" : now - c > -0.42 ? "takeaway… (not the hit)" : "";
        if (cur === 7) rv.ievent.textContent = "e = −120 ms → GOOD";
      }
      var speed = Math.hypot(vy, vz, (nb[0] - b[0]) / RC.DT);
      rv.readout.textContent = "t = " + t.toFixed(2) + " s · ball " + b[2].toFixed(2) + " m high · " + speed.toFixed(1) + " m/s";
      // side panel
      $$("#rally .lanes2 li").forEach(function (li) { li.classList.toggle("on", st.k.indexOf(li.dataset.k) >= 0); });
      $$("#rally .clocks span").forEach(function (sp) { sp.classList.toggle("on", st.c.indexOf(+sp.dataset.c) >= 0); });
    }
  });

  // ---------- swing to shot: a paddle swings next to its turn-speed trace, then the direction wheel ----------
  // Sketch of one forehand: a takeaway (turning back), then a bigger forward swing whose peak is the hit.
  function turnRate(ms) { return -520 * Math.exp(-Math.pow((ms + 300) / 55, 2)) + 920 * Math.exp(-Math.pow(ms / 50, 2)); }
  var G_T0 = -560, G_T1 = 200, G_ANG = [];
  (function () { var a = 0; for (var ms = G_T0; ms <= G_T1; ms++) { a += turnRate(ms) / 1000; G_ANG.push(a); } })();
  function gAngle(ms) { return G_ANG[clamp(Math.round(ms - G_T0), 0, G_ANG.length - 1)]; }
  function gX(ms) { return 215 + (ms - G_T0) / (G_T1 - G_T0) * 405; }
  function gY(dps) { return 250 - dps / 1000 * 205; }
  // Stroke sectors by swing direction, degrees (desktop/config.py): smash -125..-65, dink 55..113, else by side.
  var SECT = [["forehand", -65, 55, "#65a30d"], ["dink", 55, 113, "#7c3aed"], ["backhand", 113, 235, "#0284c7"], ["smash", 235, 295, "#ea580c"]];
  var G_EX = [20, 84, 168, -95];
  function sectOf(deg) { var d = ((deg + 65) % 360 + 360) % 360 - 65; for (var i = 0; i < SECT.length; i++) if (d < SECT[i][2]) return SECT[i]; return SECT[0]; }
  var G_TXT = [
    ["READY", "paddle still", "#64748b", "The Pico reads how fast the paddle turns, 200 times a second."],
    ["SWING 1", "the takeaway", "#64748b", "Turning the paddle back is fast too. The Pico notes it as a swing and keeps watching."],
    ["SWING 2", "the forward swing", "#0284c7", "A bigger swing follows. It counts once it peaks above 250 °/s."],
    ["HIT", "at the forward-swing peak", "#059669", "The game uses the latest swing that is nearly as strong as the strongest, so the takeaway is ignored. The peak's time is compared with the ball's for the timing grade."],
    ["73%", "pace", "#0284c7", "Faster turning (up to 900 °/s) and a harder push (up to 2.5 g) mean a faster ball. This swing: 940 °/s and 1.8 g."],
    ["", "", "", "The direction the paddle moves at the peak picks the stroke: up for a dink, down for a smash, otherwise forehand or backhand by side."]];
  var gate = null;
  function buildGate(trace, wheel) {
    trace.innerHTML = ""; wheel.innerHTML = "";
    var svg = el("svg", { viewBox: "0 0 640 300", "class": "trace-svg" }, trace), o = {};
    // paddle, seen from above the player's hand
    el("text", { x: 110, y: 34, "class": "ax-t mid" }, svg, "the paddle");
    var pv = "translate(118 250)";
    function paddle(cls) {
      var g = el("g", { "class": cls }, svg);
      el("rect", { x: -5, y: -52, width: 10, height: 52, rx: 4, "class": "p-handle" }, g);
      el("ellipse", { cx: 0, cy: -95, rx: 28, ry: 40, "class": "p-head" }, g);
      return g;
    }
    o.ghost = paddle("p-ghost"); o.ghost.setAttribute("transform", pv);
    o.arc = el("path", { "class": "p-arc" }, svg);
    o.pad = paddle("p-live");
    el("circle", { cx: 118, cy: 250, r: 7, "class": "p-hand" }, svg);
    o.ball = el("circle", { r: 9, "class": "g-ball" }, svg);
    // trace
    el("line", { x1: 215, y1: 250, x2: 625, y2: 250, "class": "axis" }, svg);
    el("line", { x1: 215, y1: 40, x2: 215, y2: 250, "class": "axis" }, svg);
    el("text", { x: 221, y: 34, "class": "ax-t start" }, svg, "turn speed");
    el("text", { x: 625, y: 270, "class": "ax-t end" }, svg, "time →");
    o.th = el("line", { x1: 215, y1: gY(250), x2: 625, y2: gY(250), "class": "th" }, svg);
    o.thT = el("text", { x: 622, y: gY(250) - 6, "class": "th-t end" }, svg, "250 °/s");
    o.curve = el("path", { "class": "curve" }, svg);
    o.dot = el("circle", { r: 5, "class": "g-dot" }, svg);
    o.pk1 = el("circle", { cx: gX(-300), cy: gY(540), r: 8, "class": "pk1" }, svg);
    o.pk1T = el("text", { x: gX(-300), y: gY(540) - 16, "class": "pk-t" }, svg, "takeaway");
    o.pk2 = el("circle", { cx: gX(0), cy: gY(940), r: 9, "class": "hit" }, svg);
    o.pk2T = el("text", { x: gX(0) + 14, y: gY(940) + 4, "class": "pk-t start" }, svg, "hit");
    // direction wheel
    var w = el("svg", { viewBox: "-120 -120 240 240", "class": "wheel-svg" }, wheel);
    function pt(r, deg) { var a = deg * Math.PI / 180; return (r * Math.cos(a)).toFixed(1) + " " + (-r * Math.sin(a)).toFixed(1); }
    o.sect = SECT.map(function (sc) {
      var big = sc[2] - sc[1] > 180 ? 1 : 0;
      var d = "M" + pt(34, sc[1]) + " L" + pt(100, sc[1]) + " A100 100 0 " + big + " 0 " + pt(100, sc[2]) + " L" + pt(34, sc[2]) + " A34 34 0 " + big + " 1 " + pt(34, sc[1]) + "Z";
      var g = el("g", { "class": "sect" }, w);
      el("path", { d: d, fill: sc[3] }, g);
      var m = (sc[1] + sc[2]) / 2, q = pt(67, m).split(" ");
      el("text", { x: q[0], y: +q[1] + 4 }, g, sc[0]);
      return g;
    });
    el("text", { x: 0, y: -106, "class": "w-ax" }, w, "up");
    el("text", { x: 0, y: 116, "class": "w-ax" }, w, "down");
    o.arrow = el("line", { x1: 0, y1: 0, x2: 80, y2: 0, "class": "w-arrow" }, w);
    el("circle", { r: 6, "class": "w-hub" }, w);
    return o;
  }
  function gTime(p) {
    if (p < 0.14) return G_T0;
    if (p < 0.3) return lerp(G_T0, -200, seg(p, 0.14, 0.28));
    if (p < 0.46) return lerp(-200, 0, seg(p, 0.3, 0.44));
    return lerp(0, G_T1, seg(p, 0.46, 0.56));
  }
  story("gate", {
    update: function (p, sc, parts, s) {
      if (!gate) gate = buildGate($("#whyTrace"), $("#wheel"));
      var ph = phase(p, s), cur = ph.cur, ms = gTime(p), t = G_TXT[cur];
      function show(e, on) { e.style.opacity = on ? 1 : 0; }
      // paddle angle = turn speed added up over time
      var ang = gAngle(ms), lo = Math.min(0, Math.min.apply(null, G_ANG.slice(0, Math.max(1, Math.round(ms - G_T0)))));
      gate.pad.setAttribute("transform", "translate(118 250) rotate(" + ang.toFixed(1) + ")");
      gate.ghost.style.opacity = cur >= 1 ? 0.18 : 0;
      function arcPt(deg) { var a = (deg - 90) * Math.PI / 180; return (118 + 142 * Math.cos(a)).toFixed(1) + " " + (250 + 142 * Math.sin(a)).toFixed(1); }
      gate.arc.setAttribute("d", cur >= 1 ? "M" + arcPt(lo) + " A142 142 0 0 1 " + arcPt(Math.max(lo + 0.1, ang)) : "");
      // ball leaves the paddle face after the hit
      var bk = seg(ms, 0, G_T1);
      show(gate.ball, ms >= -20 && cur <= 4);
      var a0r = gAngle(0) * Math.PI / 180;
      gate.ball.setAttribute("cx", (118 + Math.sin(a0r) * 148 + bk * 70).toFixed(1));
      gate.ball.setAttribute("cy", (250 - Math.cos(a0r) * 148 - bk * 60).toFixed(1));
      // trace up to now
      var pts = [];
      for (var m = G_T0; m <= ms; m += 4) pts.push(gX(m).toFixed(1) + " " + gY(20 + Math.abs(turnRate(m))).toFixed(1));
      gate.curve.setAttribute("d", pts.length > 1 ? "M" + pts.join(" L") : "");
      gate.dot.setAttribute("cx", gX(ms).toFixed(1)); gate.dot.setAttribute("cy", gY(20 + Math.abs(turnRate(ms))).toFixed(1));
      show(gate.dot, cur >= 1 && cur <= 3);
      show(gate.th, cur >= 1); show(gate.thT, cur >= 1);
      show(gate.pk1, ms > -280); show(gate.pk1T, ms > -280);
      gate.pk1.setAttribute("class", "pk1" + (cur >= 3 ? " skip" : ""));
      gate.pk1T.textContent = cur >= 3 ? "takeaway · ignored" : "takeaway";
      show(gate.pk2, cur >= 3); show(gate.pk2T, cur >= 3);
      // wheel: shows this forehand, then sweeps through the four strokes
      var deg = G_EX[0];
      if (cur === 5) {
        var f = clamp(ph.frac * 1.15, 0, 0.999) * 4, i = Math.floor(f), u = ease(seg(f - i, 0.55, 1));
        var a0 = G_EX[i], a1 = G_EX[Math.min(3, i + 1)];
        if (a1 - a0 > 180) a1 -= 360; if (a0 - a1 > 180) a1 += 360;
        deg = i >= 3 ? a0 : lerp(a0, a1, u);
      }
      var st = sectOf(deg), r = deg * Math.PI / 180;
      gate.arrow.setAttribute("x2", (86 * Math.cos(r)).toFixed(1)); gate.arrow.setAttribute("y2", (-86 * Math.sin(r)).toFixed(1));
      gate.sect.forEach(function (g, k) { g.setAttribute("class", "sect" + (cur === 5 ? (SECT[k] === st ? " on" : "") : " idle")); });
      $("#wheel").classList.toggle("live", cur === 5);
      var v = $("#whyVerdict");
      if (cur === 5) { v.innerHTML = st[0].toUpperCase() + "<small>swing direction " + Math.round(((deg + 180) % 360 + 360) % 360 - 180) + "°</small>"; v.style.color = st[3]; }
      else { v.innerHTML = t[0] + "<small>" + t[1] + "</small>"; v.style.color = t[2]; }
      $("#whyText").textContent = t[3];
    }
  });

  // ---------- modes: a 2D court; scroll steps through the ways to play ----------
  var P1 = "#a3e635", P2 = "#38bdf8", CPU = "#fb923c";
  var MODES = [
    { name: "You vs CPU", kick: "Solo", text: "One paddle against one CPU player. Serves wait until you swing.",
      slots: [[100, 150, "P1", P1, 1], [100, 150, "", P2, 0], [420, 150, "CPU", CPU, 1], [420, 150, "", CPU, 0]], balls: 1 },
    { name: "Paddle vs paddle", kick: "Versus", text: "Two people, two paddles, split screen. Paddle 1 runs the match and the PC relays paddle 2's swings.",
      slots: [[100, 150, "P1", P1, 1], [100, 150, "", P2, 0], [420, 150, "P2", P2, 1], [420, 150, "", CPU, 0]], balls: 1 },
    { name: "Two paddles vs two CPUs", kick: "2v2", text: "Both players on one team against two CPU players, on one shared screen.",
      slots: [[100, 100, "P1", P1, 1], [100, 200, "P2", P2, 1], [420, 100, "CPU", CPU, 1], [420, 200, "CPU", CPU, 1]], balls: 1 },
    { name: "Two balls at once", kick: "Any mode", text: "Turn on a second ball in solo, versus or 2v2. Both balls decide the point.",
      slots: [[100, 100, "P1", P1, 1], [100, 200, "P2", P2, 1], [420, 100, "CPU", CPU, 1], [420, 200, "CPU", CPU, 1]], balls: 2 },
    { name: "At the net", kick: "Rallies", text: "Short balls draw both sides to the kitchen line for fast volleys. Badly timed or off-centre hits can go wide, long or into the net.",
      slots: [[205, 105, "P1", P1, 1], [205, 195, "P2", P2, 1], [315, 105, "CPU", CPU, 1], [315, 195, "CPU", CPU, 1]], balls: 1 },
    { name: "The venue", kick: "Graphics", text: "Stands behind and beside the court fill with a crowd that reacts to points. Drawn by the PC. The game itself is unchanged.",
      slots: [[100, 100, "P1", P1, 1], [100, 200, "P2", P2, 1], [420, 100, "CPU", CPU, 1], [420, 200, "CPU", CPU, 1]], balls: 1 }];
  var court = null;
  function buildCourt(box) {
    box.innerHTML = "";
    var svg = el("svg", { viewBox: "0 0 520 300", "class": "court-svg" }, box), o = { crowd: [], players: [], balls: [] };
    for (var r = 0; r < 2; r++) for (var c = 0; c < 34; c++) {
      [[14 + r * 12, 0], [286 - r * 12, 1]].forEach(function (row, k) {
        o.crowd.push(el("circle", { cx: 32 + c * 13.6, cy: row[0], r: 4.2, "class": "fan f" + ((c * 7 + r * 3 + k) % 4) }, svg));
      });
    }
    el("rect", { x: 40, y: 50, width: 440, height: 200, "class": "court-bg" }, svg);
    el("rect", { x: 190, y: 50, width: 140, height: 200, "class": "kitchen" }, svg);
    el("path", { d: "M40 150 H190 M330 150 H480", "class": "cline" }, svg);
    el("line", { x1: 260, y1: 42, x2: 260, y2: 258, "class": "net" }, svg);
    el("text", { x: 225, y: 64, "class": "court-t dim" }, svg, "kitchen");
    for (var i = 0; i < 2; i++) {
      var g = el("g", { "class": "ballg" }, svg);
      el("ellipse", { rx: 7, ry: 3, "class": "shadow" }, g); el("circle", { r: 6.5, "class": "ball" }, g);
      o.balls.push(g);
    }
    for (var j = 0; j < 4; j++) {
      var pg = el("g", { "class": "pl" }, svg);
      el("circle", { r: 15 }, pg); el("text", { y: 4 }, pg);
      o.players.push(pg);
    }
    return o;
  }
  story("modes", {
    update: function (p, sc, parts, s) {
      if (!court) court = buildCourt($("#court"));
      var ph = phase(p, s), cur = ph.cur, f = ph.frac, m = MODES[cur], prev = MODES[Math.max(0, cur - 1)], k = ease(seg(f, 0, 0.3));
      var pos = m.slots.map(function (sl, i) { var a = prev.slots[i]; return [lerp(a[0], sl[0], k), lerp(a[1], sl[1], k)]; });
      court.players.forEach(function (g, i) {
        var sl = m.slots[i];
        g.setAttribute("transform", "translate(" + pos[i][0].toFixed(1) + " " + pos[i][1].toFixed(1) + ")");
        g.style.opacity = sl[4] ? 1 : 0;
        g.firstChild.setAttribute("fill", sl[3]);
        g.lastChild.textContent = sl[2];
      });
      // Each ball rallies between one left and one right player, driven by scroll.
      court.balls.forEach(function (g, b) {
        var on = b < m.balls;
        g.style.opacity = on ? 1 : 0;
        if (!on) return;
        var L = pos[m.balls === 2 ? b : 0], R = pos[m.balls === 2 ? 3 - b : 2];
        var u = (f * 3 + b * 0.5) % 2, t = u < 1 ? u : 2 - u;
        var x = lerp(L[0] + 18, R[0] - 18, t), y = lerp(L[1], R[1], t), h = Math.sin(t * Math.PI) * (cur === 4 ? 10 : 34);
        g.firstChild.setAttribute("cx", x.toFixed(1)); g.firstChild.setAttribute("cy", (y + 4).toFixed(1));
        g.lastChild.setAttribute("cx", x.toFixed(1)); g.lastChild.setAttribute("cy", (y - h).toFixed(1));
      });
      court.crowd.forEach(function (c, i) {
        c.style.opacity = cur === 5 ? 1 : 0.12;
        c.style.transform = cur === 5 ? "translateY(" + (-3 * Math.max(0, Math.sin(i * 0.4 - f * 24))).toFixed(2) + "px)" : "";
      });
      $("#modeKick").textContent = m.kick; $("#modeName").textContent = m.name;
      $("#modeText").textContent = m.text;
    }
  });

  // ---------- strokes: recorded turn-speed traces as a 2D chart ----------
  var ORDER = ["forehand", "backhand", "smash", "dink"], SCOL = { forehand: "#65a30d", backhand: "#0284c7", smash: "#ea580c", dink: "#7c3aed" };
  function stX(ms) { return 70 + (ms + 400) / 620 * 540; }
  function stY(g) { return 290 - g / 1500 * 255; }
  var stc = null;
  function buildStrokes(box) {
    box.innerHTML = "";
    var svg = el("svg", { viewBox: "0 0 640 330", "class": "st-svg" }, box), o = { lines: {}, labels: {} };
    [0, 500, 1000, 1500].forEach(function (g) {
      el("line", { x1: 70, y1: stY(g), x2: 615, y2: stY(g), "class": g ? "st-grid" : "axis" }, svg);
      el("text", { x: 62, y: stY(g) + 4, "class": "st-t end" }, svg, g);
    });
    el("line", { x1: stX(0), y1: 30, x2: stX(0), y2: 290, "class": "st-peak" }, svg);
    el("text", { x: stX(0), y: 24, "class": "st-t mid" }, svg, "peak");
    el("text", { x: 70, y: 16, "class": "st-t start" }, svg, "turn speed, °/s");
    el("text", { x: 615, y: 318, "class": "st-t end" }, svg, "time from the peak →");
    [-400, -200, 0, 200].forEach(function (ms) { el("text", { x: stX(ms), y: 306, "class": "st-t mid" }, svg, (ms > 0 ? "+" : "") + ms + " ms"); });
    ORDER.forEach(function (k) {
      o.lines[k] = el("path", { "class": "st-line", stroke: SCOL[k] }, svg);
      o.labels[k] = el("text", { "class": "st-lab", fill: SCOL[k] }, svg, k);
    });
    return o;
  }
  story("strokes", {
    update: function (p) {
      if (!stc) stc = buildStrokes($("#strokeChart"));
      var f = seg(p, 0, 0.88) * 4, cur = Math.min(3, Math.floor(f)), tr = D.traces[ORDER[cur]];
      $("#strokeReadout").innerHTML = "<b style='color:" + SCOL[ORDER[cur]] + "'>" + ORDER[cur] + "</b> · peak " + Math.round(Math.max.apply(null, tr.g)) + " °/s · " + tr.n + " recordings";
      ORDER.forEach(function (k, i) {
        var t = D.traces[k], grow = i < cur ? 1 : i === cur ? ease(seg(f - i, 0, 0.8)) : 0;
        var m = Math.max(2, Math.round(t.t.length * grow)), pts = [];
        for (var j = 0; j < m; j++) pts.push(stX(t.t[j]).toFixed(1) + " " + stY(t.g[j]).toFixed(1));
        var line = stc.lines[k], lab = stc.labels[k];
        line.setAttribute("d", grow > 0 ? "M" + pts.join(" L") : "");
        line.style.opacity = i === cur ? 1 : 0.28; line.style.strokeWidth = i === cur ? 4 : 2.5;
        var pk = t.g.indexOf(Math.max.apply(null, t.g));
        lab.setAttribute("x", (stX(t.t[pk]) + 8).toFixed(1)); lab.setAttribute("y", (stY(t.g[pk]) - 6).toFixed(1));
        lab.style.opacity = grow > 0.6 ? (i === cur ? 1 : 0.4) : 0;
      });
    }
  });

  // ---------- timing: the ball rides along the hit window (2D) ----------
  // On screen (firmware/sdk/game.c): PERFECT, GOOD, EARLY / LATE, SAVED!, else MISSED.
  var ZONES = [[-950, -800, 0.06, "#cbd5e1"], [-800, -500, 0.3, "#7c3aed"], [-500, -180, 0.5, "#ea580c"], [-180, -70, 0.75, "#0284c7"],
    [-70, 70, 1.05, "#65a30d"], [70, 180, 0.75, "#0284c7"], [180, 400, 0.5, "#ea580c"], [400, 560, 0.3, "#7c3aed"], [560, 700, 0.06, "#cbd5e1"]];
  function zoneAt(ms) { for (var i = 0; i < ZONES.length; i++) if (ms <= ZONES[i][1]) return ZONES[i]; return ZONES[ZONES.length - 1]; }
  function tmX(ms) { return 20 + (ms + 950) / 1650 * 600; }
  var tm = null;
  function buildTiming(box) {
    box.innerHTML = "";
    var svg = el("svg", { viewBox: "0 0 640 244", "class": "tm-svg" }, box), o = {};
    ZONES.forEach(function (z) {
      var h = z[2] * 140;
      el("rect", { x: tmX(z[0]), y: 190 - h, width: tmX(z[1]) - tmX(z[0]), height: h, fill: z[3], "class": "tm-zone" }, svg);
    });
    el("line", { x1: 15, y1: 190, x2: 625, y2: 190, "class": "axis" }, svg);
    [-800, -500, -180, 0, 180, 400, 560].forEach(function (ms) {
      el("text", { x: tmX(ms), y: 210, "class": "tm-t" }, svg, (ms > 0 ? "+" : "") + ms);
    });
    el("text", { x: 625, y: 240, "class": "tm-t end" }, svg, "ms from the ideal moment");
    o.mark = el("line", { y1: 20, y2: 190, "class": "tm-mark" }, svg);
    o.ball = el("circle", { r: 11, "class": "g-ball" }, svg);
    return o;
  }
  story("timing", {
    update: function (p) {
      if (!tm) tm = buildTiming($("#timingSvg"));
      var ms = Math.round(lerp(-950, 700, seg(p, 0.05, 0.95))), a = Math.abs(ms), label, color;
      if (ms < -800 || ms > 560) { label = "MISSED"; color = "#64748b"; }
      else if (a <= 70) { label = "PERFECT"; color = "#65a30d"; }
      else if (a <= 180) { label = "GOOD"; color = "#0284c7"; }
      else if (ms >= -500 && ms <= 400) { label = ms < 0 ? "EARLY" : "LATE"; color = "#ea580c"; }
      else { label = "SAVED!"; color = "#7c3aed"; }
      var g = $("#timingGrade"); g.textContent = label; g.style.color = color;
      $("#timingReadout").innerHTML = "e = " + (ms > 0 ? "+" : "") + ms + " ms";
      var x = tmX(ms).toFixed(1), y = 190 - zoneAt(ms)[2] * 140 - 12;
      tm.ball.setAttribute("cx", x); tm.ball.setAttribute("cy", y.toFixed(1));
      tm.mark.setAttribute("x1", x); tm.mark.setAttribute("x2", x);
    }
  });

  addEventListener("scroll", onScroll, { passive: true });
  addEventListener("resize", onScroll);
  tick();
})();
