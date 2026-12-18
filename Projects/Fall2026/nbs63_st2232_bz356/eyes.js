// A line-by-line port of robot/eyes.c, so the faces on this page are drawn
// pixel for pixel the way the robot's 128x64 OLED draws them. The animation
// is adapted from Intellar's MIT-licensed oled_eye_display.
"use strict";

const OLED_W = 128;
const OLED_H = 64;
const EYE_WIDTH = 40;
const EYE_HEIGHT = 40;
const EYE_SPACING = 10;
const CORNER_RADIUS = 10;
const STILL_EYE_HEIGHT = 26;

// C integer division truncates toward zero.
const idiv = (a, b) => Math.trunc(a / b);
const min = Math.min;

class OledEyes {
  constructor(canvas) {
    canvas.width = OLED_W;
    canvas.height = OLED_H;
    this.ctx = canvas.getContext("2d");
    this.image = this.ctx.createImageData(OLED_W, OLED_H);
    this.pixels = new Uint8Array(OLED_W * OLED_H);
    this.reset();
  }

  clear() { this.pixels.fill(0); }

  set(x, y, on) {
    if (x < 0 || x >= OLED_W || y < 0 || y >= OLED_H) return;
    this.pixels[y * OLED_W + x] = on ? 1 : 0;
  }

  show() {
    const d = this.image.data;
    for (let i = 0; i < this.pixels.length; ++i) {
      const on = this.pixels[i];
      d[i * 4] = on ? 214 : 0;
      d[i * 4 + 1] = on ? 246 : 0;
      d[i * 4 + 2] = on ? 255 : 0;
      d[i * 4 + 3] = on ? 255 : 0;
    }
    this.ctx.putImageData(this.image, 0, 0);
  }

  reset() {
    const center = OLED_W / 2;
    const offset = idiv(EYE_WIDTH + EYE_SPACING, 2);
    this.left = { x: center - offset, y: OLED_H / 2, width: EYE_WIDTH, height: EYE_HEIGHT };
    this.right = { x: center + offset, y: OLED_H / 2, width: EYE_WIDTH, height: EYE_HEIGHT };
    this.radius = CORNER_RADIUS;
  }

  drawEye(eye) {
    const limit = idiv(min(eye.width, eye.height), 2) - 1;
    const radius = min(this.radius, limit);
    const left = eye.x - idiv(eye.width, 2);
    const top = eye.y - idiv(eye.height, 2);
    for (let y = 0; y < eye.height; ++y) {
      const rowEdge = min(y, eye.height - 1 - y);
      const dy = radius - min(radius, rowEdge);
      for (let x = 0; x < eye.width; ++x) {
        const columnEdge = min(x, eye.width - 1 - x);
        const dx = radius - min(radius, columnEdge);
        const outer = dx > dy ? dx : dy;
        if (outer === 0 || dx * dx + dy * dy < radius * radius + outer) {
          this.set(left + x, top + y, true);
        }
      }
    }
  }

  face() {
    // Two tiny diagonal strokes on each cheek.
    for (let side = -1; side <= 1; side += 2) {
      for (let i = 0; i < 3; ++i) {
        const x = OLED_W / 2 + side * (37 + i);
        this.set(x, 56 - i, true);
        this.set(x + side * 4, 56 - i, true);
      }
    }
    this.show();
  }

  setHeight(height, minHeight) {
    this.left.height = height;
    this.right.height = height;
    this.radius = 1 + idiv((height - minHeight) * (CORNER_RADIUS - 1), EYE_HEIGHT - minHeight);
  }

  pair() {
    this.clear();
    this.drawEye(this.left);
    this.drawEye(this.right);
    this.face();
  }

  dot(x, y) {
    for (let dx = -2; dx <= 2; ++dx) {
      const half = dx === -2 || dx === 2 ? 1 : 2;
      for (let dy = -half; dy <= half; ++dy) this.set(x + dx, y + dy, true);
    }
  }

