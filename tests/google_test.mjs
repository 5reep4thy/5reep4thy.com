// Tests "Continue with Google" against a stand-in for Google.
//   node tests/google_test.mjs   (Node 18 or newer, after building)
import assert from "node:assert/strict";
import { spawn, spawnSync } from "node:child_process";
import { createHash, randomUUID } from "node:crypto";
import { mkdtempSync, rmSync } from "node:fs";
import { createServer } from "node:http";
import { connect } from "node:net";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";

const root = fileURLToPath(new URL("..", import.meta.url)), binary = join(root, "build/5reep4thy-com-backend");
const data = mkdtempSync(join(tmpdir(), "5reep4thy-com-google-"));
const PORT = 18081, HOST = `localhost:${PORT}`, CLIENT = "client-1", SECRET = "s3cret-" + randomUUID();
const password = "orbit " + randomUUID();

// What Google would say. Each test sets `person`, and may change the claims or the answer.
let person, twist, answer, asked;
const google = createServer((req, res) => {
  let body = "";
  req.on("data", (chunk) => (body += chunk)).on("end", () => {
    asked = Object.fromEntries(new URLSearchParams(body));
    if (answer) return answer(res);
    const claims = { iss: "https://accounts.google.com", aud: CLIENT, nonce, exp: Math.floor(Date.now() / 1000) + 3600,
      email_verified: true, ...person, ...twist };
    const part = (value) => Buffer.from(JSON.stringify(value)).toString("base64url");
    res.setHeader("Content-Type", "application/json");
    res.end(JSON.stringify({ id_token: `${part({ alg: "RS256" })}.${part(claims)}.signature` }));
  });
});
await new Promise((resolve) => google.listen(0, "127.0.0.1", resolve));

const env = { ...process.env, SITE_DATA: data, SITE_PORT: String(PORT), SITE_ORIGIN: `http://${HOST}`,
  SITE_GOOGLE_ID: CLIENT, SITE_GOOGLE_SECRET: SECRET, SITE_GOOGLE_TEST_PORT: String(google.address().port) };
const admin = (args, input = "") => spawnSync(binary, args, { cwd: root, env, input, encoding: "utf8" });
const add = (email) => assert.equal(admin(["add-user", email], `${password}\n${password}\n`).status, 0);

function call(path, { method = "GET", cookies = {}, host = HOST, body = "" } = {}) {
  const cookie = Object.entries(cookies).map(([name, value]) => `${name}=${value}`).join("; ");
  return new Promise((resolve, reject) => {
    let text = "";
    connect(PORT, "127.0.0.1", function () {
      this.write(`${method} ${path} HTTP/1.1\r\nHost: ${host}\r\nX-Site: 1\r\nCookie: ${cookie}\r\nConnection: close\r\nContent-Length: ${body.length}\r\n\r\n${body}`);
    }).on("data", (chunk) => (text += chunk)).on("error", reject).on("close", () => {
      const set = Object.fromEntries([...text.matchAll(/^Set-Cookie: ([^=]+)=([^;\r]*)/gim)].map((m) => [m[1], m[2]]));
      resolve({ status: Number(text.slice(9, 12)), location: text.match(/^Location: (.*)\r$/im)?.[1], set, text });
    });
  });
}
let nonce;
async function begin() {
  const res = await call("/api/google");
  assert.equal(res.status, 302);
  const to = new URL(res.location);
  nonce = to.searchParams.get("nonce");
  return { cookies: { site_google: res.set.site_google }, to, state: to.searchParams.get("state"), res };
}
async function signIn(who, changes) {
  person = who;
  twist = changes;
  const { cookies, state } = await begin();
  return call(`/api/google/callback?state=${state}&code=4%2Fabc`, { cookies });
}
const session = async (res) => JSON.parse((await call("/api/session", { cookies: { site_session: res.set.site_session } })).text.split("\r\n\r\n")[1]);
const refused = (res, reason, note) => {
  assert.equal(res.location, "/account/?google=" + reason, note);
  assert.equal(res.set.site_session, undefined, note);
};

