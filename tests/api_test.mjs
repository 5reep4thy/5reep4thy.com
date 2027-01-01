// End-to-end test: starts real servers on an empty database and drives the API.
//   node tests/api_test.mjs   (Node 18 or newer, after building)
import assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import { randomBytes, randomUUID } from "node:crypto";
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, statSync, symlinkSync, writeFileSync } from "node:fs";
import { createServer } from "node:http";
import { connect } from "node:net";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";

const root = fileURLToPath(new URL("..", import.meta.url));
const data = mkdtempSync(join(tmpdir(), "5reep4thy-com-test-"));
const PORT = 18080, SITE = `http://127.0.0.1:${PORT}`;
const env = (extra) => ({ ...process.env, SITE_DATA: data, SITE_PORT: String(PORT), ...extra });
let server, log = "";

// Waits for a line in the server's log, as it can arrive just after the response.
async function logged(line) {
  for (let i = 0; i < 100 && !log.split("\n").includes(line); i++) await new Promise((r) => setTimeout(r, 20));
  assert.ok(log.split("\n").includes(line), `not in the log: ${line}\n${log}`);
}
async function start(extra = {}) {
  log = "";
  server = spawn(join(root, "build/5reep4thy-com-backend"), { cwd: root, env: env(extra) });
  await new Promise((resolve, reject) => {
    server.stdout.on("data", (chunk) => { log += chunk; if (log.includes("Serving")) resolve(); });
    server.stderr.on("data", (chunk) => process.stderr.write(chunk));
    server.on("exit", (code) => reject(new Error("server exited: " + code)));
  });
}
const stop = () => new Promise((resolve) => {
  server.removeAllListeners("exit");
  server.on("exit", resolve);
  server.kill();
});
const admin = (args, input = "") =>
  spawnSync(join(root, "build/5reep4thy-com-backend"), args, { cwd: root, env: env(), input, encoding: "utf8" });

// One browser: keeps its own cookie.
function browser() {
  const self = { cookie: "", async call(path, body, headers = { "X-Site": "1" }) {
    const res = await fetch(`${SITE}/api/${path}`, body === undefined
      ? { headers: { cookie: self.cookie } }
      : { method: "POST", headers: { ...headers, cookie: self.cookie }, body: JSON.stringify(body) });
    const set = res.headers.get("set-cookie");
    if (set) self.cookie = set.split(";")[0];
    return { status: res.status, set, retry: Number(res.headers.get("retry-after")), ...(await res.json()) };
  } };
  return self;
}
const raw = (text) => new Promise((resolve) => {
  let out = "";
  const socket = connect(PORT, "127.0.0.1", () => socket.write(text));
  socket.on("data", (d) => (out += d)).on("close", () => resolve(out)).on("error", () => resolve(out));
});
const get = (path) => raw(`GET ${path} HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n`);

const email = "pat@example.com", password = "orbit " + randomUUID(), next = "comet " + randomUUID();
const a = browser(), b = browser();
const tests = [];
const test = (name, run) => tests.push([name, run]);

