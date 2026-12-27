// Runs the alert watcher on a stand-in journal and mail server.
//   node tests/alerts_test.mjs   (Node 18 or newer, after building)
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { appendFileSync, chmodSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { createServer } from "node:net";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";

const program = fileURLToPath(new URL("../build/5reep4thy-com-alerts", import.meta.url));
const folder = mkdtempSync(join(tmpdir(), "5reep4thy-com-alerts-"));
const journal = join(folder, "journal"), args = join(folder, "args"), state = join(folder, "state");
writeFileSync(journal, "");
mkdirSync(state);
mkdirSync(join(folder, "bin"));
writeFileSync(join(folder, "bin/journalctl"), `#!/bin/sh\necho "$@" > "${args}"\nexec tail -n +1 -f "${journal}"\n`);
chmodSync(join(folder, "bin/journalctl"), 0o755);

const mails = [];
let refuse = false;
const smtp = createServer((socket) => {
  let data = null, buffer = "";
  const mail = { to: [] };
  socket.write("220 test\r\n");
  socket.on("error", () => {});
  socket.on("data", (chunk) => {
    buffer += chunk;
    for (let end; (end = buffer.indexOf("\r\n")) >= 0;) {
      const line = buffer.slice(0, end);
      buffer = buffer.slice(end + 2);
      if (data) {
        if (line === ".") { mail.text = data.join("\n"); data = null; mails.push(mail); socket.write("250 ok\r\n"); }
        else { mail.bare ||= /[\r\n]/.test(line); data.push(line.replace(/^\./, "")); }
      } else if (/^EHLO/.test(line)) socket.write("250 test\r\n");
      else if (/^MAIL/.test(line) && refuse) socket.write("451 not now\r\n");
      else if (/^RCPT/.test(line)) { mail.to.push(line); socket.write("250 ok\r\n"); }
      else if (/^DATA/.test(line)) { data = []; socket.write("354 go\r\n"); }
      else if (/^QUIT/.test(line)) { socket.write("221 bye\r\n"); socket.end(); }
      else socket.write("250 ok\r\n");
    }
  });
});
await new Promise((resolve) => smtp.listen(0, "127.0.0.1", resolve));
const config = join(folder, "mail.curl");
writeFileSync(config, `url = "smtp://127.0.0.1:${smtp.address().port}"
mail-from = "owner@example.com"\nmail-rcpt = "owner@example.com"
header = "From: Site <owner@example.com>"\n`);  // the header is left from an earlier version, and must not be sent
const env = { ...process.env, PATH: `${join(folder, "bin")}:${process.env.PATH}`, ALERTS_MAIL: config, ALERTS_STATE: state,
              ALERTS_GATHER: "1", ALERTS_BETWEEN: "3" };

const website = { _SYSTEMD_UNIT: "5reep4thy-com-backend.service", SYSLOG_IDENTIFIER: "5reep4thy-com-backend", _TRANSPORT: "stdout" };
const ssh = { _SYSTEMD_UNIT: "sshd.service", SYSLOG_IDENTIFIER: "sshd-session", _TRANSPORT: "syslog" };
let number = 0;
const write = (MESSAGE, fields = {}, boot = "aaa") => appendFileSync(journal, JSON.stringify({
  MESSAGE, PRIORITY: "6", _BOOT_ID: boot, _PID: "77", __CURSOR: `s=1;i=${++number}`,
  __REALTIME_TIMESTAMP: String(Date.now() * 1000), ...fields }) + "\n");
const wait = (ms) => new Promise((r) => setTimeout(r, ms));
async function mail(count, patience = 8000) {
  for (const end = Date.now() + patience; mails.length < count && Date.now() < end;) await wait(50);
  assert.equal(mails.length, count);
  assert.ok(!mails[count - 1].bare, "every line must end in \\r\\n");
  // Gmail bounced alerts whose headers were not exactly like this.
  assert.match(mails[count - 1].text, new RegExp(String.raw`^From: "5reep4thy\.com" <owner@example\.com>
To: owner@example\.com
Subject: 5reep4thy\.com alert: .+
Date: \w{3}, \d\d \w{3} \d{4} \d\d:\d\d:\d\d [+-]\d{4}
Message-ID: <\S+>
MIME-Version: 1\.0
Content-Type: text/plain; charset=utf-8

`));
  const ids = mails.map((m) => m.text.match(/^Message-ID: (<[0-9a-f]{32}@example\.com>)$/m)?.[1]);
  assert.equal(new Set(ids.filter(Boolean)).size, count, "each email needs its own Message-ID, or Gmail bounces it");
  return mails[count - 1].text;
}
let watcher, output;
async function start() {
  output = "";
  rmSync(args, { force: true });
  watcher = spawn(program, { env, detached: true });  // a group of its own, with the stand-in journalctl
  for (const stream of [watcher.stdout, watcher.stderr]) stream.on("data", (chunk) => (output += chunk));
  for (let i = 0; i < 200 && !(existsSync(args) && readFileSync(args, "utf8")); i++) await wait(25);
}
const stop = () => new Promise((resolve) => { watcher.on("exit", resolve); process.kill(-watcher.pid, "SIGKILL"); });

const tests = {
  "a test email can be sent, and a refused one is reported": async () => {
    assert.equal(await new Promise((r) => spawn(program, ["test"], { env }).on("exit", r)), 0);
    assert.match(await mail(1), /^Subject: 5reep4thy\.com alert: test$/m);
    refuse = true;
    assert.equal(await new Promise((r) => spawn(program, ["test"], { env }).on("exit", r)), 1);
    refuse = false;
  },
  "everything critical arrives in one email, with repeats counted": async () => {
    await start();
    assert.match(readFileSync(args, "utf8"), /--boot=all --follow --output=json --lines=0/);
    write("sign-in failed: eve@example.com (no such account) from 203.0.113.7", { ...website, PRIORITY: "4" });
    for (const port of [50001, 50002, 50003]) write(`Failed password for root from 203.0.113.9 port ${port} ssh2`, ssh);
    write("Connection closed by authenticating user root 203.0.113.9 port 5 [preauth]", ssh);
    write("5reep4thy-com-backend.service: Failed with result 'signal'.", { _PID: "1", _SYSTEMD_UNIT: "init.scope" });
    write("pat : 3 incorrect password attempts ; TTY=pts/0", { SYSLOG_IDENTIFIER: "sudo", PRIORITY: "1" });
    write("pam_unix(lightdm:auth): authentication failure; user=x", { SYSLOG_IDENTIFIER: "lightdm" });
    write("Out of memory: Killed process 5 (x)", { _TRANSPORT: "kernel", PRIORITY: "3" });
    const text = await mail(2);
    assert.match(text, /^Subject: 5reep4thy\.com alert: Website: sign-in failed: eve@example\.com .*\(\+8 more\)$/m);
    assert.match(text, /^To: owner@example\.com$/m);
    assert.match(text, /^Date: \w{3}, \d/m);
    assert.match(text, /SSH: Failed password for root from 203\.0\.113\.9 port 50001 ssh2\n +3 times, until/);
    for (const part of ["authenticating user root", "Service stopped: 5reep4thy", "sudo: pat", "Login on the machine: pam_unix", "System: Out of memory"])
      assert.ok(text.includes(part), part + "\n" + text);
  },
  "ordinary events are left alone, also when they imitate critical ones": async () => {
    write("signed in: pat@example.com", website);
    write("Accepted publickey for pat from 203.0.113.9 port 1 ssh2", ssh);
    write("x.service: Failed with result 'signal'.", { SYSLOG_IDENTIFIER: "other" });
    write("pam_unix(sudo:auth): authentication failure; user=x", { SYSLOG_IDENTIFIER: "sudo" });
    write("a warning", { SYSLOG_IDENTIFIER: "other", PRIORITY: "3" });
    appendFileSync(journal, "not json\n");
    await wait(4500);  // longer than the least time between two emails
    assert.equal(mails.length, 2);
  },
  "a second email waits its turn, and text from strangers cannot shape it": async () => {
    write("Invalid user one from 203.0.113.9 port 1", ssh);
    await mail(3);
    const sent = Date.now();
    write("Invalid user a\r\n.\r\nSubject: fake\u202e from 203.0.113.9 port 1", ssh);
    write([...Buffer.from("Invalid user \xff from 203.0.113.9", "latin1")], ssh);
    const text = await mail(4);
    assert.ok(Date.now() - sent > 2500);
    assert.equal(text.match(/^Subject:/gm).length, 1);
    assert.match(text, /Invalid user \? from/);
  },
  "after a restart nothing is repeated and nothing is missed": async () => {
    await stop();
    const saved = readFileSync(join(state, "cursor"), "utf8").split(" ");
    assert.equal(saved[0], `s=1;i=${number}`);
    writeFileSync(journal, "");  // the stand-in ignores --after-cursor, so leave only what is new
    write("Invalid user late from 203.0.113.9 port 1", ssh);
    write("Linux version 7", { _TRANSPORT: "kernel" }, "bbb");
    await start();
    const text = await mail(5);
    assert.ok(readFileSync(args, "utf8").includes(`--no-tail --after-cursor=${saved[0]}`));
    assert.match(text, /SSH: Invalid user late/);
    assert.match(text, /System: the machine restarted; it was last running at \d/);
  },
  "an email that cannot be sent is kept": async () => {
    refuse = true;
    write("Invalid user kept from 203.0.113.9 port 1", ssh);
    for (let i = 0; i < 160 && !output.includes("could not send"); i++) await wait(50);
    assert.match(output, /could not send the email; trying again in 60 s/);
    assert.ok(!readFileSync(join(state, "cursor"), "utf8").includes(`i=${number} `), "its place must not be saved");
    refuse = false;
  },
};
let failed = 0;
for (const [name, run] of Object.entries(tests)) {
  try { await run(); console.log("ok    " + name); }
  catch (error) { failed++; console.log("FAIL  " + name + "\n" + error.stack + "\n" + (output ?? "")); }
}
if (watcher?.exitCode === null && watcher.signalCode === null) await stop();
smtp.close();
rmSync(folder, { recursive: true });
process.exit(failed ? 1 : 0);
