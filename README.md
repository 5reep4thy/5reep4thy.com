# Homepage

A personal homepage set in space, with user accounts, served by a small C++20 server.

## Run it

```bash
./run.sh
```

Then open http://localhost:8080. Web files are read at startup, so restart after editing anything in `web/`.

Needs CMake, a C++20 compiler, OpenSSL 3 or newer, SQLite and Boost headers. Boost is looked for in `../boost` first, then in the system.

| Setting (environment variable) | Default | |
|---|---|---|
| `SITE_PORT` | `8080` | |
| `SITE_BIND` | `127.0.0.1` | Only this computer can connect. `0.0.0.0` also lets the local network in |
| `SITE_SIGNUP` | `closed` | `open` lets any visitor create an account |
| `SITE_DATA` | `data` | Where `accounts.db` is kept |
| `SITE_FILES` | `data/files` | The shared folder |
| `SITE_WEB` | `web` | |

## Accounts

Only you can add people. The email address is the username:

```bash
./build/5reep4thy-com-backend add-user someone@example.com
```

It asks for a first password. Pass it on privately, and ask them to change it after signing in. They can also change their email or delete the account.

- Passwords are stored only as salted scrypt hashes. They need at least 12 characters.
- A sign-in lasts 30 days, or 14 days without a visit. Changing the password signs out every other device.
- After 5 wrong passwords for an email, sign-in for it pauses for 30 seconds, doubling up to 16 minutes. There are overall limits too: 60 wrong passwords a minute and, if sign-up is open, 20 attempts an hour.
- **Email addresses are not checked.** The server sends no email, and people can change their address to any other. Do not treat an account's email as proof of who someone is.

The server logs every sign-in, wrong password, password change, email change, and account created or deleted on the site, with the email but never the password. Attempts refused during a pause are not logged one by one. Accounts you manage from the command line are not in this log.

Because emails are not checked, there is no "forgot password" link. The other commands, which also work while the server is running:

```bash
./build/5reep4thy-com-backend users
```
```bash
./build/5reep4thy-com-backend set-password someone@example.com
```
```bash
./build/5reep4thy-com-backend delete-user someone@example.com
```

Back up by stopping the server and copying `accounts.db`.

To act on who is signed in, page scripts can read `/api/session`. To protect something, check the session in the C++ server, as `AccountsApi::handle` does: hiding it in the page alone protects nothing.

## Files

Everyone with an account can use one shared folder, at `/files/`: upload, download, rename, move and delete files, and make folders. It works like a desktop file explorer, with dragging, a right-click menu, and the arrow keys, Enter, Space, F2 and Delete. On the laptop it is `/srv/5reep4thy-com-files`, which you can also use directly there. Copy files in rather than moving them: a moved file keeps its old permissions, and the server may not be able to read or delete it.

- Uploading, renaming and moving never replace anything. **Deleting is permanent**, for everyone, and a folder goes with everything in it, so keep another copy of anything that matters.
- Uploads stop when the disk has 2 GB left. There is no other size limit here, but if you switch to Cloudflare Tunnel, its free plan refuses uploads over 100 MB.
- Symbolic links and names starting with a dot are ignored, so nothing outside the folder can be reached. Folders cannot be uploaded or downloaded whole.
- Downloads are always saved, never opened as pages on this site.
- Every change is logged with the person's email.

## Move it to the laptop

For Arch Linux. Only the package names differ on other systems that use systemd.

1. On the laptop, update and install what the build needs. Arch does not support partial upgrades, so this updates everything:

   ```bash
   sudo pacman -Syu --needed base-devel cmake boost openssl sqlite
   ```

   The MacBook Air was set up with `deploy/arch-first-update.sh` instead, because it had not been updated since April 2025 and its Wi-Fi driver needs care.

2. On this computer, send, build and install in one step. It asks for the laptop's sudo password. Re-run it to update:

   ```bash
   ./deploy/push.sh user@laptop
   ```