const pat = { sub: "1001", email: "Pat@Example.com" };
const tests = {
  "the browser is sent to Google with everything that must match later": async () => {
    const { to, res, cookies, state } = await begin();
    const sent = Object.fromEntries(to.searchParams);
    assert.equal(sent.client_id, CLIENT);
    assert.equal(sent.redirect_uri, `http://${HOST}/api/google/callback`);
    assert.equal(sent.scope, "openid email");
    assert.match(res.text, /site_google=[0-9a-f]{64}; Path=\/api\/google; HttpOnly; SameSite=Lax/);
    assert.ok(!res.location.includes(cookies.site_google) && !res.text.includes(SECRET));
    person = pat; twist = {};
    await call(`/api/google/callback?state=${state}&code=4%2Fabc`, { cookies });
    assert.equal(asked.code, "4/abc");
    assert.equal(asked.client_secret, SECRET);
    assert.equal(createHash("sha256").update(asked.code_verifier).digest("base64url"), sent.code_challenge);
  },
  "only people the owner added get in": async () => {
    refused(await signIn(pat), "not-added");
    add("pat@example.com");
    const res = await signIn(pat);
    assert.equal(res.location, "/account/");
    assert.equal(res.set.site_google, "");
    assert.equal((await session(res)).email, "pat@example.com");
    assert.match(admin(["users"]).stdout, /pat@example\.com {2}\(Google sign-in: linked\)/);
  },
  "an account stays tied to the first Google account": async () => {
    refused(await signIn({ sub: "2002", email: "pat@example.com" }), "not-added");
    assert.equal((await session(await signIn({ sub: "1001", email: "new-address@example.com" }))).email, "pat@example.com");
  },
  "an email that someone chose on the site does not let its owner in through Google": async () => {
    add("sam@example.com");
    const login = await call("/api/login", { method: "POST", body: JSON.stringify({ email: "sam@example.com", password }) });
    const change = await call("/api/email", { method: "POST", cookies: { site_session: login.set.site_session },
      body: JSON.stringify({ email: "stranger@example.com", password }) });
    assert.equal(change.status, 200);
    refused(await signIn({ sub: "3003", email: "stranger@example.com" }), "not-added");
    assert.match(admin(["users"]).stdout, /stranger@example\.com {2}\(Google sign-in: no\)/);
  },
  "false or foreign tokens are refused": async () => {
    for (const changes of [{ aud: "another-site" }, { iss: "https://evil.example" }, { nonce: "old" }, { exp: 1 },
      { email_verified: false }, { email_verified: undefined }, { sub: "" }, { email: "nonsense" }])
      refused(await signIn(pat, changes), "failed", JSON.stringify(changes));
  },
  "a reply that this browser did not ask for is refused before Google is asked": async () => {
    const mine = await begin(), other = await begin();
    asked = undefined;
    for (const [state, cookies] of [[mine.state, {}], [mine.state, other.cookies], ["", mine.cookies]])
      refused(await call(`/api/google/callback?state=${state}&code=x`, { cookies }), "failed");
    refused(await call(`/api/google/callback?state=${mine.state}&error=access_denied`, { cookies: mine.cookies }), "cancelled");
    refused(await call(`/api/google/callback?state=${mine.state}`, { cookies: mine.cookies }), "failed");
    assert.equal(asked, undefined);
  },
  "errors and nonsense from Google are refused": async () => {
    for (const reply of [(res) => { res.statusCode = 400; res.end('{"error":"invalid_grant"}'); }, (res) => res.end("<html>"),
      (res) => res.end("{}"), (res) => res.end('{"id_token":"a.b"}'), (res) => res.end('{"id_token":"a.!!.c"}'), (res) => res.destroy()]) {
      answer = reply;
      refused(await signIn(pat), "failed");
    }
    answer = undefined;
    assert.equal((await signIn(pat)).location, "/account/");
  },
  "offered only at the site's own address": async () => {
    const offered = async (host) => JSON.parse((await call("/api/session", { host })).text.split("\r\n\r\n")[1]).google;
    assert.equal(await offered(HOST), true);
    assert.equal(await offered("192.168.1.50:8080"), false);
    assert.equal((await call("/api/google", { host: "192.168.1.50:8080" })).status, 404);
  },
  "an unresponsive Google holds up neither the site nor the visitor for long": async () => {
    answer = () => {};
    const start = Date.now(), waiting = signIn(pat);
    await new Promise((r) => setTimeout(r, 300));
    assert.equal((await call("/")).status, 200);
    assert.ok(Date.now() - start < 2000);
    refused(await waiting, "failed");
    assert.ok(Date.now() - start < 12_000);
    answer = undefined;
  },
};

