/* Pat Pat Satellite site: the two desks, the menu-bar clock, and the simulator that runs the real firmware.
   No libraries. The firmware and its world model are in sim/twin.js (built from Workbench Studio's Pat Pat twin). */
(function () {
  'use strict';
  document.documentElement.classList.add('js');
  var $ = function (s) { return document.querySelector(s); };

  // ---------------------------------------------------------------- clock
  var clock = $('.menubar .clock');
  function tick() { if (clock) clock.textContent = new Date().toLocaleTimeString([], { hour: 'numeric', minute: '2-digit' }); }
  tick(); setInterval(tick, 20000);

  // ---------------------------------------------------------------- desks
  var desks = { meet: $('#meet'), report: $('#report') };
  var current = null;
  function deskFor(id) {
    if (!id) return 'meet';
    if (id === 'report' || id === 'report-top') return 'report';
    var el = document.getElementById(id);
    if (el && desks.report.contains(el)) return 'report';
    return 'meet';
  }
  function show(id, scroll) {
    var d = deskFor(id);
    if (d !== current) {
      current = d;
      Object.keys(desks).forEach(function (k) { desks[k].classList.toggle('shown', k === d); });
      document.querySelectorAll('.menubar nav a').forEach(function (a) {
        a.classList.toggle('on', a.dataset.desk === d && (d === 'report' || a.getAttribute('href') === '#' + (id || 'meet-top')));
      });
      if (sim) sim.visible(d === 'meet');
    }
    if (d === 'meet') document.querySelectorAll('.menubar nav a[data-desk=meet]').forEach(function (a) {
      a.classList.toggle('on', a.getAttribute('href') === '#' + (id || 'meet-top'));
    });
    if (scroll) {
      var el = id && id !== 'report' ? document.getElementById(id) : null;
      if (el) el.scrollIntoView(); else window.scrollTo(0, 0);
    }
  }
  window.addEventListener('hashchange', function () { show(location.hash.slice(1), true); });

  // ---------------------------------------------------------------- the simulator
  var sim = null;
  var top = $('#sim-top');
  if (top && window.PatPatSim) sim = makeSim();
  show(location.hash.slice(1), !!location.hash);
  // the ground station page grows to its content (Dashboard and Controller differ in height)
  var sf = $('#station-frame');
  if (sf) setInterval(function () {
    try { var h = sf.contentDocument.documentElement.scrollHeight; if (h && Math.abs(h - sf.offsetHeight) > 4) sf.style.height = h + 'px'; } catch (e) {}
  }, 500);

  function makeSim() {
    var D = Math.PI / 180;
    var tc = top.getContext('2d'), pc = $('#sim-plot') && $('#sim-plot').getContext('2d'), oc = $('#sim-oled').getContext('2d');
    var logEl = $('#sim-log') || document.createElement('pre'), lines = [];
    var tw = null, booting = false, paused = false, visible = true, last = 0, hist = [], lastHist = -1;
    var lamp = { on: true, bearing: 25, elevation: 0 };
    var room = 44, speed = 1;

    function say(text, cls) {
      lines.push({ text: text, cls: cls || '' });
      if (lines.length > 300) lines.splice(0, lines.length - 300);
      var atEnd = logEl.scrollTop + logEl.clientHeight >= logEl.scrollHeight - 4;
      logEl.textContent = lines.map(function (l) { return l.text; }).join('\n');
      if (atEnd) logEl.scrollTop = logEl.scrollHeight;
    }

    function boot() {
      if (booting) return;
      booting = true; tw = null; hist = []; lastHist = -1; lines = []; logEl.textContent = '';
      say('[booting the panel v1 firmware (82b4ab5) in your browser…]');
      PatPatSim.PatPatTwin.start({}).then(function (t) {
        tw = t; booting = false;
        var push = Array.prototype.push;
        tw.log.push = function () { for (var i = 0; i < arguments.length; i++) say(String(arguments[i])); return push.apply(this, arguments); };
        tw.speed = speed;
        tw.send('face xinrong', 2.2);
        tw.send('point', 5);
        say('[the station sends its calibration, as on the bench; at 5 s it sends "point" so Pat Pat follows the light]');
        applyRoom();
      }).catch(function (e) {
        booting = false;
        say('[could not start the firmware: ' + (e && e.message ? e.message : e) + ']');
        say('[the simulator needs the page served over http(s), as on the website]');
      });
    }
    function applyRoom() {
      if (!tw) return;
      tw.world.lamp = { on: lamp.on, bearing: lamp.bearing, elevation: lamp.elevation || 0, lux: 115 };
      tw.world.room = { lux: [room * 40 / 44, room * 47 / 44], wingLight: Math.max(0.05, room / 44) };
    }
    function send(cmd) {
      cmd = cmd.trim(); if (!cmd) return;
      say('> ' + cmd, 'me');
      if (tw) tw.send(cmd, 0);
    }

    // controls
    document.querySelectorAll('#try [data-cmd]').forEach(function (b) { b.addEventListener('click', function () { send(b.dataset.cmd); }); });
    // A pat: the firmware plays its wing gesture only while the wings are not tracking the light (so a flap is
    // never mistaken for a better angle). So pause the tracking for the pat, as the Controller's "Wings limp"
    // would, and turn it back on once the gesture is over.
    var resumeWings = null;
    $('#sim-pat').addEventListener('click', function () {
      if (!tw) return;
      var t = tw.tele, tracking = t && t.wing_state && (t.wing_state[0] !== 'limp' || t.wing_state[1] !== 'limp');
      if (tracking && !resumeWings) tw.send('wings off', 0);
      if (tracking || resumeWings) {
        clearTimeout(resumeWings);
        resumeWings = setTimeout(function () { resumeWings = null; if (tw) tw.send('wings on', 0); }, 2500);
      }
      setTimeout(function () {
        if (!tw) return;
        tw.world.touched = true;
        setTimeout(function () { if (tw) tw.world.touched = false; }, 160);
      }, tracking ? 120 : 0);
    });
    if ($('#sim-lamp')) $('#sim-lamp').addEventListener('change', function (e) { lamp.on = e.target.checked; applyRoom(); });
    if ($('#sim-room')) $('#sim-room').addEventListener('input', function (e) { room = +e.target.value; $('#sim-room-out').textContent = room + ' lx'; applyRoom(); });
    if ($('#sim-speed')) $('#sim-speed').addEventListener('change', function (e) { speed = +e.target.value; if (tw) tw.speed = speed; });
    if ($('#sim-pause')) $('#sim-pause').addEventListener('click', function (e) { paused = !paused; e.target.textContent = paused ? 'Run' : 'Pause'; });
    if ($('#sim-reset')) $('#sim-reset').addEventListener('click', boot);

    // drag the lamp around the satellite
    var W = top.width, H = top.height, cx = W / 2, cy = H / 2 + 4, R = Math.min(W, H) / 2 - 34;
    function bearingAt(ev) {
      var r = top.getBoundingClientRect(), x = (ev.clientX - r.left) * W / r.width - cx, y = (ev.clientY - r.top) * H / r.height - cy;
      return Math.atan2(-x, -y) / D;
    }
    var dragging = false;
    top.addEventListener('pointerdown', function (ev) { dragging = true; top.classList.add('dragging'); top.setPointerCapture(ev.pointerId); lamp.bearing = bearingAt(ev); applyRoom(); });
    top.addEventListener('pointermove', function (ev) { if (dragging) { lamp.bearing = bearingAt(ev); applyRoom(); } });
    top.addEventListener('pointerup', function () { dragging = false; top.classList.remove('dragging'); });
    top.addEventListener('keydown', function (ev) {
      if (ev.key === 'ArrowLeft') lamp.bearing += 5; else if (ev.key === 'ArrowRight') lamp.bearing -= 5; else return;
      ev.preventDefault(); applyRoom();
    });

    function wrap(a) { while (a > 180) a -= 360; while (a < -180) a += 360; return a; }
    function pt(a, r) { return [cx - r * Math.sin(a * D), cy - r * Math.cos(a * D)]; }

    function drawTop() {
      var s = tw ? tw.physics.s : { heading: 0, wheelAngle: 0 }, head = s.heading / D;
      var tele = tw && tw.tele;
      tc.clearRect(0, 0, W, H);
      // the track the lamp runs on
      tc.strokeStyle = '#000'; tc.setLineDash([3, 4]); tc.lineWidth = 1;
      tc.beginPath(); tc.arc(cx, cy, R, 0, 2 * Math.PI); tc.stroke(); tc.setLineDash([]);
      tc.font = '11px Monaco, Menlo, monospace'; tc.fillStyle = '#555'; tc.textAlign = 'center';
      [0, 90, 180, -90].forEach(function (a) { var p = pt(a, R + 16); tc.fillText((a > 0 ? '+' : '') + a + '°', p[0], p[1] + 4); });
      // light beam
      var lp = pt(lamp.bearing, R);
      if (lamp.on) {
        var g = tc.createLinearGradient(lp[0], lp[1], cx, cy);
        g.addColorStop(0, 'rgba(255,200,40,0.45)'); g.addColorStop(1, 'rgba(255,200,40,0)');
        tc.fillStyle = g; tc.beginPath();
        var a1 = pt(lamp.bearing + 8, R - 4), a2 = pt(lamp.bearing - 8, R - 4);
        tc.moveTo(lp[0], lp[1]); tc.lineTo(cx + (a1[0] - cx) * -0.4, cy + (a1[1] - cy) * -0.4);
        tc.lineTo(cx + (a2[0] - cx) * -0.4, cy + (a2[1] - cy) * -0.4); tc.closePath(); tc.fill();
      }
      // the satellite, rotated to its heading
      tc.save(); tc.translate(cx, cy); tc.rotate(-head * D);
      // wings (orange carriers with cells)
      var wd = tw ? tw.world.wing.deg : [0, 0]; // where the servos actually are (gestures included)
      [[1, wd[0]], [-1, wd[1]]].forEach(function (w) {
        var tilt = Math.cos((w[1] || 0) * D);
        tc.fillStyle = '#FF6A13'; tc.strokeStyle = '#000';
        var x0 = w[0] > 0 ? 62 : -62 - 92;
        tc.fillRect(x0, -16 * tilt, 92, 32 * tilt); tc.strokeRect(x0, -16 * tilt, 92, 32 * tilt);
        tc.fillStyle = '#5b4b48'; tc.fillRect(x0 + 6, -11 * tilt, 38, 22 * tilt); tc.fillRect(x0 + 48, -11 * tilt, 38, 22 * tilt);
      });
      // body: green left frame, orange right frame, pink and blue side panels
      tc.fillStyle = '#fff'; tc.strokeStyle = '#000'; tc.lineWidth = 1.5;
      tc.fillRect(-60, -60, 120, 120); tc.strokeRect(-60, -60, 120, 120);
      tc.fillStyle = '#00AE42'; tc.fillRect(-60, -60, 14, 120);
      tc.fillStyle = '#FF6A13'; tc.fillRect(46, -60, 14, 120);
      tc.fillStyle = '#F5547C'; tc.fillRect(-60, -6, 6, 50);
      tc.fillStyle = '#0A2989'; tc.fillRect(54, -6, 6, 50);
      // flywheel on top, spinning with the real wheel angle
      tc.save(); tc.rotate(-(s.wheelAngle || 0));
      tc.fillStyle = '#0A2989'; tc.beginPath(); tc.arc(0, 0, 44, 0, 2 * Math.PI); tc.fill(); tc.stroke();
      tc.fillStyle = '#454545';
      for (var k = 0; k < 3; k++) { tc.beginPath(); tc.arc(38 * Math.cos(k * 2.094), 38 * Math.sin(k * 2.094), 6, 0, 2 * Math.PI); tc.fill(); }
      tc.strokeStyle = '#fff'; tc.lineWidth = 3; tc.beginPath(); tc.moveTo(0, 0); tc.lineTo(0, -30); tc.stroke();
      tc.restore();
      // nose: the face, and the two light sensors at ±45°
      tc.fillStyle = '#000'; tc.fillRect(-22, -66, 44, 8);
      tc.strokeStyle = '#000'; tc.lineWidth = 1;
      [-45, 45].forEach(function (a) {
        var x = -Math.sin(a * D) * 84, y = -Math.cos(a * D) * 84;
        tc.setLineDash([2, 3]); tc.beginPath(); tc.moveTo(-Math.sin(a * D) * 70, -Math.cos(a * D) * 70); tc.lineTo(x, y); tc.stroke(); tc.setLineDash([]);
        tc.fillStyle = '#fff'; tc.fillRect(x - 5, y - 5, 10, 10); tc.strokeRect(x - 5, y - 5, 10, 10);
      });
      tc.restore();
      // the lamp
      tc.fillStyle = lamp.on ? '#ffd21f' : '#fff'; tc.strokeStyle = '#000'; tc.lineWidth = 1.5;
      tc.beginPath(); tc.arc(lp[0], lp[1], 13, 0, 2 * Math.PI); tc.fill(); tc.stroke();
      if (lamp.on) for (var i = 0; i < 8; i++) { var a = i * Math.PI / 4; tc.beginPath(); tc.moveTo(lp[0] + 17 * Math.cos(a), lp[1] + 17 * Math.sin(a)); tc.lineTo(lp[0] + 23 * Math.cos(a), lp[1] + 23 * Math.sin(a)); tc.stroke(); }
      // labels
      tc.fillStyle = '#000'; tc.textAlign = 'left'; tc.font = '12px Monaco, Menlo, monospace';
      tc.fillText('heading ' + wrap(head).toFixed(1) + '°', 10, 18);
      tc.fillText('lamp    ' + wrap(lamp.bearing).toFixed(1) + '°', 10, 34);
      tc.fillText('off by  ' + wrap(lamp.bearing - head).toFixed(1) + '°', 10, 50);
      tc.textAlign = 'right';
      tc.fillText(tw ? 't = ' + tw.world.time.toFixed(1) + ' s' : 'booting', W - 10, 18);
      if (tw && tw.error) { tc.fillStyle = '#d9403f'; tc.fillText(tw.error, W - 10, 34); }
      tc.fillStyle = '#555'; tc.textAlign = 'left'; tc.fillText('drag the lamp', 10, H - 10);
    }

    function drawPlot() {
      var w = pc.canvas.width, h = pc.canvas.height, half = h / 2, span = 30, now = tw ? tw.world.time : 0;
      pc.clearRect(0, 0, w, h);
      pc.strokeStyle = '#000'; pc.lineWidth = 1; pc.beginPath(); pc.moveTo(0, half + 0.5); pc.lineTo(w, half + 0.5); pc.stroke();
      pc.strokeStyle = '#ddd'; pc.beginPath(); pc.moveTo(0, half / 2); pc.lineTo(w, half / 2); pc.moveTo(0, half * 1.5); pc.lineTo(w, half * 1.5); pc.stroke();
      function x(t) { return w - (now - t) / span * w; }
      function trace(key, scale, mid, colour, dash) {
        pc.strokeStyle = colour; pc.lineWidth = 1.8; pc.setLineDash(dash || []); pc.beginPath();
        var started = false;
        hist.forEach(function (p) {
          if (now - p.t > span) return;
          var y = mid - p[key] / scale * (half / 2 - 6);
          if (!started) { pc.moveTo(x(p.t), y); started = true; } else pc.lineTo(x(p.t), y);
        });
        pc.stroke(); pc.setLineDash([]);
      }
      trace('lamp', 180, half / 2, '#FF6A13', [5, 4]);
      trace('head', 180, half / 2, '#0A2989');
      trace('wheel', 820, half * 1.5, '#00AE42');
      pc.font = '11px Monaco, Menlo, monospace'; pc.textAlign = 'left';
      pc.fillStyle = '#0A2989'; pc.fillText('heading', 8, 14); pc.fillStyle = '#FF6A13'; pc.fillText('lamp  (±180°)', 70, 14);
      pc.fillStyle = '#00AE42'; pc.fillText('wheel speed (±820 rpm)', 8, half + 14);
      pc.fillStyle = '#555'; pc.textAlign = 'right'; pc.fillText('last 30 s', w - 8, h - 6);
    }

    function drawOled() {
      var img = oc.createImageData(128, 64), d = img.data;
      if (tw) for (var y = 0; y < 64; y++) for (var x = 0; x < 128; x++) {
        var i = (y * 128 + x) * 4, on = tw.oled.pixel(x, y);
        d[i] = on ? 235 : 0; d[i + 1] = on ? 240 : 0; d[i + 2] = on ? 255 : 0; d[i + 3] = 255;
      } else for (var j = 3; j < d.length; j += 4) d[j] = 255;
      oc.putImageData(img, 0, 0);
    }

    function readouts() {
      var t = tw && tw.tele; if (!t) return;
      var modeText = t.mode + (t.mode === 'point' ? ': ' + t.point : '') + (t.mood ? ' · ' + t.mood : '');
      $('#ro-mode').textContent = modeText;
      $('#ro-sun').textContent = (t.sun == null ? '—' : (+t.sun).toFixed(1) + '°');
      $('#ro-lux').textContent = t.lux ? t.lux[0] + ' · ' + t.lux[1] : '—';
      $('#ro-wheel').textContent = Math.round(t.wheel || 0) + ' rpm';
      $('#ro-gyro').textContent = ((t.gyro || 0) / D).toFixed(1) + '°/s';
      $('#ro-wings').textContent = t.wing_deg ? t.wing_deg[0].toFixed(0) + '° · ' + t.wing_deg[1].toFixed(0) + '°' : '—';
    }

    function frame(ms) {
      var dt = last ? Math.min(0.1, (ms - last) / 1000) : 0; last = ms;
      if (tw && !paused && visible) {
        tw.advance(dt);
        if (tw.world.time - lastHist >= 0.05) {
          lastHist = tw.world.time;
          hist.push({ t: tw.world.time, head: wrap(tw.physics.s.heading / D), lamp: wrap(lamp.bearing), wheel: (tw.tele && tw.tele.wheel) || 0 });
          if (hist.length > 900) hist.splice(0, hist.length - 900);
        }
      }
      if (visible) { if (!top.hidden) drawTop(); if (pc) drawPlot(); drawOled(); }
      requestAnimationFrame(frame);
    }

    window.PatTry = { tw: function () { return tw; }, lamp: lamp, apply: applyRoom };
    boot();
    requestAnimationFrame(frame);
    return { visible: function (v) { visible = v; } };
  }
})();
