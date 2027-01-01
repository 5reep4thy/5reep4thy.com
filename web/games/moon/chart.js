// The maps and the compass, drawn from above with north up. The game works out the relief.
const world = 8192;  // metres across the relief
// What the large map shows: the land around the base, or the far side for whoever is there.
export const mapArea = ({ x, z }) => x > 3000 && z < -3000 ? { x: 3600, z: -3600, shown: 980 } : { x: 0, z: 0, shown: 6600 };
const onRim = ["task", "base", "ping", "sos", "station", "site", "gate", "far"];
let relief;

export function setRelief(pixels, size) {
  relief = new OffscreenCanvas(size, size);
  relief.getContext("2d").putImageData(new ImageData(new Uint8ClampedArray(pixels.buffer), size, size), 0, 0);
}

function dot(context, x, y, { kind, color }, scale) {
  context.beginPath();
  if (kind === "task" || kind === "site") {
    context.moveTo(x, y - 7 * scale); context.lineTo(x + 6 * scale, y); context.lineTo(x, y + 7 * scale); context.lineTo(x - 6 * scale, y);
    context.closePath();
  } else if (kind === "base") {
    context.rect(x - 5 * scale, y - 5 * scale, 10 * scale, 10 * scale);
  } else {
    context.arc(x, y, ({ gate: 5, far: 5, scan: 4.5, find: 4, item: 2.5, person: 5, ping: 6, landmark: 3.5, alien: 3.5, sos: 7, station: 5 }[kind] ?? 3) * scale, 0, 7);
  }
  context.fillStyle = color;
  context.fill();
  context.lineWidth = 1.5 * scale;
  context.strokeStyle = "rgb(0 0 0 / 0.75)";
  context.stroke();
}
function arrow(context, x, y, heading, color, scale) {
  context.save();
  context.translate(x, y);
  context.rotate(-heading);
  context.beginPath();
  context.moveTo(0, -10 * scale); context.lineTo(7 * scale, 8 * scale); context.lineTo(0, 4 * scale); context.lineTo(-7 * scale, 8 * scale);
  context.closePath();
  context.fillStyle = color;
  context.fill();
  context.lineWidth = 2 * scale;
  context.strokeStyle = "#000";
  context.stroke();
  context.restore();
}

export function drawMini(canvas, { x, z, heading, places, me }) {
  const context = canvas.getContext("2d"), size = canvas.width, reach = 220, half = size / 2, scale = half / reach;
  context.clearRect(0, 0, size, size);
  context.save();
  context.beginPath();
  context.arc(half, half, half, 0, 7);
  context.clip();
  const pixel = relief.width / world;
  context.fillStyle = "#1a1e27";
  context.fillRect(0, 0, size, size);
  context.drawImage(relief, (x + world / 2 - reach) * pixel, (z + world / 2 - reach) * pixel, 2 * reach * pixel, 2 * reach * pixel, 0, 0, size, size);
  for (const place of places) {
    let dx = (place.x - x) * scale, dy = (place.z - z) * scale;
    const off = Math.hypot(dx, dy), edge = half - 9;
    if (off > edge) {
      if (!onRim.includes(place.kind)) continue;
      dx *= edge / off; dy *= edge / off;  // on the rim, to show the way
    }
    dot(context, half + dx, half + dy, place, 0.85);
  }
  arrow(context, half, half, heading, me, 0.8);
  context.restore();
}

