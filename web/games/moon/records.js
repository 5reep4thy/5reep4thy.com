// The leaderboard and the player's achievements, in a dialog of the game.
export async function showRecords(dialog, element, suits) {
  const status = dialog.querySelector("[role=status]"), rows = dialog.querySelector("tbody"), medals = dialog.querySelector("#medals");
  try {
    const response = await fetch("/api/moon/board");
    if (!response.ok) throw new Error((await response.json()).error);
    const { leaders, races, achievements, landmarks } = await response.json();
    rows.replaceChildren(...leaders.map((person) => {
      const name = element("th", { scope: "row" }, person.name + (person.you ? " (you)" : ""));
      name.style.setProperty("--suit", suits[person.colour]);
      return element("tr", { className: person.you ? "you" : "" }, element("td", {}, String(person.rank)), name,
        ...[person.score, person.tasks, `${person.found}/${landmarks}`, `${person.achievements}/${achievements.length}`].map((value) => element("td", {}, String(value))));
    }));
    const course = dialog.querySelector("#races ol");
    course.replaceChildren(...races.map(({ name, colour, ms, you }) => {
      const line = element("li", { className: you ? "you" : "" }, element("b", {}, name + (you ? " (you)" : "")), element("span", {}, `${Math.floor(ms / 60000)}:${((ms % 60000) / 1000).toFixed(2).padStart(5, "0")}`));
      line.style.setProperty("--suit", suits[colour]);
      return line;
    }));
    if (!races.length) course.append(element("li", {}, "Nobody has finished a race yet. The start is south-east of the base."));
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
