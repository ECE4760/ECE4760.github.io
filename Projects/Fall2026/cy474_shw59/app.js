/* Builds the sidebar from the h1/h2/h3 headings inside <main>.
   h1 = top level, h2 = nested once, h3 = nested twice.
   Edit or add headings and the sidebar updates by itself. */
(function () {
  var main = document.getElementById('content');
  var tocBox = document.getElementById('toc');
  var details = document.querySelector('.toc-details');
  if (!main || !tocBox) return;

  var headings = Array.prototype.slice.call(main.querySelectorAll('h1, h2, h3'));

  // Make sure every heading has a unique id to link to
  headings.forEach(function (h) {
    if (h.id) return;
    var base = h.textContent.trim().toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-+|-+$/g, '') || 'section';
    var id = base, n = 2;
    while (document.getElementById(id)) { id = base + '-' + n++; }
    h.id = id;
  });

  // Build nested <ul> lists that mirror the heading levels
  var root = document.createElement('ul');
  var stack = [{ level: 1, ul: root }];
  var lastLi = null;
  var linkFor = {};

  headings.forEach(function (h) {
    var level = parseInt(h.tagName.charAt(1), 10);
    while (stack.length > 1 && stack[stack.length - 1].level > level) stack.pop();
    if (stack[stack.length - 1].level < level) {
      var sub = document.createElement('ul');
      (lastLi || root).appendChild(sub);
      stack.push({ level: level, ul: sub });
    }
    var li = document.createElement('li');
    li.className = 'toc-l' + level;
    var a = document.createElement('a');
    a.href = '#' + h.id;
    a.textContent = h.textContent.trim();
    li.appendChild(a);
    stack[stack.length - 1].ul.appendChild(li);
    linkFor[h.id] = a;
    lastLi = li;
  });
  tocBox.appendChild(root);

  // On narrow screens the contents start collapsed and close after a tap
  var narrow = window.matchMedia('(max-width: 992px)');
  if (details && narrow.matches) details.open = false;
  tocBox.addEventListener('click', function (e) {
    if (details && narrow.matches && e.target.closest && e.target.closest('a')) details.open = false;
  });

  // Highlight the section currently being read
  var current = null;
  function update() {
    var active = headings[0];
    for (var i = 0; i < headings.length; i++) {
      if (headings[i].getBoundingClientRect().top <= 120) active = headings[i]; else break;
    }
    if (window.innerHeight + window.scrollY >= document.documentElement.scrollHeight - 2) {
      active = headings[headings.length - 1];
    }
    if (active === current) return;
    current = active;

    Array.prototype.forEach.call(tocBox.querySelectorAll('a.active, a.in-section'), function (el) {
      el.classList.remove('active', 'in-section');
      el.removeAttribute('aria-current');
    });
    var a = linkFor[active.id];
    if (!a) return;
    a.classList.add('active');
    a.setAttribute('aria-current', 'location');
    for (var li = a.parentElement.parentElement.closest('li'); li; li = li.parentElement.closest('li')) {
      li.firstChild.classList.add('in-section');
    }

    // Keep the active link visible inside the sidebar's own scroll area
    var r = a.getBoundingClientRect(), b = tocBox.getBoundingClientRect();
    if (r.top < b.top + 40) tocBox.scrollTop -= (b.top + 40 - r.top);
    else if (r.bottom > b.bottom - 40) tocBox.scrollTop += (r.bottom - (b.bottom - 40));
  }

  var ticking = false;
  function onScroll() {
    if (ticking) return;
    ticking = true;
    window.requestAnimationFrame(function () { ticking = false; update(); });
  }
  window.addEventListener('scroll', onScroll, { passive: true });
  window.addEventListener('resize', onScroll);
  update();
})();

