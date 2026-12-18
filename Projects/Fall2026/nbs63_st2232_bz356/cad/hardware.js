// Simplified component geometry, in the same millimeter coordinates as the
// transformed STLs (front +Z, top +Y). Positions are estimated from the build.
window.robotHardware = (() => {
  const models = [];
  const metal = "#a7aeb2";
  const dark = "#252a30";
  const gold = "#cdb266";
  const green = "#167650";
  const blue = "#216dbe";
  const red = "#cf3b39";

  function model(id, group, name, anchor, separation, description, build) {
    const materials = new Map();
    function triangles(color, faces) {
      if (!materials.has(color)) materials.set(color, []);
      materials.get(color).push(...faces);
    }
    function box(center, size, color, angle = 0) {
      const points = [-1, 1].flatMap(z => [-1, 1].flatMap(y => [-1, 1].map(x => {
        const a = x * size[0] / 2, b = y * size[1] / 2;
        return [center[0] + a * Math.cos(angle) - b * Math.sin(angle),
                center[1] + a * Math.sin(angle) + b * Math.cos(angle),
                center[2] + z * size[2] / 2];
      })));
      const faces = [[0, 2, 3, 1], [4, 5, 7, 6], [0, 1, 5, 4],
                     [2, 6, 7, 3], [0, 4, 6, 2], [1, 3, 7, 5]];
      triangles(color, faces.flatMap(([a, b, c, d]) => [[points[a], points[b], points[c]], [points[a], points[c], points[d]]]));
    }
    function cylinder(a, b, radius, color, sides = 32) {
      const axis = b.map((v, i) => v - a[i]);
      const length = Math.hypot(...axis);
      if (!length) return;
      const n = axis.map(v => v / length);
      const cross = (u, v) => [u[1]*v[2] - u[2]*v[1], u[2]*v[0] - u[0]*v[2], u[0]*v[1] - u[1]*v[0]];
      const u0 = cross(n, Math.abs(n[1]) > 0.9 ? [1, 0, 0] : [0, 1, 0]);
      const u = u0.map(v => v / Math.hypot(...u0));
      const v = cross(n, u);
      const ring = (center, i) => {
        const t = i * 2 * Math.PI / sides;
        return center.map((p, j) => p + radius * (u[j] * Math.cos(t) + v[j] * Math.sin(t)));
      };
      const faces = [];
      for (let i = 0; i < sides; i++) {
        const p = ring(a, i), q = ring(a, i + 1);
        const r = ring(b, i), s = ring(b, i + 1);
        faces.push([p, q, r], [q, s, r], [a, q, p], [b, r, s]);
      }
      triangles(color, faces);
    }
    function wire(points, color, radius = 0.7) {
      // A rounded interpolating path reduces sharp corners in the wire bundles.
      const path = [points[0]];
      for (let i = 0; i < points.length - 1; i++) {
        const a = points[Math.max(0, i - 1)], b = points[i];
        const c = points[i + 1], d = points[Math.min(points.length - 1, i + 2)];
        for (let j = 1; j <= 5; j++) {
          const t = j / 5;
          path.push(b.map((v, k) => 0.5 * ((2 * v) + (-a[k] + c[k])*t +
            (2*a[k] - 5*v + 4*c[k] - d[k])*t*t + (-a[k] + 3*v - 3*c[k] + d[k])*t*t*t)));
        }
      }
      for (let i = 1; i < path.length; i++) cylinder(path[i - 1], path[i], radius, color, 6);
    }
    build({box, cylinder, wire});
    models.push({id, group, name, anchor, separation, description, materials: [...materials]});
  }

  model("battery", "electronics", "3S LiPo battery", [0, 33, 10], [0, 68, -30],
    "Ceiling-mounted 11.1 V, 2200 mAh Zeee short pack (75 × 34 × 26.5 mm). Battery positive feeds the L298N and buck converter; negative joins common ground.",
    ({box, wire}) => {
      // Ceiling interior is y=47; thin mounting pad fills the remaining gap.
      box([0, 46.65, 10], [30, 0.7, 65], "#333639");
      box([0, 33.05, 10], [34, 26.5, 75], "#252629");
      box([0, 33.05, -27], [34, 26.5, 2], "#a6a7a9");
      box([0, 33.05, 47], [34, 26.5, 2], "#a6a7a9");
      box([0, 33.05, -28.2], [28, 20, 0.5], "#303238");
      box([0, 19.7, 10], [30, 0.4, 69], "#1f4d8e");
      box([0, 19.4, 7], [24, 0.2, 19], "#dce9f4");
      box([0, 19.4, -11], [23, 0.2, 5], "#242a36");
      box([-7, 30, -29], [6, 5, 2], red);
      box([10, 30, -29], [8, 5, 2], "#ecece6");
      // Balance lead and connector are part of the pack, as visible in the photo.
      for (let i = 0; i < 4; i++) wire([[8+i*1.3,30,-29],[17+i*1.3,23,-43],[24+i*1.3,15,-52]],
        [red,"#e7bd32","#e7bd32","#171b20"][i],0.55);
      box([26, 14, -54], [11, 6, 8], "#e6e8e5");
    });

  // The shared perfboard sits on the top compartment floor (top of plate y=-10.35).
  model("pico", "electronics", "Robot Pico and perfboard", [13, -7, -22], [0, 10, -105],
    "The Pico runs the balance controller, handles the wireless glove commands, and is mounted beside the BNO085 on a shared perfboard. It reads the sensors and sends motor PWM on GP16–19.",
    ({box}) => {
      box([0, -9.55, -20], [56, 1.6, 60], "#785d43");
      for (let x=-25.4; x<=25.4; x+=2.54) {
        for (let z=-47.94; z<=7.94; z+=2.54) {
          box([x,-8.7,z],[0.8,0.1,0.8],gold);
        }
      }
      box([13, -5, -22], [21, 1, 51], green);
      box([13, -3, -48], [8, 3, 6], metal);
      box([13, -3, -50.8], [5, 1.6, 0.5], dark);
      box([13, -3.7, -18], [7, 1.5, 7], dark);
      box([17, -3.6, -29], [5, 1.4, 7], "#b6bab8");
      box([13, -4.2, -0.5], [14, 0.5, 8], "#d6b267");
      for (const x of [4.1, 21.9]) {
        box([x, -6.5, -22], [2.2, 3, 50], dark);
        for (let i = 0; i < 20; i++) box([x, -3.7, -46.1 + 2.54*i], [1.3, 2, 1.3], gold);
      }
    });

  model("imu", "electronics", "Adafruit BNO085 IMU", [-13, -7, -10], [0, 10, -105],
    "The BNO085 measures body orientation and angular velocity for the balance controller. It communicates with the Pico over SPI (GP4–7), with control signals on GP20–22.",
    ({box, cylinder}) => {
      box([-13, -7.6, -10], [25.6, 1.6, 22.7], "#323436");
      box([-12, -6, -7], [5.2, 1.6, 3.8], dark);
      box([-15, -6, -13.2], [5.5, 1.3, 5], "#232527");
      for (const z of [-19.5, -0.5]) {
        for (let i = 0; i < 7; i++) {
          cylinder([-20.62+i*2.54,-6.8,z],[-20.62+i*2.54,-6.4,z],0.9,gold,12);
          cylinder([-20.62+i*2.54,-6.4,z],[-20.62+i*2.54,-6.35,z],0.45,dark,12);
        }
        for (const x of [-23, -3]) {
          cylinder([x,-6.8,z],[x,-6.3,z],1.8,gold,20);
          cylinder([x,-6.3,z],[x,-6.25,z],1.15,dark,20);
        }
      }
      for (const x of [-23, -3]) {
        box([x, -5.4, -10], [5.5, 3, 6], "#cbd0d0");
        box([x, -5.1, -12.9], [3.8, 1.6, 0.5], dark);
      }
      for (let i=0; i<5; i++) box([-18+i*2.5,-6.5,-4], [1,0.6,1.6], "#c6ac70");
    });

  model("oled", "electronics", "2.42-inch SSD1309 OLED", [0, 2, 66], [0, 8, 55],
    "The 2.42-inch OLED displays the robot's animated eyes and status. It is mounted behind the large front opening and connects to the Pico via SPI (GP10–14).",
    ({box}) => {
      box([0, 2, 62.8], [61.5, 39.5, 1.6], "#205d99");
      box([0, 2, 65], [59, 33, 2.8], "#171923");
      box([0, 2, 66.5], [55, 27.5, 0.7], "#0a1016");
      for (const x of [-12, 12]) box([x, 3, 67], [16, 12, 0.6], "#a9eaff");
      box([0, -13, 60.5], [18, 5, 4], "#e9e6d9");
    });
  model("tof", "electronics", "VL53L0X range sensor", [0, 37, 65], [0, 45, 48],
    "The time-of-flight sensor measures distance to objects in front of the robot. It communicates over I²C on GP0 (SDA) and GP1 (SCL).",
    ({box}) => {
      box([0, 37, 64], [13, 18, 1.6], "#25272b");
      box([0, 37, 66], [4.5, 2.5, 2.2], "#b1afb0");
      for (const x of [-1.2, 1.2]) box([x, 37, 67.3], [1.5, 1.5, 0.5], dark);
      for (let i=0; i<4; i++) box([-4+i*2.54, 30, 62.5], [1, 1, 2.5], gold);
    });

  model("driver", "electronics", "L298N dual H-bridge", [0, -67, -25], [0, -15, -85],
    "The dual H-bridge supplies bidirectional motor current from the battery, using PWM signals on GP16–19. OUT1/2 drive the left motor and OUT3/4 drive the right.",
    ({box, cylinder}) => {
      box([0, -80, -25], [48, 2, 48], "#bd3534");
      box([0, -75, -22], [22, 7, 21], dark);
      for (let i=0; i<7; i++) box([-10.5+i*3.5, -65, -22], [1.5, 16, 20], "#292b2d");
      for (const x of [-20, 20]) {
        box([x, -75, -28], [8, 8, 15], blue);
        for (const z of [-32, -24]) cylinder([x, -71, z], [x, -70, z], 2, metal, 12);
      }
      box([0, -75, -45], [20, 9, 9], blue);
      for (const x of [-6, 0, 6]) cylinder([x, -70, -45], [x, -69, -45], 2, metal, 12);
      for (let i=0; i<4; i++) box([-6+i*4, -76, -4], [2, 6, 2], gold);
      for (const x of [-15, 15]) cylinder([x, -79, -10], [x, -70, -10], 4, "#303338");
    });
  model("buck", "electronics", "LM2596 buck converter", [43, -73, 3], [60, -12, -40],
    "The LM2596 converts battery voltage to regulated 3.3 V for the IMU, range sensor, OLED and both encoders. It is mounted on the lower compartment floor.",
    ({box, cylinder}) => {
      box([43, -80.2, 3], [23, 1.6, 43], "#1c5690");
      box([40, -75, 8], [13, 9, 13], "#43474a");
      cylinder([40,-70.4,8],[40,-70,8],5.5,"#666a6b",24);
      for (const z of [-12, 18]) {
        cylinder([39, -79.4, z], [39, -69, z], 4.5, metal);
        cylinder([39, -69, z], [39, -68.6, z], 3.7, "#d4d6d3",24);
      }
      box([40, -78, -3], [10, 2.8, 9], dark);
      for (let i=0;i<5;i++) box([35.8+i*2.1,-78.5,2.1],[1.1,1.4,3],metal);
      box([50, -75.6, -4], [6.5, 7.5, 13], "#227bb5");
      cylinder([50,-71.8,-8],[50,-71.1,-8],1.6,gold,16);
      box([50,-71.05,-8],[1.8,0.2,0.4],dark);
      for (const z of [-16, 22]) {
        for (const x of [36,50]) box([x,-79.3,z],[4,0.4,4],gold);
      }
    });

  for (const side of [-1, 1]) {
    const name = side > 0 ? "Left" : "Right";
    const axle = [0, -99, 0];
    // Both gearmotors point outwards, with encoders at their inboard ends.
    model(name.toLowerCase()+"motor", "drivetrain", name+" DC gearmotor", [side*44, axle[1], axle[2]], [side*24, -32, 0],
      name === "Left" ? "The geared DC motor spins the left wheel to balance and steer the robot. Its red lead connects to L298N OUT1 and its white lead to OUT2." : "The geared DC motor spins the right wheel to balance and steer the robot. Its white lead connects to L298N OUT3 and its red lead to OUT4.",
      ({cylinder, box}) => {
        const p = x => [side*x, axle[1], axle[2]];
        cylinder(p(21), p(58), 12, metal);
        cylinder(p(58), p(73), 12.5, "#818a91");
        cylinder(p(73), p(85), 3, metal);
        cylinder(p(20), p(24), 12.5, "#717a82");
        cylinder(p(20), p(21.5), 12.2, "#1d477a");
        box([side*48.15, -87, 0], [25, 4, 24], "#656a6e");
        // Four hole centers in the bottom STL, two on each motor bracket.
        for (const z of [-7.78,7.78]) {
          cylinder([side*48.15,-90,z],[side*48.15,-80,z],1.45,metal,16);
          cylinder([side*48.15,-80.7,z],[side*48.15,-79.2,z],2.6,metal,16);
        }
      });
    model(name.toLowerCase()+"encoder", "drivetrain", name+" quadrature encoder", [side*16, axle[1], axle[2]], [side*14, -44, 0],
      name === "Left" ? "Measures left wheel rotation and direction for the position and speed estimates. Channel A (yellow) connects to GP2 and B (green) to GP3." :
      "Measures right wheel rotation and direction for the position and speed estimates. Channel A (yellow) connects to GP8 and B (green) to GP9.",
      ({cylinder, box}) => {
        const p = x => [side*x, axle[1], axle[2]];
        cylinder(p(17), p(21), 9, green);
        cylinder(p(12), p(17), 7, dark);
        cylinder(p(10), p(12), 5, metal);
        box([side*16, -89, 0], [7, 5, 8], "#e9e9e3");
      });
    model(name.toLowerCase()+"wheel", "drivetrain", name+" wheel", [side*83, axle[1], axle[2]], [side*60, -32, 0],
      "65 mm wheel diameter from robot/config.h. Tire width, hub and tread are approximated from the photo.",
      ({box, cylinder}) => {
        const p = x => [side*x, axle[1], axle[2]];
        cylinder(p(72), p(94), 31.5, "#22272b", 64);
        cylinder(p(71.9), p(94.1), 23, "#2773c3", 48);
        cylinder(p(71.8), p(94.2), 20.5, "#172a43", 48);
        cylinder(p(71.7), p(94.3), 5.6, "#2667ae");
        cylinder(p(71.6),p(94.5),2.6,metal);
        for (let i=0; i<10; i++) {
          const t=i*Math.PI/5;
          // Hub ribs on the outer face.
          const a=[side*94.4, axle[1]+4*Math.cos(t+0.15),4*Math.sin(t+0.15)];
          const b=[side*94.4, axle[1]+13*Math.cos(t),13*Math.sin(t)];
          const c=[side*94.4, axle[1]+21*Math.cos(t-0.12),21*Math.sin(t-0.12)];
          cylinder(a,b,1.15,"#318ee1",10);
          cylinder(b,c,1.15,"#318ee1",10);
        }
        for (let i=0; i<48; i++) {
          const t=i*2*Math.PI/48;
          const y=axle[1]+31.4*Math.cos(t), z=31.4*Math.sin(t);
          for (const x of [side*77, side*89]) {
            cylinder([x-3,y,z], [x+3,y,z], 1.1, "#3d4245", 8);
          }
        }
      });
  }

  model("wiring", "wiring", "Wiring harness", [0, -30, -45], [0, 0, 0],
    "Routes illustrate the signal groups and power connections in Appendix C. Cable lengths, connector positions and individual routing are approximate.",
    ({wire}) => {
      const black = "#171b20", yellow = "#e7bd32", signalGreen = "#31a25a";
      // Physical header pins: 1–20 on one edge, 21–40 on the other.
      const pin = p => p <= 20 ? [4.1, -2, -46.1+(p-1)*2.54] : [21.9, -2, -46.1+(40-p)*2.54];
      const connect = (p, end, color, bend) => wire([pin(p), bend, end], color, 0.55);
      // SPI and control lines to the IMU.
      [6,7,9,10,26,27,29].forEach((p,i) => connect(p,[-20.62+i*2.54,-5,-19.5],["#e1c34e","#a44eae",blue,signalGreen,red,"#a0a4a8","#e0e0d8"][i],[-2,3,-29+i*1.6]));
      // OLED SPI and range I2C.
      [14,15,16,17,19].forEach((p,i) => connect(p,[-8+i*4,-13,60],["#d8b53f",blue,"#e0ded5",signalGreen,"#a44eae"][i],[36+i*2,1,24]));
      [1,2].forEach((p,i) => connect(p,[-3+i*5,30,62],i?yellow:signalGreen,[-27+i*2,32,38]));
      // Motor driver inputs.
      [21,22,24,25].forEach((p,i) => wire([pin(p),[5+i*2,0,-56],[5+i*2,-19,-63],[-6+i*4,-73,-4]],["#e6c64d",signalGreen,blue,"#dfded3"][i],0.55));
      // +5 V terminal to VSYS, and common Pico ground.
      wire([[0,-70,-45],[4,-37,-58],[6,-9,-63],pin(39)],red,0.9);
      wire([[6,-70,-45],[9,-37,-57],[9,-9,-63],pin(38)],black,0.9);
      // Battery leads to driver input and regulator input.
      wire([[-9,30,-29],[-22,23,-56],[-7,2,-61],[-7,-22,-62],[-6,-70,-45]],red,1.4);
      wire([[-5,30,-29],[-19,20,-58],[-3,0,-62],[-3,-24,-62],[6,-70,-45]],black,1.4);
      wire([[-6,-70,-45],[25,-73,-48],[36,-79,-16]],red,1);
      wire([[6,-70,-45],[30,-73,-49],[50,-79,-16]],black,1);
      // 3.3 V supply to sensors and display.
      [[-20,-5,-0.5],[1,30,62],[7,-13,60]].forEach((end,i) => {
        wire([[36,-79,22],[42,-26,8+i*2],[42,-8,8+i*2],end],red,0.65);
        wire([[50,-79,22],[46,-26,8+i*2],[46,-8,8+i*2],end.map((v,j)=>j===0?v+2:v)],black,0.65);
      });
      for (const side of [-1,1]) {
        const motorTerminal=[side*21,-70,-32];
        // The main body's bottom cable opening is centered at (0, -85, -15).
        const white = "#f1f0e9";
        wire([motorTerminal,[side*7,-76,-15],[side*4,-89,-15],[side*39,-96,-15]],side > 0 ? red : white,1);
        wire([[side*21,-70,-24],[side*4,-76,-18],[side*3,-91,-18],[side*42,-96,-13]],side > 0 ? white : red,1);
        const pair = side > 0 ? [4,5] : [11,12];
        pair.forEach((p,i) => wire([pin(p),[side*(5+i*2),-9,-63],[side*(5+i*2),-31,-60],
          [side*(3+i),-77,-16+i*3],[side*(3+i),-90,-16+i*3],[side*16,-88,-2+i*2]],i?signalGreen:yellow,0.65));
        wire([[36,-79,22],[side*3,-77,-10],[side*3,-90,-10],[side*16,-88,3]],blue,0.7);
        wire([[50,-79,22],[side*6,-77,-10],[side*6,-90,-10],[side*16,-88,5]],black,0.7);
      }
    });
  return models;
})();
