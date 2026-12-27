// Says who is on the Moon right now.
try {
  const response = await fetch("/api/moon");
  const { online, level, signedIn } = await response.json();
  const status = document.querySelector("#moon-status");
  const people = online === 0 ? "Nobody is there right now" : online === 1 ? "1 person is there right now" : `${online} people are there right now`;
  status.textContent = `${people}. The base is at level ${level}.${signedIn ? "" : " You need an account on this site to play."}`;
} catch {
  // The text in the page will do.
}
