// Folders and files are lists of names, from the top folder down. A key is the same as
// one string, percent-encoded so that it can be split again.
export const keyOf = (names) => names.map(encodeURIComponent).join("/");
export const namesOf = (key) => (key ? key.split("/").map(decodeURIComponent) : []);
export const urlOf = (names) => "/api/files/" + keyOf(names);

// `path` is under /api/. With a body it is a POST, unless told otherwise.
export async function call(path, { body, method = body === undefined ? "GET" : "POST" } = {}) {
  let response;
  try {
    response = await fetch("/api/" + path, { method, headers: { "X-Site": "1" }, body: body && JSON.stringify(body) });
  } catch {
    throw new Error("Cannot reach the server. Check your connection and try again.");
  }
  const data = await response.json().catch(() => ({}));
  if (response.status === 401) dispatchEvent(new Event("signed-out"));
  if (!response.ok) throw new Error(data.error ?? "Something went wrong on the server. Try again.");
  return data;
}

// method GET lists a folder; for the others see files_api.h.
export const request = (method, names, { folder = false, to } = {}) =>
  call("files/" + keyOf(names) + (folder && names.length ? "/" : ""), { method, body: to && { to: keyOf(to) } });

export function element(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  if (tag === "button") node.type = "button";
  return node;
}

export function icon(name) {
  const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
  const use = document.createElementNS("http://www.w3.org/2000/svg", "use");
  use.setAttribute("href", "#icon-" + name);
  svg.setAttribute("class", "icon " + name);
  svg.setAttribute("aria-hidden", "true");
  svg.append(use);
  return svg;
}

export function formatSize(bytes) {
  const units = ["bytes", "KB", "MB", "GB", "TB"];
  let unit = 0;
  for (; bytes >= 1000 && unit < units.length - 1; unit++) bytes /= 1000;
  return `${bytes.toFixed(unit && bytes < 10 ? 1 : 0)} ${units[unit]}`;
}

export const byName = (a, b) => a.localeCompare(b, undefined, { numeric: true });