  status(height, gaze) {
    this.reset();
    this.setHeight(height, 2);
    this.left.x += gaze;
    this.right.x += gaze;
    this.pair();
  }

  idle(height, frame) {
    const poses = [
      [0, 0, 0], [12, 0, 0], [16, 10, -3], [34, 10, -3],
      [40, -8, 1], [58, -8, 1], [63, 0, 0], [100, 0, 0],
    ];
    const beat = frame % 100;
    const side = idiv(frame, 100) % 2 ? -1 : 1;
    let i = 1;
    while (beat > poses[i][0]) ++i;
    const elapsed = beat - poses[i - 1][0];
    const span = poses[i][0] - poses[i - 1][0];
    const x = poses[i - 1][1] + idiv((poses[i][1] - poses[i - 1][1]) * elapsed, span);
    const y = poses[i - 1][2] + idiv((poses[i][2] - poses[i - 1][2]) * elapsed, span);
    this.reset();
    if (beat >= 70 && beat <= 73) height = beat === 70 || beat === 73 ? idiv(height + 2, 2) : 2;
    this.setHeight(height, 2);
    this.left.x += side * x;
    this.right.x += side * x;
    this.left.y += y;
    this.right.y += y;
    this.pair();
  }

  steady(height, frame) {
    const beat = frame % 80;
    if (beat <= 4) height = beat === 0 || beat === 4 ? idiv(height + 2, 2) : 2;
    this.reset();
    this.setHeight(height, 2);
    this.pair();
  }

  sleep(frame, disarmed) {
    if (!disarmed) {
      if (frame < 20) {
        this.status(EYE_HEIGHT - idiv((EYE_HEIGHT - 3) * frame, 19), 0);
        return;
      }
      frame -= 20;
    }
    this.reset();
    this.clear();
    const beat = frame % 80;
    const rise = idiv(min(beat, 80 - beat), 16);
    for (let dx = -14; dx <= 14; ++dx) {
      const y = 36 - rise - idiv(dx * dx, 48);
      for (let dy = 0; dy < 3; ++dy) {
        this.set(this.left.x + dx, y + dy, true);
        this.set(this.right.x + dx, y + dy, true);
      }
    }
    if (beat < 64) {
      const x = 107 + idiv(beat, 16);
      const y = 20 - idiv(beat, 8);
      for (let i = 0; i < 6; ++i) {
        this.set(x + i, y, true);
        this.set(x + 5 - i, y + i, true);
        this.set(x + i, y + 5, true);
      }
    }
    this.face();
  }

  home(gaze) {
    this.reset();
    this.clear();
    for (let dx = -14; dx <= 14; ++dx) {
      const y = 23 + idiv(Math.abs(dx) * 3, 4);
      this.dot(this.left.x + gaze + dx, y);
      this.dot(this.right.x + gaze + dx, y);
    }
    this.face();
  }

  squeeze(sway) {
    this.reset();
    this.clear();
    for (let side = -1; side <= 1; side += 2) {
      const x = (side < 0 ? this.left.x : this.right.x) + 2 * sway;
      const y = OLED_H / 2 + 2 * side * sway;
      for (let i = 0; i <= 22; ++i) {
        const px = x + side * (i - 11);
        this.dot(px, y + idiv(i, 2));
        this.dot(px, y - idiv(i, 2));
      }
    }
    this.face();
  }

  grumpy(gaze) {
    this.reset();
    this.setHeight(32, 2);
    this.clear();
    for (let side = -1; side <= 1; side += 2) {
      const eye = { ...(side < 0 ? this.left : this.right) };
      eye.x += gaze;
      this.drawEye(eye);
      for (let i = 0; i < eye.width; ++i) {
        const x = eye.x - idiv(eye.width, 2) + i;
        const inward = side < 0 ? i : eye.width - 1 - i;
        for (let y = 0; y < 3 + idiv(inward, 3); ++y) {
          this.set(x, eye.y - idiv(eye.height, 2) + y, false);
        }
      }
    }
    this.face();
  }

