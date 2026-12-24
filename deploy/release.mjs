#!/usr/bin/env node
// Builds an Android app, signs it and publishes it on the site. See "Releases" in README.md.
import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import { copyFileSync, existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { homedir, tmpdir } from "node:os";
import { basename, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { parseArgs } from "node:util";

const usage = `Usage: ./deploy/release.mjs APP_FOLDER [--to user@laptop] [--summary TEXT] [--notes TEXT]
  --to       where to publish; without it, the site on this computer
  --summary  one line about the app; needed for its first release, and changes it later
  --notes    what is new in this release`;
const die = (message) => { console.error(message); process.exit(1); };

function run(command, args, options = {}) {
  const result = spawnSync(command, args, { stdio: "inherit", maxBuffer: 2 ** 30, ...options });
  // EPIPE: it stopped before reading all its input, and has said why.
  if (result.error && result.error.code !== "EPIPE") die(`Cannot run ${command}: ${result.error.message}`);
  if (result.status !== 0) die(`${basename(command)} failed.`);
  return result.stdout;
}
const read = (command, args, options) => run(command, args, { stdio: ["ignore", "pipe", "inherit"], ...options });

let options;
try {
  options = parseArgs({
    allowPositionals: true,
    options: { to: { type: "string" }, summary: { type: "string" }, notes: { type: "string", default: "" } },
  });
} catch (error) { die(`${error.message}\n${usage}`); }
const { positionals, values } = options;
if (positionals.length !== 1 || values.to?.startsWith("-")) die(usage);
const project = resolve(positionals[0]);
if (!existsSync(join(project, "gradlew"))) die(`${project} is not an Android project: it has no gradlew.`);
const id = basename(project).toLowerCase();

const properties = join(project, "local.properties");
const sdk = process.env.ANDROID_HOME
  || (existsSync(properties) && readFileSync(properties, "utf8").match(/^sdk\.dir=(.+)$/m)?.[1].trim())
  || join(homedir(), "Library/Android/sdk");
const toolFolders = join(sdk, "build-tools");
if (!existsSync(toolFolders)) die(`No Android build tools in ${sdk}. Set ANDROID_HOME.`);
const newest = readdirSync(toolFolders).sort((a, b) => a.localeCompare(b, "en", { numeric: true })).at(-1);
const tool = (name) => join(toolFolders, newest, name);

// Phones accept an update only if it is signed with the same key as the installed version.
const key = process.env.ANDROID_RELEASE_KEY || join(homedir(), ".android/5reep4thy-release.jks");
if (!existsSync(key)) die(`There is no signing key at ${key}. Create it once, and keep a backup of it and its password:

keytool -genkeypair -keystore ${key} -alias release -keyalg RSA -keysize 4096 -validity 10000`);

run("./gradlew", ["testDebugUnitTest", "assembleRelease"], { cwd: project });
const output = join(project, "app/build/outputs/apk/release");
const built = join(output, JSON.parse(readFileSync(join(output, "output-metadata.json"), "utf8")).elements[0].outputFile);

const staging = mkdtempSync(join(tmpdir(), "release-"));
process.on("exit", () => rmSync(staging, { recursive: true, force: true }));
const about = read(tool("aapt2"), ["dump", "badging", built], { encoding: "utf8" });
const [, code, version] = about.match(/^package:.* versionCode='(\d+)' versionName='([^']*)'/m) ?? [];
const name = about.match(/^application-label:'(.*)'$/m)?.[1] || basename(project);
const sdkNeeded = Number(about.match(/^(?:minSdkVersion|sdkVersion):'(\d+)'/m)?.[1]);
if (about.includes("application-debuggable")) die("This is a debug build, which should not be published.");
for (const part of [id, version ?? ""])
  if (!/^[A-Za-z0-9_-][A-Za-z0-9._-]*$/.test(part)) die(`"${part}" cannot be used in a web address. Use letters, digits, dots and dashes.`);

const file = `${id}-${version}.apk`;
const publish = join(staging, "publish");
mkdirSync(publish);
run(tool("zipalign"), ["-P", "16", "-f", "4", built, join(staging, "aligned.apk")]);
console.log(`Signing with ${key}`);
run(tool("apksigner"), ["sign", "--ks", key, "--v4-signing-enabled", "false", "--out", join(publish, file), join(staging, "aligned.apk")]);
run(tool("apksigner"), ["verify", join(publish, file)]);

const android = { 28: "9", 29: "10", 30: "11", 31: "12", 32: "12L", 33: "13", 34: "14", 35: "15", 36: "16" }[sdkNeeded];
const now = new Date();
writeFileSync(join(publish, "release.json"), JSON.stringify({
  code: Number(code),
  date: [now.getFullYear(), now.getMonth() + 1, now.getDate()].map((n) => String(n).padStart(2, "0")).join("-"),
  requires: android ? `Android ${android} or later` : `Android API level ${sdkNeeded} or later`,
  notes: values.notes,
  file,
  sha256: createHash("sha256").update(readFileSync(join(publish, file))).digest("hex"),
}, null, 2) + "\n");
if (values.summary) {
  const origin = spawnSync("git", ["remote", "get-url", "origin"], { cwd: project, encoding: "utf8" }).stdout?.trim() ?? "";
  const repository = origin.match(/github\.com[:/](.+?)(?:\.git)?$/)?.[1];
  writeFileSync(join(publish, "app.json"), JSON.stringify({
    name, summary: values.summary, source: repository ? `https://github.com/${repository}` : "",
  }, null, 2) + "\n");
}

// Put together under a hidden name, so nobody sees half a release. Never replaces one.
const place = `${id}/${version}`;
const script = `set -e; umask 022
if [ -e ${place} ]; then echo "${place} is already published. Raise versionCode and versionName." >&2; exit 1; fi
mkdir -p ${id}; new=$(mktemp -d ${id}/.new-XXXXXX); trap 'rm -rf "$new"' EXIT
mkdir "$new/release"; tar -xzf - -C "$new/release"
if [ -e "$new/release/app.json" ]; then mv "$new/release/app.json" ${id}/app.json; fi
if [ ! -e ${id}/app.json ]; then echo "The first release of ${id} needs --summary." >&2; exit 1; fi
mv "$new/release" ${place}`;
const archive = read("tar", ["--no-xattrs", "-czf", "-", "-C", publish, ...readdirSync(publish)],
  { env: { ...process.env, COPYFILE_DISABLE: "1" } });
const send = { input: archive, stdio: ["pipe", "inherit", "inherit"] };
if (values.to) {
  // Rides out a short network drop. Only connecting is repeated, never the upload.
  run("ssh", ["-o", "ConnectionAttempts=20", "-o", "ConnectTimeout=10", values.to, `cd /srv/5reep4thy-com-releases && { ${script}\n}`], send);
} else {
  const local = process.env.SITE_RELEASES || fileURLToPath(new URL("../data/releases", import.meta.url));
  mkdirSync(local, { recursive: true });
  run("sh", ["-c", script], { ...send, cwd: local });
}
console.log(`Published ${name} ${version} ${values.to ? `on ${values.to}` : "on this computer"}.`);
