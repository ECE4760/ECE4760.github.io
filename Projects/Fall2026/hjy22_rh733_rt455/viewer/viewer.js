// =====================================================================
// DISCLAIMER: This script is fully written by AI (Claude). It is not part
// of the project's firmware. It only shows the SolidWorks model of the
// stand in 3D, to give the reader a better intuition for the mechanical
// design and to help explain it more clearly. The magnetic field lines are
// an illustration from a two-dipole approximation (coil + magnet), not a
// measurement or a simulation of our hardware.
// Library: three.js r168 (MIT licence, Copyright 2010-2024 Three.js Authors).
// =====================================================================
// ################## BEGIN AI-GENERATED CODE ##################

import * as THREE from 'three';
import { OrbitControls } from './three/orbit_controls.js';
import { LineSegments2 } from './three/line_segments2.js';
import { LineSegmentsGeometry } from './three/line_segments_geometry.js';
import { LineMaterial } from './three/line_material.js';

// Optional settings (used only when making the static figures):
// window.STAND_VIEWER_CONFIG = { design, preset, field, only, hideUi, capture(canvas) }
const CONFIG = Object.assign(
  { design: 'final', preset: 'iso', field: true, only: null, hideUi: false, capture: null },
  window.STAND_VIEWER_CONFIG || {}
);

const container = document.getElementById('stand_viewer');
const controlsBox = document.getElementById('stand_viewer_legend');

// Five bright colours, brightened from the team's swatches. Cool colours (azure,
// cyan) for the printed structure, warm colours for the parts that make the field
// (coil orange, magnet yellow) and coral for the coil holder; the base is a
// neutral slate so it does not compete.
const PARTS = {
  'base.stl': { label: 'Base plate', colour: '#55627a' },
  'column.stl': { label: 'Column', colour: '#3d8bff' },
  'coil_holder.stl': { label: 'Coil holder', colour: '#ff5d73' },
  'sensor_pedestal.stl': { label: 'Hall sensor platform', colour: '#3ee0f2' },
  'coil.stl': { label: 'Adafruit 3875 electromagnet (5 V DC)', colour: '#ff8a3d' },
  'magnet_radial8022_placeholder.stl': { label: 'Neodymium magnet', colour: '#ffcc3d' },
  'stopper_18mm.stl': { label: 'Dovetail stopper (first iteration)', colour: '#eef2f8' },
  'drv5055_to92_placeholder.stl': { label: 'Hall sensor', colour: '#eef2f8' },
};
const DESIGNS = { final: 'Final design', first: 'First iteration' };
const BACKGROUND = '#0e1116';

// ---------------------------------------------------------------- loading

// Read a binary STL file into a three.js geometry (units: mm).
function parseBinaryStl(buffer) {
  const view = new DataView(buffer);
  const count = view.getUint32(80, true);
  const positions = new Float32Array(count * 9);
  const normals = new Float32Array(count * 9);
  for (let i = 0; i < count; i++) {
    const offset = 84 + i * 50;
    const n = [view.getFloat32(offset, true), view.getFloat32(offset + 4, true), view.getFloat32(offset + 8, true)];
    for (let v = 0; v < 3; v++) {
      const p = offset + 12 + v * 12;
      for (let k = 0; k < 3; k++) {
        positions[i * 9 + v * 3 + k] = view.getFloat32(p + k * 4, true);
        normals[i * 9 + v * 3 + k] = n[k];
      }
    }
  }
  const geometry = new THREE.BufferGeometry();
  geometry.setAttribute('position', new THREE.BufferAttribute(positions, 3));
  geometry.setAttribute('normal', new THREE.BufferAttribute(normals, 3));
  return geometry;
}

// SolidWorks component transform: 3x3 rotation (row-vector form) then translation in metres.
function solidworksMatrix(t) {
  const m = new THREE.Matrix4();
  if (!t) return m;
  m.set(t[0], t[3], t[6], t[9] * 1000,
        t[1], t[4], t[7], t[10] * 1000,
        t[2], t[5], t[8], t[11] * 1000,
        0, 0, 0, 1);
  return m;
}