  uwu(frame) {
    this.reset();
    this.clear();
    const bob = idiv(frame, 10) % 2;
    for (let side = -1; side <= 1; side += 2) {
      const cx = side < 0 ? this.left.x : this.right.x;
      const top = 16 + bob, bottom = 30 + bob, radius = 11;
      for (let y = top; y <= bottom; ++y) {
        this.dot(cx - radius, y);
        this.dot(cx + radius, y);
      }
      for (let dx = -radius; dx <= radius; ++dx) {
        let dy = 0;
        while ((dy + 1) * (dy + 1) + dx * dx <= radius * radius) ++dy;
        this.dot(cx + dx, bottom + dy);
      }
    }
    const mx = OLED_W / 2, my = 44 + bob;
    for (let i = 0; i <= 5; ++i) {
      for (let t = 0; t < 2; ++t) {
        this.set(mx - 10 + i, my + i + t, true);
        this.set(mx - i, my + i + t, true);
        this.set(mx + i, my + i + t, true);
        this.set(mx + 10 - i, my + i + t, true);
      }
    }
    this.face();
  }
}

// Each expression as the robot shows it, driven by a 20 Hz frame count
// (the robot redraws its eyes at 20 Hz). "Awake" blinks for 100 ms every
// 3.6 s and glances 12 pixels toward a turn, 3 pixels per frame.
function awakeGaze(frame) {
  const beat = frame % 160;  // Turn left, settle, turn right, settle.
  const target = beat >= 40 && beat < 70 ? -12 : beat >= 110 && beat < 140 ? 12 : 0;
  return target;
}

const EXPRESSIONS = {
  awake: (e, f) => {
    e.gaze ??= 0;
    const target = awakeGaze(f);
    e.gaze += e.gaze < target ? 3 : e.gaze > target ? -3 : 0;
    e.status(f % 72 < 2 ? 4 : 40, e.gaze);
  },
  armed: (e) => e.status(20, 0),
  steady: (e, f) => e.steady(STILL_EYE_HEIGHT, f),
  idle: (e, f) => e.idle(40, f),
  uwu: (e, f) => e.uwu(f),
  sleep: (e, f) => e.sleep(f, true),
  squeeze: (e, f) => e.squeeze(idiv(f, 3) % 2 ? 1 : -1),
  grumpy: (e) => e.grumpy(0),
  home: (e) => e.home(0),
  fault: (e) => e.status(2, 0),
};

// One shared 20 Hz clock drives every canvas with a data-face attribute, and
// pauses canvases that are off screen. Reduced motion shows a single frame.
function startEyes() {
  const reduce = window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  const screens = [];
  for (const canvas of document.querySelectorAll("canvas[data-face]")) {
    const eyes = new OledEyes(canvas);
    const screen = { canvas, eyes, frame: 0, visible: true };
    screens.push(screen);
    draw(screen);
  }

  function draw(screen) {
    const name = screen.canvas.dataset.face;
    (EXPRESSIONS[name] || EXPRESSIONS.awake)(screen.eyes, screen.frame);
  }

  if (reduce) return;

  if ("IntersectionObserver" in window) {
    const observer = new IntersectionObserver((entries) => {
      for (const entry of entries) {
        const screen = screens.find((s) => s.canvas === entry.target);
        if (screen) screen.visible = entry.isIntersecting;
      }
    });
    screens.forEach((s) => observer.observe(s.canvas));
  }

  setInterval(() => {
    for (const screen of screens) {
      if (!screen.visible) continue;
      ++screen.frame;
      draw(screen);
    }
  }, 50);
}

window.OledEyes = OledEyes;
window.addEventListener("DOMContentLoaded", startEyes);
