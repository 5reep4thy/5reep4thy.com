// The computer on the player's wrist, for first person. The game shows this picture on its screen.
import { drawChart, drawMini } from "/games/moon/chart.js";

const canvas = new OffscreenCanvas(640, 400), map = new OffscreenCanvas(300, 300);
const shown = { task: 1, site: 1, base: 1, sos: 1, station: 1, person: 1, cave: 1, gate: 1, far: 1, scan: 1 };
const metres = (far) => far >= 1000 ? `${(far / 1000).toFixed(1)} km` : `${Math.round(far)} m`;

export function drawWrist({ oxygen, fuel, health, speed, mode, view, chart, signal, tasks, shift, time }) {
  const context = canvas.getContext("2d"), below = mode === 6;
  const text = (words, x, y, size, color = "#dfe9f5", align = "left") => {
    context.font = `600 ${size}px "Avenir Next", "Segoe UI", system-ui, sans-serif`;
    context.textAlign = align;
    context.fillStyle = color;
    context.fillText(words, x, y);
  };
  context.fillStyle = "#071019";
  context.fillRect(0, 0, 640, 400);
  if (!view) return canvas;
  text(time.toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" }), 20, 42, 30);
  const left = shift ? Math.max(0, Math.ceil((shift.end - performance.now()) / 1000)) : 0;
  text(below ? (signal.base ? "Base in reach" : signal.linked ? "No base" : "No signal") : `Shift ${Math.floor(left / 60)}:${String(left % 60).padStart(2, "0")}`, 620, 42, 26, below && !signal.base ? "#ffb866" : "#8ff0b0", "right");

  if (below && chart) drawChart(map, view, chart, 45);
  else drawMini(map, view);
  context.drawImage(map, 14, 66, 320, 320);

  for (const [i, [name, value, low]] of [["Oxygen", oxygen, 0.25], ["Health", health, 0.35], ["Jetpack", fuel, 0.2]].entries()) {
    const y = 92 + i * 46, color = value < low ? "#ff6a55" : "#9fd0ff";
    text(name, 356, y, 22, value < low ? color : "#dfe9f5");
    context.fillStyle = "#1d2b3a";
    context.fillRect(462, y - 15, 158, 14);
    context.fillStyle = color;
    context.fillRect(462, y - 15, 158 * value, 14);
  }
  text(`${Math.round(speed * 3.6)} km/h`, 356, 236, 22);
  text(below ? "" : tasks === 1 ? "1 task" : `${tasks} tasks`, 620, 236, 22, "#dfe9f5", "right");
  // The nearest places, with an arrow for the way there.
  const places = view.places.filter(({ kind, distance }) => shown[kind] && distance > 2).sort((a, b) => a.distance - b.distance).slice(0, 4);
  for (const [i, { text: name, color, distance, x, z }] of places.entries()) {
    const y = 278 + i * 34;
    context.save();
    context.translate(366, y - 7);
    context.rotate(Math.atan2(x - view.x, -(z - view.z)) + view.heading);
    context.beginPath();
    context.moveTo(0, -11); context.lineTo(8, 9); context.lineTo(0, 4); context.lineTo(-8, 9);
    context.closePath();
    context.fillStyle = color;
    context.fill();
    context.restore();
    context.save();
    context.beginPath();
    context.rect(386, y - 26, 150, 36);
    context.clip();
    text(name, 386, y, 21);
    context.restore();
    text(metres(distance), 622, y, 21, "#a9b8cc", "right");
  }
  return canvas;
}