let log = "", failed = 0, server;
const start = (extra = {}) => new Promise((resolve, reject) => {
  let begun = "";
  server = spawn(binary, { cwd: root, env: { ...env, ...extra } });
  server.stdout.on("data", (chunk) => { log += chunk; begun += chunk; if (begun.includes("Serving")) resolve(); });
  server.stderr.on("data", (chunk) => process.stderr.write(chunk));
  server.on("exit", (code) => reject(new Error("server exited: " + code)));
});
const stop = () => new Promise((resolve) => {
  server.removeAllListeners("exit");
  server.on("exit", resolve);
  server.kill();
});
try {
  await start();
  tests["neither secrets nor codes are logged"] = async () => {
    assert.match(log, /signed in with Google: pat@example\.com/);
    for (const word of [SECRET, "4/abc", "4%2F"]) assert.ok(!log.includes(word));
  };
  tests["an invite makes an account with Google, once"] = async () => {
    const post = (path, body, cookies) => call("/api/" + path, { method: "POST", cookies, body: JSON.stringify(body) });
    const read = (res) => JSON.parse(res.text.split("\r\n\r\n")[1]);
    const boss = "boss@example.com";
    add(boss);
    await stop();
    await start({ SITE_PASSWORD_LOGIN: "off", SITE_ROOT_ADMIN: boss });
    const root = { site_session: (await signIn({ sub: "2001", email: boss })).set.site_session };
    const invite = async () => read(await post("admin/invite", { note: "", days: 7 }, root)).token;
    const token = await invite(), other = await invite();
    const join = async (who, use) => {
      const kept = await post("invite/google", { token: use });
      if (kept.status !== 200) return kept;
      assert.match(kept.text, /site_invite=[0-9a-f]{32}; Path=\/api\/google; HttpOnly; SameSite=Lax/);
      person = who;
      twist = {};
      const { cookies, state } = await begin();
      return call(`/api/google/callback?state=${state}&code=4%2Fabc`, { cookies: { ...cookies, site_invite: kept.set.site_invite } });
    };
    refused(await signIn({ sub: "3001", email: "asha@example.com" }), "not-added", "without the invite");
    assert.deepEqual([read(await post("invite", { token })).passwords, read(await post("invite", { token })).google], [false, true]);
    assert.equal((await post("invite/accept", { token, email: "asha@example.com", password })).status, 403);
    const res = await join({ sub: "3001", email: "asha@example.com" }, token);
    assert.equal((await session(res)).email, "asha@example.com");
    assert.equal(res.set.site_invite, "", "forgotten again");
    assert.equal((await post("invite", { token })).status, 404);
    assert.equal((await session(await signIn({ sub: "3001", email: "asha@example.com" }))).signedIn, true, "later without it");
    // Someone who has an account already just signs in, and the invite is still good.
    assert.equal((await session(await join({ sub: "3001", email: "asha@example.com" }, other))).signedIn, true);
    assert.equal((await post("invite", { token: other })).status, 200);
    for (const one of [token, other]) assert.ok(!log.includes(one));
    await stop();
    await start();
  };
  tests["with passwords off, Google is the only way in"] = async () => {
    const post = (path, body, cookies) => call("/api/" + path, { method: "POST", cookies, body: JSON.stringify(body) });
    const login = { email: "pat@example.com", password };
    assert.equal((await post("login", login)).status, 200);
    const shown = JSON.parse((await call("/api/session")).text.split("\r\n\r\n")[1]);
    assert.deepEqual([shown.passwords, shown.google], [true, true]);
    await stop();
    await start({ SITE_PASSWORD_LOGIN: "off", SITE_SIGNUP: "open" });
    assert.equal((await post("login", login)).status, 403);
    assert.equal((await post("signup", { email: "new@example.com", password })).status, 403);
    assert.match(log, /password request refused: login while passwords are off, from 127\.0\.0\.1/);
    const res = await signIn(pat), cookies = { site_session: res.set.site_session }, now = await session(res);
    assert.deepEqual([now.email, now.passwords, now.google], ["pat@example.com", false, true], "the page needs both after signing out");
    for (const [path, body] of [["password", { password, newPassword: password + "x" }], ["email", { email: "x@example.com", password }],
      ["delete-account", { password }]])
      assert.equal((await post(path, body, cookies)).status, 403, path);
    const out = JSON.parse((await call("/api/session")).text.split("\r\n\r\n")[1]);
    assert.deepEqual([out.passwords, out.signupOpen, out.google], [false, false, true]);
    assert.equal((await post("logout", {}, cookies)).status, 200);
    assert.equal((await session(res)).signedIn, false);
    for (const bad of [{ SITE_PASSWORD_LOGIN: "no" }, { SITE_PASSWORD_LOGIN: "off", SITE_GOOGLE_ID: "", SITE_GOOGLE_SECRET: "" }])
      assert.equal(spawnSync(binary, { cwd: root, env: { ...env, ...bad }, timeout: 5000 }).status, 1);
  };
  for (const [name, run] of Object.entries(tests)) {
    try { await run(); console.log("ok    " + name); }
    catch (error) { failed++; console.log("FAIL  " + name + "\n" + error.stack); }
  }
} finally {
  server.removeAllListeners("exit");
  server.kill();
  google.closeAllConnections();
  google.close();
  rmSync(data, { recursive: true, force: true });
}
if (failed) console.log(log);
process.exit(failed ? 1 : 0);
