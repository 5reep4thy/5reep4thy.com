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
  loadPhotos();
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
