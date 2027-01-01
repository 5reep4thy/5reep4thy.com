import { element, formatSize } from "./api.js";

const kMostText = 256 * 1024;

// Puts a file into `box`, for people to look at. `kind` is what the server says it can be shown
// as, and `url` where it is downloaded from.
export async function showIn(box, { kind, url, name, size }) {
  const failed = (text = "This file cannot be shown here. Download it instead.") => box.replaceChildren(element("p", "hint", text));
  if (kind === "image") {
    const image = element("img");
    image.alt = name;
    image.addEventListener("error", () => failed());
    image.src = url + "?view";
    return box.replaceChildren(image);
  }
  if (kind === "video" || kind === "audio") {
    const player = element(kind);
    Object.assign(player, { controls: true, preload: "metadata", playsInline: true });
    player.setAttribute("aria-label", name);
    player.addEventListener("error", () => failed(`This browser cannot play this ${kind === "video" ? "video" : "sound"}. Download it instead.`));
    player.src = url + "?view";
    return box.replaceChildren(player);
  }
  if (kind === "text") {
    box.replaceChildren(element("p", "hint", "Loading"));
    try {
      let text = "";
      if (size) {
        const response = await fetch(url + "?view", { headers: { Range: `bytes=0-${kMostText - 1}` } });
        if (!response.ok) throw new Error();
        text = await response.text();
      }
      const page = element("pre", "", text || "This file is empty.");
      page.tabIndex = 0; // so that the keyboard can scroll it
      box.replaceChildren(page);
      if (size > kMostText) box.append(element("p", "hint", `Only the first ${formatSize(kMostText)} are shown.`));
    } catch {
      failed();
    }
    return;
  }
  failed();
}

export async function copy(text, button, from) {
  // Browsers allow this only over HTTPS and on this computer itself. Selecting it always works.
  try { await navigator.clipboard.writeText(text); button.textContent = "Copied"; }
  catch { getSelection().selectAllChildren(from); }
}
