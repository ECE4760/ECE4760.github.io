// Live 3D Pat Pat: the CAD model (sim/pat_pat_live.glb) posed every frame from the firmware twin.
// Used twice: the title window (its own twin; the cursor is the lamp, a click pats its head) and the
// bird's-eye / front tabs of "Try it" (drives the same twin as the 2D view, from site.js's window.PatTry).
import * as THREE from 'three';
import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js';
import { DRACOLoader } from 'three/addons/loaders/DRACOLoader.js';

const D = Math.PI / 180;
const $ = (s) => document.querySelector(s);
const wrap = (a) => { while (a > 180) a -= 360; while (a < -180) a += 360; return a; };

let modelPromise = null;
function loadModel() {
  if (!modelPromise) {
    const draco = new DRACOLoader().setDecoderPath('https://www.gstatic.com/draco/versioned/decoders/1.5.7/');
    modelPromise = new GLTFLoader().setDRACOLoader(draco).loadAsync('sim/pat_pat_live.glb').then((g) => g.scene);
  }
  return modelPromise;
}

// One 3D view on a canvas. get() returns { tw, lamp: {on, bearing, elevation} } each frame.
function makeView(canvas, get, view) {
  const renderer = new THREE.WebGLRenderer({ canvas, antialias: true, alpha: false });
  renderer.setPixelRatio(Math.min(2, window.devicePixelRatio || 1));
  renderer.outputColorSpace = THREE.SRGBColorSpace;
  const scene = new THREE.Scene();
  scene.background = new THREE.Color('#ffffff');
  const cam = new THREE.PerspectiveCamera(30, 1, 0.01, 10);
  scene.add(new THREE.HemisphereLight('#ffffff', '#b9b9b9', 1.6));
  const sunLight = new THREE.DirectionalLight('#fff3c4', 2.6);
  scene.add(sunLight, sunLight.target);
  sunLight.target.position.set(0, 0.1, 0);

  // floor ring like the 2D view: the lamp travels on it
  const R = 0.22;
  const ring = new THREE.Mesh(new THREE.RingGeometry(R - 0.0015, R + 0.0015, 128),
    new THREE.MeshBasicMaterial({ color: '#000000', side: THREE.DoubleSide }));
  ring.rotation.x = -Math.PI / 2; ring.position.y = 0.0005; scene.add(ring);
  const floor = new THREE.Mesh(new THREE.CircleGeometry(R + 0.05, 96), new THREE.MeshLambertMaterial({ color: '#efefef' }));
  floor.rotation.x = -Math.PI / 2; scene.add(floor);
  // front marker on the floor (0 deg)
  const tick = new THREE.Mesh(new THREE.PlaneGeometry(0.004, 0.03), new THREE.MeshBasicMaterial({ color: '#000' }));
  tick.rotation.x = -Math.PI / 2; tick.position.set(0, 0.001, R + 0.025); scene.add(tick);

  const lampMesh = new THREE.Mesh(new THREE.SphereGeometry(0.018, 24, 16), new THREE.MeshBasicMaterial({ color: '#ffd21f' }));
  scene.add(lampMesh);
  const beam = new THREE.Line(new THREE.BufferGeometry().setFromPoints([new THREE.Vector3(), new THREE.Vector3()]),
    new THREE.LineDashedMaterial({ color: '#e0a800', dashSize: 0.01, gapSize: 0.008 }));
  scene.add(beam);

  // the OLED, drawn from the firmware's frame buffer
  const oc = document.createElement('canvas'); oc.width = 128; oc.height = 64;
  const octx = oc.getContext('2d'), img = octx.createImageData(128, 64);
  const otex = new THREE.CanvasTexture(oc); otex.magFilter = THREE.NearestFilter; otex.colorSpace = THREE.SRGBColorSpace;
  const screen = new THREE.Mesh(new THREE.PlaneGeometry(0.0218, 0.0109), new THREE.MeshBasicMaterial({ map: otex }));
  screen.position.set(0, 0.1232, 0.0593);

  let parts = null;
  loadModel().then((m) => {
    const root = m.clone(true);
    const g = (n) => root.getObjectByName(n);
    parts = { body: g('body'), wheel: g('wheel'), wingR: g('wingR'), wingL: g('wingL') };
    // the wheel and wings ride on the body
    ['wheel', 'wingR', 'wingL'].forEach((k) => parts.body.attach(parts[k]));
    parts.body.add(screen);
    scene.add(root);
    canvas.dispatchEvent(new Event('model-ready'));
  }).catch((e) => canvas.dispatchEvent(new CustomEvent('model-failed', { detail: e })));

  function size() {
    const w = canvas.clientWidth, h = canvas.clientHeight;
    if (!w || !h) return;
    if (canvas.width !== Math.round(w * renderer.getPixelRatio()) || canvas.height !== Math.round(h * renderer.getPixelRatio())) renderer.setSize(w, h, false);
    cam.aspect = w / h;
    if (view.mode === 'top') {
      const half = R + 0.04, dist = half / Math.tan(cam.fov / 2 * D) / Math.min(1, cam.aspect);
      cam.up.set(0, 0, 1); cam.position.set(0, dist, 0.0001); cam.lookAt(0, 0.08, 0);
    } else {
      cam.up.set(0, 1, 0);
      const half = 0.19, dist = half / Math.tan(cam.fov / 2 * D) / Math.min(1, cam.aspect);
      cam.position.set(0, 0.2, dist); cam.lookAt(0, 0.125, 0);
    }
    cam.updateProjectionMatrix();
  }

  function render() {
    const s = get(); const tw = s.tw, lamp = s.lamp;
    size();
    const el = (lamp.elevation || 0) * D, b = lamp.bearing * D;
    const lr = view.mode === 'top' ? R : 0.2;
    lampMesh.position.set(Math.sin(b) * Math.cos(el) * lr, 0.12 + Math.sin(el) * lr * 0.8, Math.cos(b) * Math.cos(el) * lr);
    lampMesh.material.color.set(lamp.on ? '#ffd21f' : '#ffffff');
    sunLight.position.copy(lampMesh.position); sunLight.intensity = lamp.on ? 2.6 : 0;
    beam.visible = lamp.on;
    beam.geometry.setFromPoints([lampMesh.position, new THREE.Vector3(0, 0.12, 0)]); beam.computeLineDistances();
    if (parts && tw) {
      const ph = tw.physics.s, t = tw.tele;
      parts.body.rotation.y = ph.heading;
      parts.wheel.rotation.y = ph.wheelAngle;
      const wd = tw.world.wing.deg; parts.wingR.rotation.x = -wd[0] * D; parts.wingL.rotation.x = -wd[1] * D;
      const d = img.data;
      for (let y = 0; y < 64; y++) for (let x = 0; x < 128; x++) {
        const i = (y * 128 + x) * 4, on = tw.oled.pixel(x, y);
        d[i] = on ? 235 : 0; d[i + 1] = on ? 240 : 0; d[i + 2] = on ? 255 : 0; d[i + 3] = 255;
      }
      octx.putImageData(img, 0, 0); otex.needsUpdate = true;
    }
    renderer.render(scene, cam);
  }
  return { render, view };
}

