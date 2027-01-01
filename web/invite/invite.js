const $ = (selector) => document.querySelector(selector);
// After the #, so that it is not sent along when the page itself is asked for.
const token = location.hash.slice(1);

async function api(path, fields = {}) {
  let response;
  try {
    response = await fetch("/api/invite" + path, { method: "POST", headers: { "X-Site": "1" }, body: JSON.stringify({ token, ...fields }) });
  } catch {
    throw new Error("Cannot reach the server. Check your connection and try again.");
  }
  const data = await response.json().catch(() => ({}));
  if (!response.ok) throw new Error(data.error ?? "Something went wrong on the server. Try again.");
  return data;
}

// Runs `work`, and shows what went wrong under the form.
async function attempt(work) {
  const problem = $(".form-error"), buttons = document.querySelectorAll("#join button");
  problem.hidden = true;
  for (const button of buttons) button.disabled = true;
  try {
    await work();
  } catch (error) {
    problem.textContent = error.message;
    problem.hidden = false;
    for (const button of buttons) button.disabled = false;
  }
}

$("#with-google").addEventListener("click", () => attempt(async () => {
  await api("/google");
  location.href = "/api/google";
}));
$("#join").addEventListener("submit", (event) => {
  event.preventDefault();
  const { email, password, repeat } = event.target.elements;
  attempt(async () => {
    if (password.value !== repeat.value) throw new Error("The two passwords do not match.");
    await api("/accept", { email: email.value, password: password.value });
    location.replace("/account/");
  });
});

try {
  const { passwords, google } = await api("");
  $("#google").hidden = !google;
  $("#by-password").hidden = !passwords;
  $("#or").hidden = !passwords;
  $("#about").textContent = google || passwords ? "Make an account to use the shared files and play ChandraKon. This invite works once."
    : "Accounts can only be made at this site's public address. Ask for a link that starts with it.";
  $("#join").hidden = !google && !passwords;
} catch (error) {
  $("#about").textContent = error.message;
}
addEventListener("hashchange", () => location.reload());
addEventListener("pageshow", (event) => { if (event.persisted) location.reload(); });  // back from Google
