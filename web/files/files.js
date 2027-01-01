import { byName, call, element, formatSize, icon, keyOf, namesOf, request, urlOf } from "./api.js";
import { createTree } from "./tree.js";
import { upload } from "./uploads.js";
import { copy, showIn } from "./viewer.js";

const $ = (selector) => document.querySelector(selector);
const items = $("#items"), menu = $("#menu");

let folder = [];            // the one on screen
let entries = [];           // what is in it, in the order shown
let selected = new Set();   // names
let anchor = null;          // where a Shift selection starts
let reveal = null;          // what to select in the folder that opens next
let touch = false;          // whether the last press was a finger
const saved = (name, fallback) => { try { return localStorage.getItem(name) ?? fallback; } catch { return fallback; } };
const save = (name, value) => { try { localStorage.setItem(name, value); } catch { /* private window */ } };
let view = saved("files-view", "grid"), sort = saved("files-sort", "name");

const go = (names) => { location.hash = "#/" + keyOf(names); };
const tree = createTree($("#tree"), go);
const entryOf = (name) => entries.find((entry) => entry.name === name);
const selection = () => entries.filter((entry) => selected.has(entry.name));
const things = (list) => (list.length === 1 ? `“${list[0].name}”` : `${list.length} items`);

// ---- What is on screen

let noticeTimer;
function notice(message = "", failed = false) {
  clearTimeout(noticeTimer);
  $("#notice").textContent = message;
  $("#notice").hidden = !message;
  $("#notice").classList.toggle("failed", failed);
  if (message) noticeTimer = setTimeout(notice, failed ? 12000 : 5000);
}

function tile(entry) {
  const item = element("li", "item");
  item.dataset.name = entry.name;
  item.draggable = true;
  if (entry.folder) item.dataset.folder = keyOf([...folder, entry.name]);

  const open = element("button", "open");
  open.title = entry.name; // long names are cut short
  const picture = element("span", "picture");
  picture.append(icon(entry.folder ? "folder" : "file"));
  const extension = /\.([a-z0-9]{1,4})$/i.exec(entry.name)?.[1];
  if (!entry.folder && extension) {
    picture.append(element("span", "extension", extension));
    picture.lastChild.setAttribute("aria-hidden", "true");
  }
  const date = new Date(entry.modified * 1000);
  const when = element("time", "date", date.toLocaleDateString(undefined, { dateStyle: "medium" }));
  when.dateTime = date.toISOString();
  open.append(picture, element("span", "name", entry.name),
    element("span", "size", entry.folder ? "Folder" : formatSize(entry.size)), when);

  const more = element("button", "more", "⋯");
  more.tabIndex = -1; // the same actions are above the list
  more.setAttribute("aria-label", "Actions for " + entry.name);
  item.append(open, more);
  return item;
}

function render() {
  const focused = document.activeElement?.closest?.("#items .item")?.dataset.name;
  entries.sort((a, b) => b.folder - a.folder || (sort !== "name" && b[sort] - a[sort]) || byName(a.name, b.name));
  items.className = view;
  items.replaceChildren(...entries.map(tile));
  for (const button of document.querySelectorAll("[data-view]")) button.setAttribute("aria-pressed", button.dataset.view === view);
  $("#sort").value = sort;
  $("#empty").hidden = entries.length > 0;
  select(entries.filter((entry) => selected.has(entry.name)).map((entry) => entry.name), focused);
  if (focused) tileOf(focused)?.querySelector(".open").focus();
}

const tileOf = (name) => [...items.children].find((item) => item.dataset.name === name);