// A dark, slightly tinted solid with bright edges in the part's colour.
function neonPart(geometry, colourText, isStar) {
  const colour = new THREE.Color(colourText);
  const body = new THREE.Color(BACKGROUND).lerp(colour, isStar ? 0.95 : 0.62);
  const material = new THREE.MeshStandardMaterial({
    color: body, roughness: 0.55, metalness: 0.1,
    emissive: colour, emissiveIntensity: isStar ? 0.45 : 0.12,
    polygonOffset: true, polygonOffsetFactor: 1, polygonOffsetUnits: 1,
  });
  const mesh = new THREE.Mesh(geometry, material);
  const edges = new THREE.LineSegments(
    new THREE.EdgesGeometry(geometry, 25),
    new THREE.LineBasicMaterial({ color: colour.clone().lerp(new THREE.Color('#ffffff'), 0.35), transparent: true, opacity: 0.95 })
  );
  mesh.add(edges);
  return mesh;
}

async function loadDesign(name) {
  const folder = 'viewer/models/' + name + '/';
  const parts = await (await fetch(folder + 'parts.json')).json();
  const group = new THREE.Group();
  const meshes = [];
  for (const part of parts) {
    const info = PARTS[part.file] || { label: part.name, colour: '#94a3b8' };
    const buffer = await (await fetch(folder + part.file)).arrayBuffer();
    const mesh = neonPart(parseBinaryStl(buffer), info.colour, part.file.startsWith('magnet'));
    mesh.applyMatrix4(solidworksMatrix(part.transform));
    mesh.userData = { file: part.file, label: info.label, colour: info.colour };
    group.add(mesh);
    meshes.push(mesh);
  }
  return { group, meshes };
}

// ------------------------------------------------------- field lines (approx.)

// Field of a point dipole with moment m (along +y) at position c, without constants.
function addDipoleField(out, point, centre, moment) {
  const r = point.clone().sub(centre);
  const d = Math.max(r.length(), 1.5);
  const rHat = r.divideScalar(d);
  const m = new THREE.Vector3(0, moment, 0);
  out.add(rHat.multiplyScalar(3 * m.dot(rHat)).sub(m).divideScalar(d * d * d));
}

// Colour ramp for field strength (cool to warm, neighbouring hues only):
// weak = deep azure, then cyan, yellow, and warm white where strongest.
const RAMP = ['#1d3f9e', '#3d8bff', '#3ee0f2', '#ffcc3d', '#fff6e0'].map((c) => new THREE.Color(c));
function rampColour(t) {
  const x = Math.min(Math.max(t, 0), 1) * (RAMP.length - 1);
  const i = Math.min(Math.floor(x), RAMP.length - 2);
  return RAMP[i].clone().lerp(RAMP[i + 1], x - i);
}

