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

try {
  const session = await api("session");
  signupOpen = session.signupOpen ?? signupOpen;
  if (session.signedIn) showSettings(session.email);
  else show("login");
} catch (error) {
  notice(error.message);
}
