/* moe_sim.js -- MoE Pong in the browser, with the real trained model.
 *
 * Embedding (classic script, no build step, no dependencies):
 *   <script src="sim/moe_sim.js"></script>
 *   <script>MoESim.mount(document.getElementById('c'), document.getElementById('p'));</script>
 * The weights (moe_weights.js, next to this file) are loaded automatically if
 * the page has not already loaded them.
 *
 * What is ported, and from where:
 *   physics   ml/pongml/physics.py advance()/spawn() with pico_physics()
 *             (ml/pongml/split/config.py) = Spencer's pi4/pong_ethernet.c @ 53405c5:
 *             1280x480 field made of two 640 px screens, 10 px ball, paddle 80x6
 *             10 px from each edge, MAX_OFFSET 44, serve +-3 / +-1 px/frame at the
 *             centre of the screen that missed, 17/16 speed-up on every bounce,
 *             12 px/frame cap, Q.5 positions and Q.11 velocities in integers.
 *   game loop ml/pongml/split/env.py Arena.step(): AI paddle moves (the move
 *             decided last frame), then the left paddle, then the ball.
 *   inputs    ml/c/moe_input.c (4-frame ball history + human paddle; AI paddle
 *             enters after the trunk).
 *   model     ml/c/moe.c (trunk -> router B with hysteresis -> expert -> head),
 *             evaluated in float32 (Math.fround after every operation).
 */