// Selects exactly these names. `focus` is the one the Tab key lands on.
function select(names, focus = names.at(-1)) {
  selected = new Set(names);
  const stop = tileOf(focus) ?? items.firstElementChild;
  for (const item of items.children) {
    const chosen = selected.has(item.dataset.name);
    const open = item.querySelector(".open");
    item.classList.toggle("selected", chosen);
    open.setAttribute("aria-pressed", chosen);
    open.tabIndex = item === stop ? 0 : -1;
  }
  const list = selection(), files = list.filter((entry) => !entry.folder);
  const enabled = { download: list.length, share: list.length === 1 && files.length, rename: list.length === 1, move: list.length, delete: list.length };
  for (const button of document.querySelectorAll("[data-action]")) button.disabled = !enabled[button.dataset.action];
  const bytes = files.length ? ", " + formatSize(files.reduce((sum, entry) => sum + entry.size, 0)) : "";
  $("#count").textContent = list.length ? `${list.length} of ${entries.length} selected${bytes}`
    : entries.length === 1 ? "1 item" : `${entries.length} items`;
}

const toggle = (name) => select(selected.has(name) ? [...selected].filter((other) => other !== name) : [...selected, name], name);

function selectRange(name) {
  const at = entries.findIndex((entry) => entry.name === name);
  const from = Math.max(0, entries.findIndex((entry) => entry.name === anchor));
  select(entries.slice(Math.min(at, from), Math.max(at, from) + 1).map((entry) => entry.name), name);
}

let latest = 0;
async function refresh() {
  const mine = ++latest; // a slow reply must not replace a newer one
  const shown = folder;
  let found;
  try {
    ({ entries: found } = await request("GET", shown, { folder: true }));
  } catch (error) {
    if (mine !== latest || !$("#signed-out").hidden) return;
    $("#browser").hidden = false;
    entries = [];
    render();
    $("#empty").hidden = true;
    notice(error.message, true);
    return;
  }
  if (mine !== latest) return;
  entries = found;
  $("#signed-out").hidden = true;
  $("#browser").hidden = false;
  render();
  tree.update(shown, found);
}
const changed = () => Promise.all([refresh(), tree.reload()]);