function buildFieldLines(meshes) {
  const box = (file) => {
    const mesh = meshes.find((m) => m.userData.file === file);
    return mesh ? new THREE.Box3().setFromObject(mesh) : null;
  };
  const coilBox = box('coil.stl');
  const magnetBox = box('magnet_radial8022_placeholder.stl');
  if (!coilBox || !magnetBox) return null;

  const coilCentre = coilBox.getCenter(new THREE.Vector3());
  const magnetCentre = magnetBox.getCenter(new THREE.Vector3());
  const coilBottom = coilBox.min.y;
  // Both moments point the same way (+y), so the coil attracts the magnet upward.
  const sources = [
    { centre: coilCentre, moment: 1.0 },
    { centre: magnetCentre, moment: 0.25 },
  ];
  const field = (p) => {
    const b = new THREE.Vector3();
    for (const s of sources) addDipoleField(b, p, s.centre, s.moment);
    return b;
  };
  const inside = (p) =>
    Math.abs(p.x - coilCentre.x) < 75 && Math.abs(p.z - coilCentre.z) < 75 && p.y > 9 && p.y < coilBox.max.y + 45;
  const nearSource = (p) => sources.some((s) => p.distanceTo(s.centre) < 2.5);

  // Seed points: rings just below the coil face and just above the magnet.
  const seeds = [];
  for (let a = 0; a < 12; a++) {
    const angle = (a / 12) * Math.PI * 2;
    for (const radius of [3, 7, 11]) {
      seeds.push(new THREE.Vector3(coilCentre.x + radius * Math.cos(angle), coilBottom - 0.5, coilCentre.z + radius * Math.sin(angle)));
    }
    seeds.push(new THREE.Vector3(magnetCentre.x + 5.5 * Math.cos(angle), magnetBox.max.y + 0.5, magnetCentre.z + 5.5 * Math.sin(angle)));
  }

  const lines = [];
  let minLog = Infinity, maxLog = -Infinity;
  for (const seed of seeds) {
    for (const direction of [1, -1]) {
      const points = [seed.clone()];
      const logs = [];
      let p = seed.clone();
      for (let step = 0; step < 900; step++) {
        const b = field(p);
        const strength = b.length();
        if (strength === 0) break;
        logs.push(Math.log10(strength));
        // Midpoint (RK2) step of 0.6 mm along the field direction.
        const half = p.clone().addScaledVector(b.normalize(), 0.3 * direction);
        const b2 = field(half).normalize();
        p = p.clone().addScaledVector(b2, 0.6 * direction);
        if (!inside(p) || nearSource(p)) break;
        points.push(p);
      }
      if (points.length > 8) {
        logs.length = points.length;
        if (direction < 0) { points.reverse(); logs.reverse(); }   // every line runs along +B
        lines.push({ points, logs });
        for (const v of logs) if (v !== undefined) { minLog = Math.min(minLog, v); maxLog = Math.max(maxLog, v); }
      }
    }
  }

  // Colour each point by field strength on a log scale, and draw every line
  // twice: a wide faint glow, and a thinner dashed line whose dashes move.
  const span = Math.max(maxLog - minLog, 1e-6);
  const positions = [];
  const colours = [];
  for (const line of lines) {
    for (let i = 0; i + 1 < line.points.length; i++) {
      const a = line.points[i], b = line.points[i + 1];
      positions.push(a.x, a.y, a.z, b.x, b.y, b.z);
      for (const j of [i, i + 1]) {
        const t = Math.pow(((line.logs[j] ?? minLog) - minLog) / span, 1.2);
        const c = rampColour(t);
        colours.push(c.r, c.g, c.b);
      }
    }
  }
  const geometry = new LineSegmentsGeometry();
  geometry.setPositions(positions);
  geometry.setColors(colours);

  const glow = new LineSegments2(geometry, new LineMaterial({
    vertexColors: true, linewidth: 7, transparent: true, opacity: 0.16,
    blending: THREE.AdditiveBlending, depthWrite: false,
  }));
  const dashes = new LineSegments2(geometry, new LineMaterial({
    vertexColors: true, linewidth: 2.2, transparent: true, opacity: 1,
    dashed: true, dashSize: 2.2, gapSize: 1.6, dashScale: 1,
    blending: THREE.AdditiveBlending, depthWrite: false,
  }));
  dashes.computeLineDistances();
  const group = new THREE.Group();
  group.add(glow, dashes);
  group.userData.materials = [glow.material, dashes.material];
  group.userData.dashMaterial = dashes.material;
  return group;
}

// ------------------------------------------------------------------- scene

