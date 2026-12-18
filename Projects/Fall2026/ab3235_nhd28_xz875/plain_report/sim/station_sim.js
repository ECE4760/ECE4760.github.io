// The ground station page (ground/web/index.html at 82b4ab5), connected to the firmware running on the page
// around it instead of to station.py. station.py's job is done here: serial lines become the same events
// (/events), and /cmd goes to the firmware's USB serial. The twin itself lives in the parent page
// (site.js, window.PatTry), so the lamp, the 3D view and this page all see one satellite.
(function () {
  function twin() { var P = window.parent && window.parent.PatTry; return P ? P.tw() : null; }
  var sources = [], state = { connected: false, via: '', link: 'usb', tele: null, tests: [], test_summary: null, eyes: null, health: null };
  var hooked = null, lastEyes = 0, sawEyes = 0;

  function emit(kind, data) {
    var msg = { data: JSON.stringify({ kind: kind, data: data }) };
    sources.forEach(function (s) { if (s.onmessage) s.onmessage(msg); });
  }

  function handleTest(line) {
    var parts = line.split(' ');
    if (parts[1] === 'BEGIN') { state.tests = []; emit('test_begin', parts[2]); }
    else if (parts[1] === 'END') {
      var summary = {}; parts.slice(2).forEach(function (kv) { var i = kv.indexOf('='); if (i > 0) summary[kv.slice(0, i)] = kv.slice(i + 1); });
      state.test_summary = summary; emit('test_end', summary);
    } else if (parts[1] === 'UNKNOWN') emit('info', "the satellite doesn't know the test " + parts[2]);
    else if (parts.length >= 3) {
      var r = { name: parts[1], verdict: parts[2], detail: parts.slice(3).join(' ') };
      state.tests.push(r); emit('test', r);
    }
  }

  function line(text) {
    if (text.indexOf('EYES ') === 0) { sawEyes = Date.now(); state.eyes = text.slice(5).trim(); emit('eyes', state.eyes); return; }
    if (text.indexOf('HEALTH ') === 0) { try { state.health = JSON.parse(text.slice(7)); emit('health', state.health); } catch (e) {} return; }
    if (text.indexOf('TEL ') === 0) { try { state.tele = JSON.parse(text.slice(4)); emit('tele', state.tele); } catch (e) {} return; }
    if (text.indexOf('TEST ') === 0) handleTest(text);
    emit('line', text);
  }

  // the OLED frame as an EYES line, when the firmware isn't printing them itself
  function eyesFromOled(tw) {
    var b = new Uint8Array(1024);
    for (var x = 0; x < 128; x++) for (var y = 0; y < 64; y++) if (tw.oled.pixel(x, y)) b[x + (y >> 3) * 128] |= 1 << (y & 7);
    var s = ''; for (var i = 0; i < b.length; i++) s += String.fromCharCode(b[i]);
    return btoa(s);
  }

  function watch() {
    var tw = twin();
    if (tw && tw !== hooked) {
      hooked = tw;
      var take = tw.take;
      tw.take = function (text) { try { line(text); } catch (e) {} return take.call(this, text); };
      state.connected = true; state.via = 'USB serial, to the firmware running in this page';
      emit('state', state);
      emit('info', 'connected to the simulated satellite: the real panel v1 firmware (82b4ab5) as WebAssembly');
    } else if (!tw && hooked) { hooked = null; state.connected = false; emit('status', { connected: false, via: '' }); }
    if (tw && Date.now() - sawEyes > 1500 && Date.now() - lastEyes > 200) { lastEyes = Date.now(); state.eyes = eyesFromOled(tw); emit('eyes', state.eyes); }
  }
  setInterval(watch, 100);

  window.EventSource = function () {
    var self = this; sources.push(this);
    setTimeout(function () { if (self.onmessage) self.onmessage({ data: JSON.stringify({ kind: 'state', data: state }) }); }, 0);
  };
  window.EventSource.prototype.close = function () { var i = sources.indexOf(this); if (i >= 0) sources.splice(i, 1); };

  function reply(obj) { return Promise.resolve(new Response(JSON.stringify(obj), { headers: { 'Content-Type': 'application/json' } })); }
  var realFetch = window.fetch.bind(window);
  window.fetch = function (url, opts) {
    var body = {}; try { body = JSON.parse((opts && opts.body) || '{}'); } catch (e) {}
    var tw = twin();
    if (url === '/cmd') {
      var c = String(body.cmd || '').trim().slice(0, 120);
      if (!tw) { emit('info', 'not connected, command not sent: ' + c); return reply({ sent: false }); }
      tw.send(c, 0); if (!body.quiet) emit('sent', c);
      return reply({ sent: true });
    }
    if (url === '/cal') {
      if (opts && opts.method === 'POST') {
        Object.keys(body).forEach(function (k) { if (typeof body[k] === 'number' && tw) tw.send('set ' + k + ' ' + body[k].toFixed(5), 0); });
        emit('info', 'calibration set on the simulated satellite (not saved)');
        return reply({ saved: true });
      }
      return reply({});
    }
    if (url === '/flash') { emit('info', 'flashing is not part of the simulator'); return reply({ started: false, why: 'simulator' }); }
    return realFetch(url, opts);
  };
})();
