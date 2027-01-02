const $ = (selector) => document.querySelector(selector);
const element = (tag, properties = {}, ...children) => {
  const node = Object.assign(document.createElement(tag), properties);
  node.append(...children.filter((child) => child !== null));
  return node;
};

async function api(path, body) {
  let response;
  try {
    response = await fetch("/api/admin/" + path, body && { method: "POST", headers: { "X-Site": "1" }, body: JSON.stringify(body) });
  } catch {
    throw new Error("Cannot reach the server. Check your connection and try again.");
  }
  const data = await response.json().catch(() => ({}));
  if (response.status === 401 || response.status === 403) $("#content").hidden = true;
  if (!response.ok) throw new Error(data.error ?? "Something went wrong on the server. Try again.");
  return data;
}

function notice(text = "") {
  $("#notice").textContent = text;
  $("#notice").hidden = !text;
}
const date = (seconds) => new Date(seconds * 1000).toLocaleDateString([], { day: "numeric", month: "short", year: "numeric" });
const moment = (seconds) => new Date(seconds * 1000).toLocaleString([], { day: "numeric", month: "short", hour: "2-digit", minute: "2-digit" });
const size = (bytes) => bytes >= 1e12 ? `${(bytes / 1e12).toFixed(1)} TB` : `${Math.round(bytes / 1e9)} GB`;
const length = (seconds) => seconds >= 172800 ? `${Math.floor(seconds / 86400)} days` : seconds >= 7200 ? `${Math.floor(seconds / 3600)} hours` : `${Math.floor(seconds / 60)} minutes`;

let events = [], passwords = true;
function showEvents() {
  const shown = events.filter((event) => event.alert || !$("#only-alerts").checked);
  $("#events").replaceChildren(...shown.map((event) => element("li", { className: event.alert ? "alert" : "" }, element("time", {}, moment(event.time)), element("span", {}, event.text))));
  if (!shown.length) $("#events").append(element("li", {}, "Nothing yet."));
}
$("#only-alerts").addEventListener("change", showEvents);

function showPassword({ email, password }) {
  $("#password-for").textContent = email;
  $("#password-text").textContent = password;
  $("#copy").textContent = "Copy";
  $("#password-off").hidden = passwords;
  $("#password").showModal();
}
async function copy(button, from) {
  // Browsers allow this only over HTTPS and on this computer itself. Selecting it always works.
  try { await navigator.clipboard.writeText(from.textContent); button.textContent = "Copied"; }
  catch { getSelection().selectAllChildren(from); }
}
$("#copy").addEventListener("click", ({ target }) => copy(target, $("#password-text")));
$("#done").addEventListener("click", () => $("#password").close());
$("#password").addEventListener("close", () => { $("#password-text").textContent = ""; });

// A button that does something to an account, then shows how things are now.
function does(text, work, className = "quiet") {
  const button = element("button", { type: "button", className }, text);
  button.addEventListener("click", async () => {
    button.disabled = true;
    notice();
    try {
      const said = await work();
      if (!said) return;
      await load();
      notice(said);
    } catch (error) {
      notice(error.message);
      scrollTo({ top: 0 });
    } finally {
      button.disabled = false;
    }
  });
  return button;
}

function person(one) {
  const { id, email } = one;
  const facts = [`Added ${date(one.createdAt)}`, one.devices ? `last seen ${date(one.lastSeen)}` : "not signed in",
    one.devices > 1 ? `${one.devices} devices` : null,
    { linked: "uses Google", allowed: "can use Google", no: "cannot use Google" }[one.google], one.callsign ? `plays as ${one.callsign}` : null];
  const signOut = one.devices ? does("Sign out everywhere", async () => {
    if (!confirm(`Sign ${email} out on every device?${one.root ? " That includes this one." : ""}`)) return;
    await api("sign-out", { id });
    return `${email} is signed out everywhere.`;
  }) : null;
  return element("li", {},
    element("div", {}, element("strong", {}, email), one.root ? element("small", {}, "Root admin") : one.admin ? element("small", {}, "Admin") : null,
      element("p", {}, facts.filter(Boolean).join(", "))),
    element("div", { className: "does" }, signOut, ...one.root ? [] : [
      does(one.admin ? "Remove as admin" : "Make admin", async () => {
        if (!one.admin && !confirm(`Let ${email} turn the photo and chat servers on and off?`)) return;
        await api("admin", { id, on: !one.admin });
        return one.admin ? `${email} is no longer an admin.` : `${email} can now turn the photo and chat servers on and off.`;
      }),
      does("Reset password", async () => {
        if (!confirm(`Give ${email} a new password? They are signed out everywhere, and the old one stops working.`)) return;
        showPassword(await api("password", { id }));
        return `${email} has a new password.`;
      }),
      does("Delete", async () => {
        if (!confirm(`Delete the account of ${email}, with their score in the game? This cannot be undone.`)) return;
        await api("delete", { id, email });
        return `${email} is deleted.`;
      }, "quiet danger")]));
}

async function load() {
  const { people, invites, server, events: lines } = await api("overview");
  const fact = (name, value) => element("div", {}, element("dt", {}, name), element("dd", {}, value));
  $("#server").replaceChildren(
    fact("Running for", length(server.seconds)),
    fact("Disk space left", server.diskSize ? `${size(server.diskFree)} of ${size(server.diskSize)}` : "Unknown"),
    fact("Playing on the Moon", String(server.players)),
    fact("Sign-in", [server.passwords ? "Password" : null, server.google ? "Google" : null].filter(Boolean).join(" and ")),
    fact("New accounts", server.signupOpen ? "Open to anyone" : "Only added or invited by you"));
  $("#people").replaceChildren(...people.map(person));
  $("#invites").replaceChildren(...invites.map(invited));
  events = lines;
  passwords = server.passwords;
  showEvents();
  $("#content").hidden = false;
}

// Sends a form, and shows what went wrong under it.
function onSubmit(form, work) {
  const button = form.querySelector("button"), problem = form.nextElementSibling;
  form.addEventListener("submit", async (event) => {
    event.preventDefault();
    button.disabled = true;
    problem.hidden = true;
    notice();
    try {
      await work(form.elements);
      form.reset();
      await load();
    } catch (error) {
      problem.textContent = error.message;
      problem.hidden = false;
    } finally {
      button.disabled = false;
    }
  });
}
onSubmit($("#add"), async ({ email }) => showPassword(await api("add", { email: email.value })));
onSubmit($("#invite"), async ({ note, days }) => {
  const { token, origin } = await api("invite", { note: note.value.trim(), days: Number(days.value) });
  $("#link-text").textContent = `${origin || location.origin}/invite/#${token}`;
  $("#link-copy").textContent = "Copy";
  $("#link").showModal();
});
$("#link-copy").addEventListener("click", ({ target }) => copy(target, $("#link-text")));
$("#link-done").addEventListener("click", () => $("#link").close());
$("#link").addEventListener("close", () => { $("#link-text").textContent = ""; });

function invited({ id, note, createdAt, expiresAt }) {
  return element("li", {},
    element("div", {}, element("strong", {}, note || "No note"), element("p", {}, `Made ${date(createdAt)}, works until ${moment(expiresAt)}`)),
    element("div", { className: "does" }, does("End invite", async () => {
      await api("invite-end", { id });
      return "That invite no longer works.";
    }, "quiet danger")));
}

load().catch((error) => notice(error.message));
