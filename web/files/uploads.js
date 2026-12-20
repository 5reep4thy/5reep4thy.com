import { element, formatSize, urlOf } from "./api.js";

const list = document.querySelector("#uploads");
let queue = Promise.resolve(); // one at a time, so that each gets the full speed of the connection

// Uploads files into a folder. `taken` holds names known to be in use there.
export function upload(files, folder, taken, changed) {
  for (const file of files) {
    const item = element("li"), state = element("span", "state", "Waiting");
    const bar = element("progress"), button = element("button", "quiet", "Cancel");
    bar.max = 1;
    bar.value = 0;
    bar.setAttribute("aria-label", "Uploading " + file.name);
    item.append(element("span", "name", file.name), state, bar, button);
    list.append(item);
    list.hidden = false;

    const request = new XMLHttpRequest(); // fetch cannot report upload progress
    let finished = false;
    const remove = () => {
      item.remove();
      list.hidden = !list.children.length;
    };
    const fail = (message) => {
      finished = true;
      state.textContent = message;
      state.classList.add("failed");
      bar.remove();
      button.textContent = "Dismiss";
    };
    button.addEventListener("click", () => {
      const cancelled = !finished;
      finished = true;
      if (cancelled) request.abort();
      remove();
    });

    if (taken.has(file.name)) {
      fail("There is already something with that name.");
      continue;
    }
    taken.add(file.name);
    queue = queue.then(() => new Promise((done) => {
      if (finished) return done(); // cancelled while waiting
      request.upload.addEventListener("progress", ({ loaded, total }) => {
        bar.value = total ? loaded / total : 1;
        state.textContent = loaded < total ? `${formatSize(loaded)} of ${formatSize(total)}` : "Finishing";
      });
      request.addEventListener("load", () => {
        if (request.status === 201) {
          finished = true;
          return remove();
        }
        if (request.status === 401) dispatchEvent(new Event("signed-out"));
        let message = request.status === 507 ? "There is not enough free space on the server." : "The upload failed. Try again.";
        try { message = JSON.parse(request.responseText).error ?? message; } catch { /* keep it */ }
        fail(message);
      });
      request.addEventListener("error", () => fail("The connection was lost, or this is not a file. Try again."));
      request.addEventListener("loadend", () => { changed(); done(); });
      request.open("PUT", urlOf([...folder, file.name]));
      request.setRequestHeader("X-Site", "1");
      request.setRequestHeader("Content-Type", "application/octet-stream");
      request.send(file);
    }));
  }
}

addEventListener("beforeunload", (event) => {
  if (list.querySelector("progress")) event.preventDefault();
});