/* Code page tabs, URL hash deep-linking, and copy buttons */
(function () {
  var tabs = Array.prototype.slice.call(document.querySelectorAll('.code-tab'));
  var panels = Array.prototype.slice.call(document.querySelectorAll('.code-panel'));
  if (!tabs.length || !panels.length) return;

  function activateTab(targetId, updateHash) {
    var matched = false;
    tabs.forEach(function (tab) {
      var isTarget = tab.getAttribute('data-target') === targetId;
      if (isTarget) matched = true;
      tab.classList.toggle('active', isTarget);
      tab.setAttribute('aria-selected', isTarget ? 'true' : 'false');
      tab.tabIndex = isTarget ? 0 : -1;
    });

    if (!matched) return;

    panels.forEach(function (panel) {
      var isTarget = panel.id === 'panel-' + targetId;
      panel.classList.toggle('active', isTarget);
      panel.hidden = !isTarget;
    });

    if (updateHash && window.history && window.history.replaceState) {
      window.history.replaceState(null, '', '#' + targetId);
    }
  }

  tabs.forEach(function (tab, idx) {
    tab.addEventListener('click', function () {
      activateTab(tab.getAttribute('data-target'), true);
    });

    tab.addEventListener('keydown', function (e) {
      var nextIdx = null;
      if (e.key === 'ArrowRight') nextIdx = (idx + 1) % tabs.length;
      else if (e.key === 'ArrowLeft') nextIdx = (idx - 1 + tabs.length) % tabs.length;
      if (nextIdx === null) return;
      e.preventDefault();
      tabs[nextIdx].focus();
      activateTab(tabs[nextIdx].getAttribute('data-target'), true);
    });
  });

  // Activate tab matching URL hash (e.g., code.html#tuner-c)
  function syncFromHash() {
    var hash = window.location.hash.replace(/^#/, '');
    if (hash) activateTab(hash, false);
  }
  window.addEventListener('hashchange', syncFromHash);
  syncFromHash();
})();

/* Banner guitar Easter egg: "Blackbird" opening riff in G major with sheet-music rhythm */
(function () {
  var guitar = document.querySelector('.banner-guitar');
  if (!guitar) return;

  var ctx = null;
  var activeNodes = [];
  var timers = [];
  var isPlaying = false;

  function noteToFreq(note) {
    var semitones = {
      C: -9, 'C#': -8, Db: -8, D: -7, 'D#': -6, Eb: -6, E: -5,
      F: -4, 'F#': -3, Gb: -3, G: -2, 'G#': -1, Ab: -1, A: 0,
      'A#': 1, Bb: 1, B: 2
    };
    var match = note.match(/^([A-G][#b]?)(-?\d+)$/);
    var midiOffset = semitones[match[1]] + (parseInt(match[2], 10) - 4) * 12;
    return 440 * Math.pow(2, midiOffset / 12);
  }

  function pluckString(freq, startTime, duration, volume) {
    var sr = ctx.sampleRate;
    var period = Math.round(sr / freq);
    var totalSamples = Math.ceil(sr * duration);
    var buffer = ctx.createBuffer(1, totalSamples, sr);
    var data = buffer.getChannelData(0);

    // Filtered noise burst to excite the virtual string
    var ring = new Float32Array(period);
    var prev = 0;
    for (var i = 0; i < period; i++) {
      var white = Math.random() * 2 - 1;
      prev = 0.55 * white + 0.45 * prev; // warm acoustic body damping
      ring[i] = prev;
    }

    // Karplus-Strong delay-line feedback loop
    var decay = 0.9965;
    for (var n = 0; n < totalSamples; n++) {
      var idx = n % period;
      var nextIdx = (idx + 1) % period;
      data[n] = ring[idx];
      ring[idx] = decay * 0.5 * (ring[idx] + ring[nextIdx]);
    }

    var src = ctx.createBufferSource();
    src.buffer = buffer;

    var gain = ctx.createGain();
    gain.gain.setValueAtTime(volume, startTime);
    gain.gain.exponentialRampToValueAtTime(0.0008, startTime + duration);

    src.connect(gain);
    gain.connect(ctx.destination);
    src.start(startTime);
    activeNodes.push(src);
  }

  function triggerAnimation() {
    guitar.classList.remove('strumming');
    void guitar.offsetWidth; // restart CSS animation
    guitar.classList.add('strumming');
  }

  function stopSong() {
    timers.forEach(clearTimeout);
    timers = [];
    activeNodes.forEach(function (src) {
      try { src.stop(); } catch (e) {}
    });
    activeNodes = [];
    isPlaying = false;
  }

  function playSong() {
    var AudioCtx = window.AudioContext || window.webkitAudioContext;
    if (!AudioCtx) return;
    if (!ctx) ctx = new AudioCtx();
    if (ctx.state === 'suspended') ctx.resume();

    if (isPlaying) {
      stopSong();
      return;
    }

    isPlaying = true;
    var now = ctx.currentTime + 0.03;
    var q = 60 / 96; // Quarter note = 96 BPM (0.625 s)

    // Positions measured in quarter-note beats (0.5 = eighth, 0.25 = sixteenth)
    var events = [
      // === Measure 1 (3/4): G -> Am7 -> G/B ===
      // Beat 1: G (G2 bass quarter + B3 eighth, then open G3 eighth)
      { beat: 0.0,  notes: ['G2', 'B3'], dur: 1.4, vol: 0.22, anim: true },
      { beat: 0.5,  notes: ['G3'],       dur: 0.7, vol: 0.14 },

      // Beat 2: Am7 (A2 bass quarter + C4 eighth, then open G3 eighth)
      { beat: 1.0,  notes: ['A2', 'C4'], dur: 1.4, vol: 0.22, anim: true },
      { beat: 1.5,  notes: ['G3'],       dur: 0.7, vol: 0.14 },

      // Beat 3: G/B (B2 bass quarter + D4 quarter)
      { beat: 2.0,  notes: ['B2', 'D4'], dur: 1.4, vol: 0.23, anim: true },
      { beat: 2.5,  notes: ['G3'],       dur: 0.7, vol: 0.14 },

      // === Measure 2 (4/4): G with syncopated 16th-note fingerpicking ===
      { beat: 3.0,  notes: ['G3', 'B4'], dur: 2.6, vol: 0.24, anim: true },
      { beat: 3.5,  notes: ['G3'],       dur: 0.6, vol: 0.15 },
      { beat: 3.75, notes: ['B4'],       dur: 0.6, vol: 0.20 }, // tied across beat 2
      { beat: 4.0,  notes: ['G3'],       dur: 0.6, vol: 0.15 },
      { beat: 4.25, notes: ['B4'],       dur: 0.6, vol: 0.19 },
      { beat: 4.5,  notes: ['G3'],       dur: 0.6, vol: 0.15 },

      // Beat 3–4: Same syncopated two-beat pattern
      { beat: 5.0,  notes: ['G3', 'B4'], dur: 2.6, vol: 0.24, anim: true },
      { beat: 5.5,  notes: ['G3'],       dur: 0.6, vol: 0.15 },
      { beat: 5.75, notes: ['B4'],       dur: 0.6, vol: 0.20 }, // tied across beat 2
      { beat: 6.0,  notes: ['G3'],       dur: 0.6, vol: 0.15 },
      { beat: 6.25, notes: ['B4'],       dur: 0.6, vol: 0.19 },
      { beat: 6.5,  notes: ['G3'],       dur: 0.6, vol: 0.15 },

      // Repeat
      { beat: 7.0,  notes: ['G2', 'B3'], dur: 1.4, vol: 0.22, anim: true },
      { beat: 7.5,  notes: ['G3'],       dur: 0.7, vol: 0.14 },

      { beat: 8.0,  notes: ['A2', 'C4'], dur: 1.4, vol: 0.22, anim: true },
      { beat: 8.5,  notes: ['G3'],       dur: 0.7, vol: 0.14 },

      { beat: 9.0,  notes: ['B2', 'D4'], dur: 1.4, vol: 0.23, anim: true },
      { beat: 9.5,  notes: ['G3'],       dur: 0.7, vol: 0.14 },

      { beat: 10.0,  notes: ['G3', 'B4'], dur: 2.6, vol: 0.24, anim: true },
      { beat: 10.5,  notes: ['G3'],       dur: 0.6, vol: 0.15 },
      { beat: 10.75, notes: ['B4'],       dur: 0.6, vol: 0.20 }, // tied across beat 2
      { beat: 11.0,  notes: ['G3'],       dur: 0.6, vol: 0.15 },
      { beat: 11.25, notes: ['B4'],       dur: 0.6, vol: 0.19 },
      { beat: 11.5,  notes: ['G3'],       dur: 0.6, vol: 0.15 },

      // Final G major chord (rolled down-strum across all 6 strings)
      { beat: 12.0,  notes: ['G2', 'B2', 'D3', 'G3', 'B3', 'G4'], dur: 2.8, vol: 0.19, strum: 0.045, anim: true }
    ];

    events.forEach(function (ev) {
      var startSec = ev.beat * q;
      var strumGap = ev.strum || 0;
      ev.notes.forEach(function (n, idx) {
        pluckString(noteToFreq(n), now + startSec + idx * strumGap, ev.dur, ev.vol);
      });
      if (ev.anim) {
        timers.push(setTimeout(triggerAnimation, startSec * 1000));
      }
    });

    var totalMs = (12.0 * q + 2.8) * 1000;
    timers.push(setTimeout(function () {
      isPlaying = false;
      activeNodes = [];
    }, totalMs));
  }

  guitar.addEventListener('click', playSong);
  guitar.addEventListener('keydown', function (e) {
    if (e.key === 'Enter' || e.key === ' ') {
      e.preventDefault();
      playSong();
    }
  });
})();