function navigate() {
  try {
    folder = namesOf(location.hash.replace(/^#\/?/, "")).filter(Boolean);
  } catch {
    folder = [];
  }
  selected = new Set(reveal ? [reveal] : []);
  reveal = anchor = null;
  closeMenu();
  stopSearch();
  $("#trail").replaceChildren(...["All files", ...folder].map((name, depth) => {
    const link = element("a", "", name);
    link.href = "#/" + keyOf(folder.slice(0, depth));
    link.draggable = false;
    link.dataset.folder = keyOf(folder.slice(0, depth));
    if (depth === folder.length) link.setAttribute("aria-current", "page");
    return link;
  }));
  tree.show(folder);
  refresh();
}

// ---- Actions

// A folder comes as a zip.
function download(list, from = folder) {
  list.forEach((entry, i) => setTimeout(() => { // browsers drop downloads started at the same moment
    const link = element("a");
    link.href = urlOf([...from, entry.name]) + (entry.folder ? "/?zip" : "");
    link.download = entry.name + (entry.folder ? ".zip" : "");
    link.click();
  }, i * 300));
}

// Shows what the browser can show, and downloads the rest. The arrows in the preview go through `among`.
function open(entry, from = folder, among = entries) {
  if (entry.folder) return go([...from, entry.name]);
  if (!entry.kind) return download([entry], from);
  if (entry.kind === "pdf") return window.open(urlOf([...from, entry.name]) + "?view", "_blank", "noopener");
  preview(entry, from, among.filter((other) => other.kind && other.kind !== "pdf"));
}

let previewed = null; // { entry, from, among }
function preview(entry, from, among) {
  previewed = { entry, from, among };
  $("#preview-name").textContent = entry.name;
  $("#preview-back").hidden = $("#preview-on").hidden = among.length < 2;
  showIn($("#preview .viewer"), { ...entry, url: urlOf([...from, entry.name]) });
  if (!$("#preview").open) $("#preview").showModal();
}
function step(by) {
  const { entry, from, among } = previewed;
  if (among.length > 1) preview(among.at((among.indexOf(entry) + by) % among.length), from, among);
}
$("#preview-back").addEventListener("click", () => step(-1));
$("#preview-on").addEventListener("click", () => step(1));
$("#preview-download").addEventListener("click", () => download([previewed.entry], previewed.from));
$("#preview").addEventListener("close", () => $("#preview .viewer").replaceChildren()); // stops a video
$("#preview").addEventListener("keydown", (event) => {
  if (event.target.matches("video, audio, pre") || !["ArrowLeft", "ArrowRight"].includes(event.key)) return;
  step(event.key === "ArrowLeft" ? -1 : 1);
  event.preventDefault();
});

function share([entry]) {
  const path = keyOf([...folder, entry.name]);
  $("#share-title").textContent = `Share “${entry.name}”`;
  ask($("#share-dialog"), async ({ days }) => {
    const { token, origin } = await call("shares", { body: { path, days: Number(days.value) } });
    $("#link-text").textContent = `${origin || location.origin}/s/#${token}`;
    $("#link-copy").textContent = "Copy";
    $("#link-dialog").showModal();
  });
}
$("#link-copy").addEventListener("click", ({ target }) => copy($("#link-text").textContent, target, $("#link-text")));
$("#link-dialog").addEventListener("close", () => { $("#link-text").textContent = ""; });

async function showLinks() {
  const problem = $("#links-dialog .form-error"), list = $("#links");
  problem.hidden = true;
  if (!$("#links-dialog").open) {
    list.replaceChildren();
    $("#links-dialog").showModal();
  }
  try {
    const { links } = await call("shares");
    list.replaceChildren(...links.map(({ id, path, mine, expiresAt }) => {
      const item = element("li"), text = element("div"), end = element("button", "tool", "End link");
      const until = new Date(expiresAt * 1000).toLocaleString([], { day: "numeric", month: "short", hour: "2-digit", minute: "2-digit" });
      text.append(element("strong", "", path), element("p", "hint", `Works until ${until}${mine ? ", made by you" : ""}`));
      end.setAttribute("aria-label", `End the link to ${path}`);
      end.addEventListener("click", async () => {
        end.disabled = true;
        try { await call("shares/end", { body: { id } }); } catch (error) { notice(error.message, true); }
        showLinks();
      });
      item.append(text, end);
      return item;
    }));
    if (!links.length) list.append(element("li", "hint", "No links right now. Select a file and choose Share link."));
  } catch (error) {
    problem.textContent = error.message;
    problem.hidden = false;
  }
}
$("#show-links").addEventListener("click", showLinks);

// ---- Search, in the names of everything

let searchTimer, asked = 0;
function stopSearch() {
  clearTimeout(searchTimer);
  asked++;
  $("#search").value = "";
  showResults(null);
}
function showResults(found, more = false) {
  $("#results").hidden = !found;
  $(".panes").hidden = $(".actions").hidden = !!found;
  if (!found) return select([...selected]);
  const files = found.map((entry) => ({ ...entry, from: entry.path.split("/").slice(0, -1) }));
  $("#results").replaceChildren(...files.map((entry) => {
    const item = element("li"), main = element("button", "found"), text = element("span", "name", entry.name);
    text.append(element("span", "where", ["All files", ...entry.from].join(" / ")));
    main.append(icon(entry.folder ? "folder" : "file"), text, element("span", "size", entry.folder ? "Folder" : formatSize(entry.size)));
    main.addEventListener("click", () => open(entry, entry.from, [entry]));
    const place = element("button", "tool", "Show in folder");
    place.addEventListener("click", () => {
      reveal = entry.name;
      if (keyOf(entry.from) === keyOf(folder)) navigate();
      else go(entry.from);
    });
    item.append(main, place);
    return item;
  }));
  $("#count").textContent = !files.length ? "Nothing found." : more ? `The first ${files.length} found. Add a word to narrow it down.` : files.length === 1 ? "1 found" : `${files.length} found`;
}
async function search() {
  const words = $("#search").value.trim(), mine = ++asked;
  if (!words) return showResults(null);
  try {
    const { entries: found, more } = await call("files/?search=" + encodeURIComponent(words));
    if (mine === asked) showResults(found.sort((a, b) => byName(a.name, b.name)), more);
  } catch (error) {
    if (mine === asked) notice(error.message, true);
  }
}
$("#search").addEventListener("input", () => {
  clearTimeout(searchTimer);
  searchTimer = setTimeout(search, 250);
});
$("#search").addEventListener("keydown", (event) => { if (event.key === "Escape") { stopSearch(); event.preventDefault(); } });

// Shows a dialog until `work` succeeds or it is closed. Errors appear inside it.
function ask(dialog, work) {
  const form = dialog.querySelector("form"), button = form.querySelector(".primary"), line = form.querySelector(".form-error");
  line.hidden = true;
  button.disabled = false;
  form.onsubmit = async (event) => {
    event.preventDefault();
    button.disabled = true;
    line.hidden = true;
    try {
      await work(form.elements);
      dialog.close();
    } catch (error) {
      line.textContent = error.message;
      line.hidden = false;
    } finally {
      button.disabled = false;
    }
  };
  dialog.showModal();
}
for (const button of document.querySelectorAll("[data-close]"))
  button.addEventListener("click", () => button.closest("dialog").close());

function askName(title, action, value, work) {
  const input = $("#name-dialog input");
  $("#name-title").textContent = title;
  $("#name-dialog .primary").textContent = action;
  ask($("#name-dialog"), () => work(input.value.trim()));
  input.value = value;
  input.focus();
  const dot = value.lastIndexOf(".");
  input.setSelectionRange(0, dot > 0 ? dot : value.length);
}

function newFolder() {
  const into = folder;
  askName("New folder", "Create folder", "", async (name) => {
    await request("POST", [...into, name], { folder: true });
    selected = new Set([name]);
    await changed();
  });
}

function rename(entry) {
  const inside = folder;
  askName(entry.folder ? "Rename folder" : "Rename file", "Rename", entry.name, async (name) => {
    if (name === entry.name) return;
    await request("POST", [...inside, entry.name], { to: [...inside, name] });
    selected = new Set([name]);
    await changed();
  });
}

// Runs `work` for each entry, carrying on past failures, and reports them together.
async function each(list, work, done) {
  const failures = [];
  for (const entry of list) {
    try { await work(entry); } catch (error) { failures.push(`“${entry.name}”: ${error.message}`); }
  }
  await changed();
  if (failures.length) throw new Error(failures.slice(0, 3).join(" ") + (failures.length > 3 ? ` And ${failures.length - 3} more.` : ""));
  notice(done);
}

const moveTo = (list, from, to) => each(list,
  (entry) => request("POST", [...from, entry.name], { to: [...to, entry.name] }),
  `Moved ${things(list)} to “${to.at(-1) ?? "All files"}”.`);

function move(list) {
  const from = folder, title = $("#move-title");
  let to = from;
  title.textContent = `Move ${things(list)}`;
  const places = createTree($("#destinations"), (names) => { to = names; places.show(names); });
  places.show(from);
  places.reload();
  ask($("#move-dialog"), () => {
    if (keyOf(to) === keyOf(from)) throw new Error("Choose a different folder.");
    return moveTo(list, from, to);
  });
}

function remove(list) {
  const from = folder, folders = list.some((entry) => entry.folder);
  $("#delete-title").textContent = `Delete ${things(list)}?`;
  $("#delete-text").textContent = (!folders ? "" : list.length === 1 ? "Everything inside it is deleted too. " : "Everything inside folders is deleted too. ") + "It will be gone for everyone, and this cannot be undone.";
  ask($("#delete-dialog"), () => each(list,
    (entry) => request("DELETE", [...from, entry.name], { folder: entry.folder }), `Deleted ${things(list)}.`));
}

const actions = {
  download, share, move, delete: remove,
  rename: ([entry]) => rename(entry),
};
for (const button of document.querySelectorAll("[data-action]"))
  button.addEventListener("click", () => actions[button.dataset.action](selection()));
for (const button of document.querySelectorAll("[data-view]"))
  button.addEventListener("click", () => { view = button.dataset.view; save("files-view", view); render(); });
$("#sort").addEventListener("change", ({ target }) => { sort = target.value; save("files-sort", sort); render(); });
$("#new-folder").addEventListener("click", newFolder);

// ---- Menu

function openMenu(x, y, choices) {
  menu.replaceChildren(...choices.map(([label, run]) => {
    const button = element("button", "", label);
    button.setAttribute("role", "menuitem");
    button.addEventListener("click", () => { closeMenu(); run(); });
    return button;
  }));
  menu.hidden = false;
  menu.style.left = Math.max(8, Math.min(x, innerWidth - menu.offsetWidth - 8)) + "px";
  menu.style.top = Math.max(8, Math.min(y, innerHeight - menu.offsetHeight - 8)) + "px";
  menu.firstChild.focus();
}
function closeMenu() { menu.hidden = true; }

function itemMenu(name, x, y) {
  if (!selected.has(name)) select([name]);
  anchor = name;
  const list = selection(), [first] = list, choices = [];
  if (list.length === 1 && (first.folder || first.kind)) choices.push(["Open", () => open(first)]);
  choices.push(["Download", () => download(list)]);
  if (list.length === 1 && !first.folder) choices.push(["Share link", () => share(list)]);
  if (list.length === 1) choices.push(["Rename", () => rename(first)]);
  choices.push(["Move", () => move(list)], ["Delete", () => remove(list)]);
  openMenu(x, y, choices);
}

$("#content").addEventListener("contextmenu", (event) => {
  event.preventDefault();
  const item = event.target.closest(".item");
  if (item) return itemMenu(item.dataset.name, event.clientX, event.clientY);
  select([]);
  openMenu(event.clientX, event.clientY, [["New folder", newFolder], ["Upload files", () => $("#pick").click()]]);
});
addEventListener("pointerdown", (event) => {
  touch = event.pointerType === "touch";
  if (!menu.contains(event.target)) closeMenu();
}, true);
addEventListener("scroll", closeMenu, true);
addEventListener("resize", closeMenu);
menu.addEventListener("keydown", (event) => {
  const buttons = [...menu.children], at = buttons.indexOf(document.activeElement);
  const to = { ArrowDown: at + 1, ArrowUp: at - 1, Home: 0, End: -1 }[event.key];
  if (to !== undefined) buttons.at(to % buttons.length).focus();
  else if (event.key === "Escape" || event.key === "Tab") {
    closeMenu();
    (tileOf([...selected].at(-1)) ?? items.firstElementChild)?.querySelector(".open").focus();
  } else return;
  event.preventDefault();
});

// ---- Mouse, touch and keyboard

$("#content").addEventListener("click", (event) => {
  const item = event.target.closest(".item");
  if (!item) return select([]);
  const { name } = item.dataset;
  const more = event.target.closest(".more");
  if (more) {
    const box = more.getBoundingClientRect();
    return itemMenu(name, box.left, box.bottom);
  }
  if (event.detail === 0 || touch) return open(entryOf(name)); // a screen reader, or a tap
  if (event.shiftKey) return selectRange(name);
  anchor = name;
  if (event.metaKey || event.ctrlKey) toggle(name);
  else select([name]);
});
$("#content").addEventListener("dblclick", (event) => {
  const item = event.target.closest(".item");
  if (item && !touch && !event.target.closest(".more")) open(entryOf(item.dataset.name));
});

items.addEventListener("keydown", (event) => {
  const name = event.target.closest(".item")?.dataset.name;
  if (!name) return;
  const at = entries.findIndex((entry) => entry.name === name), last = entries.length - 1;
  const top = items.firstElementChild.offsetTop;
  const columns = [...items.children].filter((item) => item.offsetTop === top).length;
  const command = event.metaKey || event.ctrlKey;
  const steps = { ArrowRight: 1, ArrowLeft: -1, ArrowDown: columns, ArrowUp: -columns, Home: -at, End: last - at };
  if (event.key in steps && !command && !event.altKey) {
    const to = at + steps[event.key];
    if (to >= 0 && to <= last) {
      const next = entries[to].name;
      if (event.shiftKey) selectRange(next);
      else { anchor = next; select([next]); }
      tileOf(next).querySelector(".open").focus();
    }
  } else if (event.key === "Enter" && event.target.matches(".open")) open(entryOf(name));
  else if (event.key === " " && event.target.matches(".open")) { anchor = name; toggle(name); }
  else if (event.key === "a" && command) select(entries.map((entry) => entry.name), name);
  else if (event.key === "Escape") select([], name);
  else if (event.key === "F2") { select([name]); rename(entryOf(name)); }
  else if (event.key === "Delete" || (event.key === "Backspace" && event.metaKey)) {
    if (!selected.size) select([name]);
    remove(selection());
  } else return;
  event.preventDefault();
});
items.addEventListener("keyup", (event) => { if (event.key === " " && event.target.matches(".open")) event.preventDefault(); });

// ---- Dragging: items onto folders, and files from the computer onto the page

let dragged = null; // { from, list }
let target = null;
items.addEventListener("dragstart", (event) => {
  const { name } = event.target.closest(".item").dataset;
  if (!selected.has(name)) select([name]);
  dragged = { from: folder, list: selection() };
  event.dataTransfer.effectAllowed = "move";
  event.dataTransfer.setData("text/plain", dragged.list.map((entry) => entry.name).join("\n"));
});

// The folder a drop would go to, or null if it would do nothing.
function destination(event) {
  const over = event.target.closest?.("[data-folder]")?.dataset.folder;
  if (!dragged) return over ?? keyOf(folder);
  if (over === undefined || over === keyOf(dragged.from)) return null;
  const inside = dragged.list.some((entry) => `${over}/`.startsWith(keyOf([...dragged.from, entry.name]) + "/"));
  return inside ? null : over;
}
const accepts = (event) => !$("#browser").hidden && !document.querySelector("dialog[open]") &&
  (dragged || event.dataTransfer?.types.includes("Files"));
function mark(node) {
  if (node === target) return;
  target?.classList.remove("drop-target");
  target = node;
  target?.classList.add("drop-target");
}
addEventListener("dragover", (event) => {
  if (!accepts(event)) return;
  const to = destination(event);
  if (to === null) return mark(null);
  event.preventDefault();
  event.dataTransfer.dropEffect = dragged ? "move" : "copy";
  mark(event.target.closest?.("[data-folder]") ?? $(".explorer"));
});
addEventListener("dragleave", (event) => { if (!event.relatedTarget) mark(null); });
addEventListener("dragend", () => { dragged = null; mark(null); });
addEventListener("drop", async (event) => {
  if (!accepts(event)) return;
  const to = destination(event), moving = dragged;
  mark(null);
  dragged = null;
  if (to === null) return;
  event.preventDefault();
  if (moving) {
    try { await moveTo(moving.list, moving.from, namesOf(to)); } catch (error) { notice(error.message, true); }
    return;
  }
  const dropped = [...event.dataTransfer.items].filter((item) => item.kind === "file");
  const isFolder = (item) => item.webkitGetAsEntry?.()?.isDirectory;
  const files = dropped.filter((item) => !isFolder(item)).map((item) => item.getAsFile()).filter(Boolean);
  if (dropped.some(isFolder)) notice("Folders cannot be uploaded. Make the folder here, then drop the files into it.", true);
  uploadTo(files, namesOf(to));
});

const uploadTo = (files, into) => upload(files, into,
  new Set(keyOf(into) === keyOf(folder) ? entries.map((entry) => entry.name) : []), changed);
$("#pick").addEventListener("change", ({ target: input }) => {
  uploadTo([...input.files], folder);
  input.value = ""; // so that the same file can be chosen again
});

addEventListener("signed-out", () => {
  $("#browser").hidden = true;
  $("#signed-out").hidden = false;
  for (const dialog of document.querySelectorAll("dialog[open]")) dialog.close();
});
addEventListener("hashchange", navigate);
navigate();
