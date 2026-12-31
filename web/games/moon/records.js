// The leaderboard and the player's achievements, in a dialog of the game.
export async function showRecords(dialog, element, suits) {
  const status = dialog.querySelector("[role=status]"), rows = dialog.querySelector("tbody"), medals = dialog.querySelector("#medals");
  try {
    const response = await fetch("/api/moon/board");
    if (!response.ok) throw new Error((await response.json()).error);
    const { leaders, achievements, landmarks } = await response.json();
    rows.replaceChildren(...leaders.map((person) => {
      const name = element("th", { scope: "row" }, person.name + (person.you ? " (you)" : ""));
      name.style.setProperty("--suit", suits[person.colour]);
      return element("tr", { className: person.you ? "you" : "" }, element("td", {}, String(person.rank)), name,
        ...[person.score, person.tasks, `${person.found}/${landmarks}`, `${person.achievements}/${achievements.length}`].map((value) => element("td", {}, String(value))));
    }));
    const earned = ({ count, goal }) => count >= goal;
    dialog.querySelector("#medal-count").textContent = `${achievements.filter(earned).length} of ${achievements.length}`;
    medals.replaceChildren(...achievements.map((one) => element("li", { className: earned(one) ? "earned" : "" },
      element("strong", {}, one.name), element("p", {}, one.how),
      earned(one) ? element("small", {}, "Earned") : one.goal > 1 ? element("small", {}, `${one.count.toLocaleString("en")} of ${one.goal.toLocaleString("en")}`) : null,
      earned(one) || one.goal === 1 ? null : element("progress", { max: one.goal, value: one.count, ariaLabel: one.name }))));
    status.textContent = "";
  } catch (error) {
    status.textContent = error instanceof TypeError ? "The records could not be loaded. Close this and try again." : error.message;
  }
}
