import { startSky } from "/sky.js";

// Each nav link also gets a satellite: [orbit radius, inclination, ascending node, period (s), phase]
const orbits = {
  Projects: [1.3, 0.42, 0.5, 64, 2.5],
  LinkedIn: [1.42, -0.62, 2.1, 78, 4.4],
  Experience: [1.2, 1.05, 4.0, 56, 0.6],
  Account: [1.55, 0.2, 5.2, 92, 3.5],
};
const layer = document.querySelector("#satellites");
const satellites = [...document.querySelectorAll("nav a")].map((link) => {
  const label = document.createElement("a");
  label.href = link.href;
  label.textContent = link.textContent;
  label.tabIndex = -1;
  layer.append(label);
  const [radius, inclination, node, period, phase] = orbits[link.dataset.satellite];
  return { label, radius, inclination, node, period, phase };
});

const sky = startSky(document.querySelector("#sky"), { planet: true, satellites });

const button = document.querySelector("#motion");
const setMotion = (moving) => {
  sky?.setMoving(moving);
  button.textContent = moving ? "Pause motion" : "Resume motion";
};
const saved = localStorage.getItem("motion");
setMotion(saved ? saved === "on" : !matchMedia("(prefers-reduced-motion: reduce)").matches);
button.addEventListener("click", () => {
  const moving = button.textContent !== "Pause motion";
  localStorage.setItem("motion", moving ? "on" : "off");
  setMotion(moving);
});
button.hidden = !sky;

// Someone already signed in wants their account, not the sign-in form.
fetch("/api/session").then((response) => response.json()).then(({ signedIn }) => {
  if (!signedIn) return;
  for (const link of document.querySelectorAll('a[href$="/account/"]')) link.textContent = "Account";
}).catch(() => {});
