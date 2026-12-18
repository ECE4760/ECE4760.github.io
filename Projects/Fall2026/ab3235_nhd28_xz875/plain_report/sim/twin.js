var PatPatSim = (function(exports) {
	Object.defineProperty(exports, Symbol.toStringTag, { value: "Module" });
	// ../../workbench-studio-sim/web/src/lib/sim/parts/ssd1306.ts
	const ARGS = {
		32: 1,
		33: 2,
		34: 2,
		129: 1,
		141: 1,
		163: 2,
		168: 1,
		211: 1,
		213: 1,
		217: 1,
		218: 1,
		219: 1,
		38: 6,
		39: 6,
		41: 5,
		42: 5
	};
	var Ssd1306 = class {
		width;
		height;
		pages;
		fb;
		on = false;
		inverted = false;
		contrast = 127;
		mode = 2;
		col = 0;
		page = 0;
		colStart = 0;
		colEnd;
		pageStart = 0;
		pageEnd;
		cmd = [];
		/** Bumps on every change, so a renderer knows when to redraw. */
		version = 0;
		constructor(width = 128, height = 64) {
			this.width = width;
			this.height = height;
			this.pages = height / 8;
			this.fb = new Uint8Array(width * this.pages);
			this.colEnd = width - 1;
			this.pageEnd = this.pages - 1;
		}
		/** One I2C write: a control byte (0x00 commands, 0x40 data; Co bit 0x80 = one byte, then another control). */
		write(bytes) {
			let i = 0;
			while (i < bytes.length) {
				const control = bytes[i++];
				const single = (control & 128) !== 0;
				const data = (control & 64) !== 0;
				const end = single ? Math.min(i + 1, bytes.length) : bytes.length;
				for (; i < end; i++) if (data) this.data(bytes[i]);
				else this.command(bytes[i]);
			}
			this.version++;
		}
		command(b) {
			if (this.cmd.length) {
				this.cmd.push(b);
				if (this.cmd.length - 1 < ARGS[this.cmd[0]]) return;
				this.run(this.cmd);
				this.cmd = [];
				return;
			}
			if (ARGS[b]) {
				this.cmd = [b];
				return;
			}
			this.run([b]);
		}
		run([c, a = 0, b = 0]) {
			if (c === void 0) return;
			if (c === 174) this.on = false;
			else if (c === 175) this.on = true;
			else if (c === 166) this.inverted = false;
			else if (c === 167) this.inverted = true;
			else if (c === 129) this.contrast = a;
			else if (c === 32) this.mode = a & 3;
			else if (c === 33) {
				this.colStart = a % this.width;
				this.colEnd = b % this.width;
				this.col = this.colStart;
			} else if (c === 34) {
				this.pageStart = a % this.pages;
				this.pageEnd = b % this.pages;
				this.page = this.pageStart;
			} else if (c >= 176 && c <= 183) this.page = (c & 7) % this.pages;
			else if (c <= 15) this.col = this.col & 240 | c;
			else if (c >= 16 && c <= 31) this.col = (c & 15) << 4 | this.col & 15;
		}
		data(b) {
			this.fb[this.page * this.width + this.col % this.width] = b;
			if (this.mode === 0) {
				if (++this.col > this.colEnd) {
					this.col = this.colStart;
					if (++this.page > this.pageEnd) this.page = this.pageStart;
				}
			} else if (this.mode === 1) {
				if (++this.page > this.pageEnd) {
					this.page = this.pageStart;
					if (++this.col > this.colEnd) this.col = this.colStart;
				}
			} else this.col = (this.col + 1) % this.width;
		}
		pixel(x, y) {
			return (this.fb[(y >> 3) * this.width + x] >> (y & 7) & 1) === 1 !== this.inverted;
		}
	};
	// ../../workbench-studio-sim/web/src/lib/sim/worlds/patpat/physics.ts
	const DEFAULT_PHYSICS = {
		supplyVolts: 5,
		driverOhms: .36,
		motorOhms: 18.3,
		ratedVolts: 6,
		ratedRpm: 720,
		wheelInertia: 171e-6,
		rotorInertia: 28e-6,
		bodyInertia: .00168,
		gearCoulomb: .00475,
		gearStiction: .0051,
		gearViscous: 28e-6,
		bearingCoulomb: 49e-5,
		bearingStiction: 6e-4,
		bearingViscous: 39e-6,
		runningStiction: .35
	};
	const RPM = 2 * Math.PI / 60;
	var PatPatPhysics = class PatPatPhysics {
		p;
		s = PatPatPhysics.rest();
		ke = 0;
		constructor(p = DEFAULT_PHYSICS) {
			this.p = { ...p };
			this.retune();
		}
		static rest() {
			return {
				body: 0,
				wheel: 0,
				heading: 0,
				wheelAngle: 0,
				bodyStuck: true,
				gearStuck: true,
				volts: 0,
				amps: 0,
				motorTorque: 0
			};
		}
		/** Back-EMF constant from the rated no-load speed: at rated volts the motor's torque just meets the gearbox's friction.
		* When the friction is more than that speed allows (the fitted constants are), the constant that gives the most
		* speed instead: about 610 rpm on 6 V with the defaults. */
		retune() {
			const { ratedVolts: v, gearCoulomb: c, gearViscous: b } = this.p;
			const r = this.p.motorOhms + this.p.driverOhms;
			const w = this.p.ratedRpm * RPM;
			const disc = v * v - 4 * w * r * (c + b * w);
			this.ke = disc > 0 ? (v + Math.sqrt(disc)) / (2 * w) : v / (2 * w);
		}
		get backEmfConstant() {
			return this.ke;
		}
		reset() {
			this.s = PatPatPhysics.rest();
		}
		/**
		* One step. `drive` is the signed duty the bridge applies (IN1 duty - IN2 duty, -1..1); `awake` is the DRV8833's
		* EEP pin. `dt` should stay at or under 0.5 ms.
		*/
		step(drive, awake, dt) {
			const s = this.s;
			const p = this.p;
			const rel = s.wheel - s.body;
			const emf = this.ke * rel;
			const r = p.motorOhms + p.driverOhms;
			const v = awake ? Math.max(-1, Math.min(1, drive)) * p.supplyVolts : 0;
			let amps = 0;
			if (v > 0) amps = Math.max(0, (v - emf) / r);
			else if (v < 0) amps = Math.min(0, (v - emf) / r);
			s.volts = amps !== 0 ? v : emf;
			s.amps = amps;
			const motor = this.ke * amps;
			s.motorTorque = motor;
			const jw = p.wheelInertia + p.rotorInertia;
			let gear;
			if (s.gearStuck) {
				if (Math.abs(motor) > p.gearStiction) s.gearStuck = false;
			}
			if (s.gearStuck) gear = 0;
			else gear = motor - friction(rel, p.gearCoulomb, p.gearViscous);
			if (s.gearStuck) {
				const j = jw + p.bodyInertia;
				this.bearing(0, j, dt, true);
				s.wheel = s.body;
			} else {
				const relBefore = rel;
				s.wheel += gear / jw * dt;
				this.bearing(-gear, p.bodyInertia, dt, false);
				const relAfter = s.wheel - s.body;
				if (relBefore !== 0 && Math.sign(relAfter) !== Math.sign(relBefore) && Math.abs(motor) <= p.gearCoulomb) {
					s.wheel = s.body = (jw * s.wheel + p.bodyInertia * s.body) / (jw + p.bodyInertia);
					s.gearStuck = true;
				}
			}
			s.heading += s.body * dt;
			s.wheelAngle += (s.wheel - s.body) * dt;
		}
		/** The body against the bearings, pushed by `torque` (the pair's inertia `j` when the gearbox is held). */
		bearing(torque, j, dt, pair) {
			const s = this.s;
			const p = this.p;
			if (s.bodyStuck) {
				const grip = s.gearStuck ? p.bearingStiction : p.bearingCoulomb + p.runningStiction * (p.bearingStiction - p.bearingCoulomb);
				if (Math.abs(torque) > grip) s.bodyStuck = false;
				else {
					s.body = 0;
					return;
				}
			}
			const before = s.body;
			s.body += (torque - friction(s.body, p.bearingCoulomb, p.bearingViscous)) / j * dt;
			if (before !== 0 && Math.sign(s.body) !== Math.sign(before) && Math.abs(torque) <= p.bearingCoulomb) {
				s.body = 0;
				s.bodyStuck = true;
			}
			if (pair) s.wheel = s.body;
		}
	};
	const friction = (speed, coulomb, viscous) => (speed === 0 ? 0 : Math.sign(speed) * coulomb) + viscous * speed;
	// ../../workbench-studio-sim/web/src/lib/sim/worlds/patpat/world.ts
	/** The light-direction fit from the ground station's Calibration tab (ground/calibration.json, 2026-12-11). */
	const LIGHT_MODEL = {
		alpha: 56.75,
		n: 1.5,
		k: .8422,
		phi0: 4.15
	};
	/** Its angle table, as the station sends it on connect (`suncal room 0 3 20`, `suncal t ...`, `suncal on`). */
	const SUNCAL = {
		room: [0, 3],
		min: 20,
		ang: [
			-25,
			-24.8,
			-20.4,
			-19.3,
			-18,
			-16.7,
			-15.5,
			-14.4,
			-13.7,
			-13,
			-12.3,
			-11.3,
			-10,
			-7.8,
			-5.3,
			-3.9,
			-3.1,
			-2.5,
			-1.7,
			-.4,
			2,
			4.9,
			6.6,
			7.9,
			8.9,
			10,
			10.9,
			11.7,
			12.4,
			13.2,
			14.2,
			15.5,
			17.1,
			19,
			20.8,
			22.6,
			25,
			29.5,
			34,
			50.6,
			50.6
		]
	};
	/** What the ground station sends when it connects: the saved calibration, then the light table. */
	function connectBurst(cal = {}) {
		const lines = Object.entries(cal).map(([k, v]) => `set ${k} ${v.toFixed(5)}`);
		lines.push(`suncal room ${SUNCAL.room[0]} ${SUNCAL.room[1]} ${SUNCAL.min}`);
		for (let i = 0; i < SUNCAL.ang.length; i += 10) lines.push(`suncal t ${i} ${SUNCAL.ang.slice(i, i + 10).map((a) => a.toFixed(1)).join(" ")}`);
		lines.push("suncal on");
		return lines;
	}
	const BUS0 = 0;
	const BUS1 = 1;
	const MPU = 104;
	const OLED = 60;
	const BH_LEFT = 35;
	const BH_RIGHT = 92;
	const PIN = {
		in1: 2,
		in2: 3,
		eep: 5,
		fault: 6,
		touch: 9,
		servoR: 12,
		servoL: 13
	};
	const ADC_WING_RIGHT = 1;
	const ADC_WING_LEFT = 2;
	const DEG = Math.PI / 180;
	/** A solar cell's open-circuit volts against its light (in bench room-light units), each wing on its own: through
	* the panel sweep on 2026-12-11 (dim room, room, room + flashlight), straight lines in log light between them. */
	const WING_CURVE = [
		[
			0,
			0,
			0
		],
		[
			.02,
			420,
			260
		],
		[
			.45,
			1763,
			1137
		],
		[
			1,
			2487,
			1730
		],
		[
			3.5,
			2584,
			1992
		],
		[
			40,
			2950,
			2600
		]
	];
	var PatPatWorld = class {
		physics;
		room = {
			lux: [40, 47],
			wingLight: 1
		};
		lamp = {
			on: false,
			bearing: 0,
			elevation: 0,
			lux: 115
		};
		touched = false;
		/** -1: the right front sensor (0x5C) looks to + bearings, the left one (0x23) to - bearings. */
		lightHand = -1;
		/** Where the gyro reads zero, deg/s (the firmware's `calgyro` takes it off at start-up), and how fast that wanders. */
		gyroBias = .35;
		gyroDrift = .04;
		gyroNoise = .031;
		/** The MPU-6050 reads 7% low on this board: the firmware's GYRO_SCALE 1.0764 makes up for it. */
		gyroGain = 1 / 1.0764;
		wing = {
			deg: [0, 0],
			limp: [true, true]
		};
		/** MG90S unloaded, 4.8 V: 60 deg in 0.1 s. */
		servoRate = 600;
		mem = null;
		gpio = 0;
		pwm = 0;
		t = 0;
		oled;
		random;
		mpu = /* @__PURE__ */ new Uint8Array(128);
		mpuReg = 0;
		gyroOut = 0;
		gyroWander = 0;
		nextSample = 0;
		bh = [{
			on: false,
			mode: 0,
			count: 0,
			next: 0
		}, {
			on: false,
			mode: 0,
			count: 0,
			next: 0
		}];
		constructor(o) {
			this.physics = o.physics;
			this.oled = o.oled;
			this.random = o.random ?? Math.random;
			this.mpu[117] = 104;
			this.mpu[107] = 64;
		}
		/** After instantiating: where the firmware keeps its pin and PWM tables. */
		attach(memory, gpioTable, pwmTable) {
			this.mem = memory;
			this.gpio = gpioTable;
			this.pwm = pwmTable;
		}
		/** The wasm imports this world answers. */
		imports() {
			return {
				sim_world: (tUs) => this.step(tUs * 1e-6),
				sim_i2c_write: (bus, addr, ptr, len) => this.i2cWrite(bus, addr, this.bytes(ptr, len)),
				sim_i2c_read: (bus, addr, ptr, len) => this.i2cRead(bus, addr, this.bytes(ptr, len)),
				sim_adc: (ch) => this.adc(ch),
				sim_gpio_in: (g) => this.gpioIn(g)
			};
		}
		get time() {
			return this.t;
		}
		/** Signed duty on the motor (+ = IN1), and whether the DRV8833 is awake. */
		drive() {
			return {
				duty: this.duty(PIN.in1) - this.duty(PIN.in2),
				awake: this.out(PIN.eep)
			};
		}
		/** Pulse width on a servo pin, µs (0: no pulses, the servo goes limp). */
		servoPulse(pin) {
			const slice = pin >> 1 & 7, s = this.slice(slice);
			if (!s || !s.enabled || this.func(pin) !== 4) return 0;
			const ticksPerUs = 150 / (s.div || 1);
			return s.level[pin & 1] / ticksPerUs;
		}
		/** Raw lux on each front sensor now (left, right), before the firmware's gains. */
		frontLux() {
			const phi = this.lightHand * (this.lamp.bearing - this.physics.s.heading / DEG);
			const m = LIGHT_MODEL;
			const el = Math.cos(this.lamp.elevation * DEG);
			const lit = this.lamp.on ? this.lamp.lux * el : 0;
			const left = Math.max(0, Math.cos((wrap(phi) - m.phi0 - m.alpha) * DEG)) ** m.n;
			const right = m.k * Math.max(0, Math.cos((wrap(phi) - m.phi0 + m.alpha) * DEG)) ** m.n;
			return [this.room.lux[0] + lit * left, this.room.lux[1] + lit * right];
		}
		/** Each wing cell's volts, mV (right, left). */
		wingMv() {
			const out = [0, 0];
			for (let side = 0; side < 2; side++) {
				const tilt = this.wing.deg[side] * DEG;
				const room = this.room.wingLight * Math.max(.15, Math.cos(tilt + 20 * DEG));
				let lamp = 0;
				if (this.lamp.on) {
					const rel = wrap(this.lamp.bearing - this.physics.s.heading / DEG) * DEG;
					const el = this.lamp.elevation * DEG;
					const cos = Math.cos(rel) * Math.cos(el) * Math.cos(tilt) + Math.sin(el) * Math.sin(tilt);
					lamp = Math.max(0, cos) * (this.lamp.lux / 115) * 2.5;
				}
				out[side] = curve(room + lamp, side);
			}
			return out;
		}
		step(t) {
			const dt = t - this.t;
			if (dt <= 0) return;
			this.t = t;
			const { duty, awake } = this.drive();
			this.physics.step(duty, awake, dt);
			for (let side = 0; side < 2; side++) {
				const us = this.servoPulse(side ? PIN.servoL : PIN.servoR);
				this.wing.limp[side] = us < 400;
				if (us < 400) continue;
				const d = clamp((us - 1500) / 10 * (side ? -1 : 1), -90, 90) - this.wing.deg[side], max = this.servoRate * dt;
				this.wing.deg[side] = this.wing.deg[side] + clamp(d, -max, max);
			}
			const rate = this.physics.s.body / DEG * this.gyroGain;
			this.gyroWander += (this.random() - .5) * this.gyroDrift * .2 * Math.sqrt(dt);
			this.gyroOut += (rate - this.gyroOut) * Math.min(1, dt / .0049);
			if (t >= this.nextSample) {
				this.nextSample = t + .01;
				this.sampleImu();
			}
			for (let i = 0; i < 2; i++) {
				const b = this.bh[i];
				if (b.on && b.mode && t >= b.next) {
					b.next = t + .016;
					const lux = this.frontLux()[i] * (1 + (this.random() - .5) * .02);
					b.count = Math.min(65535, Math.max(0, Math.floor(lux * 1.2 / 4) * 4));
				}
			}
		}
		sampleImu() {
			const noise = (this.random() + this.random() + this.random() - 1.5) * this.gyroNoise * 2;
			const z = -this.gyroOut + this.gyroBias + this.gyroWander + noise;
			const put = (reg, v) => {
				const i = clamp(Math.round(v), -32768, 32767) & 65535;
				this.mpu[reg] = i >> 8;
				this.mpu[reg + 1] = i & 255;
			};
			put(59, 0);
			put(61, 0);
			put(63, -16384);
			put(65, (24 - 36.53) * 340);
			put(67, (this.random() - .5) * 6);
			put(69, (this.random() - .5) * 6);
			put(71, z * 131);
		}
		i2cWrite(bus, addr, data) {
			if (bus === BUS0 && addr === MPU) {
				if (data.length) this.mpuReg = data[0];
				for (let i = 1; i < data.length; i++) this.mpu[this.mpuReg + i - 1 & 127] = data[i];
				return data.length;
			}
			if (bus === BUS0 && addr === OLED) {
				this.oled?.write(data);
				return data.length;
			}
			const b = bus === BUS1 ? addr === BH_LEFT ? this.bh[0] : addr === BH_RIGHT ? this.bh[1] : null : null;
			if (b) {
				for (const op of data) if (op === 0) b.on = false;
				else if (op === 1) b.on = true;
				else if (op === 7) b.count = 0;
				else if ((op & 240) === 16 || (op & 240) === 32) {
					b.mode = op;
					b.next = this.t + ((op & 3) === 3 ? .024 : .18);
				}
				return data.length;
			}
			return -1;
		}
		i2cRead(bus, addr, out) {
			if (bus === BUS0 && addr === MPU) {
				for (let i = 0; i < out.length; i++) out[i] = this.mpu[this.mpuReg + i & 127];
				this.mpuReg = this.mpuReg + out.length & 127;
				return out.length;
			}
			if (bus === BUS0 && addr === OLED) {
				out.fill(0);
				return out.length;
			}
			const b = bus === BUS1 ? addr === BH_LEFT ? this.bh[0] : addr === BH_RIGHT ? this.bh[1] : null : null;
			if (b) {
				out[0] = b.count >> 8;
				if (out.length > 1) out[1] = b.count & 255;
				return out.length;
			}
			return -1;
		}
		adc(ch) {
			const counts = (ch === ADC_WING_RIGHT ? this.wingMv()[0] : ch === ADC_WING_LEFT ? this.wingMv()[1] : 0) / 3300 * 4096 + (this.random() - .5) * 6;
			return clamp(Math.round(counts), 0, 4095);
		}
		gpioIn(g) {
			if (g === PIN.touch) return this.touched ? 1 : 0;
			if (g === PIN.fault) return 1;
			return -1;
		}
		bytes(ptr, len) {
			return new Uint8Array(this.mem.buffer, ptr, len);
		}
		func(pin) {
			return this.mem ? new Uint8Array(this.mem.buffer, this.gpio + pin * 4, 4)[0] : 31;
		}
		out(pin) {
			if (!this.mem) return false;
			const g = new Uint8Array(this.mem.buffer, this.gpio + pin * 4, 4);
			return g[0] === 5 && g[1] === 1 && g[2] === 1;
		}
		slice(n) {
			if (!this.mem) return null;
			const u = new Uint32Array(this.mem.buffer, this.pwm + n * 24, 5);
			const f = new Float32Array(this.mem.buffer, this.pwm + n * 24 + 20, 1);
			return {
				enabled: u[0] !== 0,
				top: u[2],
				level: [u[3], u[4]],
				div: f[0]
			};
		}
		duty(pin) {
			const fn = this.func(pin);
			if (fn === 5) return this.out(pin) ? 1 : 0;
			if (fn !== 4) return 0;
			const s = this.slice(pin >> 1 & 7);
			if (!s || !s.enabled) return 0;
			return Math.min(1, s.level[pin & 1] / (s.top + 1));
		}
	};
	function curve(light, side) {
		const c = WING_CURVE;
		if (light <= 0) return 0;
		for (let i = 1; i < c.length; i++) if (light <= c[i][0]) {
			const [a, b] = [c[i - 1], c[i]];
			const f = a[0] > 0 ? Math.log(light / a[0]) / Math.log(b[0] / a[0]) : light / b[0];
			return a[side + 1] + f * (b[side + 1] - a[side + 1]);
		}
		return c[c.length - 1][side + 1];
	}
	const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
	const wrap = (deg) => ((deg + 180) % 360 + 360) % 360 - 180;
	// ../../../../../../private/tmp/claude-501/s/314212823223/scratchpad/site/twin.ts
	const defaultFirmware = "sim/patpat_82b4ab5.wasm";
	/** The bench's settings, as the ground station sends them on connect (ground/calibration.json, saved 2026-12-11). */
	const BENCH_CALIBRATION = {
		wing_amb_r: 2487.1,
		wing_amb_l: 1730.4,
		wing_full_r: 2584.4,
		wing_full_l: 1992.1,
		servo_r_center: 1500,
		servo_r_scale: 10,
		servo_r_sign: 1,
		servo_l_center: 1500,
		servo_l_scale: 10,
		servo_l_sign: -1
	};
	const FIRMWARE_LABEL = "panel v1 (82b4ab5)";
	var PatPatTwin = class PatPatTwin {
		oled = new Ssd1306(128, 64);
		physics;
		world;
		/** Serial lines from the firmware (telemetry and health lines left out), newest last. */
		log = [];
		tele = null;
		history = [];
		/** Simulated seconds per real second. */
		speed = 1;
		running = true;
		error = "";
		firmwareName = FIRMWARE_LABEL;
		exports = null;
		line = "";
		pending = [];
		listeners = /* @__PURE__ */ new Set();
		lastSample = -1;
		constructor(physics) {
			this.physics = new PatPatPhysics({
				...DEFAULT_PHYSICS,
				...physics
			});
			this.world = new PatPatWorld({
				physics: this.physics,
				oled: { write: (b) => this.oled.write(b) }
			});
		}
		/** Loads the firmware (the built-in panel v1 build, or a .wasm from tools/pico_wasm/build.py) and boots it. */
		static async start(physics = {}, wasm, name) {
			const twin = new PatPatTwin(physics);
			const bytes = wasm ?? await (await fetch(defaultFirmware)).arrayBuffer();
			if (name) twin.firmwareName = name;
			await twin.boot(bytes);
			return twin;
		}
		async boot(bytes) {
			const M1 = [
				Math.sin,
				Math.cos,
				Math.tan,
				Math.asin,
				Math.acos,
				Math.atan,
				Math.exp,
				Math.log,
				Math.log10,
				Math.tanh
			];
			const decoder = new TextDecoder();
			const env = {
				...this.world.imports(),
				sim_math1: (op, x) => M1[op](x),
				sim_math2: (op, a, b) => op === 0 ? Math.atan2(a, b) : Math.pow(a, b),
				sim_write: (p, n) => {
					this.line += decoder.decode(new Uint8Array(this.exports.memory.buffer, p, n));
					let i;
					while ((i = this.line.indexOf("\n")) >= 0) {
						this.take(this.line.slice(0, i));
						this.line = this.line.slice(i + 1);
					}
				},
				sim_reboot: () => {
					throw new Error("the firmware asked to reboot");
				}
			};
			const { instance } = await WebAssembly.instantiate(bytes, { env });
			this.exports = instance.exports;
			this.world.attach(this.exports.memory, this.exports.sim_gpio_table(), this.exports.sim_pwm_table());
			this.exports.sim_setup();
			connectBurst(BENCH_CALIBRATION).forEach((cmd, i) => this.send(cmd, 1 + i * .05));
			this.send("tele on 10", 1.6);
		}
		/** Sends a line to the firmware's USB serial, now or at a simulated time. */
		send(cmd, at = 0) {
			this.pending.push({
				at,
				cmd
			});
		}
		/** Runs the firmware forward by `dt` real seconds. */
		advance(dt) {
			if (!this.running || this.error) return;
			const until = this.world.time + Math.min(.1, dt) * this.speed;
			try {
				let guard = 0;
				while (this.world.time < until && guard++ < 400) {
					for (let i = 0; i < this.pending.length; i++) {
						const p = this.pending[i];
						if (p.at > this.world.time) continue;
						for (const c of p.cmd + "\n") this.exports.sim_stdin(c.charCodeAt(0));
						this.pending.splice(i--, 1);
					}
					this.exports.sim_loop();
					this.exports.sim_flush();
					if (this.world.time - this.lastSample >= .05) this.sample();
				}
			} catch (e) {
				this.error = e instanceof Error ? e.message : String(e);
			}
			for (const f of this.listeners) f();
		}
		onChange(f) {
			this.listeners.add(f);
			return () => this.listeners.delete(f);
		}
		sample() {
			this.lastSample = this.world.time;
			const s = this.physics.s;
			const [luxL, luxR] = this.world.frontLux();
			this.history.push({
				t: this.world.time,
				heading: this.tele?.heading ?? 0,
				target: this.tele?.target ?? 0,
				wheel: this.tele?.wheel ?? 0,
				trueWheel: (s.wheel - s.body) * 60 / (2 * Math.PI),
				luxL,
				luxR
			});
			if (this.history.length > 1200) this.history.splice(0, this.history.length - 1200);
		}
		take(text) {
			if (text.startsWith("TEL {")) {
				try {
					this.tele = JSON.parse(text.slice(4));
				} catch {}
				return;
			}
			if (text.startsWith("HEALTH ")) return;
			this.log.push(text);
			if (this.log.length > 400) this.log.splice(0, this.log.length - 400);
		}
	};
	exports.DEFAULT_PHYSICS = DEFAULT_PHYSICS;
	exports.FIRMWARE_LABEL = FIRMWARE_LABEL;
	exports.PatPatTwin = PatPatTwin;
	return exports;
})({});
