const $ = (selector) => document.querySelector(selector);
let signupOpen = false;

async function api(path, body) {
  let response;
  try {
    response = await fetch("/api/" + path, body && {
      method: "POST",
      headers: { "X-Site": "1", "Content-Type": "application/json" },
      body: JSON.stringify(body),
    });
  } catch {
    throw new Error("Cannot reach the server. Check your connection and try again.");
  }
  const data = await response.json().catch(() => ({}));
  if (response.status === 401) {
    show("login");
    notice("You were signed out. Sign in again.");
  }
  if (!response.ok) throw new Error(data.error ?? "Something went wrong on the server. Try again.");
  return data;
}

function show(view) {
  for (const id of ["login", "signup", "settings"]) $("#" + id).hidden = id !== view;
  $("#sign-out").hidden = view !== "settings";
  $("#to-signup").hidden = !signupOpen;
  for (const form of document.querySelectorAll("form")) {
    form.reset();
    formError(form, "");
  }
}

function showSettings(email) {
  show("settings");
  $("#email").textContent = email;
  $("#password").elements.username.defaultValue = email; // tells password managers which account
  $("#photos").hidden = true;
  $("#chat").hidden = true;
  $("#to-admin").hidden = true;
  loadPhotos();
  api("chat/switch").then(showChat).catch(() => {}); // not an admin, or there is no chat server
  loadDevices();
  api("session").then(({ root }) => { $("#to-admin").hidden = !root; }).catch(() => {});
}

function notice(message = "") {
  $("#notice").textContent = message;
  $("#notice").hidden = !message;
  if (message) scrollTo({ top: 0 });
}

function formError(form, message) {
  const line = form.querySelector(".form-error");
  line.textContent = message;
  line.hidden = !message;
}

function onSubmit(id, work) {
  const form = $("#" + id);
  form.addEventListener("submit", async (event) => {
    event.preventDefault();
    const button = form.querySelector(".primary");
    button.disabled = true;
    formError(form, "");
    notice();
    try {
      await work(form.elements);
    } catch (error) {
      formError(form, error.message);
    } finally {
      button.disabled = false;
    }
  });
}

function matching(password, repeat) {
  if (password.value !== repeat.value) throw new Error("The two passwords do not match.");
  return password.value;
}

onSubmit("login", async ({ email, password }) =>
  showSettings((await api("login", { email: email.value, password: password.value })).email));

onSubmit("signup", async ({ email, password, repeat }) => {
  const created = await api("signup", { email: email.value, password: matching(password, repeat) });
  showSettings(created.email);
  notice("Account created. You are signed in.");
});

onSubmit("password", async ({ current, password, repeat }) => {
  await api("password", { password: current.value, newPassword: matching(password, repeat) });
  $("#password").reset();
  loadDevices();
  notice("Password changed. Other devices were signed out.");
});

onSubmit("change-email", async ({ email, current }) => {
  const changed = await api("email", { email: email.value, password: current.value });
  showSettings(changed.email);
  notice("Email changed. Use it to sign in from now on.");
});

onSubmit("delete", async ({ current }) => {
  if (!confirm("Delete your account? This cannot be undone.")) return;
  await api("delete-account", { password: current.value });
  show("login");
  notice("Account deleted.");
});

// Where this account is signed in.
const day = (seconds) => new Date(seconds * 1000).toLocaleDateString([], { day: "numeric", month: "long" });
function showDevices({ devices }) {
  $("#devices ul").replaceChildren(...devices.map(({ id, name, createdAt, lastUsed, current }) => {
    const line = document.createElement("li"), text = document.createElement("div"), title = document.createElement("strong"), when = document.createElement("p");
    title.textContent = name;
    // The server notes the time of use once an hour.
    const used = Date.now() / 1000 - lastUsed < 7200 ? "used in the last two hours" : `last used ${day(lastUsed)}`;
    when.textContent = current ? `This device, signed in ${day(createdAt)}` : `Signed in ${day(createdAt)}, ${used}`;
    text.append(title, when);
    line.append(text);
    if (!current) {
      const button = document.createElement("button");
      Object.assign(button, { type: "button", className: "quiet", textContent: "Sign out", ariaLabel: `Sign out ${name}` });
      button.addEventListener("click", () => endDevices(button, { id }, `${name} is signed out.`));
      line.append(button);
    }
    return line;
  }));
  $("#end-others").hidden = devices.length < 3;  // with only one other, its own button does
}
async function loadDevices() {
  $("#devices ul").replaceChildren();
  $("#end-others").hidden = true;
  formError($("#devices"), "");
  try {
    showDevices(await api("devices"));
  } catch (error) {
    formError($("#devices"), error.message);
  }
}
async function endDevices(button, which, said) {
  button.disabled = true;
  formError($("#devices"), "");
  try {
    showDevices(await api("devices", which));
    notice(said);
  } catch (error) {
    formError($("#devices"), error.message);
  } finally {
    button.disabled = false;
  }
}
$("#end-others").addEventListener("click", ({ target }) => endDevices(target, { others: true }, "All other devices are signed out."));

