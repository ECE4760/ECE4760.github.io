// Local STL viewer. All dimensions are in millimeters.
(() => {
  const viewer = document.querySelector("#cad-viewer");
  const canvas = viewer.querySelector("canvas");
  const status = viewer.querySelector(".cad-status");
  const gl = canvas.getContext("webgl", { antialias: true });
  if (!gl || !window.robotSTL || !window.robotHardware) {
    status.textContent = "The 3D preview is unavailable in this browser. The STL files can still be downloaded below.";
    return;
  }

  function compile(type, source) {
    const shader = gl.createShader(type);
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) {
      throw new Error(gl.getShaderInfoLog(shader));
    }
    return shader;
  }

  const program = gl.createProgram();
  gl.attachShader(program, compile(gl.VERTEX_SHADER, `
    attribute vec3 position;
    attribute vec3 normal;
    uniform vec3 right, up, forward, offset;
    uniform vec2 scale;
    uniform vec3 color;
    varying vec3 shaded;
    void main() {
      vec3 p = position + offset;
      gl_Position = vec4(dot(p, right) * scale.x, dot(p, up) * scale.y,
                         -dot(p, forward) / 600.0, 1.0);
      vec3 n = normalize(normal);
      vec3 light = normalize(up * 0.8 + forward * 0.9 - right * 0.5);
      float diffuse = max(dot(n, light), 0.0);
      shaded = color * (0.52 + 0.48 * diffuse);
    }
  `));
  gl.attachShader(program, compile(gl.FRAGMENT_SHADER, `
    precision mediump float;
    varying vec3 shaded;
    uniform bool picking;
    uniform vec3 pickColor;
    void main() { gl_FragColor = vec4(picking ? pickColor : shaded, 1.0); }
  `));
  gl.linkProgram(program);
  if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
    status.textContent = "Unable to initialize the 3D preview.";
    return;
  }
  gl.useProgram(program);
  gl.enable(gl.DEPTH_TEST);

  const position = gl.getAttribLocation(program, "position");
  const normal = gl.getAttribLocation(program, "normal");
  const uniforms = Object.fromEntries(
    ["right", "up", "forward", "offset", "scale", "color", "picking", "pickColor"].map(name =>
      [name, gl.getUniformLocation(program, name)])
  );

  const components = [
    {id: "body", group: "body", name: "Main body", description: "The 3D-printed enclosure holds the electronics and provides the mounting openings for the front sensors and motor brackets."},
    {id: "plate", group: "plate", name: "Internal plate", description: "The removable printed shelf supports the Pico and IMU perfboard and divides the chassis into upper and lower compartments."},
    {id: "left-ear", group: "ears", name: "Left lightning ear", description: "A 3D-printed lightning-bolt decoration attached to the left side of the enclosure."},
    {id: "right-ear", group: "ears", name: "Right lightning ear", description: "A 3D-printed lightning-bolt decoration attached to the right side of the enclosure."},
    ...window.robotHardware
  ];
  const componentById = new Map(components.map((model, i) => [model.id, {
    ...model, pickId: i + 1, min: [Infinity, Infinity, Infinity], max: [-Infinity, -Infinity, -Infinity]
  }]));

  // STL exports use negative X toward the front and positive Y up.
  // Convert them to a front-facing, Y-up display coordinate system.
  const world = (x, y, z) => [z + 66, y - 85, -x - 66];
  function geometry(triangles, label, color, separation, component) {
    const vertices = new Float32Array(triangles.length * 18);
    const model = componentById.get(component);
    model.separation = separation;
    triangles.forEach((points, face) => {
      const a = points[1].map((v, i) => v - points[0][i]);
      const b = points[2].map((v, i) => v - points[0][i]);
      const n = [a[1]*b[2] - a[2]*b[1], a[2]*b[0] - a[0]*b[2], a[0]*b[1] - a[1]*b[0]];
      const length = Math.hypot(...n) || 1;
      const unit = n.map(v => v / length);
      points.forEach((p, i) => {
        vertices.set([...p, ...unit], face * 18 + i * 6);
        p.forEach((v, axis) => {
          model.min[axis] = Math.min(model.min[axis], v);
          model.max[axis] = Math.max(model.max[axis], v);
        });
      });
    });
    const buffer = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, buffer);
    gl.bufferData(gl.ARRAY_BUFFER, vertices, gl.STATIC_DRAW);
    return { label, buffer, count: triangles.length * 3, color, separation, component };
  }
  function mesh(name, label, color, transform, separation = [0, 0, 0], component = label) {
    const binary = Uint8Array.from(atob(window.robotSTL[name]), c => c.charCodeAt(0));
    const data = new DataView(binary.buffer);
    const count = data.getUint32(80, true);
    const triangles = Array.from({length: count}, (_, face) =>
      Array.from({length: 3}, (_, i) => {
        const p = 84 + face * 50 + 12 + i * 12;
        return transform(data.getFloat32(p, true), data.getFloat32(p + 4, true),
                         data.getFloat32(p + 8, true));
      })
    );
    return geometry(triangles, label, color, separation, component);
  }

  const lime = [0.77, 0.86, 0.18];
  const parts = [
    mesh("main_body", "body", lime, world),
    // The 2 mm plate rests in the body's 2.3 mm horizontal slots.
    mesh("internal_plate", "plate", [0.87, 0.91, 0.35],
      (x, y, z) => world(x, y + 72.65, z - 0.595), [0, 0, -105]),
    // The bolt STL contains one ear. Place a copy on each side as in the photo.
    mesh("lightning_ears", "ears", lime,
      (x, y, z) => world(z - 68, x + 111.5, y + 4), [38, 30, 0], "left-ear"),
    mesh("lightning_ears", "ears", lime,
      (x, y, z) => world(z - 68, x + 111.5, y - 140), [-38, 30, 0], "right-ear")
  ];
  for (const model of window.robotHardware) {
    for (const [hex, triangles] of model.materials) {
      const color = [1, 3, 5].map(i => parseInt(hex.slice(i, i + 2), 16) / 255);
      parts.push(geometry(triangles, model.group, color, model.separation, model.id));
    }
  }
  for (const model of componentById.values()) {
    model.center = model.min.map((v, i) => (v + model.max[i]) / 2);
    model.radius = Math.hypot(...model.max.map((v, i) => (v - model.min[i]) / 2));
  }

  let yaw = Math.PI + 0.18;
  let pitch = 0.15;
  let zoom = 1;
  let explosion = 0;
  let selected = "";
  let hovered = "";
  let hoverPosition = null;
  const inputs = viewer.querySelectorAll("[data-part]");
  const visible = Object.fromEntries(Array.from(inputs, input => [input.dataset.part, input.checked]));
  const selector = viewer.querySelector("#cad-component");
  const isolate = viewer.querySelector("#cad-isolate");
  const selectionName = viewer.querySelector("#cad-component-name");
  const description = viewer.querySelector("#cad-component-description");
  for (const model of components) {
    const option = document.createElement("option");
    option.value = model.id;
    option.textContent = model.name;
    selector.append(option);
  }
  let frame = 0;
  const pickFramebuffer = gl.createFramebuffer();
  const pickTexture = gl.createTexture();
  const pickDepth = gl.createRenderbuffer();
  let pickWidth = 0;
  let pickHeight = 0;
  let pickValid = false;

  // Render component IDs into a separate, non-antialiased depth buffer.
  // The ID at any pixel is the visible component nearest the camera.
  function bindPickBuffer(width, height) {
    gl.bindFramebuffer(gl.FRAMEBUFFER, pickFramebuffer);
    if (width !== pickWidth || height !== pickHeight) {
      gl.bindTexture(gl.TEXTURE_2D, pickTexture);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, width, height, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, pickTexture, 0);
      gl.bindRenderbuffer(gl.RENDERBUFFER, pickDepth);
      gl.renderbufferStorage(gl.RENDERBUFFER, gl.DEPTH_COMPONENT16, width, height);
      gl.framebufferRenderbuffer(gl.FRAMEBUFFER, gl.DEPTH_ATTACHMENT, gl.RENDERBUFFER, pickDepth);
      pickWidth = width;
      pickHeight = height;
    }
    return gl.checkFramebufferStatus(gl.FRAMEBUFFER) === gl.FRAMEBUFFER_COMPLETE;
  }

  function renderScene(picking = false) {
    const ratio = Math.min(window.devicePixelRatio || 1, 2);
    const width = Math.max(1, Math.round(canvas.clientWidth * ratio));
    const height = Math.max(1, Math.round(canvas.clientHeight * ratio));
    if (canvas.width !== width || canvas.height !== height) {
      canvas.width = width;
      canvas.height = height;
    }
    if (picking && !bindPickBuffer(width, height)) return false;
    if (!picking) gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    if (picking) gl.disable(gl.DITHER);
    else gl.enable(gl.DITHER);
    gl.uniform1i(uniforms.picking, picking ? 1 : 0);
    gl.viewport(0, 0, width, height);
    if (picking) gl.clearColor(0, 0, 0, 1);
    else gl.clearColor(0.94, 0.95, 0.96, 1);
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
    const c = Math.cos(yaw), s = Math.sin(yaw);
    const cp = Math.cos(pitch), sp = Math.sin(pitch);
    const inspected = isolate.checked && componentById.get(selected);
    const separatedCenter = inspected && inspected.center.map((v, i) => v + inspected.separation[i] * explosion);
    const span = (inspected ? Math.max(12, inspected.radius * 1.3) : 140 + explosion * 105) / zoom;
    const aspect = width / height;
    gl.uniform3f(uniforms.right, c, 0, -s);
    gl.uniform3f(uniforms.up, -s * sp, cp, -c * sp);
    gl.uniform3f(uniforms.forward, s * cp, sp, c * cp);
    gl.uniform2f(uniforms.scale, 1 / (span * Math.max(1, aspect)),
                 1 / (span * Math.max(1, 1 / aspect)));
    for (const part of parts) {
      if (!visible[part.label] || (part.label === "wiring" && explosion > 0) ||
          (selected && isolate.checked && part.component !== selected)) continue;
      gl.bindBuffer(gl.ARRAY_BUFFER, part.buffer);
      gl.enableVertexAttribArray(position);
      gl.enableVertexAttribArray(normal);
      gl.vertexAttribPointer(position, 3, gl.FLOAT, false, 24, 0);
      gl.vertexAttribPointer(normal, 3, gl.FLOAT, false, 24, 12);
      const component = componentById.get(part.component);
      if (picking) {
        gl.uniform3f(uniforms.pickColor, component.pickId / 255, 0, 0);
      } else {
        const isSelected = part.component === selected;
        const isHovered = part.component === hovered;
        const color = isHovered ? part.color.map((v, i) => v * 0.25 + [0.2, 0.85, 1][i] * 0.75) :
          !selected || inspected ? part.color :
          isSelected ? part.color.map((v, i) => v * 0.4 + [0.12, 0.78, 1][i] * 0.6) :
          part.color.map(v => 0.58 + v * 0.22);
        gl.uniform3fv(uniforms.color, color);
      }
      const [x, y, z] = part.separation;
      const offset = inspected ? [x, y, z].map((v, i) => v * explosion - separatedCenter[i]) :
        [x * explosion, 22 + y * explosion, (z + 25) * explosion];
      gl.uniform3fv(uniforms.offset, offset);
      gl.drawArrays(gl.TRIANGLES, 0, part.count);
    }
    return true;
  }

  function render() {
    frame = 0;
    if (hoverPosition && !pointer) {
      hovered = componentAt(hoverPosition.x, hoverPosition.y) || "";
    }
    canvas.classList.toggle("cad-hover", Boolean(hovered));
    renderScene();
  }

  function componentAt(clientX, clientY) {
    const rect = canvas.getBoundingClientRect();
    if (clientX < rect.left || clientX >= rect.right || clientY < rect.top || clientY >= rect.bottom) return "";
    // Camera and visibility changes invalidate this buffer. Hovering over an
    // unchanged scene only needs to read one pixel from the cached image.
    if (!pickValid) pickValid = renderScene(true);
    else gl.bindFramebuffer(gl.FRAMEBUFFER, pickFramebuffer);
    const pixel = new Uint8Array(4);
    if (pickValid) {
      const x = Math.floor((clientX - rect.left) * canvas.width / rect.width);
      const y = canvas.height - 1 - Math.floor((clientY - rect.top) * canvas.height / rect.height);
      gl.readPixels(x, y, 1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixel);
    }
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    return pickValid ? components[pixel[0] - 1]?.id || "" : null;
  }

  function redraw(invalidatePick = true) {
    if (invalidatePick) pickValid = false;
    if (!frame) frame = requestAnimationFrame(render);
  }
  function rotate(dx, dy) {
    yaw -= dx * 0.009;
    pitch = Math.max(-1.48, Math.min(1.48, pitch + dy * 0.009));
    redraw();
  }
  function zoomBy(factor) {
    zoom = Math.max(0.65, Math.min(2.8, zoom * factor));
    redraw();
  }
  let pointer = null;
  function clearHover() {
    hoverPosition = null;
    hovered = "";
    redraw(false);
  }
  canvas.addEventListener("pointerdown", event => {
    if (pointer || event.button !== 0) return;
    clearHover();
    pointer = { id: event.pointerId, x: event.clientX, y: event.clientY, dragged: false };
    canvas.setPointerCapture(event.pointerId);
  });
  canvas.addEventListener("pointermove", event => {
    if (!pointer) {
      if (event.pointerType !== "touch") {
        hoverPosition = { x: event.clientX, y: event.clientY };
        redraw(false);
      }
      return;
    }
    if (pointer.id !== event.pointerId) return;
    if (!pointer.dragged && Math.hypot(event.clientX - pointer.x, event.clientY - pointer.y) < 5) return;
    pointer.dragged = true;
    rotate(event.clientX - pointer.x, event.clientY - pointer.y);
    pointer.x = event.clientX;
    pointer.y = event.clientY;
  });
  canvas.addEventListener("pointerup", event => {
    if (!pointer || pointer.id !== event.pointerId) return;
    if (!pointer.dragged && Math.hypot(event.clientX - pointer.x, event.clientY - pointer.y) < 5) {
      const id = componentAt(event.clientX, event.clientY);
      if (id !== null) selectComponent(id);
    }
    pointer = null;
    if (event.pointerType !== "touch") {
      hoverPosition = { x: event.clientX, y: event.clientY };
      redraw(false);
    }
  });
  canvas.addEventListener("pointerleave", clearHover);
  canvas.addEventListener("pointercancel", () => { pointer = null; clearHover(); });
  canvas.addEventListener("lostpointercapture", () => { pointer = null; });
  canvas.addEventListener("wheel", event => {
    event.preventDefault();
    zoomBy(Math.exp(-event.deltaY * 0.001));
  }, { passive: false });
  canvas.addEventListener("keydown", event => {
    const actions = {
      ArrowLeft: () => rotate(-15, 0), ArrowRight: () => rotate(15, 0),
      ArrowUp: () => rotate(0, -15), ArrowDown: () => rotate(0, 15),
      "+": () => zoomBy(1.15), "-": () => zoomBy(1 / 1.15),
      Escape: () => selectComponent("")
    };
    if (actions[event.key]) {
      event.preventDefault();
      actions[event.key]();
    }
  });
  inputs.forEach(input => {
    input.addEventListener("change", () => {
      visible[input.dataset.part] = input.checked;
      redraw();
    });
  });
  const slider = viewer.querySelector('input[type="range"]');
  slider.addEventListener("input", () => {
    explosion = Number(slider.value) / 100;
    status.textContent = explosion ? "Wiring is hidden while parts are separated." : instructions;
    redraw();
  });
  function selectComponent(id) {
    selected = selector.value = id;
    const model = componentById.get(selected);
    selectionName.textContent = model ? model.name : "Explore the robot";
    description.textContent = model ? model.description : "Click a component or choose one from the list to see its details.";
    if (!model) isolate.checked = false;
    if (model) {
      const input = viewer.querySelector('[data-part="' + model.group + '"]');
      visible[model.group] = input.checked = true;
      if (model.group === "wiring") {
        explosion = 0;
        slider.value = 0;
        status.textContent = instructions;
      }
    }
    redraw();
  }
  selector.addEventListener("change", () => selectComponent(selector.value));
  isolate.addEventListener("change", redraw);
  viewer.querySelector('[data-view="front"]').addEventListener("click", () => {
    yaw = 0.65; pitch = 0.31; redraw();
  });
  viewer.querySelector('[data-view="rear"]').addEventListener("click", () => {
    yaw = Math.PI + 0.18; pitch = 0.15;
    redraw();
  });
  viewer.querySelector('[data-view="reset"]').addEventListener("click", () => {
    yaw = Math.PI + 0.18; pitch = 0.15; zoom = 1; explosion = 0; slider.value = 0;
    selectComponent("");
    status.textContent = instructions;
    inputs.forEach(input => {
      visible[input.dataset.part] = input.checked = true;
    });
    redraw();
  });
  viewer.querySelector('[data-view="zoom-in"]').addEventListener("click", () => zoomBy(1.2));
  viewer.querySelector('[data-view="zoom-out"]').addEventListener("click", () => zoomBy(1 / 1.2));
  new ResizeObserver(redraw).observe(canvas);
  const instructions = "Hover over a part to highlight it, or click to inspect it. Drag to rotate, scroll to zoom, and click empty space to clear the selection.";
  status.textContent = instructions;
  redraw();
})();