async function start() {
  const scene = new THREE.Scene();
  scene.background = new THREE.Color(BACKGROUND);
  scene.fog = new THREE.Fog(BACKGROUND, 220, 520);
  scene.add(new THREE.HemisphereLight(0xf2f6ff, 0x0e1116, 1.7));
  const key = new THREE.DirectionalLight(0xffffff, 1.1);
  key.position.set(120, 220, 160);
  scene.add(key);
  const rim = new THREE.DirectionalLight(0x3ee0f2, 0.8);
  rim.position.set(-160, 80, -140);
  scene.add(rim);

  // Faint floor grid for depth.
  const grid = new THREE.GridHelper(240, 24, 0x2b4a8a, 0x1a2233);
  grid.material.transparent = true;
  grid.material.opacity = 0.45;
  grid.position.set(-15, -0.2, 0);
  scene.add(grid);

  const designs = {};
  let current = null;
  let fieldVisible = CONFIG.field;

  const camera = new THREE.PerspectiveCamera(30, 4 / 3, 1, 5000);
  const renderer = new THREE.WebGLRenderer({ antialias: true, preserveDrawingBuffer: !!CONFIG.capture });
  renderer.setPixelRatio(CONFIG.capture ? 1 : window.devicePixelRatio);
  container.replaceChildren(renderer.domElement);   // replaces the static fallback image
  const controls = new OrbitControls(camera, renderer.domElement);
  controls.enableDamping = true;
  controls.enablePan = false;

  function frame(objects, preset, zoomOut = 1) {
    const bounds = new THREE.Box3();
    objects.forEach((o) => bounds.expandByObject(o));
    const centre = bounds.getCenter(new THREE.Vector3());
    const size = bounds.getSize(new THREE.Vector3()).length();
    const directions = {
      iso: new THREE.Vector3(1.05, 0.5, 1.3),
      front: new THREE.Vector3(0, 0.04, 1.85),
      detail: new THREE.Vector3(0, 0.02, 2.0),
    };
    const dir = directions[preset] || directions.iso;
    camera.position.copy(centre).addScaledVector(dir, size * zoomOut);
    controls.target.copy(centre);
    controls.minDistance = size * 0.4;
    controls.maxDistance = size * 3;
    controls.update();
  }

  async function show(name) {
    if (!designs[name]) {
      const loaded = await loadDesign(name);
      loaded.field = buildFieldLines(loaded.meshes);
      if (loaded.field) loaded.group.add(loaded.field);
      designs[name] = loaded;
    }
    if (current) scene.remove(current.group);
    current = designs[name];
    scene.add(current.group);
    if (current.field) {
      current.field.visible = fieldVisible;
      current.field.userData.materials.forEach((m) => m.resolution.set(container.clientWidth, Math.round(container.clientWidth * 0.75)));
    }

    let framed = current.meshes;
    if (CONFIG.only) {
      current.meshes.forEach((m) => { m.visible = m.userData.file === CONFIG.only; });
      framed = current.meshes.filter((m) => m.visible);
      grid.visible = false;
    }
    if (CONFIG.preset === 'detail') {
      // Close-up of the coil holder, stopper and magnet only.
      current.meshes.forEach((m) => { m.visible = /coil|stopper|magnet/.test(m.userData.file); });
      framed = current.meshes.filter((m) => m.visible);
      grid.visible = false;
    }
    frame(framed, CONFIG.preset, CONFIG.only ? 1.2 : 1);
    buildControls(name);
  }

  function buildControls(activeName) {
    if (!controlsBox || CONFIG.hideUi) return;
    controlsBox.replaceChildren();
    const row = document.createElement('div');
    row.className = 'viewer_row';
    for (const [key, label] of Object.entries(DESIGNS)) {
      const button = document.createElement('button');
      button.type = 'button';
      button.textContent = label;
      button.className = key === activeName ? 'active' : '';
      button.addEventListener('click', () => show(key));
      row.append(button);
    }
    const fieldToggle = document.createElement('label');
    fieldToggle.className = 'field_toggle';
    const fieldBox = document.createElement('input');
    fieldBox.type = 'checkbox';
    fieldBox.checked = fieldVisible;
    fieldBox.addEventListener('change', () => {
      fieldVisible = fieldBox.checked;
      if (current.field) current.field.visible = fieldVisible;
    });
    fieldToggle.append(fieldBox, document.createTextNode('Magnetic field (approx.)'));
    row.append(fieldToggle);
    controlsBox.append(row);

    const partsRow = document.createElement('div');
    partsRow.className = 'viewer_row parts_row';
    for (const mesh of current.meshes) {
      const label = document.createElement('label');
      const box = document.createElement('input');
      box.type = 'checkbox';
      box.checked = mesh.visible;
      box.addEventListener('change', () => { mesh.visible = box.checked; });
      const swatch = document.createElement('span');
      swatch.className = 'swatch';
      swatch.style.background = mesh.userData.colour;
      swatch.style.boxShadow = '0 0 6px ' + mesh.userData.colour;
      label.append(box, swatch, document.createTextNode(mesh.userData.label));
      partsRow.append(label);
    }
    controlsBox.append(partsRow);
  }

  function resize() {
    const width = container.clientWidth;
    const height = Math.round(width * 0.75);   // same 4:3 shape as the static figures
    renderer.setSize(width, height);
    for (const d of Object.values(designs)) {
      if (d.field) d.field.userData.materials.forEach((m) => m.resolution.set(width, height));
    }
    camera.aspect = width / height;
    camera.updateProjectionMatrix();
  }
  window.addEventListener('resize', resize);
  resize();

  await show(CONFIG.design);

  if (CONFIG.capture) {
    renderer.render(scene, camera);
    CONFIG.capture(renderer.domElement);
    return;
  }
  const clock = new THREE.Clock();
  renderer.setAnimationLoop(() => {
    // Move the dashes along the field direction (from N to S outside the magnets).
    if (current.field) current.field.userData.dashMaterial.dashOffset -= clock.getDelta() * 6;
    controls.update();
    renderer.render(scene, camera);
  });
}

start().catch((error) => {
  // Keep the static picture if anything fails (for example, opened from a local file).
  console.warn('3D viewer not started:', error);
});

// ################### END AI-GENERATED CODE ###################