(function (global) {
  'use strict';

  var f32 = Math.fround;

  /* ------------------------------------------------------------------ */
  /* Physics (integers: positions Q.5, velocities Q.11)                  */
  /* ------------------------------------------------------------------ */
  var P = {
    W: 1280, H: 480, BALL: 10, PAD_H: 80, PAD_W: 6, PAD_X: 10,
    SPEED_NUM: 17, SPEED_DEN: 16, MAX_SPEED: 24576,
    SERVE_VX: 6144, SERVE_VY: 2048, MIN_HIT_VX: 0,
    FAST: 192, SLOW: 48            /* AI moves, Q.5 px/frame (6 and 1.5 px) */
  };
  P.MAX_OFFSET = P.PAD_H / 2 + P.BALL / 2 - 1;                 /* 44 */
  var G = {
    yMin: 1 << 5,
    yMax: (P.H - 1 - P.BALL) << 5,
    xMax: (P.W - 1 - P.BALL) << 5,
    lFace: (P.PAD_X + P.PAD_W) << 5,
    rFace: (P.W - P.PAD_X - P.PAD_W - P.BALL) << 5,
    seam: (P.W / 2) << 5,
    seamL: (P.W / 2 - P.BALL) << 5,
    edgeL: 1 << 5,
    serveX: [(P.W / 4) << 5, (3 * P.W / 4) << 5],
    serveY: (P.H / 2) << 5,
    padMin: 1, padMax: P.H - 1 - P.PAD_H
  };

  function cdiv(a, d) { return a >= 0 ? Math.floor(a / d) : -Math.floor(-a / d); }
  function clamp(v, lo, hi) { return v < lo ? lo : v > hi ? hi : v; }
  function velStep(v) { return (v + 32) >> 6; }
  function boost(v) { return clamp(cdiv(v * P.SPEED_NUM, P.SPEED_DEN), -P.MAX_SPEED, P.MAX_SPEED); }
  function speedUp(b) { b.vx = boost(b.vx); b.vy = boost(b.vy); }
  function overlap(y, padTop) {
    var top = y >> 5;
    return top + P.BALL > padTop && top < padTop + P.PAD_H;
  }
  /* physics.apply_hit_angle, "replace" mode (vx already flipped) */
  function hitAngle(b, padTop) {
    var off = clamp(((b.y >> 5) + P.BALL / 2) - (padTop + P.PAD_H / 2), -P.MAX_OFFSET, P.MAX_OFFSET);
    var avx = Math.max(Math.abs(b.vx), P.MIN_HIT_VX);
    b.vx = b.vx >= 0 ? avx : -avx;
    b.vy = cdiv(avx * off, P.MAX_OFFSET);
  }

  /* One frame of physics.advance(). b = {x, y, vx, vy} is changed in place.
   * left: 'paddle' | 'wall';  right: 'paddle' | 'stop' (prediction mode).
   * Returns events {wall, leftHit, rightHit, leftOut, rightOut, rightCross}. */
  function advance(b, huY, aiY, left, right) {
    var oldX = b.x, ev = { wall: false, leftHit: false, rightHit: false,
                           leftOut: false, rightOut: false, rightCross: false };
    b.vx = clamp(b.vx, -P.MAX_SPEED, P.MAX_SPEED);
    b.vy = clamp(b.vy, -P.MAX_SPEED, P.MAX_SPEED);
    b.x += velStep(b.vx);
    b.y += velStep(b.vy);
    if (b.y < G.yMin && b.vy < 0) { b.y = G.yMin; b.vy = -b.vy; speedUp(b); ev.wall = true; }
    if (b.y > G.yMax && b.vy > 0) { b.y = G.yMax; b.vy = -b.vy; speedUp(b); ev.wall = true; }
    /* right (AI) paddle; the face counts inclusively */
    var cross = b.vx > 0 && oldX <= G.rFace && b.x >= G.rFace;
    if (right === 'stop') {
      ev.rightCross = cross;
    } else {
      if (cross && overlap(b.y, aiY)) {
        b.x = G.rFace; b.vx = -b.vx; hitAngle(b, aiY); speedUp(b); ev.rightHit = true;
      }
      ev.rightOut = b.x > G.xMax && b.vx > 0;
    }
    /* left (human) paddle */
    cross = b.vx < 0 && oldX >= G.lFace && b.x <= G.lFace;
    if (cross && (left === 'wall' || overlap(b.y, huY))) {
      b.x = G.lFace; b.vx = -b.vx;
      if (left === 'paddle') hitAngle(b, huY);
      speedUp(b); ev.leftHit = true;
    }
    if (left === 'paddle') ev.leftOut = b.x < G.edgeL && b.vx < 0;
    /* screen handover at the seam (the UDP hand-off on the hardware) */
    if (b.vx > 0 && oldX <= G.seamL && b.x > G.seamL) b.x = G.seam;
    else if (b.vx < 0 && oldX >= G.seam && b.x < G.seam) b.x = G.seamL;
    return ev;
  }

  /* pong_ethernet spawnBall() on the screen that missed (side 0 left, 1 right) */
  function spawn(side, rnd) {
    return { x: G.serveX[side], y: G.serveY,
             vx: rnd() < 0.5 ? P.SERVE_VX : -P.SERVE_VX,
             vy: rnd() < 0.5 ? P.SERVE_VY : -P.SERVE_VY };
  }

  /* physics.predict_arrival(side="right"): wall bounces before the ball
   * reaches the AI paddle face, with the human side treated as a flat wall. */
  function bouncesLeft(ball) {
    if (ball.vx <= 0) return -1;
    var b = { x: ball.x, y: ball.y, vx: ball.vx, vy: ball.vy }, n = 0;
    for (var t = 0; t < 3000; t++) {
      var ev = advance(b, 0, 0, 'wall', 'stop');
      if (ev.wall) n++;
      if (ev.rightCross) return { bounces: n, frames: t + 1, y: b.y >> 5 };
    }
    return -1;
  }

  /* ------------------------------------------------------------------ */
  /* Model (port of ml/c/moe.c, float32)                                 */
  /* ------------------------------------------------------------------ */
  function Model(Wsrc) {
    var c = Wsrc.consts, w = {};
    for (var k in Wsrc) if (k !== 'consts') w[k] = new Float32Array(Wsrc[k].data);
    this.w = w;
    this.IN = c.MOE_IN; this.T1 = c.MOE_T1; this.H = c.MOE_H; this.R_IN = c.MOE_R_IN;
    this.R_HID = c.MOE_R_HID; this.N_EXP = c.MOE_N_EXP; this.E_HID = c.MOE_E_HID;
    this.N_MOVES = c.MOE_N_MOVES; this.HYST = f32(c.MOE_HYSTERESIS);
    this.FIELD_W = c.MOE_FIELD_W; this.FIELD_H = c.MOE_FIELD_H;
    this.PADDLE_H = c.MOE_PADDLE_H; this.MAX_SPEED = c.MOE_MAX_SPEED_Q11;
    if (c.MOE_BALL !== P.BALL || c.MOE_MAX_SPEED_Q11 !== P.MAX_SPEED ||
        c.MOE_MOVE_FAST_Q5 !== P.FAST || c.MOE_MOVE_SLOW_Q5 !== P.SLOW)
      throw new Error('moe_weights.js was trained on different physics');
  }

  /* y = W x + b, W row-major [nOut][nIn] starting at offset wo / bo */
  function linear(W, wo, B, bo, x, nIn, nOut, relu) {
    var y = new Float32Array(nOut);
    for (var o = 0; o < nOut; o++) {
      var s = B[bo + o], r = wo + o * nIn;
      for (var i = 0; i < nIn; i++) s = f32(s + f32(W[r + i] * x[i]));
      y[o] = (relu && s < 0) ? 0 : s;
    }
    return y;
  }
  function argmax(v) {
    var best = 0;
    for (var i = 1; i < v.length; i++) if (v[i] > v[best]) best = i;
    return best;
  }

  Model.prototype.trunk = function (obs) {
    var w = this.w;
    var t1 = linear(w.moe_t1_w, 0, w.moe_t1_b, 0, obs, this.IN, this.T1, true);
    var h = linear(w.moe_t2_w, 0, w.moe_t2_b, 0, t1, this.T1, this.H, true);
    var aux = linear(w.moe_aux_w, 0, w.moe_aux_b, 0, h, this.H, 2, false);
    return { h: h, aux: aux };
  };
  /* router B: |y_u - centre| / H and "ball moving toward the AI" */
  Model.prototype.route = function (aux, obs, cur) {
    var w = this.w, feat = new Float32Array([Math.abs(aux[0]), obs[2] > 0 ? 1 : 0]);
    var hid = linear(w.moe_r1_w, 0, w.moe_r1_b, 0, feat, this.R_IN, this.R_HID, true);
    var logit = linear(w.moe_r2_w, 0, w.moe_r2_b, 0, hid, this.R_HID, this.N_EXP, false);
    var mx = logit[argmax(logit)], sum = 0, p = new Float32Array(this.N_EXP), k;
    for (k = 0; k < this.N_EXP; k++) { p[k] = f32(Math.exp(f32(logit[k] - mx))); sum = f32(sum + p[k]); }
    for (k = 0; k < this.N_EXP; k++) p[k] = f32(p[k] / sum);
    var best = argmax(p);
    var pick = (cur < 0 || f32(p[best] - p[cur]) > this.HYST) ? best : cur;
    return { expert: pick, probs: p };
  };
  Model.prototype.expert = function (k, h, paddle) {
    var w = this.w, n = this.H + 1, x = new Float32Array(n);
    x.set(h); x[this.H] = paddle;
    var hid = linear(w.moe_e1_w, k * this.E_HID * n, w.moe_e1_b, k * this.E_HID, x, n, this.E_HID, true);
    return linear(w.moe_e2_w, k * this.H * this.E_HID, w.moe_e2_b, k * this.H, hid, this.E_HID, this.H, false);
  };
  Model.prototype.head = function (h, eOut, paddle) {
    var w = this.w, x = new Float32Array(this.H + 1);
    for (var i = 0; i < this.H; i++) x[i] = f32(h[i] + eOut[i]);
    x[this.H] = paddle;
    var s = linear(w.moe_head_w, 0, w.moe_head_b, 0, x, this.H + 1, this.N_MOVES, false);
    return { move: argmax(s), scores: s };
  };
  /* moe_step: whole chain on one board */
  Model.prototype.step = function (obs, paddle, cur) {
    var t = this.trunk(obs), r = this.route(t.aux, obs, cur);
    var e = this.expert(r.expert, t.h, paddle), hd = this.head(t.h, e, paddle);
    return { expert: r.expert, probs: r.probs, move: hd.move, scores: hd.scores, aux: t.aux };
  };

  /* port of ml/c/moe_input.c */
  function Input(model) { this.m = model; this.n = (model.IN - 1) / 4; this.hist = []; this.started = false; }
  Input.prototype.push = function (x, y, vx, vy, serve) {
    var m = this.m;
    var f = [f32(x / (m.FIELD_W << 5)), f32(y / (m.FIELD_H << 5)),
             f32(vx / m.MAX_SPEED), f32(vy / m.MAX_SPEED)];
    if (serve || !this.started) {
      this.hist = [];
      for (var t = 0; t < this.n; t++) this.hist.push(f.slice());
      this.started = true;
      return;
    }
    this.hist.pop();
    this.hist.unshift(f);
  };
  Input.prototype.obs = function (humanTopPx) {
    var o = new Float32Array(this.m.IN);
    for (var t = 0; t < this.n; t++) for (var k = 0; k < 4; k++) o[4 * t + k] = this.hist[t][k];
    o[this.m.IN - 1] = f32((humanTopPx + this.m.PADDLE_H / 2) / this.m.FIELD_H);
    return o;
  };
  Input.prototype.paddle = function (aiTopPx) {
    return f32((aiTopPx + this.m.PADDLE_H / 2) / this.m.FIELD_H);
  };

  /* ------------------------------------------------------------------ */
  /* Scripted left paddle (stands in for the human)                      */
  /* Like env.py AimingHuman: sees the ball a few frames late, moves with */
  /* a speed limit through a low-pass filter, and aims at an offset. Now */
  /* and then it misjudges a ball badly, so points do get scored.        */
  /* ------------------------------------------------------------------ */
  function mulberry32(a) {
    return function () {
      a = (a + 0x6D2B79F5) | 0;
      var t = Math.imul(a ^ (a >>> 15), 1 | a);
      t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }
  function Opponent(rnd) { this.rnd = rnd; this.buf = []; this.y = (P.H - P.PAD_H) / 2; this.newRally(); }
  Opponent.prototype.newRally = function () {
    var r = this.rnd;
    this.lag = 2 + Math.floor(r() * 6);              /* 2..7 frames late */
    this.speed = 5 + Math.floor(r() * 6);            /* 5..10 px/frame */
    this.offset = Math.round((r() * 2 - 1) * 30);    /* aim within +-30 px */
    if (r() < 0.12)                                  /* misjudges this one */
      this.offset = (r() < 0.5 ? -1 : 1) * (52 + Math.floor(r() * 20));
  };
  Opponent.prototype.update = function (ball) {
    var cy = (ball.y >> 5) + P.BALL / 2;
    this.buf.unshift(cy);
    if (this.buf.length > 16) this.buf.pop();
    var seen = this.buf[Math.min(this.lag, this.buf.length - 1)];
    var tc = ball.vx < 0 ? seen - this.offset : P.H / 2;
    var move = clamp((tc - P.PAD_H / 2 - this.y) >> 2, -this.speed, this.speed);
    this.y = clamp(this.y + move, G.padMin, G.padMax);
    return this.y;
  };

  /* ------------------------------------------------------------------ */
  /* Game: env.py Arena.step() order                                     */
  /* ------------------------------------------------------------------ */
  var MOVE_DELTA = [-P.FAST, -P.SLOW, 0, P.SLOW, P.FAST];
  var MOVE_NAME = ['up fast', 'up slow', 'stay', 'down slow', 'down fast'];

  function Game(model, seed) {
    this.m = model;
    this.rnd = mulberry32(seed >>> 0);
    this.opp = new Opponent(this.rnd);
    this.input = new Input(model);
    var mid = (P.H - P.PAD_H) / 2;
    this.aiQ = mid << 5; this.huY = mid;
    this.ball = spawn(this.rnd() < 0.5 ? 0 : 1, this.rnd);
    this.input.push(this.ball.x, this.ball.y, this.ball.vx, this.ball.vy, true);
    this.pending = 2; this.cur = -1;
    this.score = { human: 0, ai: 0 };
    this.out = null; this.frame = 0;
    this.player = null; this.lastInput = -1e9;   /* visitor's paddle target (top px), if playing */
  }
  var PLAYER_SPEED = 20;        /* px per frame the visitor's paddle can move */
  var PLAYER_IDLE = 300;        /* frames (5 s) without input before the scripted player takes over */
  Game.prototype.setPlayer = function (topPx) {
    this.player = clamp(Math.round(topPx), G.padMin, G.padMax);
    this.lastInput = this.frame;
  };
  Game.prototype.aiY = function () { return this.aiQ >> 5; };
  Game.prototype.step = function () {
    var b = this.ball;
    /* 1. AI paddle: the move decided last frame */
    this.aiQ = clamp(this.aiQ + MOVE_DELTA[this.pending], G.padMin << 5, G.padMax << 5);
    /* 2. left paddle */
    var oldVx = b.vx;
    if (this.player !== null && this.frame - this.lastInput < PLAYER_IDLE) {
      this.huY = clamp(this.huY + clamp(this.player - this.huY, -PLAYER_SPEED, PLAYER_SPEED), G.padMin, G.padMax);
      this.opp.y = this.huY;
    } else {
      this.player = null;
      this.huY = this.opp.update(b);
    }
    /* 3. ball */
    var ev = advance(b, this.huY, this.aiY(), 'paddle', 'paddle');
    var serve = ev.leftOut || ev.rightOut;
    if (serve) {
      if (ev.leftOut) this.score.ai++; else this.score.human++;
      this.ball = b = spawn(ev.rightOut ? 1 : 0, this.rnd);
    }
    if ((oldVx >= 0 && b.vx < 0) || serve) this.opp.newRally();
    /* 4. model, its move is applied next frame */
    this.input.push(b.x, b.y, b.vx, b.vy, serve);
    var obs = this.input.obs(this.huY);
    var r = this.m.step(obs, this.input.paddle(this.aiY()), this.cur);
    this.cur = r.expert; this.pending = r.move;
    this.out = r; this.frame++;
    return ev;
  };

  /* ------------------------------------------------------------------ */
  /* Drawing and side panel                                              */
  /* ------------------------------------------------------------------ */
  var EXPERT_COL = ['#e0453a', '#e6c229', '#2bc4d6'];
  var EXPERT_ROLE = ['straight shots (0 bounces)', '1-bounce shots', '2-3 bounce shots'];

  function draw(ctx, cw, ch, game) {
    var s = cw / P.W;
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.fillStyle = '#000';
    ctx.fillRect(0, 0, cw, ch);
    ctx.setTransform(s, 0, 0, s, 0, 0);
    /* screen boundary */
    ctx.strokeStyle = 'rgba(255,255,255,0.22)';
    ctx.lineWidth = Math.max(1, 1 / s);
    ctx.setLineDash([8, 10]);
    ctx.beginPath(); ctx.moveTo(P.W / 2, 0); ctx.lineTo(P.W / 2, P.H); ctx.stroke();
    ctx.setLineDash([]);
    /* paddles */
    ctx.fillStyle = '#fff';
    ctx.fillRect(P.PAD_X, game.huY, P.PAD_W, P.PAD_H);
    ctx.fillRect(P.W - P.PAD_X - P.PAD_W, game.aiY(), P.PAD_W, P.PAD_H);
    /* ball, coloured by the expert in charge */
    ctx.fillStyle = game.cur >= 0 ? EXPERT_COL[game.cur] : '#fff';
    ctx.fillRect(game.ball.x >> 5, game.ball.y >> 5, P.BALL, P.BALL);
    /* score */
    ctx.fillStyle = '#fff';
    ctx.font = '28px "Courier New", monospace';
    ctx.textAlign = 'center'; ctx.textBaseline = 'top';
    ctx.fillText(String(game.score.human), P.W / 4, 14);
    ctx.fillText(String(game.score.ai), 3 * P.W / 4, 14);
    ctx.font = '13px "Courier New", monospace';
    ctx.fillStyle = 'rgba(255,255,255,0.55)';
    ctx.fillText(game.player !== null ? 'YOU' : 'HUMAN (scripted)', P.W / 4, 46);
    if (game.player === null) {
      ctx.fillStyle = 'rgba(255,255,255,0.75)';
      ctx.font = '16px "Courier New", monospace';
      ctx.textBaseline = 'bottom';
      ctx.fillText('Move your mouse or finger here to play', P.W / 4, P.H - 16);
    }
    ctx.fillText('AI', 3 * P.W / 4, 46);
  }

  var CSS =
    '.moesim-panel{font-family:"PT Sans",Helvetica,Arial,sans-serif;color:#515151;font-size:15px;line-height:1.45}' +
    '.moesim-panel h4{font-family:"PT Sans",Helvetica,Arial,sans-serif;color:#313131;font-size:1.05em;margin:0 0 .4em;font-weight:700}' +
    '.moesim-row{display:flex;align-items:center;gap:.5em;margin:0 0 .55em}' +
    '.moesim-sw{display:inline-block;width:14px;height:14px;border-radius:2px;flex:none}' +
    '.moesim-exp{color:#313131;font-weight:700}' +
    '.moesim-lbl{color:#9a9a9a;font-size:.85em;text-transform:uppercase;letter-spacing:.04em;margin:.7em 0 .2em}' +
    '.moesim-bar{display:flex;align-items:center;gap:.5em;margin:.15em 0;font-size:.85em}' +
    '.moesim-bar span:first-child{width:1.6em}' +
    '.moesim-track{flex:1;height:4px;background:#eee;border-radius:2px;overflow:hidden}' +
    '.moesim-fill{height:100%;width:0}' +
    '.moesim-bar span:last-child{width:3.2em;text-align:right;font-variant-numeric:tabular-nums}' +
    '.moesim-say{margin:.8em 0;min-height:4.4em}' +
    '.moesim-btns button{font:inherit;font-size:.85em;color:#313131;background:#f9f9f9;border:1px solid #ddd;border-radius:3px;padding:.2em .7em;margin-right:.4em;cursor:pointer}' +
    '.moesim-btns button:hover{background:#eee}';

  function el(tag, cls, text) {
    var e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text != null) e.textContent = text;
    return e;
  }

  function buildPanel(panel) {
    if (!document.getElementById('moesim-css')) {
      var st = el('style'); st.id = 'moesim-css'; st.textContent = CSS;
      document.head.appendChild(st);
    }
    panel.classList.add('moesim-panel');
    panel.textContent = '';
    var u = {};
    panel.appendChild(el('h4', null, 'Expert in charge'));
    var row = el('div', 'moesim-row');
    u.sw = el('span', 'moesim-sw'); u.exp = el('span', 'moesim-exp', '-');
    row.appendChild(u.sw); row.appendChild(u.exp); panel.appendChild(row);
    panel.appendChild(el('div', 'moesim-lbl', 'Bounces left before the AI paddle'));
    u.bounce = el('div', null, '-'); panel.appendChild(u.bounce);
    panel.appendChild(el('div', 'moesim-lbl', 'Router scores'));
    u.bars = [];
    for (var k = 0; k < 3; k++) {
      var b = el('div', 'moesim-bar'), tr = el('div', 'moesim-track'), fi = el('div', 'moesim-fill');
      fi.style.background = EXPERT_COL[k];
      tr.appendChild(fi);
      var v = el('span', null, '0.00');
      b.appendChild(el('span', null, 'E' + k)); b.appendChild(tr); b.appendChild(v);
      panel.appendChild(b);
      u.bars.push({ fill: fi, val: v });
    }
    panel.appendChild(el('div', 'moesim-lbl', 'AI move'));
    u.move = el('div', null, '-'); panel.appendChild(u.move);
    u.say = el('p', 'moesim-say'); panel.appendChild(u.say);
    var btns = el('div', 'moesim-btns');
    u.play = el('button', null, 'Pause'); u.speed = el('button', null, 'Speed: 1x');
    u.play.type = u.speed.type = 'button';
    btns.appendChild(u.play); btns.appendChild(u.speed); panel.appendChild(btns);
    return u;
  }

  function landing(offPx) {
    if (offPx < 60) return 'landing near the centre line';
    if (offPx < 180) return 'landing off centre';
    return 'landing far off centre';
  }

  function updatePanel(u, game) {
    var r = game.out;
    if (!r) return;
    var k = game.cur;
    u.sw.style.background = EXPERT_COL[k];
    u.exp.textContent = 'E' + k + ', ' + EXPERT_ROLE[k];
    var pr = bouncesLeft(game.ball);
    u.bounce.textContent = pr === -1 ? 'none: ball moving away from the AI'
      : pr.bounces + (pr.bounces === 1 ? ' bounce' : ' bounces') + ', arrives in ' + pr.frames + ' frames';
    for (var i = 0; i < 3; i++) {
      u.bars[i].fill.style.width = (100 * r.probs[i]).toFixed(1) + '%';
      u.bars[i].val.textContent = r.probs[i].toFixed(2);
    }
    u.move.textContent = MOVE_NAME[r.move];
    var offPx = Math.abs(r.aux[0]) * P.H;
    var dir = game.ball.vx > 0 ? 'Ball coming at the AI' : 'Ball moving away';
    u.say.textContent = dir + ', ' + landing(offPx) + ' (trunk guesses ' + Math.round(offPx) +
      ' px off): E' + k + ' handles ' + EXPERT_ROLE[k] + '.';
  }

  /* ------------------------------------------------------------------ */
  /* mount                                                               */
  /* ------------------------------------------------------------------ */
  var SCRIPT_DIR = (function () {
    var s = document.currentScript && document.currentScript.src;
    return s ? s.slice(0, s.lastIndexOf('/') + 1) : '';
  })();

  function withWeights(cb) {
    if (global.MOE_WEIGHTS) return cb(global.MOE_WEIGHTS);
    var s = document.createElement('script');
    s.src = SCRIPT_DIR + 'moe_weights.js';
    s.onload = function () { cb(global.MOE_WEIGHTS); };
    s.onerror = function () { throw new Error('MoESim: could not load ' + s.src); };
    document.head.appendChild(s);
  }

  /* MoESim.mount(canvas, panel[, {seed, speed, paused}]) -> controller */
  function mount(canvas, panel, opts) {
    opts = opts || {};
    var ctl = { game: null, paused: !!opts.paused, speed: opts.speed || 1 };
    withWeights(function (W) {
      var game = ctl.game = new Game(new Model(W), opts.seed != null ? opts.seed : (Date.now() & 0x7fffffff));
      var u = panel ? buildPanel(panel) : null;
      var ctx = canvas.getContext('2d'), cw = 0, ch = 0, acc = 0, last = null, visible = true;
      function resize() {
        var dpr = global.devicePixelRatio || 1, w = canvas.clientWidth || canvas.width || 640;
        cw = Math.round(w * dpr); ch = Math.round(cw * P.H / P.W);
        canvas.width = cw; canvas.height = ch;
        canvas.style.height = (ch / dpr) + 'px';
        draw(ctx, cw, ch, game);
      }
      if (u) {
        u.play.onclick = function () { ctl.paused = !ctl.paused; u.play.textContent = ctl.paused ? 'Play' : 'Pause'; };
        u.speed.onclick = function () { ctl.speed = ctl.speed === 1 ? 0.5 : 1; u.speed.textContent = 'Speed: ' + ctl.speed + 'x'; };
        u.play.textContent = ctl.paused ? 'Play' : 'Pause';
        u.speed.textContent = 'Speed: ' + ctl.speed + 'x';
      }
      /* the visitor plays the left paddle: mouse, touch or arrow keys */
      function aim(clientY) {
        var r = canvas.getBoundingClientRect();
        game.setPlayer((clientY - r.top) / r.height * P.H - P.PAD_H / 2);
      }
      canvas.style.touchAction = 'none';
      canvas.tabIndex = 0;
      canvas.addEventListener('pointermove', function (e) { aim(e.clientY); });
      canvas.addEventListener('pointerdown', function (e) { aim(e.clientY); canvas.focus({ preventScroll: true }); });
      var keyDir = 0;
      canvas.addEventListener('keydown', function (e) {
        var k = e.key;
        if (k === 'ArrowUp' || k === 'w' || k === 'W') { keyDir = -1; e.preventDefault(); }
        else if (k === 'ArrowDown' || k === 's' || k === 'S') { keyDir = 1; e.preventDefault(); }
      });
      canvas.addEventListener('keyup', function () { keyDir = 0; });
      canvas.addEventListener('blur', function () { keyDir = 0; });
      ctl.keys = function () {
        if (keyDir) game.setPlayer((game.player !== null ? game.player : game.huY) + keyDir * 12);
      };
      if (global.ResizeObserver) new ResizeObserver(resize).observe(canvas);
      else global.addEventListener('resize', resize);
      if (global.IntersectionObserver)
        new IntersectionObserver(function (es) { visible = es[0].isIntersecting; }).observe(canvas);
      resize();
      /* warm up one frame so the panel has something to show */
      game.step(); draw(ctx, cw, ch, game); if (u) updatePanel(u, game);
      var tick = 0;
      function frame(ts) {
        if (last !== null && !ctl.paused && visible) {
          acc += Math.min(ts - last, 100) * 60 / 1000 * ctl.speed;   /* 60 game frames per second */
          var n = 0;
          while (acc >= 1 && n < 6) { ctl.keys(); game.step(); acc -= 1; n++; }
          if (n) { draw(ctx, cw, ch, game); if (u && (tick++ % 3 === 0)) updatePanel(u, game); }
        }
        last = ts;
        global.requestAnimationFrame(frame);
      }
      global.requestAnimationFrame(frame);
      if (opts.onReady) opts.onReady(ctl);
    });
    return ctl;
  }

  global.MoESim = {
    mount: mount,
    /* internals, exposed for the test page */
    Model: Model, Input: Input, Game: Game, advance: advance, spawn: spawn,
    bouncesLeft: bouncesLeft, P: P, G: G, MOVE_DELTA: MOVE_DELTA,
    _draw: draw
  };
})(typeof window !== 'undefined' ? window : this);
