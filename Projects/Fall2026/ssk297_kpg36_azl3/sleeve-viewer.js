// Sleeve geometry and component placement adapted from the supplied portfolio project.
// The fabric and strap are generated as hollow shells.
(() => {
  const sdf = (() => {
    function smin(a, b, k) {
      if (k <= 0) return Math.min(a, b);
      var h = Math.max(k - Math.abs(a - b), 0) / k;
      return Math.min(a, b) - h * h * k * 0.25;
    }

    function sub(a, b) {
      return [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
    }
    function dot(a, b) {
      return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    }
    function norm(a) {
      var l = Math.hypot(a[0], a[1], a[2]) || 1;
      return [a[0] / l, a[1] / l, a[2] / l];
    }
    function cross(a, b) {
      return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
    }
    function add(a, b, s) {
      s = s === undefined ? 1 : s;
      return [a[0] + b[0] * s, a[1] + b[1] * s, a[2] + b[2] * s];
    }
    // Rodrigues: v rotated by angle (radians) about the unit axis k.
    function rotate(v, k, angle) {
      var c = Math.cos(angle), s = Math.sin(angle), kv = cross(k, v), kd = dot(k, v) * (1 - c);
      return [v[0] * c + kv[0] * s + k[0] * kd, v[1] * c + kv[1] * s + k[1] * kd, v[2] * c + kv[2] * s + k[2] * kd];
    }

    // A capsule from a to b whose radius tapers from ra to rb (Inigo Quilez's round cone). squash < 1 flattens
    // its cross-section along the unit vector up, for forearms and palms that are wider than they are deep.
    function roundCone(a, b, ra, rb, up, squash) {
      var ba = sub(b, a), l2 = dot(ba, ba), rr = ra - rb, a2 = l2 - rr * rr, il2 = 1 / l2;
      var s = squash || 1, u = up ? norm(up) : [0, 1, 0], stretch = 1 / s - 1;
      var r = Math.max(ra, rb);
      return {
        min: [Math.min(a[0], b[0]) - r, Math.min(a[1], b[1]) - r, Math.min(a[2], b[2]) - r],
        max: [Math.max(a[0], b[0]) + r, Math.max(a[1], b[1]) + r, Math.max(a[2], b[2]) + r],
        d: function (x, y, z) {
          var px = x - a[0], py = y - a[1], pz = z - a[2];
          if (stretch) {
            var e = (px * u[0] + py * u[1] + pz * u[2]) * stretch;
            px += u[0] * e;
            py += u[1] * e;
            pz += u[2] * e;
          }
          var yy = px * ba[0] + py * ba[1] + pz * ba[2];
          var zz = yy - l2;
          var qx = px * l2 - ba[0] * yy, qy = py * l2 - ba[1] * yy, qz = pz * l2 - ba[2] * yy;
          var x2 = qx * qx + qy * qy + qz * qz;
          var y2 = yy * yy * l2, z2 = zz * zz * l2;
          var k = Math.sign(rr) * rr * rr * x2;
          if (Math.sign(zz) * a2 * z2 > k) return Math.sqrt(x2 + z2) * il2 - rb;
          if (Math.sign(yy) * a2 * y2 < k) return Math.sqrt(x2 + y2) * il2 - ra;
          return (Math.sqrt(x2 * a2 * il2) + yy * rr) * il2 - ra;
        }
      };
    }

    // An ellipsoid with radii r along the unit axes ex, ey and ez (ez = ex x ey if left out).
    function ellipsoid(c, r, ex, ey) {
      ex = ex ? norm(ex) : [1, 0, 0];
      ey = ey ? norm(ey) : [0, 1, 0];
      var ez = cross(ex, ey), m = Math.max(r[0], r[1], r[2]);
      return {
        min: [c[0] - m, c[1] - m, c[2] - m],
        max: [c[0] + m, c[1] + m, c[2] + m],
        d: function (x, y, z) {
          var px = x - c[0], py = y - c[1], pz = z - c[2];
          var lx = (px * ex[0] + py * ex[1] + pz * ex[2]) / r[0];
          var ly = (px * ey[0] + py * ey[1] + pz * ey[2]) / r[1];
          var lz = (px * ez[0] + py * ez[1] + pz * ez[2]) / r[2];
          var k0 = Math.sqrt(lx * lx + ly * ly + lz * lz);
          var k1 = Math.sqrt((lx * lx) / (r[0] * r[0]) + (ly * ly) / (r[1] * r[1]) + (lz * lz) / (r[2] * r[2]));
          return k1 > 1e-9 ? (k0 * (k0 - 1)) / k1 : -Math.min(r[0], r[1], r[2]);
        }
      };
    }

    // A set of primitives blended into one surface. Each primitive is only evaluated near its bounding box, so a
    // field of a few dozen parts meshes quickly; far from all of them the field just reports "outside".
    function field(prims, k) {
      var margin = k * 2;
      return function (x, y, z) {
        var d = margin * 4, hit = false;
        for (var i = 0; i < prims.length; i++) {
          var p = prims[i];
          if (x < p.min[0] - margin || y < p.min[1] - margin || z < p.min[2] - margin ||
            x > p.max[0] + margin || y > p.max[1] + margin || z > p.max[2] + margin) continue;
          d = hit ? smin(d, p.d(x, y, z), p.k === undefined ? k : p.k) : p.d(x, y, z);
          hit = true;
        }
        return d;
      };
    }

    function gradient(f, x, y, z, h) {
      h = h || 1e-4;
      return [
        f(x + h, y, z) - f(x - h, y, z),
        f(x, y + h, z) - f(x, y - h, z),
        f(x, y, z + h) - f(x, y, z - h)
      ];
    }

    // Walks a point onto the surface f = offset along the field's gradient.
    function project(f, p, offset, steps) {
      var q = p.slice();
      for (var i = 0; i < (steps || 4); i++) {
        var g = gradient(f, q[0], q[1], q[2]), gl = Math.hypot(g[0], g[1], g[2]) / 2e-4;
        if (!gl) break;
        var d = (f(q[0], q[1], q[2]) - (offset || 0)) / gl;
        q = add(q, norm(g), -d);
      }
      return q;
    }

    // The outward surface normal at p.
    function normalAt(f, p) {
      return norm(gradient(f, p[0], p[1], p[2]));
    }

    // Marches from origin along dir until it meets the surface; returns the hit point or null.
    function trace(f, origin, dir, maxDist) {
      var t = 0, d = norm(dir);
      for (var i = 0; i < 200 && t < (maxDist || 1); i++) {
        var p = add(origin, d, t), v = f(p[0], p[1], p[2]);
        if (Math.abs(v) < 1e-5) return p;
        t += Math.max(Math.abs(v) * 0.8, 1e-5);
        if (v < 0) return project(f, p);
      }
      return null;
    }

    // Naive surface nets: one vertex per grid cell the surface crosses, placed at the mean of its edge
    // crossings and then pulled onto the surface, and one quad per crossed grid edge. Returns flat arrays.
    function surfaceNets(f, min, max, cell) {
      var nx = Math.ceil((max[0] - min[0]) / cell) + 1;
      var ny = Math.ceil((max[1] - min[1]) / cell) + 1;
      var nz = Math.ceil((max[2] - min[2]) / cell) + 1;
      var vals = new Float32Array(nx * ny * nz);
      var i, j, k, n = 0;
      // First a coarse pass, B cells apart: blocks whose corners are all far from the surface (allowing for the
      // flattened shapes overstating distance by up to 3 times) are filled in without evaluating the field.
      var B = 4, bx = Math.ceil((nx - 1) / B), by = Math.ceil((ny - 1) / B), bz = Math.ceil((nz - 1) / B);
      var coarse = new Float32Array((bx + 1) * (by + 1) * (bz + 1));
      for (k = 0, n = 0; k <= bz; k++) {
        for (j = 0; j <= by; j++) {
          for (i = 0; i <= bx; i++) coarse[n++] = f(min[0] + i * B * cell, min[1] + j * B * cell, min[2] + k * B * cell);
        }
      }
      var far = 3 * B * cell * Math.sqrt(3);
      var skip = new Int8Array(bx * by * bz);
      for (k = 0; k < bz; k++) {
        for (j = 0; j < by; j++) {
          for (i = 0; i < bx; i++) {
            var allOut = true, allIn = true;
            for (var c8 = 0; c8 < 8; c8++) {
              var cvv = coarse[(i + (c8 & 1)) + (j + ((c8 >> 1) & 1)) * (bx + 1) + (k + ((c8 >> 2) & 1)) * (bx + 1) * (by + 1)];
              if (cvv <= far) allOut = false;
              if (cvv >= -far) allIn = false;
            }
            skip[i + j * bx + k * bx * by] = allOut ? 1 : allIn ? -1 : 0;
          }
        }
      }
      n = 0;
      for (k = 0; k < nz; k++) {
        var z = min[2] + k * cell, kb = Math.min(bz - 1, (k / B) | 0);
        for (j = 0; j < ny; j++) {
          var y = min[1] + j * cell, jb = Math.min(by - 1, (j / B) | 0);
          for (i = 0; i < nx; i++) {
            var s = skip[Math.min(bx - 1, (i / B) | 0) + jb * bx + kb * bx * by];
            vals[n++] = s ? s * far : f(min[0] + i * cell, y, z);
          }
        }
      }
      var sx = 1, sy = nx, sz = nx * ny;
      var cx = nx - 1, cy = ny - 1, cz = nz - 1;
      var cellVert = new Int32Array(cx * cy * cz).fill(-1);
      var pos = [];
      var corner = new Float32Array(8);
      var EDGES = [[0, 1], [2, 3], [4, 5], [6, 7], [0, 2], [1, 3], [4, 6], [5, 7], [0, 4], [1, 5], [2, 6], [3, 7]];
      for (k = 0; k < cz; k++) {
        for (j = 0; j < cy; j++) {
          for (i = 0; i < cx; i++) {
            var base = i * sx + j * sy + k * sz, mask = 0;
            for (var c = 0; c < 8; c++) {
              var v = vals[base + (c & 1) * sx + ((c >> 1) & 1) * sy + ((c >> 2) & 1) * sz];
              corner[c] = v;
              if (v < 0) mask |= 1 << c;
            }
            if (mask === 0 || mask === 255) continue;
            var ax = 0, ay = 0, az = 0, cnt = 0;
            for (var e = 0; e < 12; e++) {
              var c0 = EDGES[e][0], c1 = EDGES[e][1], v0 = corner[c0], v1 = corner[c1];
              if ((v0 < 0) === (v1 < 0)) continue;
              var t = v0 / (v0 - v1);
              ax += (c0 & 1) + ((c1 & 1) - (c0 & 1)) * t;
              ay += ((c0 >> 1) & 1) + (((c1 >> 1) & 1) - ((c0 >> 1) & 1)) * t;
              az += ((c0 >> 2) & 1) + (((c1 >> 2) & 1) - ((c0 >> 2) & 1)) * t;
              cnt++;
            }
            cellVert[i + j * cx + k * cx * cy] = pos.length / 3;
            pos.push(min[0] + (i + ax / cnt) * cell, min[1] + (j + ay / cnt) * cell, min[2] + (k + az / cnt) * cell);
          }
        }
      }
      var idx = [];
      function cv(a, b, c2) {
        return cellVert[a + b * cx + c2 * cx * cy];
      }
      function quad(q0, q1, q2, q3, flip) {
        if (q0 < 0 || q1 < 0 || q2 < 0 || q3 < 0) return;
        if (flip) idx.push(q0, q2, q1, q0, q3, q2);
        else idx.push(q0, q1, q2, q0, q2, q3);
      }
      for (k = 0; k < nz; k++) {
        for (j = 0; j < ny; j++) {
          for (i = 0; i < nx; i++) {
            var p0 = vals[i * sx + j * sy + k * sz], in0 = p0 < 0;
            if (i < cx && j > 0 && k > 0 && j < ny && k < nz && in0 !== (vals[(i + 1) * sx + j * sy + k * sz] < 0)) {
              quad(cv(i, j - 1, k - 1), cv(i, j, k - 1), cv(i, j, k), cv(i, j - 1, k), !in0);
            }
            if (j < cy && i > 0 && k > 0 && in0 !== (vals[i * sx + (j + 1) * sy + k * sz] < 0)) {
              quad(cv(i - 1, j, k - 1), cv(i - 1, j, k), cv(i, j, k), cv(i, j, k - 1), !in0);
            }
            if (k < cz && i > 0 && j > 0 && in0 !== (vals[i * sx + j * sy + (k + 1) * sz] < 0)) {
              quad(cv(i - 1, j - 1, k), cv(i, j - 1, k), cv(i, j, k), cv(i - 1, j, k), !in0);
            }
          }
        }
      }
      // Pull each vertex onto the surface and take its normal from the field.
      var positions = new Float32Array(pos.length), normals = new Float32Array(pos.length);
      var h = cell * 0.05;
      for (var q = 0; q < pos.length; q += 3) {
        var px = pos[q], py = pos[q + 1], pz = pos[q + 2];
        for (var it = 0; it < 2; it++) {
          var gx = f(px + h, py, pz) - f(px - h, py, pz);
          var gy = f(px, py + h, pz) - f(px, py - h, pz);
          var gz = f(px, py, pz + h) - f(px, py, pz - h);
          var g2 = gx * gx + gy * gy + gz * gz;
          if (!g2) break;
          var dv = (f(px, py, pz) * 2 * h) / g2;
          dv = Math.max(-cell, Math.min(cell, dv));
          px -= gx * dv;
          py -= gy * dv;
          pz -= gz * dv;
        }
        positions[q] = px;
        positions[q + 1] = py;
        positions[q + 2] = pz;
        var nx2 = f(px + h, py, pz) - f(px - h, py, pz);
        var ny2 = f(px, py + h, pz) - f(px, py - h, pz);
        var nz2 = f(px, py, pz + h) - f(px, py, pz - h);
        var nl = Math.hypot(nx2, ny2, nz2) || 1;
        normals[q] = nx2 / nl;
        normals[q + 1] = ny2 / nl;
        normals[q + 2] = nz2 / nl;
      }
      return { positions: positions, normals: normals, indices: new Uint32Array(idx) };
    }

    // Distance from p to the segment a-b, and how far along it p falls (0 to 1).
    return { roundCone, ellipsoid, field, surfaceNets, project, normalAt };
  })();

  const armPrims = (() => {
    const { roundCone, ellipsoid } = sdf;
    var ARM = { elbow: -0.272, shoulder: -0.575 };
    function armPrims() {
      var P = [];
      function push(p, k) {
        p.k = k;
        P.push(p);
      }
      var w = [0, 0, -0.010], belly = [0, -0.004, -0.165], el = [0, 0.004, ARM.elbow];
      push(roundCone(w, belly, 0.0285, 0.0395, [0, 1, 0], 0.70), 0.02);
      push(roundCone(belly, el, 0.0395, 0.0355, [0, 1, 0], 0.80), 0.02);
      // The elbow's point and the bones either side of it.
      push(ellipsoid([0, 0.026, ARM.elbow - 0.006], [0.013, 0.011, 0.016]), 0.012);
      push(ellipsoid([0.031, 0.008, ARM.elbow], [0.010, 0.010, 0.012]), 0.012);
      push(ellipsoid([-0.032, 0.008, ARM.elbow], [0.011, 0.010, 0.012]), 0.012);
      // Upper arm, with the biceps in front and the triceps behind.
      var sh = [0, 0.004, ARM.shoulder + 0.03];
      push(roundCone(el, sh, 0.034, 0.042, [1, 0, 0], 0.92), 0.025);
      push(ellipsoid([0, -0.020, -0.400], [0.029, 0.021, 0.088]), 0.03);
      push(ellipsoid([0, 0.019, -0.440], [0.031, 0.021, 0.092]), 0.03);
      // The shoulder cap.
      push(ellipsoid([0, 0.002, ARM.shoulder + 0.01], [0.050, 0.048, 0.058]), 0.03);
      return P;
    }
    return armPrims;
  })();

  function createHelpers(libraries, fields) {
    const { THREE, OrbitControls, RoomEnvironment } = libraries;
    const { surfaceNets, project, normalAt } = fields;
    function createViewer(host, opts) {
      opts = opts || {};
      var renderer = new THREE.WebGLRenderer({ antialias: true, alpha: true });
      renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
      renderer.outputColorSpace = THREE.SRGBColorSpace;
      renderer.toneMapping = THREE.NeutralToneMapping;
      host.appendChild(renderer.domElement);
      renderer.domElement.style.display = "block";
      renderer.domElement.style.width = "100%";
      renderer.domElement.style.height = "100%";

      var scene = new THREE.Scene();
      var pmrem = new THREE.PMREMGenerator(renderer);
      scene.environment = pmrem.fromScene(new RoomEnvironment(), 0.04).texture;
      scene.environmentIntensity = 0.55;
      var key = new THREE.DirectionalLight(0xffffff, 1.6);
      key.position.set(0.4, 1, 0.6);
      scene.add(key);
      var fill = new THREE.HemisphereLight(0xffffff, 0x445566, 0.5);
      scene.add(fill);

      var camera = new THREE.PerspectiveCamera(opts.fov || 30, 1, 0.01, 10);
      camera.position.fromArray(opts.position || [0.3, 0.3, 0.4]);
      var controls = new OrbitControls(camera, renderer.domElement);
      controls.target.fromArray(opts.target || [0, 0, 0]);
      controls.enableDamping = true;
      controls.dampingFactor = 0.12;
      controls.enablePan = false;
      controls.enableZoom = !!opts.zoom;
      controls.minDistance = opts.minDistance || 0.1;
      controls.maxDistance = opts.maxDistance || 2;
      controls.update();
      var home = { p: camera.position.clone(), t: controls.target.clone() };

      function resize() {
        var w = host.clientWidth, h = host.clientHeight;
        if (!w || !h) return;
        renderer.setSize(w, h, false);
        camera.aspect = w / h;
        camera.updateProjectionMatrix();
      }
      new ResizeObserver(resize).observe(host);
      resize();

      return {
        renderer: renderer,
        scene: scene,
        camera: camera,
        controls: controls,
        key: key,
        resetView: function () {
          camera.position.copy(home.p);
          controls.target.copy(home.t);
          controls.update();
        },
        render: function () {
          controls.update();
          renderer.render(scene, camera);
        }
      };
    }

    function fabricMaterial(color, opts) {
      return new THREE.MeshPhysicalMaterial(Object.assign({
        color: color,
        roughness: 0.92,
        sheen: 0.8,
        sheenColor: new THREE.Color(0x6a6a72),
        sheenRoughness: 0.5
      }, opts || {}));
    }
    function plastic(color, roughness) {
      return new THREE.MeshStandardMaterial({ color: color, roughness: roughness === undefined ? 0.45 : roughness });
    }
    function metal(color) {
      return new THREE.MeshStandardMaterial({ color: color || 0xcfd3d6, roughness: 0.3, metalness: 0.9 });
    }

    // ---- implicit surfaces into meshes -----------------------------------------------------------------------
    function geometryFrom(net) {
      var g = new THREE.BufferGeometry();
      g.setAttribute("position", new THREE.BufferAttribute(net.positions, 3));
      g.setAttribute("normal", new THREE.BufferAttribute(net.normals, 3));
      g.setIndex(new THREE.BufferAttribute(net.indices, 1));
      g.computeBoundingSphere();
      return g;
    }

    function meshField(f, min, max, cell) {
      return geometryFrom(surfaceNets(f, min, max, cell));
    }

    function tube(points, radius, material, segments) {
      var curve = new THREE.CatmullRomCurve3(points.map(function (p) {
        return p.isVector3 ? p : new THREE.Vector3().fromArray(p);
      }), false, "centripetal");
      var g = new THREE.TubeGeometry(curve, segments || Math.max(24, points.length * 12), radius, 8, false);
      return new THREE.Mesh(g, material);
    }

    // Points from a to b that hug the surface f at `lift` above it: straight-line samples pulled onto the
    // surface. a and b are arrays in the field's frame; bulge pushes the middle out a little.
    function alongSurface(f, a, b, lift, n, bulge) {
      var pts = [];
      n = n || 12;
      for (var i = 0; i <= n; i++) {
        var t = i / n;
        var p = [a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t];
        var q = project(f, p, lift + (bulge || 0) * Math.sin(Math.PI * t));
        pts.push(new THREE.Vector3().fromArray(q));
      }
      return pts;
    }

    // Places object o on the surface f at point p (already on it), its +y along the surface normal and its +z
    // as close as possible to `along`.
    function placeOn(o, f, p, along, lift) {
      var n = new THREE.Vector3().fromArray(normalAt(f, p));
      var z = new THREE.Vector3().fromArray(along || [0, 0, 1]);
      z.sub(n.clone().multiplyScalar(z.dot(n))).normalize();
      var x = new THREE.Vector3().crossVectors(n, z);
      var m = new THREE.Matrix4().makeBasis(x, n, z);
      o.quaternion.setFromRotationMatrix(m);
      o.position.fromArray(p).addScaledVector(n, lift || 0);
      return { normal: n, along: z, across: x };
    }

    function ndc(e, el) {
      var r = el.getBoundingClientRect();
      return new THREE.Vector2(((e.clientX - r.left) / r.width) * 2 - 1, -((e.clientY - r.top) / r.height) * 2 + 1);
    }
    return { createViewer, fabricMaterial, plastic, metal, meshField, tube, alongSurface, placeOn, ndc };
  }

  function sleeveProfile(distance, z, outer, inner, start, end) {
    return Math.max(distance - outer, inner - distance, start - z, z - end);
  }

  const sleeveWall = { outer: 0.002, lining: -0.003 };
  const sensorLayout = {
    bicepsMiddle: { z: -0.338, angle: 0 },
    bicepsEnd: { z: -0.310, angle: 0 },
    reference: { z: -0.272, angle: 86 },
    imu: { z: -0.325, angle: 42 },
    ppg: { z: -0.372, angle: 150 },
    strap: { start: -0.356, end: -0.294 },
  };

  function strapProfile(distance, x, y, z) {
    // Follow the sleeve, with enough room for the IMU under the strap.
    const azimuth = Math.atan2(x, -y) - sensorLayout.imu.angle * Math.PI / 180;
    const angle = Math.atan2(Math.sin(azimuth), Math.cos(azimuth));
    const axialOffset = (z - sensorLayout.imu.z) / 0.024;
    const clearance = 0.006 * Math.exp(-(axialOffset ** 2 + (angle / 0.50) ** 2));
    return sleeveProfile(distance, z, 0.0072 + clearance, 0.0032 + clearance,
      sensorLayout.strap.start, sensorLayout.strap.end);
  }

  function applyFabricMode(fabric, strap, seeThrough) {
    for (const [part, opacity] of [[fabric, 0.18], [strap, 0.32]]) {
      part.material.transparent = seeThrough;
      part.material.opacity = seeThrough ? opacity : 1;
      part.material.depthWrite = !seeThrough;
      part.material.needsUpdate = true;
    }
  }

  function mountSleeve(figure, libraries) {
    const { THREE } = libraries;
    const { field } = sdf;
    const { createViewer, fabricMaterial, plastic, metal, meshField, tube, alongSurface, placeOn, ndc } = createHelpers(libraries, sdf);
    const host = figure.querySelector('[data-sleeve-canvas]');
    const view = createViewer(host, { fov: 35, position: [-0.62, 0.47, 0.44], zoom: false });
    const { scene, camera, controls } = view;
    const canvas = view.renderer.domElement;
    controls.enableDamping = false;
    canvas.tabIndex = 0;
    canvas.setAttribute('aria-label', '3D sleeve model');
    canvas.setAttribute('aria-describedby', 'sleeve-control-hint');

    const sleeveAssembly = new THREE.Group();
    sleeveAssembly.position.z = 0.2545;
    sleeveAssembly.rotation.z = Math.PI;
    scene.add(sleeveAssembly);

    const bodyF = field(armPrims(), 0.012);
    const Z0 = -0.505;
    const Z1 = -0.004;
    const D = Math.PI / 180;
    function sleeveF(x, y, z) {
      return Math.max(bodyF(x, y, z) - sleeveWall.outer, Z0 - z, z - Z1);
    }

    function liningF(x, y, z) {
      return sleeveWall.lining - bodyF(x, y, z);
    }

    function surfacePoint(z, angle, offset) {
      const x = Math.sin(angle * D);
      const y = -Math.cos(angle * D);
      let outerRadius = 0.12;
      let innerRadius = outerRadius;
      while (innerRadius > 0 && bodyF(x * innerRadius, y * innerRadius, z) > offset) {
        outerRadius = innerRadius;
        innerRadius -= 0.001;
      }
      for (let index = 0; index < 18; index++) {
        const radius = (innerRadius + outerRadius) / 2;
        if (bodyF(x * radius, y * radius, z) > offset) outerRadius = radius;
        else innerRadius = radius;
      }
      return [x * outerRadius, y * outerRadius, z];
    }

    function onSleeve(z, angle) {
      return surfacePoint(z, angle, sleeveWall.outer);
    }

    function onLining(z, angle) {
      return surfacePoint(z, angle, sleeveWall.lining);
    }

    const fabric = new THREE.Mesh(
      meshField((x, y, z) => sleeveProfile(bodyF(x, y, z), z, sleeveWall.outer, sleeveWall.lining, Z0, Z1),
        [-0.068, -0.068, Z0 - 0.008], [0.068, 0.068, Z1 + 0.008], 0.0025),
      fabricMaterial(0x1d1e21)
    );
    fabric.userData.label = 'Compression fabric';
    sleeveAssembly.add(fabric);

    const strap = new THREE.Mesh(
      meshField((x, y, z) => strapProfile(bodyF(x, y, z), x, y, z),
        [-0.072, -0.072, sensorLayout.strap.start - 0.007], [0.072, 0.072, sensorLayout.strap.end + 0.007], 0.0022),
      fabricMaterial(0xb3171c, { sheenColor: new THREE.Color(0xff7a7a) })
    );
    strap.userData.label = 'Velcro strap';
    sleeveAssembly.add(strap);

    function canvasTexture(w, h, draw) {
      var c = document.createElement("canvas");
      c.width = w;
      c.height = h;
      draw(c.getContext("2d"), w, h);
      var t = new THREE.CanvasTexture(c);
      t.colorSpace = THREE.SRGBColorSpace;
      t.anisotropy = 4;
      return t;
    }

    // A box sitting on its base (y = 0 is its underside).
    function block(w, h, d, mat) {
      var g = new THREE.BoxGeometry(w, h, d);
      g.translate(0, h / 2, 0);
      return new THREE.Mesh(g, mat);
    }
    function disc(r, h, mat, seg) {
      var g = new THREE.CylinderGeometry(r, r, h, seg || 24);
      g.translate(0, h / 2, 0);
      return new THREE.Mesh(g, mat);
    }

    var parts = [];
    function part(o, label) {
      o.userData.label = label;
      parts.push(o);
      if (!o.parent) sleeveAssembly.add(o);
      return o;
    }

    // ---- the forearm board: perfboard, Pico 2, slide potentiometer, button, LED and buzzer ----
    // Board frame: x across the arm, y out of it, z along it toward the elbow.
    var board = new THREE.Group();
    placeOn(board, sleeveF, onSleeve(-0.15, 0), [0, 0, -1], 0.0015);
    sleeveAssembly.add(board);
    var BW = 0.052, BL = 0.072;
    var perfTex = canvasTexture(416, 576, function (g, w, h) {
      g.fillStyle = "#f3f1ea";
      g.fillRect(0, 0, w, h);
      var px = w / (BW / 0.00254), py = h / (BL / 0.00254);
      g.fillStyle = "#b9894c";
      for (var i = 0.5; i < BW / 0.00254; i++) {
        for (var j = 0.5; j < BL / 0.00254; j++) {
          g.beginPath();
          g.arc(i * px, j * py, px * 0.26, 0, 7);
          g.fill();
        }
      }
      g.fillStyle = "#222";
      for (i = 0.5; i < BW / 0.00254; i++) {
        for (j = 0.5; j < BL / 0.00254; j++) {
          g.beginPath();
          g.arc(i * px, j * py, px * 0.12, 0, 7);
          g.fill();
        }
      }
      g.fillStyle = "#d8423a";
      g.fillRect(px * 1.0, 0, 3, h);
      g.fillRect(w - px * 1.0 - 3, 0, 3, h);
      g.fillStyle = "#3a6fd8";
      g.fillRect(px * 2.0, 0, 3, h);
      g.fillRect(w - px * 2.0 - 3, 0, 3, h);
    });
    var perf = block(BW, 0.0016, BL, new THREE.MeshStandardMaterial({ map: perfTex, roughness: 0.7 }));
    board.add(perf);
    part(board, "Perfboard");

    var pico = new THREE.Group();
    pico.position.set(0, 0.0016 + 0.0085, 0.009);
    var picoTex = canvasTexture(168, 408, function (g, w, h) {
      g.fillStyle = "#1f7a3f";
      g.fillRect(0, 0, w, h);
      g.fillStyle = "#d9b45a";
      for (var k = 0; k < 20; k++) {
        var y = (k + 0.5) * (h / 20);
        g.beginPath();
        g.arc(7, y, 5, 0, 7);
        g.arc(w - 7, y, 5, 0, 7);
        g.fill();
      }
      g.fillStyle = "#e9efe9";
      g.font = "bold 28px Arial";
      g.save();
      g.translate(w / 2 + 10, h * 0.62);
      g.rotate(-Math.PI / 2);
      g.fillText("Pico 2", 0, 0);
      g.restore();
    });
    pico.add(block(0.021, 0.001, 0.051, new THREE.MeshStandardMaterial({ map: picoTex, roughness: 0.5 })));
    var chip = block(0.007, 0.0009, 0.007, plastic(0x111111, 0.35));
    chip.position.set(0, 0.001, -0.002);
    var usb = block(0.008, 0.0028, 0.006, metal());
    usb.position.set(0, 0.001, 0.0235);
    pico.add(chip, usb);
    // Header strips under it.
    [-0.0089, 0.0089].forEach(function (x) {
      var hd = block(0.0025, 0.0085, 0.05, plastic(0x141414, 0.5));
      hd.position.set(x, -0.0085, 0);
      pico.add(hd);
    });
    board.add(pico);
    part(pico, "Raspberry Pi Pico 2 (RP2350)");

    // Slide potentiometer along the board's edge, its knob set by the set point.
    var pot = new THREE.Group();
    pot.position.set(-0.019, 0.0016, 0.0);
    pot.add(block(0.009, 0.0065, 0.06, plastic(0x2a2b2e, 0.5)));
    var slot = block(0.0018, 0.0002, 0.05, plastic(0x050505, 0.8));
    slot.position.y = 0.0065;
    pot.add(slot);
    var knob = block(0.0095, 0.008, 0.011, plastic(0x8d9196, 0.55));
    knob.position.y = 0.0065;
    pot.add(knob);
    board.add(pot);
    part(pot, "Slide potentiometer: the fatigue set point");

    var button = new THREE.Group();
    button.position.set(0.018, 0.0016, 0.004);
    button.add(block(0.006, 0.0034, 0.006, plastic(0x1a1a1a, 0.5)));
    var cap = disc(0.0018, 0.0016, plastic(0x3b3d42, 0.5));
    cap.position.y = 0.0034;
    button.add(cap);
    board.add(button);
    part(button, "Control button");

    var led = new THREE.Group();
    led.position.set(0.004, 0.0016, -0.027);
    var ledMat = new THREE.MeshPhysicalMaterial({ color: 0xffffff, roughness: 0.15, transmission: 0.6, thickness: 0.003,
      emissive: 0x000000, emissiveIntensity: 1 });
    var ledBody = disc(0.0025, 0.005, ledMat);
    var dome = new THREE.Mesh(new THREE.SphereGeometry(0.0025, 16, 8, 0, Math.PI * 2, 0, Math.PI / 2), ledMat);
    dome.position.y = 0.005;
    led.add(ledBody, dome);
    board.add(led);
    part(led, "RGB LED");

    var buzz = new THREE.Group();
    buzz.position.set(0.016, 0.0016, -0.024);
    buzz.add(disc(0.006, 0.0095, plastic(0x161616, 0.45), 32));
    var hole = disc(0.0012, 0.0002, plastic(0x000000, 0.9));
    hole.position.y = 0.0095;
    buzz.add(hole);
    board.add(buzz);
    part(buzz, "Buzzer");

    // A few of the jumpers on the board.
    var jumper = [0xd23a2a, 0xf07d1d, 0x1a1a1a, 0x2f9e44, 0x7d4bc4];
    [[[-0.006, 0.019], [0.012, -0.02]], [[0.006, 0.02], [-0.016, -0.03]], [[0.008, -0.016], [0.02, 0.026]],
      [[-0.008, -0.012], [0.004, -0.03]], [[0.009, 0.004], [0.022, 0.03]]].forEach(function (s, i) {
      var a = s[0], b = s[1];
      board.add(tube([[a[0], 0.0018, a[1]], [(a[0] + b[0]) / 2, 0.016, (a[1] + b[1]) / 2], [b[0], 0.0018, b[1]]],
        0.0005, plastic(jumper[i], 0.5), 24));
    });

    // ---- the MyoWare beside the board ----
    var myo = new THREE.Group();
    placeOn(myo, sleeveF, onSleeve(-0.152, 54), [0, 0, -1], 0.0012);
    var myoShape = new THREE.Shape();
    myoShape.absarc(0, 0.016, 0.0095, 0, Math.PI, false);
    myoShape.absarc(0, -0.016, 0.0095, Math.PI, Math.PI * 2, false);
    var myoGeo = new THREE.ExtrudeGeometry(myoShape, { depth: 0.0016, bevelEnabled: false, curveSegments: 20 });
    myoGeo.rotateX(-Math.PI / 2);
    myo.add(new THREE.Mesh(myoGeo, plastic(0xc8252b, 0.45)));
    [-0.014, 0.014].forEach(function (z) {
      var snap = new THREE.Mesh(new THREE.SphereGeometry(0.0042, 20, 10, 0, Math.PI * 2, 0, Math.PI / 2), metal());
      snap.position.set(0, 0.0016, z);
      myo.add(snap);
    });
    var jack = block(0.008, 0.006, 0.009, plastic(0x141414, 0.5));
    jack.position.set(0.009, 0.0016, -0.002);
    myo.add(jack);
    sleeveAssembly.add(myo);
    part(myo, "MyoWare EMG sensor");

    // The electrode contacts and optical window face the inside of the sleeve.
    function electrode({ z, angle }, lead, label) {
      const pad = new THREE.Group();
      placeOn(pad, liningF, onLining(z, angle), [0, 0, -1], 0.0028);
      pad.add(disc(0.012, 0.0012, plastic(0xf2f2ee, 0.85), 36));
      const gel = disc(0.004, 0.0002, plastic(0xc9c9c2, 0.6));
      gel.position.y = 0.0012;
      const snap = new THREE.Mesh(new THREE.SphereGeometry(0.0032, 16, 8, 0, Math.PI * 2, 0, Math.PI / 2), metal());
      snap.position.y = 0.0012;
      const clip = block(0.007, 0.003, 0.009, plastic(lead, 0.5));
      clip.position.set(0, 0.0022, 0.0035);
      pad.add(gel, snap, clip);
      return part(pad, label);
    }

    const redLead = 0xd23a2a;
    const blueLead = 0x2f6fd6;
    const referenceLead = 0x1a1a1a;
    const eMid = electrode(sensorLayout.bicepsMiddle, redLead, 'Biceps electrode · inside the sleeve');
    const eEnd = electrode(sensorLayout.bicepsEnd, blueLead, 'Lower biceps electrode · inside the sleeve');
    const eRef = electrode(sensorLayout.reference, referenceLead, 'Elbow reference electrode · inside the sleeve');

    const imu = new THREE.Group();
    placeOn(imu, sleeveF, onSleeve(sensorLayout.imu.z, sensorLayout.imu.angle), [0, 0, -1], 0.0008);
    imu.add(block(0.016, 0.0016, 0.021, plastic(0x1f4fa8, 0.5)));
    const mpu = block(0.004, 0.0009, 0.004, plastic(0x111111, 0.4));
    mpu.position.y = 0.0016;
    imu.add(mpu);
    part(imu, 'MPU6050 IMU · under the strap');

    const ppg = new THREE.Group();
    placeOn(ppg, liningF, onLining(sensorLayout.ppg.z, sensorLayout.ppg.angle), [0, 0, -1], 0.0028);
    ppg.add(block(0.014, 0.0016, 0.016, plastic(0x6a2a8c, 0.5)));
    const opticalWindow = block(0.0055, 0.0012, 0.0035, plastic(0x0b0b0b, 0.2));
    opticalWindow.position.y = 0.0016;
    ppg.add(opticalWindow);
    part(ppg, 'MAX30102 pulse sensor · inside the sleeve');

    // Route external board wiring on the fabric and the electrode/PPG leads along the lining.
    scene.updateMatrixWorld(true);
    const point = new THREE.Vector3();
    function at(object, x, y, z) {
      return sleeveAssembly.worldToLocal(object.localToWorld(point.set(x, y, z))).toArray();
    }

    function cableAlong(surface, start, end, lift, segments, bulge = 0) {
      const points = alongSurface(surface, start, end, lift, segments, bulge);
      points[0] = start;
      points[points.length - 1] = end;
      return points;
    }

    const entryZ = sensorLayout.strap.end + 0.012;
    const entryAngle = 34;
    const electrodeEntry = onSleeve(entryZ, entryAngle);
    const electrodeSplit = surfacePoint(entryZ, entryAngle, sleeveWall.lining - 0.003);
    const sleeveCable = cableAlong(sleeveF, at(myo, 0.013, 0.004, -0.002), electrodeEntry, 0.003, 22, 0.003);
    sleeveCable.push(electrodeSplit);
    sleeveAssembly.add(tube(sleeveCable, 0.0016, plastic(0x9ea3a8, 0.55), 80));
    for (const [pad, color] of [[eMid, redLead], [eEnd, blueLead], [eRef, referenceLead]]) {
      const path = cableAlong(liningF, electrodeSplit, at(pad, 0, 0.004, 0.006), 0.002, 16);
      sleeveAssembly.add(tube(path, 0.0007, plastic(color, 0.5), 48));
    }

    for (const [color, z] of [[redLead, -0.004], [referenceLead, 0], [0x7d4bc4, 0.004]]) {
      const from = at(board, 0.024, 0.004, z - 0.01);
      const to = at(myo, -0.006, 0.003, z + 0.012);
      const path = cableAlong(sleeveF, from, to, 0.003, 12, 0.007);
      sleeveAssembly.add(tube(path, 0.0005, plastic(color, 0.5), 36));
    }

    [referenceLead, redLead, 0xe2c021, blueLead].forEach((color, index) => {
      const offset = (index - 1.5) * 0.0016;
      const from = at(board, -0.012 + offset, 0.002, BL / 2 - 0.004);
      const elbow = surfacePoint(entryZ, 19 + index * 1.4, sleeveWall.outer + 0.0007);
      const end = at(imu, offset, 0.002, -0.01);
      const i2c = cableAlong(sleeveF, from, elbow, 0.0007, 16).concat(cableAlong(sleeveF, elbow, end, 0.0007, 12).slice(1));
      sleeveAssembly.add(tube(i2c, 0.00045, plastic(color, 0.5), 80));

      const portZ = sensorLayout.imu.z - 0.013 - index * 0.0008;
      const portAngle = sensorLayout.imu.angle + 9 + index * 1.5;
      const portOutside = onSleeve(portZ, portAngle);
      const portInside = surfacePoint(portZ, portAngle, sleeveWall.lining - 0.0018);
      const liningBend = surfacePoint((portZ + sensorLayout.ppg.z) / 2, 100 + index * 1.8, sleeveWall.lining - 0.0018);
      const pulseWire = cableAlong(sleeveF, at(imu, offset, 0.002, 0.01), portOutside, 0.0007, 8)
        .concat(cableAlong(liningF, portInside, liningBend, 0.0018, 13),
          cableAlong(liningF, liningBend, at(ppg, offset, 0.002, -0.008), 0.0018, 13).slice(1));
      sleeveAssembly.add(tube(pulseWire, 0.00045, plastic(color, 0.5), 86));
    });

    const hint = document.createElement('p');
    hint.className = 'sleeve-part-label';
    hint.hidden = true;
    host.append(hint);
    const ray = new THREE.Raycaster();
    const toggle = figure.querySelector('[data-see-through]');
    let seeThrough = true;
    applyFabricMode(fabric, strap, seeThrough);
    let pendingFrame = false;
    let pointerStart;

    function renderSoon() {
      if (pendingFrame) return;
      pendingFrame = true;
      requestAnimationFrame(() => {
        pendingFrame = false;
        view.render();
      });
    }

    function labelPart(event) {
      ray.setFromCamera(ndc(event, canvas), camera);
      const fabricParts = [fabric, strap];
      const hits = seeThrough
        ? ray.intersectObjects(parts, true).concat(ray.intersectObjects(fabricParts, true))
        : ray.intersectObjects(parts.concat(fabricParts), true);
      let part = hits[0]?.object;
      while (part && !part.userData.label) part = part.parent;
      hint.hidden = !part;
      if (part) hint.textContent = part.userData.label;
    }

    canvas.addEventListener('pointermove', event => {
      if (event.pointerType === 'mouse' && !event.buttons) labelPart(event);
    });
    canvas.addEventListener('pointerleave', event => {
      if (event.pointerType === 'mouse') hint.hidden = true;
    });
    canvas.addEventListener('pointerdown', event => {
      hint.hidden = true;
      pointerStart = [event.clientX, event.clientY];
    });
    canvas.addEventListener('pointerup', event => {
      if (pointerStart && Math.hypot(event.clientX - pointerStart[0], event.clientY - pointerStart[1]) < 6) {
        labelPart(event);
      }
      pointerStart = undefined;
    });

    canvas.addEventListener('keydown', event => {
      const steps = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] };
      if (!Object.hasOwn(steps, event.key)) return;
      event.preventDefault();
      const [horizontal, vertical] = steps[event.key];
      const offset = camera.position.clone().sub(controls.target);
      const orbit = new THREE.Spherical().setFromVector3(offset);
      orbit.theta += horizontal * 0.13;
      orbit.phi += vertical * 0.13;
      orbit.makeSafe();
      camera.position.copy(controls.target).add(offset.setFromSpherical(orbit));
      controls.update();
      renderSoon();
    });

    toggle.addEventListener('click', () => {
      seeThrough = !seeThrough;
      toggle.setAttribute('aria-pressed', String(seeThrough));
      applyFabricMode(fabric, strap, seeThrough);
      hint.hidden = true;
      renderSoon();
    });

    figure.querySelector('[data-reset-view]').addEventListener('click', () => {
      view.resetView();
      hint.hidden = true;
      renderSoon();
    });
    controls.addEventListener('change', renderSoon);
    new ResizeObserver(renderSoon).observe(host);
    renderSoon();
  }

  const viewer = document.querySelector('[data-sleeve-viewer]');
  const retryButton = viewer.querySelector('[data-retry-model]');
  const preview = viewer.querySelector('[data-sleeve-preview]');
  const stage = viewer.querySelector('[data-sleeve-stage]');
  const status = viewer.querySelector('[data-sleeve-status]');

  async function loadSleeve() {
    if (retryButton.disabled) return;
    retryButton.disabled = true;
    status.textContent = 'Loading the 3D model…';
    try {
      const [THREE, { OrbitControls }, { RoomEnvironment }] = await Promise.all([
        import('three'),
        import('three/addons/controls/OrbitControls.js'),
        import('three/addons/environments/RoomEnvironment.js'),
      ]);
      stage.classList.add('is-loading');
      stage.hidden = false;
      await new Promise(resolve => requestAnimationFrame(() => setTimeout(resolve, 0)));
      mountSleeve(viewer, { THREE, OrbitControls, RoomEnvironment });
      preview.hidden = true;
      stage.classList.remove('is-loading');
    } catch (error) {
      stage.hidden = true;
      stage.classList.remove('is-loading');
      stage.querySelector('[data-sleeve-canvas]').replaceChildren();
      status.textContent = 'The 3D viewer could not load. It needs WebGL and a connection to Three.js.';
      retryButton.hidden = false;
      retryButton.disabled = false;
      console.error(error);
    }
  }

  retryButton.addEventListener('click', loadSleeve);
  if (typeof IntersectionObserver === 'function') {
    const threshold = 0.1;
    const observer = new IntersectionObserver(entries => {
      if (!entries.some(entry => entry.isIntersecting && entry.intersectionRatio >= threshold)) return;
      observer.disconnect();
      loadSleeve();
    }, { threshold });
    observer.observe(viewer);
  } else {
    loadSleeve();
  }
})();
