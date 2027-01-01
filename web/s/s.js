import { formatSize } from "/files/api.js";
import { showIn } from "/files/viewer.js";

const $ = (selector) => document.querySelector(selector);

// The token is after the #, so that it is not sent along when the page itself is asked for.
async function show() {
  const token = location.hash.slice(1), url = `/api/shared/${encodeURIComponent(token)}`;
  $("#actions").hidden = $("#viewer").hidden = true;
  $("#name").textContent = "Shared file";
  let file;
  try {
    const response = await fetch(url);
    file = await response.json();
    if (!response.ok) throw new Error(file.error);
  } catch (error) {
    $("#about").textContent = error instanceof TypeError ? "Cannot reach the server. Check your connection and try again." : error.message;
    return;
  }
  const until = new Date(file.expiresAt * 1000).toLocaleDateString([], { day: "numeric", month: "long", hour: "2-digit", minute: "2-digit" });
  document.title = $("#name").textContent = file.name;
  $("#about").textContent = `${formatSize(file.size)}. This link works until ${until}.`;
  $("#download").href = url + "/file";
  $("#download").download = file.name;
  $("#open").hidden = file.kind !== "pdf";
  $("#open").href = url + "/file?view";
  $("#actions").hidden = false;
  if (!file.kind || file.kind === "pdf") return;
  $("#viewer").hidden = false;
  showIn($("#viewer"), { ...file, url: url + "/file" });
}
addEventListener("hashchange", show);
show();
