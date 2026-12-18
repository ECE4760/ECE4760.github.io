"use strict";

// Return readers to the same heading, even inside the nested program listings.
for (const heading of document.querySelectorAll("main details > summary")) {
  const section = heading.parentElement;
  const button = document.createElement("button");
  button.type = "button";
  button.className = "collapse";
  button.textContent = "Collapse";
  button.setAttribute("aria-label", "Collapse " + heading.textContent.trim());
  button.addEventListener("click", () => {
    section.open = false;
    heading.focus({ preventScroll: true });
    heading.scrollIntoView({ block: "start", behavior: "instant" });
  });
  section.append(button);
}