export function drawMap(canvas, { x, z, heading, places, me }) {
  const area = mapArea({ x, z }), { shown } = area, context = canvas.getContext("2d"), size = canvas.width, scale = size / shown;
  const pixel = relief.width / world;
  context.fillStyle = "#1a1e27";
  context.fillRect(0, 0, size, size);
  context.drawImage(relief, (area.x + world / 2 - shown / 2) * pixel, (area.z + world / 2 - shown / 2) * pixel, shown * pixel, shown * pixel, 0, 0, size, size);
  const across = (value) => (value - area.x + shown / 2) * scale, down = (value) => (value - area.z + shown / 2) * scale;
  const margin = (value) => Math.max(18, Math.min(size - 18, value));
  context.strokeStyle = "rgb(255 255 255 / 0.35)";
  context.lineWidth = 1.5;
  context.beginPath();
  context.arc(size / 2, size / 2, (area.x ? 330 : 3000) * scale, 0, 7);
  context.stroke();
  context.font = "600 21px 'Avenir Next', 'Segoe UI', system-ui, sans-serif";
  context.textBaseline = "middle";
  for (const place of places) {
    if (["item", "alien", "pylon", "helper", "breaker", "lever", "thing", "rack"].includes(place.kind)) continue;
    let px = across(place.x), py = down(place.z);
    if (px < 0 || py < 0 || px > size || py > size) {
      if (!onRim.includes(place.kind)) continue;
      px = margin(px), py = margin(py);  // somewhere beyond the edge
    }
    dot(context, px, py, place, 1.6);
    if (place.kind === "rover") continue;
    context.lineWidth = 5;
    context.strokeStyle = "rgb(0 0 0 / 0.8)";
    context.fillStyle = "#fff";
    const left = px > size * 0.8;
    context.textAlign = left ? "right" : "left";
    context.strokeText(place.text, px + (left ? -16 : 16), py);
    context.fillText(place.text, px + (left ? -16 : 16), py);
  }
  context.textAlign = "left";
  arrow(context, across(x), down(z), heading, me, 1.9);
}

// Down in the tunnels there is no map, only a chart of where this player and those in touch have
// been. `chart` has a byte for each cell. Without `reach`, all of it is shown.
export function drawChart(canvas, { x, z, heading, places, me }, { cells, across, down, cell, west, north }, reach) {
  const context = canvas.getContext("2d"), size = canvas.width, half = size / 2;
  const scale = reach ? half / reach : size / (across * cell);
  const left = reach ? x - reach : west, top = reach ? z - reach : north - (across - down) * cell / 2;
  context.save();
  context.clearRect(0, 0, size, size);
  if (reach) { context.beginPath(); context.arc(half, half, half, 0, 7); context.clip(); }
  context.fillStyle = "#0b0d12";
  context.fillRect(0, 0, size, size);
  context.fillStyle = "#6c7486";
  for (let j = 0; j < down; j++)
    for (let i = 0; i < across; i++)
      if (cells[j * across + i]) context.fillRect((west + i * cell - left) * scale - 0.5, (north + j * cell - top) * scale - 0.5, cell * scale + 1, cell * scale + 1);
  context.font = "600 21px 'Avenir Next', 'Segoe UI', system-ui, sans-serif";
  context.textBaseline = "middle";
  for (const place of places) {
    const px = (place.x - left) * scale, py = (place.z - top) * scale;
    dot(context, px, py, place, reach ? 0.85 : 1.6);
    if (reach) continue;
    context.fillStyle = "#fff";
    context.fillText(place.text, px + 16, py);
  }
  arrow(context, (x - left) * scale, (z - top) * scale, heading, me, reach ? 0.8 : 1.9);
  context.restore();
}

export function drawCompass(canvas, { x, z, heading, places }) {
  const context = canvas.getContext("2d"), { width, height } = canvas, wide = Math.PI * 0.75;
  context.clearRect(0, 0, width, height);
  context.textAlign = "center";
  context.shadowColor = "#000";
  context.shadowBlur = 5;
  const place = (angle) => {
    const off = Math.atan2(Math.sin(angle), Math.cos(angle));
    return Math.abs(off) < wide / 2 ? { at: width / 2 + (off / wide) * width, fade: 1 - Math.abs(off) / (wide / 2) } : null;
  };
  // A heading of 0 is north, and grows to the left.
  for (let i = 0; i < 24; i++) {
    const spot = place((i * Math.PI) / 12 + heading);
    if (!spot) continue;
    context.globalAlpha = Math.min(1, spot.fade * 2);
    context.fillStyle = "#fff";
    if (i % 6 === 0) {
      context.font = "600 26px Futura, 'Jost', 'Century Gothic', sans-serif";
      context.fillText("NESW"[i / 6], spot.at, 25);
    } else {
      context.fillRect(spot.at - 1, i % 3 ? 14 : 9, 2, i % 3 ? 8 : 14);
    }
  }
  for (const target of places) {
    if (!onRim.includes(target.kind)) continue;
    const spot = place(Math.atan2(target.x - x, -(target.z - z)) + heading);
    if (!spot) continue;
    context.globalAlpha = Math.min(1, spot.fade * 2);
    dot(context, spot.at, height - 11, target, 1.1);
  }
  context.globalAlpha = 1;
}
