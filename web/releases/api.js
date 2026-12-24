// What the homepage and the releases page share.

// Every app with at least one release, newest release first.
export async function loadApps() {
  const response = await fetch("/api/releases");
  if (!response.ok) throw new Error(`releases: ${response.status}`);
  const { apps } = await response.json();
  for (const app of apps)
    for (const release of app.releases) release.url = `/downloads/${app.id}/${release.version}/${release.file}`;
  return apps;
}

export function element(tag, properties = {}, ...children) {
  const node = Object.assign(document.createElement(tag), properties);
  node.append(...children.filter(Boolean));
  return node;
}

export const link = (href, text, className = "") => element("a", { href, className }, text);

function size(bytes) {
  const megabytes = bytes / 1e6;
  return megabytes < 0.1 ? `${Math.ceil(bytes / 1000)} kB` : `${megabytes.toFixed(1)} MB`;
}
function day(date) {
  // Noon, so that no time zone shows the day before.
  return new Date(`${date}T12:00`).toLocaleDateString("en-GB", { day: "numeric", month: "long", year: "numeric" });
}
// Such as "24 December 2026, 2.1 MB, Android 9 or later".
export const facts = (release) =>
  [release.date && day(release.date), size(release.size), release.requires].filter(Boolean).join(", ");
