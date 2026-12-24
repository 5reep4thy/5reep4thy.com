import { element, facts, link, loadApps } from "/releases/api.js";

const status = document.querySelector("#status");

const checksum = (release) => release.sha256 && element("details", {},
  element("summary", {}, "SHA-256 checksum"), element("code", {}, release.sha256));

function show(app) {
  const [latest, ...older] = app.releases;
  return element("section", { id: app.id },
    element("h2", {}, app.name),
    element("p", {}, app.summary),
    element("p", { className: "get" }, link(latest.url, `Download ${app.name} ${latest.version}`, "primary")),
    element("p", { className: "facts" }, facts(latest)),
    latest.notes && element("p", { className: "notes" }, latest.notes),
    checksum(latest),
    older.length > 0 && element("details", {},
      element("summary", {}, `Older versions (${older.length})`),
      element("ul", {}, ...older.map((release) => element("li", {},
        link(release.url, `${app.name} ${release.version}`),
        element("p", { className: "facts" }, facts(release)),
        release.notes && element("p", { className: "notes" }, release.notes),
        checksum(release))))),
    app.source && element("p", {}, link(app.source, "Source code")));
}

try {
  const apps = await loadApps();
  document.querySelector("#apps").append(...apps.map(show));
  status.textContent = "Nothing has been released yet.";
  status.hidden = apps.length > 0;
  // The section named in the address did not exist when the page opened.
  if (location.hash) document.getElementById(location.hash.slice(1))?.scrollIntoView({ behavior: "instant" });
} catch {
  status.textContent = "The releases could not be loaded. Reload the page to try again.";
}
