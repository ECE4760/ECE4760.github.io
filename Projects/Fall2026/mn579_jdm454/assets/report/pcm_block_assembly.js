document.querySelectorAll("#pcm-block-assembly, #agent-audio-queue-timing, #conductor-unpack-animation").forEach((figure) => {
  const image = figure.querySelector("img");
  const still = image.getAttribute("src");
  const animated = image.dataset.animatedSrc;
  const reducedMotion = window.matchMedia("(prefers-reduced-motion: reduce)");
  if (reducedMotion.matches) return;
  const caption = figure.querySelector("figcaption");
  const button = document.createElement("button");
  button.type = "button";
  caption.append(document.createElement("br"), button);
  function play(running) {
    image.src = running ? animated : still;
    button.textContent = running ? "Stop animation" : "Play animation";
  }
  play(false);
  button.addEventListener("click", () => play(image.getAttribute("src") !== animated));
  if ("IntersectionObserver" in window) {
    const observer = new IntersectionObserver(([entry]) => {
      if (entry.isIntersecting) {
        play(true);
        observer.disconnect();
      }
    }, { threshold: 0.25 });
    observer.observe(image);
    button.addEventListener("click", () => observer.disconnect(), { once: true });
  }
});
