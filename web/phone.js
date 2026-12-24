// The sample phone on the homepage. It shows what GIP's own block screen does and says.
const $ = (id) => document.getElementById("phone-" + id);
const EXIT_WAIT = 60;
let ends = 0, exitReady = null, timer = 0;

const now = () => performance.now() / 1000;
const time = (seconds) => {
  const total = Math.max(0, Math.ceil(seconds - 0.001));  // or rounding shows a second too many
  return [Math.floor(total / 60), total % 60].map((n) => String(n).padStart(2, "0")).join(":");
};

function home(message) {
  $("cover").hidden = true;
  $("home").hidden = false;
  $("toast").textContent = message;
}
function update() {
  if (ends && now() >= ends) return finish("Session finished.");
  $("time").textContent = time(ends - now());
  const wait = exitReady === null ? null : exitReady - now();
  $("end").textContent = wait === null ? "End early" : wait > 0 ? `You can end in ${time(wait)}` : "End now";
  $("end").disabled = wait !== null && wait > 0;
  $("keep").hidden = wait === null;
}
function finish(message) {
  clearInterval(timer);
  ends = 0;
  exitReady = null;
  home(message);
}

export function startPhone() {
  for (const app of document.querySelectorAll("#phone-home button")) app.addEventListener("click", () => {
    const name = app.textContent.trim();
    if (!("blocked" in app.dataset)) return home(`${name} opens as usual.`);
    if (!ends) {
      ends = now() + 25 * 60;
      timer = setInterval(update, 250);
    }
    $("title").textContent = `${name} is blocked`;
    $("home").hidden = true;
    $("cover").hidden = false;
    update();
    $("close").focus({ preventScroll: true });
  });
  $("close").addEventListener("click", () => home("Everything else works as usual."));
  $("keep").addEventListener("click", () => { exitReady = null; update(); });
  $("end").addEventListener("click", () => {
    if (exitReady !== null) return finish("Session ended.");
    exitReady = now() + EXIT_WAIT;
    update();
  });
}
