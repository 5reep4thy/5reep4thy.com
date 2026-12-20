import { byName, element, icon, keyOf, namesOf, request } from "./api.js";

// A folder tree that loads each level when it is opened. `choose` gets the names.
export function createTree(root, choose) {
  const children = new Map(); // key -> names of the folders inside
  const expanded = new Set([""]);
  let current = "";

  async function load(key) {
    try {
      update(namesOf(key), (await request("GET", namesOf(key), { folder: true })).entries);
    } catch { // deleted or renamed meanwhile
      children.delete(key);
      if (key) expanded.delete(key);
      render();
    }
  }

  function update(names, entries) {
    children.set(keyOf(names), entries.filter((entry) => entry.folder).map((entry) => entry.name).sort(byName));
    render();
  }

  function branch(names) {
    const key = keyOf(names), inside = children.get(key), open = expanded.has(key);
    const item = element("li"), row = element("div", "branch"), name = names.at(-1) ?? "All files";
    row.dataset.folder = key;
    if (names.length && inside?.length !== 0) {
      const toggle = element("button", "toggle", open ? "▾" : "▸");
      toggle.dataset.focus = "toggle:" + key;
      toggle.setAttribute("aria-label", (open ? "Close " : "Open ") + name);
      toggle.setAttribute("aria-expanded", open);
      toggle.addEventListener("click", () => {
        if (open) expanded.delete(key);
        else { expanded.add(key); load(key); }
        render();
      });
      row.append(toggle);
    }
    const button = element("button", "folder-name");
    button.dataset.focus = "name:" + key;
    button.append(icon("folder"), element("span", "", name));
    if (key === current) button.setAttribute("aria-current", "true");
    button.addEventListener("click", () => choose(names));
    row.append(button);
    item.append(row);
    if (open && inside?.length) {
      const list = element("ul");
      list.append(...inside.map((child) => branch([...names, child])));
      item.append(list);
    }
    return item;
  }

  function render() {
    const focused = root.contains(document.activeElement) ? document.activeElement.dataset.focus : null;
    const list = element("ul");
    list.append(branch([]));
    root.replaceChildren(list);
    if (focused) [...root.querySelectorAll("button")].find((button) => button.dataset.focus === focused)?.focus();
  }

  return {
    update,
    // Marks a folder as the current one and opens the way to it.
    show(names) {
      current = keyOf(names);
      for (let depth = 0; depth < names.length; depth++) {
        const key = keyOf(names.slice(0, depth));
        expanded.add(key);
        if (!children.has(key)) load(key);
      }
      render();
    },
    reload: () => Promise.all([...expanded].map(load)),
  };
}