test("pages, security headers, ETag, HEAD and redirects", async () => {
  const res = await fetch(SITE + "/");
  assert.equal(res.status, 200);
  assert.match(res.headers.get("content-security-policy"), /default-src 'none'/);
  assert.equal((await fetch(SITE + "/", { headers: { "if-none-match": res.headers.get("etag") } })).status, 304);
  const head = await fetch(SITE + "/", { method: "HEAD" });
  assert.equal(head.headers.get("content-length"), String((await res.arrayBuffer()).byteLength));
  assert.equal((await fetch(SITE + "/account", { redirect: "manual" })).headers.get("location"), "/account/");
});
test("files outside web/ are unreachable", async () => {
  for (const path of ["/../CMakeLists.txt", "/..%2fCMakeLists.txt", "/account/../../data/accounts.db"])
    assert.match(await get(path), /^HTTP\/1.1 404/, path);
});
test("releases are public, newest first, and only the published file is served", async () => {
  const folder = join(data, "releases");
  assert.deepEqual(await (await fetch(SITE + "/api/releases")).json(), { apps: [] });
  const publish = (version, code, file = `demo-${version}.apk`) => {
    mkdirSync(join(folder, "demo", version), { recursive: true });
    writeFileSync(join(folder, "demo", version, file), "build " + version);
    writeFileSync(join(folder, "demo", version, "release.json"), JSON.stringify({ code, file }));
  };
  publish("1.9", 9);
  publish("1.10", 10);
  publish(".new-abc", 11);
  publish("broken", 12);
  writeFileSync(join(folder, "demo/broken/release.json"), JSON.stringify({ code: 12, file: "../../../accounts.db" }));
  writeFileSync(join(folder, "demo/app.json"), JSON.stringify({ name: "Demo" }));
  symlinkSync(data, join(folder, "link"));

  const { apps } = await (await fetch(SITE + "/api/releases")).json();
  assert.deepEqual(apps.map((app) => [app.id, app.name]), [["demo", "Demo"]]);
  assert.deepEqual(apps[0].releases.map((r) => [r.version, r.size]), [["1.10", 10], ["1.9", 9]]);

  const url = SITE + "/downloads/demo/1.10/demo-1.10.apk";
  const res = await fetch(url);
  assert.equal(await res.text(), "build 1.10");
  assert.equal(res.headers.get("content-type"), "application/vnd.android.package-archive");
  assert.equal(res.headers.get("content-disposition"), 'attachment; filename="demo-1.10.apk"');
  assert.match(await raw("HEAD /downloads/demo/1.10/demo-1.10.apk HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n"),
    /^HTTP\/1.1 200[^]*Content-Length: 10\r\n[^]*\r\n\r\n$/);
  assert.equal((await fetch(url, { method: "POST", body: "x" })).status, 405);
  for (const path of ["", "demo", "demo/1.10", "demo/1.10/", "demo/1.10/release.json", "demo/.new-abc/demo-.new-abc.apk",
    "demo/broken/../../../accounts.db", "../accounts.db", "%2e%2e/accounts.db", "link/releases/demo", "demo/2.0/demo-2.0.apk"])
    assert.match(await get("/downloads/" + path), /^HTTP\/1.1 404/, path);
});
test("malformed and oversized requests are refused without harm", async () => {
  await raw("not http\r\n\r\n");
  assert.match(await raw("POST /api/login HTTP/1.1\r\nHost: localhost\r\nContent-Length: 99999999\r\n\r\n"), /^HTTP\/1.1 413/);
  const bad = await fetch(SITE + "/api/login", { method: "POST", headers: { "X-Site": "1" }, body: "{nope" });
  assert.equal(bad.status, 400);
  assert.equal((await a.call("login", { email: 5, password: null })).status, 400);
});
test("sign-up checks the email and password", async () => {
  for (const bad of ["", "pat", "pat@", "@example.com", "pat@localhost", "a b@example.com", "pat@a@example.com", "<pat>@example.com"])
    assert.equal((await a.call("signup", { email: bad, password })).status, 400, bad);
  for (const bad of ["", "elevenchars", "aaaaaaaaaaaaaaaa", email.toUpperCase(), "x1".repeat(600)])
    assert.equal((await a.call("signup", { email, password: bad })).status, 400, bad);
});
test("sign up, stay signed in, and the email is the username in any case", async () => {
  assert.equal((await a.call("session")).signedIn, false);
  const created = await a.call("signup", { email: "  Pat@Example.com ", password });
  assert.equal(created.status, 201);
  assert.equal(created.email, email);
  assert.match(created.set, /HttpOnly; SameSite=Lax/);
  assert.doesNotMatch(created.set, /Secure/);
  assert.equal((await a.call("session")).email, email);
  assert.equal((await b.call("signup", { email: "PAT@example.com", password })).status, 409);
  assert.equal((await b.call("login", { email: "PAT@EXAMPLE.COM", password })).status, 200);
});
test("wrong password and unknown email look the same", async () => {
  const c = browser();
  const wrong = await c.call("login", { email, password: next });
  const unknown = await c.call("login", { email: "nobody@example.com", password: next });
  assert.equal(wrong.status, 403);
  assert.deepEqual([unknown.status, unknown.error], [wrong.status, wrong.error]);
  assert.equal(c.cookie, "");
});
test("cookie is Secure behind an HTTPS hostname, and works by IP address", async () => {
  const body = JSON.stringify({ email, password });
  const login = (host) => raw(`POST /api/login HTTP/1.1\r\nHost: ${host}\r\nX-Site: 1\r\nConnection: close\r\nContent-Length: ${body.length}\r\n\r\n${body}`);
  for (const host of ["laptop.example.ts.net", "192.168.1.50.example.com"])
    assert.match(await login(host), /^HTTP\/1.1 200[^]*Set-Cookie: .*; Secure/, host);
  for (const host of ["192.168.1.50:8080", "[fe80::1]:8080", "localhost"]) {
    const reply = await login(host);
    assert.match(reply, /^HTTP\/1.1 200[^]*Set-Cookie: /, host);
    assert.doesNotMatch(reply, /Secure/, host);
  }
});
test("no session or no header means no access", async () => {
  const c = browser();
  for (const path of ["password", "email", "delete-account"]) {
    assert.equal((await c.call(path, {})).status, 401, path);
    assert.equal((await a.call(path, { password }, {})).status, 403, path);
  }
  c.cookie = "site_session=" + "0".repeat(64);
  assert.equal((await c.call("session")).signedIn, false);
});
test("the database holds no password or session token, and only its owner can read it", async () => {
  const file = readFileSync(join(data, "accounts.db"), "latin1");
  assert.ok(file.includes(email) && file.includes("scrypt-16-8-2$"));
  assert.ok(!file.includes(password) && !file.includes(a.cookie.split("=")[1]));
  assert.equal(statSync(join(data, "accounts.db")).mode & 0o077, 0);
});
test("changing the password needs the old one and signs out other devices", async () => {
  assert.equal((await a.call("password", { password: next, newPassword: next })).status, 403);
  assert.equal((await a.call("password", { password, newPassword: "short" })).status, 400);
  assert.equal((await b.call("session")).signedIn, true);
  assert.equal((await a.call("password", { password, newPassword: next })).status, 200);
  assert.equal((await a.call("session")).signedIn, true);
  assert.equal((await b.call("session")).signedIn, false);
  assert.equal((await b.call("login", { email, password })).status, 403);
  assert.equal((await b.call("login", { email, password: next })).status, 200);
});
test("changing the email", async () => {
  const c = browser();
  assert.equal((await c.call("signup", { email: "sam@example.com", password })).status, 201);
  assert.equal((await c.call("email", { email: "new@example.com", password: next })).status, 403);
  assert.equal((await c.call("email", { email, password })).status, 409);
  assert.equal((await c.call("email", { email: "New@example.com", password })).email, "new@example.com");
  assert.equal((await browser().call("login", { email: "sam@example.com", password })).status, 403);
  assert.equal((await browser().call("login", { email: "new@example.com", password })).status, 200);
});
test("the log shows account activity but never a password or session token", async () => {
  await logged(`account created: ${email} from 127.0.0.1`);
  await logged("signed in: " + email);
  await logged(`sign-in failed: ${email} (wrong password) from 127.0.0.1`);
  await logged("sign-in failed: nobody@example.com (no such account) from 127.0.0.1");
  await logged(`password change failed: ${email} (wrong password) from 127.0.0.1`);
  await logged(`password changed: ${email} from 127.0.0.1`);
  await logged("email changed: sam@example.com is now new@example.com from 127.0.0.1");
  await logged("signed in: new@example.com");  // the latest one, so everything before it has arrived
  for (const secret of [password, next, a.cookie.split("=")[1], b.cookie.split("=")[1], "scrypt"])
    assert.ok(!log.includes(secret));
});
test("the log names the visitor behind a tunnel, whatever else they claim", async () => {
  const attempt = (name, headers) => browser().call("login", { email: name, password: next }, { "X-Site": "1", ...headers });
  await attempt("v1@example.com", { "X-Forwarded-For": "10.9.9.9, 203.0.113.7", "X-Visitor": "1.1.1.1" });
  await logged("sign-in failed: v1@example.com (no such account) from 203.0.113.7");
  await attempt("v2@example.com", { "X-Forwarded-For": "nonsense", "X-Visitor": "1.1.1.1" });
  await logged("sign-in failed: v2@example.com (no such account) from 127.0.0.1");
});
// Fetch with a signed-in browser's cookie.
const files = (who, path, init = {}) => fetch(`${SITE}/api/files/${path}`,
  { ...init, headers: { cookie: who.cookie, "X-Site": "1", ...init.headers } });