// the dashboard figures, as the ground station shows them (Dashboard page stat cards)
const f = (v, d = 0) => (v == null || isNaN(v) ? '–' : (+v).toFixed(d));
function dash(el, tw) {
  const t = tw && tw.tele; if (!el || !t) return;
  const set = (k, v, c) => {
    const e = el.querySelector('[data-k=' + k + ']'); if (e && e.textContent !== v) e.textContent = v;
    if (c != null) { const n = el.querySelector('[data-c=' + k + ']'); if (n && n.textContent !== c) n.textContent = c; }
  };
  set('sun', f(t.sun, 1));
  set('wheel', f(t.wheel), 'Asked for ' + f(t.cmd) + ' rpm');
  set('gyro', f(t.gyro * 57.2958, 2));
  set('heading', f(t.heading, 1), 'Turning to ' + f(t.target, 0) + '° in angle mode');
  set('lux', (t.lux || []).map((v) => f(v)).join(' · '));
  set('mode', t.mode + (t.mode === 'point' ? ': ' + t.point : ''), 'Mood ' + (t.mood || '–') + ' · ' + (t.face || '') + "'s face");
  set('wmv', t.solar === 0 ? 'off' : (t.wing_mv || []).map((v) => f(v)).join(' · '));
  set('wdeg', (t.wing_deg || []).map((v) => f(v)).join(' · '), t.wing_state ? 'Right ' + t.wing_state[0] + ' · left ' + t.wing_state[1] : null);
}

