import { startPhone } from "/phone.js";
import { element, facts, link, loadApps } from "/releases/api.js";
import { startSky } from "/sky.js";

// Each section in the header also gets a satellite: [orbit radius, inclination, ascending node, period (s), phase]
const orbits = [
  [1.28, 0.42, 0.5, 64, 2.5],
  [1.24, -0.62, 2.1, 78, 4.4],
  [1.34, 0.8, 3.7, 84, 1.2],
  [1.3, 0.2, 5.2, 92, 3.5],
];
const layer = document.querySelector("#satellites");
const satellites = [...document.querySelectorAll("[data-satellite]")].map((item, i) => {
  const label = document.createElement("a");
  label.href = item.href;
  label.textContent = item.textContent;
  label.tabIndex = -1;
  layer.append(label);
  const [radius, inclination, node, period, phase] = orbits[i];
  return { label, radius, inclination, node, period, phase };
});
const sky = startSky(document.querySelector("#sky"), { planet: true, satellites });

const button = document.querySelector("#motion");
const setMotion = (moving) => {
  sky?.setMoving(moving);
  button.textContent = moving ? "Pause motion" : "Resume motion";
};
const saved = localStorage.getItem("motion");
const calm = matchMedia("(prefers-reduced-motion: reduce)").matches;
setMotion(saved ? saved === "on" : !calm);
button.addEventListener("click", () => {
  const moving = button.textContent !== "Pause motion";
  localStorage.setItem("motion", moving ? "on" : "off");
  setMotion(moving);
});
button.parentElement.hidden = !sky;

// Every download launches a satellite.
document.addEventListener("click", (event) => {
  if (event.target.closest('a[href^="/downloads/"]')) sky?.launch();
});

startPhone();

// The light on the app's panel follows the pointer, and the phone turns towards it.
const feature = document.querySelector(".feature"), phone = document.querySelector("#phone");
if (!calm) feature.addEventListener("pointermove", (event) => {
  const box = feature.getBoundingClientRect(), x = event.clientX - box.left, y = event.clientY - box.top;
  feature.style.setProperty("--x", `${x}px`);
  feature.style.setProperty("--y", `${y}px`);
  phone.style.setProperty("--tilt-x", `${(0.5 - y / box.height) * 10}deg`);
  phone.style.setProperty("--tilt-y", `${(x / box.width - 0.75) * 18}deg`);
}, { passive: true });

// Someone already signed in wants their account, not the sign-in form.
fetch("/api/session").then((response) => response.json()).then(({ signedIn }) => {
  if (!signedIn) return;
  for (const item of document.querySelectorAll(".sign-in")) item.textContent = "Account";
}).catch(() => {});

loadApps().then((apps) => {
  for (const app of apps) {
    const latest = app.releases[0], text = `Download ${app.name} ${latest.version}`;
    for (const item of document.querySelectorAll(`[data-download="${app.id}"]`)) {
      item.href = latest.url;
      item.textContent = text;
    }
    const shown = document.querySelector(`[data-app="${app.id}"]`);
    if (shown) {
      shown.querySelector(".facts").textContent = facts(latest);
    } else {
      document.querySelector("#more").append(element("article", { className: "card" },
        element("h3", {}, app.name),
        element("p", {}, app.summary),
        element("p", { className: "actions" }, link(latest.url, text, "primary"),
          link(app.source || `/releases/#${app.id}`, app.source ? "Source code" : "All versions", "secondary")),
        element("p", { className: "facts" }, facts(latest))));
    }
  }
}).catch(() => {});  // the buttons lead to the releases page instead