const folder = join(data, "files"), d = browser();
test("files: everyone with an account shares them, nobody else gets in", async () => {
  const body = randomBytes(5_000_000), stranger = browser();
  assert.equal((await d.call("login", { email: "new@example.com", password })).status, 200);
  for (const init of [{}, { method: "PUT", body }, { method: "DELETE" }])
    assert.equal((await files(stranger, "a.bin", init)).status, 401);
  assert.equal((await files(stranger, "")).status, 401);
  await logged("file change refused: not signed in, from 127.0.0.1");
  assert.equal(log.split("file change refused").length, 3, "reading is not reported");

  const name = "röntgen & <b>#1%.html";
  assert.equal((await files(a, encodeURIComponent(name), { method: "PUT", body })).status, 201);
  const [entry, ...rest] = (await (await files(d, "")).json()).entries;
  assert.deepEqual([entry.name, entry.size, entry.folder, rest.length], [name, body.length, false, 0]);
  assert.ok(Math.abs(entry.modified - Date.now() / 1000) < 60);

  const got = await files(d, encodeURIComponent(name));
  assert.equal(got.headers.get("content-type"), "application/octet-stream");
  assert.match(got.headers.get("content-disposition"), /^attachment; filename\*=UTF-8''r%C3%B6ntgen%20%26%20%3Cb%3E%231%25\.html$/);
  assert.equal(got.headers.get("x-content-type-options"), "nosniff");
  assert.ok(body.equals(Buffer.from(await got.arrayBuffer())));
  await logged(`file uploaded: "${name}" (${body.length} bytes) by ${email}`);

  assert.equal((await files(d, encodeURIComponent(name), { method: "DELETE" })).status, 200);
  assert.equal((await files(a, encodeURIComponent(name))).status, 404);
  assert.equal((await files(a, encodeURIComponent(name), { method: "DELETE" })).status, 404);
  await logged(`file deleted: "${name}" by new@example.com`);
});
test("files: uploads never replace anything, and other sites cannot send them", async () => {
  const put = (path, body, headers) => files(a, path, { method: "PUT", body, headers });
  assert.equal((await put("empty.txt", "")).status, 201);
  assert.equal((await put("note.txt", "first")).status, 201);
  assert.equal((await put("note.txt", randomBytes(3_000_000))).status, 409);
  assert.equal(await (await files(a, "note.txt")).text(), "first");
  assert.equal(await (await files(a, "empty.txt")).text(), "");
  assert.deepEqual((await Promise.all([1, 2, 3, 4].map((n) => put("race.txt", "x" + n)))).map((r) => r.status).sort(), [201, 409, 409, 409]);
  for (const method of ["PUT", "DELETE"])
    assert.equal((await files(a, "note.txt", { method, headers: { "X-Site": "" } })).status, 403);
  assert.equal((await fetch(SITE + "/api/login", { method: "PUT", body: "x", headers: { "X-Site": "1" } })).status, 404);
  const chunked = await raw(`PUT /api/files/chunked.txt HTTP/1.1\r\nHost: localhost\r\nCookie: ${a.cookie}\r\nX-Site: 1\r\nConnection: close\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n`);
  assert.match(chunked, /^HTTP\/1.1 201/);
  assert.equal(await (await files(a, "chunked.txt")).text(), "abcde");
  const huge = await raw(`PUT /api/files/huge HTTP/1.1\r\nHost: localhost\r\nCookie: ${a.cookie}\r\nX-Site: 1\r\nContent-Length: 999999999999999\r\n\r\n`);
  assert.match(huge, /^HTTP\/1.1 507/);
  assert.deepEqual(readdirSync(folder).sort(), ["chunked.txt", "empty.txt", "note.txt", "race.txt"], "no leftovers");
});
test("files: nothing outside the folder can be reached", async () => {
  mkdirSync(join(folder, "trip 1"));
  symlinkSync(data, join(folder, "out"));
  symlinkSync(join(data, "accounts.db"), join(folder, "db"));
  writeFileSync(join(folder, ".hidden"), "x");
  assert.equal((await files(a, "trip%201/pic.txt", { method: "PUT", body: "pic" })).status, 201);
  assert.equal(await (await files(a, "trip%201/pic.txt")).text(), "pic");
  assert.deepEqual((await (await files(a, "trip%201/")).json()).entries.map((e) => e.name), ["pic.txt"]);
  const names = (await (await files(a, "")).json()).entries.map((e) => e.name);
  assert.ok(names.includes("trip 1") && !names.some((name) => ["out", "db", ".hidden"].includes(name)));
  const bad = ["../accounts.db", "%2e%2e/accounts.db", "..%2faccounts.db", "trip%201/../../accounts.db", "out/accounts.db", "out/", "db",
    ".hidden", "%00", "a%0Ab", "a%ff", "a%2", "note.txt/x", "//etc/passwd", "missing/x", "trip%201"];
  for (const path of bad) {
    for (const method of ["GET", "DELETE", "PUT", "POST"]) {
      const reply = await raw(`${method} /api/files/${path} HTTP/1.1\r\nHost: localhost\r\nCookie: ${a.cookie}\r\nX-Site: 1\r\nConnection: close\r\nContent-Length: 0\r\n\r\n`);
      assert.match(reply, /^HTTP\/1.1 4\d\d/, `${method} ${path}`);
    }
  }
  assert.equal((await a.call("session")).signedIn, true);
});
test("files: folders can be made, renamed, moved and deleted, replacing nothing", async () => {
  const post = (path, to, headers) => files(a, path, { method: "POST", body: to === undefined ? "" : JSON.stringify({ to }), headers });
  const remove = (path) => files(a, path, { method: "DELETE" });
  const names = async (path = "") => (await (await files(a, path)).json()).entries.map((e) => e.name).sort();
  const status = async (reply) => (await reply).status;
  assert.equal(await status(post("box/")), 201);
  assert.equal(await status(post("box/")), 409);
  assert.equal(await status(post("box/in/")), 201);
  assert.equal(await status(files(a, "box/one.txt", { method: "PUT", body: "one" })), 201);
  assert.equal(await status(files(a, "box/two.txt", { method: "PUT", body: "two" })), 201);

  assert.equal(await status(post("box/one.txt", "box/two.txt")), 409);
  assert.equal(await (await files(a, "box/two.txt")).text(), "two");
  assert.equal(await status(post("box/one.txt", "box/in/%C3%BCno.txt")), 200);
  assert.deepEqual(await names("box/in/"), ["üno.txt"]);
  await logged(`moved: "box/one.txt" to "box/in/üno.txt" by ${email}`);
  assert.equal(await status(post("box", "box/in/box")), 400, "into itself");
  assert.equal(await status(post("trip%201", "box/in")), 409);
  assert.equal(await status(post("box", "crate")), 200);
  assert.deepEqual(await names("crate/"), ["in", "two.txt"]);

  for (const to of ["../x", "out/x", ".x", "a%2Fb", "", "missing/x", 5, undefined])
    assert.equal(await status(post("crate/two.txt", to)), 400, String(to));
  for (const from of ["db", "out", "nothing"]) assert.equal(await status(post(from, "y")), 404, from);
  assert.equal(await status(post("", "y")), 400);
  assert.equal(await status(remove("")), 400);
  assert.equal(await status(remove("out/")), 404);
  assert.equal(await status(post("sneaky/", undefined, { "X-Site": "" })), 403);

  symlinkSync(data, join(folder, "crate/in/link"));
  assert.equal(await status(remove("crate/")), 200);
  assert.ok(!(await names()).includes("crate"));
  assert.ok(readdirSync(data).includes("accounts.db"), "what a link points to must survive");
  await logged(`folder deleted: "crate" with 4 items by ${email}`);
});
test("files: a download goes on where it broke off, unless the file changed", async () => {
  const body = randomBytes(300_000);
  assert.equal((await files(a, "part.bin", { method: "PUT", body })).status, 201);
  const whole = await files(a, "part.bin"), etag = whole.headers.get("etag");
  assert.equal(whole.headers.get("accept-ranges"), "bytes");
  await whole.arrayBuffer();
  const part = (range, more = {}) => files(a, "part.bin", { headers: { Range: range, ...more } });
  for (const [range, from, to] of [["bytes=200000-", 200000, 300000], ["bytes=5-9", 5, 10], ["bytes=-7", 299993, 300000], ["bytes=299999-999999", 299999, 300000]]) {
    const got = await part(range, { "If-Range": etag });
    assert.equal(got.status, 206, range);
    assert.equal(got.headers.get("content-range"), `bytes ${from}-${to - 1}/300000`);
    assert.ok(body.subarray(from, to).equals(Buffer.from(await got.arrayBuffer())), range);
  }
  const past = await part("bytes=300000-");
  assert.deepEqual([past.status, past.headers.get("content-range")], [416, "bytes */300000"]);
  for (const odd of ["bytes=9-5", "bytes=a-b", "lines=1-2", "bytes=1-2,4-5"]) {
    const got = await part(odd);
    assert.equal(got.status, 200, odd);
    assert.equal((await got.arrayBuffer()).byteLength, 300_000);
  }
  await files(a, "part.bin", { method: "DELETE" });
  const other = randomBytes(300_000);
  await files(a, "part.bin", { method: "PUT", body: other });
  const again = await part("bytes=200000-", { "If-Range": etag });
  assert.equal(again.status, 200, "never half of one file and half of another");
  assert.ok(other.equals(Buffer.from(await again.arrayBuffer())));
  await files(a, "part.bin", { method: "DELETE" });
  await files(a, "empty.txt", { method: "PUT", body: "" });
  const empty = await files(a, "empty.txt");
  assert.deepEqual([empty.status, empty.headers.get("content-length"), await empty.text()], [200, "0", ""]);
  await files(a, "empty.txt", { method: "DELETE" });
});
test("files: only kinds that cannot run anything are shown", async () => {
  for (const [name, kind, type] of [["v.PNG", "image", "image/png"], ["v.pdf", "pdf", "application/pdf"], ["v.html", "text", "text/plain; charset=utf-8"],
    ["v.js", "text", "text/plain; charset=utf-8"], ["v.svg"], ["v.xhtml"], ["v"], ["v.exe"]]) {
    await files(a, name, { method: "PUT", body: "<script>1</script>" });
    const entry = (await (await files(a, "")).json()).entries.find((e) => e.name === name), got = await files(a, name + "?view");
    assert.equal(entry.kind, kind, name);
    assert.equal(got.status, kind ? 200 : 400, name);
    if (kind) assert.deepEqual([got.headers.get("content-type"), got.headers.get("content-disposition")], [type, null]);
    assert.equal(got.headers.get("x-content-type-options"), "nosniff");
    assert.match((await files(a, name)).headers.get("content-disposition"), /^attachment/);
    await files(a, name, { method: "DELETE" });
  }
});
test("files: search and a folder as a zip leave out links and hidden files", async () => {
  mkdirSync(join(folder, "trip/Deep dïr/empty"), { recursive: true });
  const photo = randomBytes(400_000);
  writeFileSync(join(folder, "trip/Beach Photo.jpg"), photo);
  writeFileSync(join(folder, "trip/Deep dïr/photo notes.txt"), "sand");
  writeFileSync(join(folder, "trip/.photo secret"), "x");
  mkdirSync(join(folder, "trip/.hidden"));
  writeFileSync(join(folder, "trip/.hidden/photo.jpg"), "x");
  writeFileSync(join(data, "outside-photo.txt"), "secret");
  symlinkSync(join(data, "outside-photo.txt"), join(folder, "trip/photo link"));
  symlinkSync(data, join(folder, "trip/photos link"));
  const find = async (words) => (await (await files(a, "?search=" + encodeURIComponent(words))).json()).entries.map((e) => e.path).sort();
  assert.deepEqual(await find("PHOTO"), ["trip/Beach Photo.jpg", "trip/Deep dïr/photo notes.txt"]);
  assert.deepEqual(await find("notes  photo"), ["trip/Deep dïr/photo notes.txt"]);
  assert.deepEqual(await find("deep"), ["trip/Deep dïr"]);
  assert.deepEqual(await find("nothing like it"), []);
  assert.equal((await files(browser(), "?search=photo")).status, 401);
  assert.equal((await files(browser(), "trip/?zip")).status, 401);

  const got = await files(a, "trip/?zip"), bytes = Buffer.from(await got.arrayBuffer()), zip = join(data, "trip.zip"), out = join(data, "unzipped");
  assert.equal(got.headers.get("content-type"), "application/zip");
  assert.equal(Number(got.headers.get("content-length")), bytes.length);
  writeFileSync(zip, bytes);
  // Python's reader checks the checksums and the list.
  const read = spawnSync("python3", ["-I", "-c", "import sys,zipfile;z=zipfile.ZipFile(sys.argv[1]);assert z.testzip() is None;print('\\n'.join(sorted(z.namelist())));z.extractall(sys.argv[2])", zip, out],
    { encoding: "utf8", env: { ...process.env, PYTHONIOENCODING: "utf-8" } });
  assert.equal(read.status, 0, read.stderr);
  assert.deepEqual(read.stdout.trim().split("\n").sort(), ["trip/", "trip/Beach Photo.jpg", "trip/Deep dïr/", "trip/Deep dïr/empty/", "trip/Deep dïr/photo notes.txt"].sort());
  assert.ok(photo.equals(readFileSync(join(out, "trip/Beach Photo.jpg"))));
  await files(a, "trip/", { method: "DELETE" });
  assert.ok(existsSync(join(data, "outside-photo.txt")));
});
test("share links: one file, for anyone who has the link, until it ends", async () => {
  const share = (path, days = 7, who = a) => who.call("shares", { path, days });
  const shared = (token, rest = "", init) => fetch(`${SITE}/api/shared/${token}${rest}`, init);
  await files(a, "box/", { method: "POST" });
  await files(a, "box/note.txt", { method: "PUT", body: "hello there" });
  await files(a, "box/private.txt", { method: "PUT", body: "private" });
  assert.equal((await share("box/note.txt", 7, browser())).status, 401);
  for (const [path, days, status] of [["box", 7, 404], ["box/none", 7, 404], ["../site.db", 7, 404], ["box/note.txt", 0, 400], ["box/note.txt", 31, 400]])
    assert.equal((await share(path, days)).status, status, path + days);
  const { token } = await share("box/note.txt");
  assert.match(token, /^[0-9a-f]{32}$/);

  const about = await (await shared(token)).json();
  assert.deepEqual([about.name, about.size, about.kind], ["note.txt", 11, "text"]);
  assert.ok(!JSON.stringify(about).includes("box"), "not where it is");
  assert.equal(await (await shared(token, "/file")).text(), "hello there");
  assert.equal(await (await shared(token, "/file", { headers: { Range: "bytes=6-" } })).text(), "there");
  assert.equal((await shared(token, "/file?view")).headers.get("content-type"), "text/plain; charset=utf-8");
  for (const rest of ["/private.txt", "/file%2F..%2Fprivate.txt", "/file/private.txt"]) assert.equal((await shared(token, rest)).status, 404, rest);
  assert.equal((await shared("0".repeat(32))).status, 404);

  // It follows the file when that moves, also with its folder, but never shows another in its place.
  await files(a, "box/note.txt", { method: "POST", body: JSON.stringify({ to: "box/letter.txt" }) });
  await files(a, "box", { method: "POST", body: JSON.stringify({ to: "chest" }) });
  assert.equal((await (await shared(token)).json()).name, "letter.txt");
  const list = await a.call("shares");
  assert.deepEqual(list.links.map((l) => [l.path, l.mine]), [["chest/letter.txt", true]]);
  assert.ok(!JSON.stringify(list).includes(token));
  rmSync(join(folder, "chest/letter.txt"));
  writeFileSync(join(folder, "chest/letter.txt"), "another one");
  assert.equal((await shared(token)).status, 404);

  const second = await share("chest/letter.txt", 1);
  assert.equal((await shared(second.token)).status, 200);
  const { links } = await d.call("shares");
  assert.equal((await d.call("shares/end", { id: links[0].id })).status, 200, "anyone with an account");
  assert.equal((await shared(second.token)).status, 404);
  const third = await share("chest/letter.txt", 1);
  await files(a, "chest/", { method: "DELETE" });
  assert.equal((await shared(third.token)).status, 404);
  assert.equal((await a.call("shares")).links.length, 0);
  await logged('shared file downloaded: "box/note.txt" from 127.0.0.1');
  for (const one of [token, second.token, third.token]) assert.ok(!log.includes(one));
});
test("files: an interrupted upload leaves nothing behind", async () => {
  const partial = () => readdirSync(folder).filter((name) => name.startsWith(".uploading-")).length;
  const until = async (done) => { for (let i = 0; i < 100 && !done(); i++) await new Promise((r) => setTimeout(r, 20)); assert.ok(done()); };
  const socket = connect(PORT, "127.0.0.1");
  socket.on("error", () => {});
  socket.write(`PUT /api/files/half.bin HTTP/1.1\r\nHost: localhost\r\nCookie: ${a.cookie}\r\nX-Site: 1\r\nContent-Length: 1000000\r\n\r\nabc`);
  await until(() => partial() === 1);
  assert.ok(!(await (await files(a, "")).json()).entries.some((e) => /half|uploading/.test(e.name)));
  socket.destroy();
  await until(() => partial() === 0);
  assert.equal((await files(a, "half.bin")).status, 404);
  writeFileSync(join(folder, ".uploading-old"), "x");  // as after a power cut; gone at the next start
});
test("sign out and delete account", async () => {
  const old = b.cookie;
  await b.call("logout", {});
  b.cookie = old;
  assert.equal((await b.call("session")).signedIn, false, "the old cookie must be dead");
  const c = browser();
  await c.call("login", { email: "new@example.com", password });
  const cookie = c.cookie;
  assert.equal((await c.call("delete-account", { password: next })).status, 403);
  assert.equal((await c.call("delete-account", { password })).status, 200);
  c.cookie = cookie;
  assert.equal((await c.call("session")).signedIn, false);
  assert.equal((await c.call("login", { email: "new@example.com", password })).status, 403);
  await logged("account deletion failed: new@example.com (wrong password) from 127.0.0.1");
  await logged("account deleted: new@example.com from 127.0.0.1");
});
test("command line: list, reset a password, delete", async () => {
  assert.match(admin(["users"]).stdout, /^\d{4}-\d\d-\d\d  pat@example\.com  \(Google sign-in: no\)\n$/);
  assert.equal(admin(["set-password", email], `${password}\nother\n`).status, 1);
  assert.equal(admin(["set-password", "nobody@example.com"]).status, 1);
  const reset = admin(["set-password", email], `${password}\n${password}\n`);
  assert.equal(reset.status, 0, reset.stderr);
  assert.ok(!reset.stdout.includes(password));
  assert.equal((await a.call("session")).signedIn, false, "a reset must end sessions in the running server");
  assert.equal((await a.call("login", { email, password })).status, 200);
  assert.equal(admin(["nonsense"]).status, 2);
});
test("accounts and sessions survive a restart; sign-up is closed by default", async () => {
  await stop();
  await start();
  assert.equal((await a.call("session")).email, email);
  assert.ok(!readdirSync(folder).includes(".uploading-old"));
  assert.equal((await browser().call("session")).signupOpen, false);
  assert.equal((await browser().call("signup", { email: "late@example.com", password })).status, 403);
});
test("the owner can add people while sign-up is closed", async () => {
  const added = admin(["add-user", "Friend@Example.com"], `${password}\n${password}\n`);
  assert.equal(added.status, 0, added.stderr);
  assert.ok(!added.stdout.includes(password));
  assert.equal((await browser().call("login", { email: "friend@example.com", password })).status, 200);
  assert.equal(admin(["add-user", "friend@example.com"], `${next}\n${next}\n`).status, 1);
  assert.equal((await browser().call("login", { email: "friend@example.com", password })).status, 200, "must not be overwritten");
  assert.equal(admin(["add-user", "nonsense"], `${password}\n${password}\n`).status, 1);
  assert.equal(admin(["add-user", "short@example.com"], "short\nshort\n").status, 1);
});
test("photos: only an admin can use the switch, and it shows whether the server answers", async () => {
  const file = join(data, "photos-switch"), c = browser();
  assert.equal((await a.call("photos")).status, 404, "no photo server is set up");
  await stop();
  await start({ SITE_PHOTOS_SWITCH: file, SITE_PHOTOS_PORT: "18283", SITE_PHOTOS_URL: "https://photos.example.com" });
  assert.equal((await c.call("photos")).status, 401);
  assert.equal((await c.call("photos", { on: true })).status, 401);
  assert.equal((await a.call("photos")).status, 403);
  assert.equal((await a.call("photos", { on: true })).status, 403);
  assert.ok(!readdirSync(data).includes("photos-switch"));

  assert.equal(admin(["make-admin", "nobody@example.com"]).status, 1);
  assert.equal(admin(["make-admin", email]).status, 0);
  assert.match(admin(["users"]).stdout, /pat@example\.com .*\)  admin\n/);
  assert.equal((await c.call("login", { email: "friend@example.com", password })).status, 200);
  assert.equal((await c.call("photos", { on: true })).status, 403, "one admin does not make others admins");

  const state = async (body) => { const { status, on, running, url } = await a.call("photos", body); return [status, on, running, url]; };
  const url = "https://photos.example.com";
  assert.deepEqual(await state(), [200, false, false, url]);
  assert.deepEqual(await state({ on: true }), [200, true, false, url]);
  assert.equal(readFileSync(file, "utf8"), "on\n");
  let code = 502;
  const immich = createServer((req, res) => { res.statusCode = req.url === "/api/server/ping" ? code : 404; res.end("{}"); });
  await new Promise((resolve) => immich.listen(18283, "127.0.0.1", resolve));
  assert.deepEqual(await state(), [200, true, false, url], "still starting");
  code = 200;
  assert.deepEqual(await state(), [200, true, true, url]);
  assert.deepEqual(await state({ on: false }), [200, false, true, url]);
  assert.equal(readFileSync(file, "utf8"), "off\n");
  await new Promise((resolve) => { immich.close(resolve); immich.closeAllConnections(); });
  assert.deepEqual(await state(), [200, false, false, url]);
  await logged(`photo server switched off by ${email}`);

  for (const body of [{}, { on: "true" }, { on: 1 }, []]) assert.equal((await a.call("photos", body)).status, 400);
  assert.equal((await a.call("photos", { on: true }, {})).status, 403, "no X-Site header");
  assert.equal(readFileSync(file, "utf8"), "off\n");
  assert.equal(admin(["remove-admin", email]).status, 0);
  assert.equal((await a.call("photos", { on: true })).status, 403);
  await logged(`photo server switch refused: ${email} is not an admin, from 127.0.0.1`);
  await stop();
  await start();
});
test("devices: listed for their owner only, and signed out one by one or all at once", async () => {
  const agents = { "Chrome on Windows": "Mozilla/5.0 (Windows NT 10.0) Chrome/140.0 Safari/537.36", "Safari on iPhone": "Mozilla/5.0 (iPhone; CPU iPhone OS 18_0 like Mac OS X) Version/18.0 Mobile Safari/604.1", "Unknown device": "<b>curl</b>" };
  await a.call("devices", { others: true });
  const more = [];
  for (const agent of Object.values(agents)) {
    const one = browser();
    await one.call("login", { email, password }, { "X-Site": "1", "user-agent": agent });
    more.push(one);
  }
  const { devices } = await a.call("devices");
  assert.deepEqual(devices.filter((d) => !d.current).map((d) => d.name).sort(), Object.keys(agents).sort());
  assert.equal(devices.filter((d) => d.current).length, 1);
  assert.ok(!JSON.stringify(devices).includes(a.cookie.split("=")[1]));
  assert.equal((await browser().call("devices")).status, 401);
  const c = browser();
  await c.call("login", { email: "friend@example.com", password });
  const phone = devices.find((d) => d.name === "Safari on iPhone");
  assert.equal((await c.call("devices", { id: phone.id })).status, 404, "not theirs");
  assert.equal((await a.call("devices", { id: phone.id }, {})).status, 403, "no X-Site header");
  assert.equal((await a.call("devices", { id: devices.find((d) => d.current).id })).status, 400);
  for (const body of [{}, { others: "yes" }, { id: 5 }]) assert.equal((await a.call("devices", body)).status, 400);
  assert.equal((await a.call("devices", { id: phone.id })).devices.length, 3);
  assert.deepEqual(await Promise.all(more.map(async (one) => (await one.call("session")).signedIn)), [true, false, true]);
  assert.equal((await a.call("devices", { others: true })).devices.length, 1);
  assert.equal((await more[0].call("session")).signedIn, false);
  assert.equal((await c.call("session")).signedIn, true, "someone else's stay");
});
test("admin page: only for the root admin, whose email nobody else can take", async () => {
  const boss = "boss@example.com", root = browser(), c = browser();
  await stop();
  await start({ SITE_ROOT_ADMIN: "Boss@Example.com", SITE_SIGNUP: "open" });
  assert.equal((await browser().call("signup", { email: boss, password })).status, 409);
  assert.equal((await a.call("email", { email: boss, password })).status, 409);
  assert.equal((await a.call("session")).root, false);
  // Someone who took the email before it was named here is not the root admin either.
  await stop();
  await start({ SITE_SIGNUP: "open" });
  assert.equal((await c.call("signup", { email: boss, password })).status, 201);
  await stop();
  await start({ SITE_ROOT_ADMIN: boss });
  assert.equal((await c.call("session")).root, false);
  assert.equal((await c.call("admin/overview")).status, 403);
  assert.equal(admin(["delete-user", boss]).status, 0);
  assert.equal(admin(["add-user", boss], `${password}\n${password}\n`).status, 0);

  assert.equal((await browser().call("admin/overview")).status, 401);
  admin(["make-admin", email]);
  assert.equal((await a.call("admin/overview")).status, 403, "an ordinary admin");
  assert.equal((await a.call("admin/add", { email: "x@example.com" })).status, 403);
  await logged(`admin change refused: ${email} is not the root admin, from 127.0.0.1`);
  assert.equal((await root.call("login", { email: boss, password })).status, 200);
  assert.equal((await root.call("session")).root, true);
  const people = async () => (await root.call("admin/overview")).people;
  const list = await people(), pat = list.find((p) => p.email === email), self = list.find((p) => p.email === boss);
  assert.deepEqual([self.root, pat.root, pat.admin, pat.devices > 0], [true, false, true, true]);
  assert.equal(list.filter((p) => p.root).length, 1);
  const overview = await root.call("admin/overview");
  assert.doesNotMatch(JSON.stringify(overview), /scrypt|password_hash|"hash/i);
  assert.ok(overview.events.some((e) => e.alert && e.text.startsWith("admin change refused")));
  assert.ok(overview.server.diskFree > 0);

  assert.equal((await root.call("admin/add", { email: "guest@example.com" }, {})).status, 403, "no X-Site header");
  assert.equal((await root.call("admin/add", { email: "nonsense" })).status, 400);
  const added = await root.call("admin/add", { email: "Guest@Example.com" }), guest = browser();
  assert.equal(added.status, 201);
  assert.equal((await root.call("admin/add", { email: "guest@example.com" })).status, 409);
  assert.equal((await guest.call("login", { email: "guest@example.com", password: added.password })).status, 200);
  const { id } = (await people()).find((p) => p.email === "guest@example.com");
  assert.equal((await root.call("admin/sign-out", { id })).status, 200);
  assert.equal((await guest.call("session")).signedIn, false);
  const reset = await root.call("admin/password", { id });
  assert.equal((await guest.call("login", { email: "guest@example.com", password: added.password })).status, 403);
  assert.equal((await guest.call("login", { email: "guest@example.com", password: reset.password })).status, 200);
  assert.ok(!log.includes(added.password) && !log.includes(reset.password));
  assert.equal((await root.call("admin/admin", { id, on: true })).status, 200);
  assert.equal((await people()).find((p) => p.id === id).admin, true);
  assert.equal((await guest.call("admin/overview")).status, 403);
  assert.equal((await root.call("admin/delete", { id, email: "other@example.com" })).status, 409);
  assert.equal((await root.call("admin/delete", { id, email: "guest@example.com" })).status, 200);
  assert.equal((await guest.call("session")).signedIn, false);
  assert.equal((await root.call("admin/delete", { id, email: "guest@example.com" })).status, 404);
  for (const what of ["delete", "password", "admin"]) assert.equal((await root.call("admin/" + what, { id: self.id, email: boss, on: false })).status, 400, what);
  assert.equal((await root.call("email", { email: "else@example.com", password })).status, 403);
  assert.equal((await root.call("delete-account", { password })).status, 403);
  await logged(`account deleted: guest@example.com by ${boss} from 127.0.0.1`);
  admin(["remove-admin", email]);
  assert.equal(admin(["delete-user", boss]).status, 0);
  await stop();
  await start();
  assert.equal((await a.call("session")).root, false);
});
test("invites: one account each, also while signing up is closed", async () => {
  const boss = "boss@example.com", root = browser();
  assert.equal(admin(["add-user", boss], `${password}\n${password}\n`).status, 0);
  await stop();
  await start({ SITE_ROOT_ADMIN: boss, SITE_SIGNUP: "closed" });
  assert.equal((await root.call("login", { email: boss, password })).status, 200);
  assert.equal((await a.call("admin/invite", { note: "", days: 7 })).status, 403);
  for (const days of [0, 31, "7"]) assert.equal((await root.call("admin/invite", { note: "", days })).status, 400);
  const { token } = await root.call("admin/invite", { note: "Asha", days: 7 });
  const spare = await root.call("admin/invite", { note: "Ravi", days: 1 });
  const shown = await root.call("admin/overview");
  assert.deepEqual(shown.invites.map((i) => i.note), ["Ravi", "Asha"]);
  assert.ok(!JSON.stringify(shown).includes(token));

  const accept = (who, email, use = token, secret = password) => who.call("invite/accept", { token: use, email, password: secret });
  assert.equal((await browser().call("signup", { email: "asha@example.com", password })).status, 403);
  assert.equal((await browser().call("invite", { token })).passwords, true);
  for (const bad of ["", "0".repeat(32), token.toUpperCase() + "0"]) assert.equal((await accept(browser(), "asha@example.com", bad)).status, 404);
  assert.equal((await accept(browser(), "asha@example.com", token, "short")).status, 400);
  for (const taken of [email, boss]) assert.equal((await accept(browser(), taken)).status, 409);
  // None of those used it up. Of two at once, one gets in.
  const both = [browser(), browser()], answers = await Promise.all(both.map((who, i) => accept(who, `asha${i}@example.com`)));
  assert.deepEqual(answers.map((r) => r.status).sort(), [201, 404]);
  assert.equal((await both[answers.findIndex((r) => r.status === 201)].call("session")).signedIn, true);
  assert.equal((await browser().call("invite", { token })).status, 404);

  assert.equal((await root.call("admin/invite-end", { id: shown.invites[0].id })).status, 200);
  assert.equal((await accept(browser(), "ravi@example.com", spare.token)).status, 404);
  assert.equal((await root.call("admin/overview")).invites.length, 0);
  await logged(`invite made for "Asha" by ${boss} from 127.0.0.1`);
  for (const one of [token, spare.token]) assert.ok(!log.includes(one));
  for (const i of [0, 1]) admin(["delete-user", `asha${i}@example.com`]);
  assert.equal(admin(["delete-user", boss]).status, 0);
  await stop();
  await start();
});
test("guessing is limited per email, also in parallel, without blocking others", async () => {
  const target = "target@example.com";
  let allowed = 0;
  for (let round = 0; round < 8; round++)
    for (const r of await Promise.all([1, 2].map(() => browser().call("login", { email: target, password: next }))))
      if (r.status === 403) allowed++;
  assert.equal(allowed, 5);
  const locked = await browser().call("login", { email: target, password: next });
  assert.equal(locked.status, 429);
  assert.ok(locked.retry > 15);
  await logged(`sign-in failed: ${target} (no such account) from 127.0.0.1, paused for 30 s`);
  assert.equal((await browser().call("login", { email, password })).status, 200);
});
test("a flood of sign-ins is shed while pages stay fast", async () => {
  const flood = Promise.all(Array.from({ length: 40 }, (_, i) =>
    browser().call("login", { email: `user${i}@example.com`, password })));
  const before = performance.now();
  assert.equal((await fetch(SITE + "/")).status, 200);
  const took = performance.now() - before;
  const statuses = (await flood).map((r) => r.status);
  assert.ok(statuses.includes(503), "extra sign-ins should be turned away");
  assert.ok(took < 1000, `homepage took ${took} ms`);
});
test("the overall limit is logged once, and refused attempts add nothing", async () => {
  let reply;
  for (let i = 0; i < 150 && reply?.status !== 429; i++)
    reply = await browser().call("login", { email: `guess${i}@example.com`, password: next });
  assert.equal(reply.status, 429);
  await logged(`too many wrong passwords overall: all sign-ins paused for ${reply.retry} s`);
  const before = log;
  for (let i = 0; i < 5; i++) assert.equal((await browser().call("login", { email, password })).status, 429);
  await stop();
  assert.equal(log, before);
  await start();
});

let failed = 0;
try {
  await start({ SITE_SIGNUP: "open" });
  for (const [name, run] of tests) {
    try { await run(); console.log("ok    " + name); }
    catch (error) { failed++; console.log("FAIL  " + name + "\n" + error.stack); }
  }
} finally {
  await stop();
  rmSync(data, { recursive: true, force: true });
}
process.exit(failed ? 1 : 0);