// The switch for the photo server, which only admins get to see.
let photosTimer, photosSince = 0;

function showPhotos({ on, running, url }) {
  if ($("#settings").hidden) return; // signed out meanwhile
  $("#photos").hidden = false;
  $("#photos-on").checked = on;
  const settled = on === running;
  photosSince = settled ? 0 : photosSince || Date.now();
  const slow = photosSince && Date.now() - photosSince > 180_000;
  $("#photos-state").textContent =
    settled ? (on ? "On. Phones can back up." : "Off. Phones wait, and back up once it is on again.")
    : slow ? "This is taking longer than usual. The log on the server says why: sudo journalctl -u ormas"
    : on ? "Starting. This can take a minute or two." : "Stopping.";
  $("#photos-open").hidden = !(on && running);
  $("#photos-open a").href = url;
  clearTimeout(photosTimer);
  if (!settled) photosTimer = setTimeout(loadPhotos, slow ? 15_000 : 2_000);
}

async function loadPhotos() {
  clearTimeout(photosTimer);
  try {
    showPhotos(await api("photos"));
  } catch {
    // Not an admin, or there is no photo server. If it was already shown, keep trying.
    if (!$("#photos").hidden && !$("#settings").hidden) photosTimer = setTimeout(loadPhotos, 5_000);
  }
}

$("#photos-on").addEventListener("change", async ({ target }) => {
  const on = target.checked;
  target.disabled = true;
  clearTimeout(photosTimer);
  photosSince = 0;
  formError($("#photos"), "");
  try {
    showPhotos(await api("photos", { on }));
  } catch (error) {
    target.checked = !on;
    formError($("#photos"), error.message);
  } finally {
    target.disabled = false;
  }
});

// The same for the messenger's relay, which starts and stops at once.
function showChat({ on }) {
  if ($("#settings").hidden) return;
  $("#chat").hidden = false;
  $("#chat-on").checked = on;
  $("#chat-state").textContent = on
    ? "On. Phones with Guudam can connect."
    : "Off. No phone can connect. Messages wait on the phone that sent them.";
}

$("#chat-on").addEventListener("change", async ({ target }) => {
  const on = target.checked;
  target.disabled = true;
  formError($("#chat"), "");
  try {
    showChat(await api("chat/switch", { on }));
  } catch (error) {
    target.checked = !on;
    formError($("#chat"), error.message);
  } finally {
    target.disabled = false;
  }
});

$("#sign-out").addEventListener("click", async () => {
  try {
    await api("logout", {});
    show("login");
    notice("Signed out.");
  } catch (error) {
    notice(error.message);
  }
});
for (const button of document.querySelectorAll("[data-show]"))
  button.addEventListener("click", () => { notice(); show(button.dataset.show); });

// Why Google sign-in sent the visitor back here without signing them in.
const googleProblems = {
  "not-added": "That Google account has not been added to this site. Ask the owner to add its email.",
  taken: "That email already has an account here. Sign in to it instead.",
  invite: "That invite has expired or was used already. Ask for a new one.",
  cancelled: "Google sign-in was cancelled.",
  failed: "Google sign-in did not work. Try again, or use your password.",
};
const googleProblem = googleProblems[new URLSearchParams(location.search).get("google")];
if (location.search) history.replaceState(null, "", location.pathname);

try {
  const session = await api("session");
  $("#google").hidden = !session.google;
  if (googleProblem) notice(googleProblem);
  signupOpen = session.signupOpen ?? signupOpen;
  // The server refuses these too when passwords are off.
  for (const id of ["or", "by-password", "password", "change-email", "delete"]) $("#" + id).hidden = !session.passwords;
  $("#elsewhere").hidden = session.passwords || session.google;
  if (session.signedIn) showSettings(session.email);
  else show("login");
} catch (error) {
  notice(error.message);
}
