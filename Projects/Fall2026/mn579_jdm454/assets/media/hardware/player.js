(() => {
  // Keep this site playable when opened directly from the submission ZIP.
  // Classic script files work on file://, where fetch() of media parts may not.
  const base = new URL(".", document.currentScript.src);
  const files = {
    full: { count: 11, bytes: 19267923 },
    short: { count: 10, bytes: 17650070 }
  };
  const receivers = new Map();
  window.paiReceiveAudioChunk = (key, index, data) => {
    const pending = receivers.get(key);
    if (!pending || pending.index !== index) return;
    const raw = atob(data);
    const bytes = new Uint8Array(raw.length);
    for (let i = 0; i < raw.length; i++) bytes[i] = raw.charCodeAt(i);
    pending.bytes = bytes;
  };

  function readPart(key, index) {
    return new Promise((resolve, reject) => {
      const script = document.createElement("script");
      const pending = { index };
      receivers.set(key, pending);
      const close = () => {
        receivers.delete(key);
        script.remove();
      };
      script.src = new URL("lossless/" + key + "/part_" + index + ".js", base).href;
      script.onload = () => {
        close();
        if (pending.bytes) resolve(pending.bytes);
        else reject(new Error("Missing audio part"));
      };
      script.onerror = () => { close(); reject(new Error("Failed to load an audio part")); };
      document.head.append(script);
    });
  }

  async function loadRecording(audio) {
    if (audio.dataset.loading || audio.src) return;
    audio.dataset.loading = "true";
    const { recording: key } = audio.dataset;
    const { count, bytes } = files[key];
    const wrap = audio.parentElement;
    const status = wrap.querySelector("[data-recording-status]");
    status.hidden = false;
    status.textContent = "Loading recording…";
    try {
      const parts = [];
      for (let i = 0; i < count; i++) parts.push(await readPart(key, i));
      const blob = new Blob(parts, { type: "audio/flac" });
      if (blob.size !== bytes) throw new Error("Incomplete recording");
      const url = URL.createObjectURL(blob);
      audio.src = url;
      status.hidden = true;
      status.textContent = "";
    } catch {
      status.textContent = "Could not load the recording. Keep the website files together and reload.";
    } finally {
      delete audio.dataset.loading;
    }
  }

  const audio = document.querySelectorAll("audio[data-recording]");
  if ("IntersectionObserver" in window) {
    const observer = new IntersectionObserver(entries => {
      for (const entry of entries) {
        if (!entry.isIntersecting) continue;
        observer.unobserve(entry.target);
        loadRecording(entry.target);
      }
    }, { rootMargin: "400px" });
    audio.forEach(player => observer.observe(player));
  } else {
    audio.forEach(loadRecording);
  }
})();