3. On the laptop, reboot once so it stays awake with the lid closed.

4. Open `http://` followed by the laptop's IP address and `:8080` on any device on the same network. This is plain HTTP, so someone on that network could read a password as it is sent. To sign in over an encrypted link instead, run this and visit http://localhost:9080 while it runs:

   ```bash
   ssh -N -L 9080:localhost:8080 user@laptop
   ```

   From anywhere else, use the public HTTPS address in the next section.

   To close the site to the network, remove the `SITE_BIND` line from `deploy/5reep4thy-com-backend.service` and deploy again.

On the laptop the accounts are in `/var/lib/5reep4thy-com-backend/accounts.db`, and `sudo 5reep4thy-com-admin` takes the commands above, for example `sudo 5reep4thy-com-admin add-user someone@example.com`. Accounts on this computer and on the laptop are separate.

Looking after it:

- The service is called `5reep4thy-com-backend`. See how it is doing with `systemctl status 5reep4thy-com-backend`, and its log with `sudo journalctl -u 5reep4thy-com-backend`.
- To see only failed attempts: `sudo journalctl -u 5reep4thy-com-backend -g "failed|paused"`. Many in a row, or for emails you do not know, mean someone is guessing.
- Update Arch every week or two with `sudo pacman -Syu`, since it now faces the internet. If the server fails to start afterwards, a library changed version: run `deploy/push.sh` again to rebuild.
- Use an Ethernet adapter if you can. Wi-Fi on old MacBooks often needs an extra driver that can break on kernel updates.
- An old battery that stays plugged in all day can swell. Check it now and then.

### Put it on the internet for free

Both options connect outward from the laptop, so there are no router ports to open and your home IP address is not published. Both use HTTPS, which keeps passwords private on the way.

**Tailscale: free, no domain needed.** You get an address like `https://laptop.your-network.ts.net`. On the laptop:

```bash
sudo pacman -S tailscale
```
```bash
sudo systemctl enable --now tailscaled
```
```bash
sudo tailscale up
```

`tailscale up` prints a link to sign in with. Then publish the site:

```bash
sudo tailscale funnel --bg 8080
```

Funnel is in beta and has bandwidth limits that Tailscale does not publish.

This is the option in use. The site is at **https://5reep4thy.tailb2713e.ts.net**, and Funnel stays on after a reboot. On the laptop:

- `tailscale funnel status` shows whether the site is public.
- `sudo tailscale funnel reset` takes it off the internet. The home network can still open it.
- In the Tailscale admin console, under Machines, choose **Disable key expiry** for the laptop. Otherwise it drops off Tailscale, and the site goes offline, when its key expires after about six months.

**Cloudflare Tunnel: for your own domain.** The tunnel costs nothing extra, but you must own the domain and use Cloudflare's nameservers for it. Cloudflare decrypts the traffic on its way through, passwords included. On the laptop:

```bash
sudo pacman -S cloudflared
```
```bash
cloudflared tunnel login
```
```bash
cloudflared tunnel create 5reep4thy-com
```
```bash
cloudflared tunnel route dns 5reep4thy-com example.com
```

Copy `deploy/cloudflared.yml` to `~/.cloudflared/config.yml`, fill in the tunnel ID, your username and the domain, then:

```bash
sudo cloudflared --config ~/.cloudflared/config.yml service install
```

## Test

```bash
node tests/api_test.mjs
```

Starts a separate server on a temporary database. Needs Node 18 or newer and a finished build.

## Layout

- `src/` server: `server` (HTTP), `static_files`, `accounts_api`, `files_api` (the shared folder), `api` (what those two share), `accounts` (email and password rules), `store` (SQLite), `crypto`
- `web/` homepage; `sky.js` draws the scene in WebGL2
- `web/account/` sign-in and account page
- `web/files/` the shared folder
- `deploy/` files for the laptop