// ---- title window: its own Pat Pat, the cursor is the lamp ----
function hero() {
  const canvas = $('#hero-3d'); if (!canvas || !window.PatPatSim) return;
  const box = $('#hero-live'), status = $('#hero-status'), board = $('#hero-dash');
  const lamp = { on: true, bearing: 20, elevation: 25 };
  let tw = null, last = 0, visible = true, sent = null, sentAt = 0;
  const view = { mode: 'front' };
  const v = makeView(canvas, () => ({ tw, lamp }), view);
  canvas.addEventListener('model-ready', () => { box.classList.add('ready'); status.textContent = ''; });
  canvas.addEventListener('model-failed', () => { status.textContent = 'Could not load the 3D model.'; });
  PatPatSim.PatPatTwin.start({}).then((t) => {
    tw = t;
    tw.send('face xinrong', 2.2);
    tw.send('wings on', 4);
    tw.send('angle zero', 4.5);
    apply();
  }).catch(() => { status.textContent = 'The live model needs the page served over http(s).'; });
  function apply() { if (tw) tw.world.lamp = { on: true, bearing: lamp.bearing, elevation: lamp.elevation, lux: 115 }; }

  // cursor -> lamp. Front view: left/right is the bearing, up/down the height (which the wings follow).
  // Bird's-eye: the lamp goes to where the cursor points around the satellite.
  canvas.addEventListener('pointermove', (ev) => {
    const r = canvas.getBoundingClientRect();
    const nx = (ev.clientX - r.left) / r.width * 2 - 1, ny = (ev.clientY - r.top) / r.height;
    if (view.mode === 'top') {
      lamp.bearing = Math.atan2(-(nx), -(ny * 2 - 1) * r.height / r.width) / D;
    } else {
      lamp.bearing = nx * 85;
      lamp.elevation = Math.max(0, Math.min(60, (1 - ny) * 70 - 5));
    }
    apply();
  });
  canvas.addEventListener('click', () => {
    if (!tw) return;
    tw.world.touched = true;
    setTimeout(() => { if (tw) tw.world.touched = false; }, 160);
  });
  document.querySelectorAll('#hero-live [data-view]').forEach((b) => b.addEventListener('click', () => {
    view.mode = b.dataset.view;
    document.querySelectorAll('#hero-live [data-view]').forEach((o) => o.classList.toggle('on', o === b));
  }));
  new IntersectionObserver((es) => { visible = es[0].isIntersecting; }).observe(canvas);

  function frame(ms) {
    const dt = last ? Math.min(0.1, (ms - last) / 1000) : 0; last = ms;
    if (visible && canvas.offsetParent) {
      if (tw) {
        tw.advance(dt);
        // turn to the lamp with the firmware's angle mode (gyro): steady in the model, unlike Follow the light
        const T = tw.world.time, b = Math.round(lamp.bearing);
        if (T > 5 && (sent === null || Math.abs(b - sent) > 2) && T - sentAt > 0.4) { tw.send('angle ' + b, 0); sent = b; sentAt = T; }
      }
      v.render();
      dash(board, tw);
    }
    requestAnimationFrame(frame);
  }
  requestAnimationFrame(frame);
}

// ---- Try it: bird's-eye and front tabs over the same twin ----
function tryViews() {
  const canvas = $('#sim-3d'), T = window.PatTry; if (!canvas || !T) return;
  const view = { mode: 'top' };
  const v = makeView(canvas, () => ({ tw: T.tw(), lamp: T.lamp }), view);
  let mode = '2d';
  document.querySelectorAll('#try [data-simview]').forEach((b) => b.addEventListener('click', () => {
    mode = b.dataset.simview;
    document.querySelectorAll('#try [data-simview]').forEach((o) => o.classList.toggle('on', o === b));
    $('#sim-top').hidden = mode !== '2d';
    canvas.hidden = mode === '2d';
    view.mode = mode === 'front' ? 'front' : 'top';
  }));
  let dragging = false;
  function move(ev) {
    const r = canvas.getBoundingClientRect();
    const nx = (ev.clientX - r.left) / r.width * 2 - 1, ny = (ev.clientY - r.top) / r.height;
    if (view.mode === 'top') T.lamp.bearing = Math.atan2(-nx * r.width, -(ny * 2 - 1) * r.height) / D;
    else { T.lamp.bearing = nx * 85; T.lamp.elevation = Math.max(0, Math.min(60, (1 - ny) * 70 - 5)); }
    T.apply();
  }
  canvas.addEventListener('pointerdown', (ev) => { dragging = true; canvas.setPointerCapture(ev.pointerId); move(ev); });
  canvas.addEventListener('pointermove', (ev) => { if (dragging) move(ev); });
  canvas.addEventListener('pointerup', () => { dragging = false; });
  const board = $('#try-dash');
  (function frame() { if (mode !== '2d' && canvas.offsetParent) v.render(); if (board && board.offsetParent) dash(board, T.tw()); requestAnimationFrame(frame); })();
}

tryViews();
