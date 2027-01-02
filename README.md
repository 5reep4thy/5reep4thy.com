# Homepage

A personal homepage set in space, with app releases to download, user accounts, an admin page and a multiplayer Moon game, served by a small C++20 server.

## Run it

```bash
./run.sh
```

Then open http://localhost:8080. Web files are read at startup, so restart after editing anything in `web/`.

Needs CMake, a C++20 compiler, OpenSSL 3 or newer, SQLite and Boost headers. Boost is looked for in `../boost` first, then in the system.

The [game](#games) also needs [Emscripten](https://emscripten.org/) 6 (`brew install emscripten`). Without it, `run.sh` says so and starts the site without the game.

| Setting (environment variable) | Default | |
|---|---|---|
| `SITE_PORT` | `8080` | |
| `SITE_BIND` | `127.0.0.1` | Only this computer can connect. `0.0.0.0` also lets the local network in |
| `SITE_SIGNUP` | `closed` | `open` lets any visitor create an account |
| `SITE_DATA` | `data` | Where `accounts.db` is kept |
| `SITE_FILES` | `data/files` | The shared folder |
| `SITE_RELEASES` | `data/releases` | Published builds |
| `SITE_GOOGLE_ID`, `SITE_GOOGLE_SECRET` | | Turn on Google sign-in |
| `SITE_PASSWORD_LOGIN` | `on` | `off` leaves Google as the only way to sign in |
| `SITE_ORIGIN` | `http://localhost:8080` | The public address, which Google sends people back to |
| `SITE_ROOT_ADMIN` | | The email of the one account that can use the [admin page](#admin-page). Without it nobody can |
| `SITE_PHOTOS_SWITCH` | | The file that holds `on` or `off` for the photo server. Without it there is no switch |
| `SITE_PHOTOS_URL` | `http://localhost:2283` | Where people open the photo server |
| `SITE_PHOTOS_PORT` | `2283` | Where it answers on this machine |
| `SITE_CHAT_KEY` | | The key that phones need to use the [messenger's relay](#messenger). Without it there is no relay, and no switch for it |
| `SITE_WEB` | `web` | |

## Accounts

Only you can add people, here or on the [admin page](#admin-page). The email address is the username:

```bash
./build/5reep4thy-com-backend add-user someone@example.com
```

It asks for a first password. Pass it on privately, and ask them to change it after signing in. They can also change their email or delete the account.

- Passwords are stored only as salted scrypt hashes. They need at least 12 characters.
- A sign-in lasts 30 days, or 14 days without a visit. Changing the password signs out every other device.
- The account page lists the devices that are signed in, and can sign out one of them or all the others. It shows the browser and system each one names, such as "Chrome on Mac", and when it was last used, to the hour. Addresses are not kept.
- After 5 wrong passwords for an email, sign-in for it pauses for 30 seconds, doubling up to 16 minutes. There are overall limits too: 60 wrong passwords a minute and, if sign-up is open, 20 attempts an hour.
- **Email addresses are not checked.** The server sends no email, and people can change their address to any other. Do not treat an account's email as proof of who someone is.

The server logs every sign-in, wrong password, refused Google sign-in, password change, email change, and account created or deleted on the site, with the email but never the password. All but the successful sign-ins are marked as warnings, with the address they came from, and can be [emailed to you](#email-alerts). Attempts refused during a pause are not logged one by one. Accounts you manage from the command line are not in this log.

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

### Admin page

At `/admin/`, one account, the root admin, can add people, reset a password, sign someone out everywhere, delete an account, and give or take the switches of the [photo server](#photo-backup) and the [chat server](#messenger). It also shows the disk space, how many are playing, and what the server logged since it started (the last 200 lines).

Set the email in `SITE_ROOT_ADMIN`. On the laptop that is a line in `deploy/site.env`, and `run.sh` uses the same one here. Then add the account on the server, if it is not there yet:

```bash
sudo 5reep4thy-com-admin add-user you@example.com
```

- Only an account whose email you set yourself counts. Someone who signs up with that email, or changes theirs to it, gets nothing, and the site refuses both.
- The root admin's own account cannot be deleted, or its email changed, on the site. Use the command line for that.
- **Invite links:** instead of adding an email, make a link and send it to one person. They choose their own email and password, or join with Google, and get an ordinary account. It works once, until the day you set, and can be ended before. Like a password, it is shown once: whoever has it can use it. With passwords off, joining takes Google.
- New passwords are made by the server and shown once. While `SITE_PASSWORD_LOGIN` is `off` they are of no use, and people sign in with Google.
- Everything done there is logged, and refused attempts count as critical events. Whoever gets into this account controls all the others, so give it a password used nowhere else.

### Google sign-in

People you have added can also use **Continue with Google**, if the email you added is that of their Google account. Nobody else gets in, even when they have a Google account. Passwords keep working.

- The first time, the account is tied to that exact Google account, and stays tied if the email later changes on either side. To undo it, delete the account and add it again.
- An email that someone set for themselves on the account page is not trusted for this. `users` shows who can use Google: `allowed`, `linked` (has used it) or `no`.
- Accounts from before this feature count as added by you. Check the list with `users` before turning it on.
- It works only at the address in `SITE_ORIGIN`, so not by IP address. The button is hidden elsewhere.

To turn it on:

1. In the [Google Cloud console](https://console.cloud.google.com/), create a project and set up its consent screen for external users. The site asks only for the email address. While the app is in testing, only the test users you list there can sign in; publish it to lift that.
2. Create an OAuth client of type **Web application** with this authorized redirect URI:

   ```text
   https://laptop.your-network.ts.net/api/google/callback
   ```

3. After deploying, enter its ID and secret on the laptop. They are kept in `/etc/5reep4thy-com-backend.env`, which only root can read:

   ```bash
   ssh -t user@laptop sudo 5reep4thy-com-google
   ```

To make it the only way in, set `SITE_PASSWORD_LOGIN=off` in `deploy/site.env` and deploy. First check with `users` that every account you need is `allowed` or `linked`. While passwords are off:

- Signing in, changing the password or email, and deleting an account on the site are refused, as they all ask for a password. Use the command line for these.
- Sign-in works only at `SITE_ORIGIN`, so not by IP address on the home network.
- Devices that are already signed in stay so until their session ends.

If you get locked out, set it to `on` in `/etc/5reep4thy-com-site.env` on the laptop and run `sudo systemctl restart 5reep4thy-com-backend`. The old passwords still work.

To turn Google off, set passwords to `on` first, then delete that file and restart the service. If the site's address changes, change `SITE_ORIGIN` in `deploy/site.env`, deploy again, and change the redirect URI at Google.

## Files

Everyone with an account can use one shared folder, at `/files/`: upload, download, rename, move and delete files, and make folders. It works like a desktop file explorer, with dragging, a right-click menu, and the arrow keys, Enter, Space, F2 and Delete. On the laptop it is `/srv/5reep4thy-com-files`, which you can also use directly there. Copy files in rather than moving them: a moved file keeps its old permissions, and the server may not be able to read or delete it.

- Uploading, renaming and moving never replace anything. **Deleting is permanent**, for everyone, and a folder goes with everything in it, so keep another copy of anything that matters.
- Uploads stop when the disk has 2 GB left. There is no other size limit here, but if you switch to Cloudflare Tunnel, its free plan refuses uploads over 100 MB.
- Symbolic links and names starting with a dot are ignored, so nothing outside the folder can be reached. Folders cannot be uploaded whole.
- **Looking at files:** pictures, video, sound and text open in a window on the page, with arrows to the next one. PDFs open in a new tab. What can be opened goes by the end of the name, and everything else, such as web pages, is only ever saved, so that no file can run as part of this site. Whether a video plays depends on the browser.
- **Search** looks through the names in all folders.
- **Folders** download as a zip, made while it is sent, so it takes no disk space. It is not compressed, and starts again if it is cut off.
- **Downloads** of single files go on where they stopped if the connection drops, and start over if the file has changed meanwhile. App downloads do too.
- **Share links:** anyone with an account can make a link to one file, for someone without an account. It ends after the days chosen, or when anyone ends it under Shared links. It follows the file when that is renamed or moved here, and ends when it is deleted. The link is shown once, and only a fingerprint of it is kept. Whoever has the link can pass it on.
- Every change is logged with the person's email.

## Games

**ChandraKon**, at `/games/moon/`, is an open world on the Moon for up to 32 people at once. Everyone who is signed in and presses Play lands in the same world, whether or not they know each other. They walk, fly a jetpack, drive rovers with up to four people in one, look for 12 landmarks, fly rockets to a space station and to the far side, race rovers, build, and explore tunnels far below. A training walk of about two minutes teaches the controls; it starts by itself the first time, can be skipped with Y, and can be taken again from the menu.

Four tasks are always open, three on the ground and one at the station. Finishing them raises the level of the shared base, which grows. Most give people different jobs: one keeps the generator running while another repairs the mast, one reads a code out while the others press the pylons in that order, one drills while the rest hold off the aliens. Every task can also be done alone, with fewer hands asked for. Masts, arrays, drills and reactors stay where they were put up (the last 40).

- **Two places at once:** while at least two people are playing, up to two more missions are open for people at different sites, marked A and B. None can be done alone, and each needs them to talk. *Relays:* each terminal shows the order for the other site's pylons, and the sites take turns. *Keys:* two keys have to be turned within a second and a half, three times. *Crane:* one works the levers without seeing the load, the other stands where it has to go and says where to. *Probes:* one reads the bearings at a post, the others dig where they are told. They give 20 points, twice as many as other tasks, and close after a minute with only one person left.
- **Leaderboard and achievements:** L shows the ten best players, your own place, the fastest times around the race course, and 28 achievements with how far you are. Achievements are worked out from counts, such as tasks finished or metres driven, that the server has kept since this was added. Landmarks found earlier count too.
- **Radio:** hold C to talk, and everyone in the game hears it. Tab shows who is there, and sets whom you talk to and whom you hear: everyone, or only friends you tick. Anyone can be muted. The microphone can also stay open, and is then sent only while you speak, or be off. Friends are remembered in that browser. People nearby sound as if they stand where they are, to the left, to the right or behind. Further off than about 40 m they come over the radio, which crackles when the signal is weak. The radio settings can turn that off.
- **Shift clock:** everyone works against the same 15 minutes, with a number of tasks to reach. It runs only while someone plays.
- **Day and night:** a day takes 40 minutes, about 26 of them light. The sun really moves, and the shadows with it. At night only the Earth, the lamps and the torch give light, and stray aliens come about three times as often.
- **Events:** every 6 to 11 minutes something happens to everyone outside.
  - *Meteor shower:* after a warning of 25 seconds, meteors fall for a minute. A ring on the ground shows where each one lands. The base and rooms that people built are shelter.
  - *Solar flare:* for 75 seconds suits reach only 30 m. The base and antennas still reach further.
  - *Moonquake:* the ground opens somewhere within walking distance, with geodes around it.
  - Meteorites and geodes lie around for five minutes and give 5 points.
- **Tools:** the rack beside the base has three, and everyone carries one at a time. H uses it. The *scanner* marks what is hidden within 170 m, for the whole crew nearby. The *grappling hook* pulls you to what you point at, up to 48 m away. The *repair kit* heals you and whoever stands close, and makes repairs and helping people up twice as fast.
- **Building:** N opens it. Every point that anyone earns also goes into one stock that the whole crew shares, and building costs from it: rooms (60) give air, shelter and a tool rack, lights cost 10, turrets (40) shoot aliens, and antennas (30) carry the radio through a flare. Up to 60 things can stand at once, and everyone finds them there the next time too. Only whoever built something can take it down, which gives half of the cost back.
- **Rover races:** the start is south-east of the base. H in a rover there starts a countdown, and everyone in a rover at the start takes part. The course has ten more gates. Best times are kept.
- **Far side:** a rocket can also land at a base about 5 km away, where the Earth never rises and the radio does not reach home. Starting its reactor and turning its three dishes brings the radio back. One dish is jammed, and takes two people or a repair kit. A capsule there goes home without a rocket.
- **Aliens** go for whoever is nearest, but never come to the base. A stray one turns up about every five minutes, in the whole world. Three missions bring a few of their own: the drill, the nest and the mites at the station. Click to fire the laser. Someone who goes down can be helped up for 40 seconds, and otherwise starts again at the base. X sends an SOS, which marks the sender for everyone.
- **Space station:** two rockets stand west of the landing pad and seat four each. A rocket docks if it touches a green ring straight on at less than 2 m/s. The station's capsule goes back to the base without one.
- **Inside the station:** behind the hangar are a garden, a laboratory, crew quarters, an observatory, a ball court and a command deck, joined by passages. People float through them, and nothing in there is a mission. They can grow and pick strawberries, poke a ball of water, ring chimes, print food, switch the music, read logs, look down at the Moon through a telescope, throw a ball through hoops or start a match in two teams (four minutes, or the first to five goals), change the lights, switch a hologram on and press a red button that they should not. Everyone sees the same lights, music, plants and ball. Aliens cannot get in, and suits refill anywhere aboard. The rooms and what is in them are listed in `game/shared/station.h`.
- **Tunnels:** a lift south-east of the base goes 600 m down.
  - *Dark:* there is no light but the torch (F), the lifts, and posts that people switch on.
  - *No map:* a chart shows only where a player, or someone in touch with them, has been since they came down.
  - *Little signal:* suits reach each other over 40 m. Crewmates in between and posts that are on pass the signal on, to the base too. Voice, messages, SOS and names reach only those in touch.
  - *Together:* the short way to what lies at the end has a door that is open only while someone stands on a plate on either side, so two people let each other through. Someone alone has to take a way half as long again, with no posts. A crystal gives 2 points to everyone down there in touch with whoever took it, and the end gives 10 to each who reaches it.
  - Oxygen refills at the lifts and at posts that are on. There are no aliens. Once the tunnels have been empty for a minute and a half, everything in them is as before. Their shape and what is in them are in `game/shared/cave.h`.

- **First person:** V, or View in the menu (Esc), switches between seeing yourself from behind and looking out of your own helmet. The choice is kept in that browser. In first person:
  - *Hands:* you see your own gloves and laser, and your body and shadow when you look down. Rovers are seen from your seat.
  - *Aiming:* hold the right mouse button, or Z, to look through the sight. The wheel zooms from 1.5 to 8 times, and the distance to what you point at is shown. Walking is slower meanwhile.
  - *Helmet:* the glass mists up when oxygen runs low or you run, and cracks as you are hurt.
  - *Wrist computer:* B raises your arm, with a map, the gauges, the tasks and the nearest places on it.
  - *Settings:* the menu sets the field of view and how much the head moves, which starts at none for people whose device asks for less motion. "Only the helmet" hides the panels, so that the wrist computer is what you go by.
  - On a phone, aiming has its own button, and the wrist computer is under More.

- The game is C++ compiled to WebAssembly. Each player's own computer draws everything with WebGL2, and works out terrain and movement on its own processor cores. The server sends no graphics after the first download of about 400 kB.
- The server handles messages, tasks, rovers, scores and the base's level over a WebSocket at `/api/moon/play`. It checks what players report, such as how far they moved. It also moves the aliens and decides what a laser hits, who is hurt and when a rocket docks. Scores, race times, the stock, the base's level and what has been built are kept in `accounts.db`.
- Players see each other's callsign, chosen when joining, and never the email. Chat messages are not stored or logged.
- Speech goes through the server, so players never learn each other's IP address. It is passed on only to those it is for, and never stored or logged. It is not encrypted from the server itself. Each speaker takes 32 kbit/s, once from them and once to every listener, so 10 people who all hear one speaker take 320 kbit/s of the laptop's upload. Browsers allow the microphone only over HTTPS and on this computer. By IP address, people can listen but not talk.
- Over plain HTTP by IP address, browsers allow a page only one core, so a second build is used there. It looks the same but can run slower.
- If a computer takes the graphics away, as it may after sleep or when its graphics card restarts, the game says so and draws everything again once they are back. If the game itself breaks, it asks the player to reload the page.
- The game lowers its resolution by itself when a computer cannot keep up, and raises it again once it can. If fewer pixels do not help, it goes back to the sharper picture. Players can also choose Fast, Balanced, Best or Realistic in its menu (Esc); phones have no Best. Fast draws about an eighth of the pixels of Best on a sharp screen, with simpler shadows, no glow and less scenery. Realistic adds soft shadows, dust and cloth seen close up, darker corners, lens flare, and eyes that get used to light and dark. On an Apple M2 it took about a quarter longer to draw than Best.

`game/build.sh` compiles it into `web/games/moon/build/`, which Git ignores. `run.sh` and `deploy/push.sh` do that for you, on this computer, so the laptop needs no Emscripten. `game/shared/` is compiled into both the game and the server, so always deploy the two together, as `push.sh` does. Deploying ends the games in progress.

## Photo backup

Admins get a switch on their account page that turns the photo server on and off. The photo server is Immich, set up by the separate `ormas` project. To make an account an admin, on the laptop:

```bash
sudo 5reep4thy-com-admin make-admin someone@example.com
```

`remove-admin` undoes it, and `users` shows who is one. Being an admin gives nothing else. The [admin page](#admin-page) is only for the root admin, who can also use the switch. The same accounts can turn the [chat server](#messenger) on and off.

This server only writes `on` or `off` to `/var/lib/5reep4thy-com-backend/photos-switch`. The `ormas.path` unit watches that file and does the rest, so the website needs no right to start or stop anything.

## Messenger

The relay for Guudam, a private messenger for Android (`../Android/Guudam`). It passes sealed packets between phones that are connected at the same moment.

- It cannot read them, and never stores or logs anything: not the packets, nor who connected, from where or when. A packet for someone who is away is dropped, and the sender's phone keeps the message and tries again.
- Phones do not sign in. They all send the same key, so the server cannot tell people apart by it. Whoever has the key can use the relay, but not read or find anyone's chats.
- Admins turn it on and off with a switch on their account page. It starts off. Turning it off disconnects every phone at once, and messages then wait on the phones that sent them. `make-admin`, under [Photo backup](#photo-backup), gives someone both switches.
- To set it up, make a key and put it in `deploy/site.env` as `SITE_CHAT_KEY=...`, then deploy. To shut everyone out, change the key. The app then needs the new one, in Settings under Server.

  ```bash
  openssl rand -hex 16
  ```

- At most 200 phones can be connected, and each can send about 100 packets of 4 kB a second.

## Releases

Anyone can download published builds, at `/releases/`. Only you can publish, from this computer:

```bash
./deploy/release.mjs ../Android/GIP --to user@laptop --summary "Limits which apps you can open for a set time." --notes "First release."
```

This runs the app's tests, builds its release version, signs it and puts it on the laptop. Nothing needs restarting. Without `--to` it publishes to the site on this computer, so you can look first. It needs Node 18.3 or newer, a JDK and the Android SDK.

- The first time, it prints the command that creates your signing key, `~/.android/5reep4thy-release.jks`. **Back up that file and its password.** Phones accept an update only if it is signed with the same key, so without it nobody can update an installed app.
- A copy installed from Android Studio or `assembleDebug` has a different key, so uninstall it before installing a release.
- For an update, raise `versionCode` and `versionName` in the app's `app/build.gradle.kts` first. A published version is never replaced.
- A new app needs only the same command with its own folder and `--summary`. The site then lists it by itself.
- To withdraw a release, delete its folder on the laptop, for example `/srv/5reep4thy-com-releases/gip/1.0`.

Other kinds of files can be put there by hand. `src/releases.h` shows what each folder holds.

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
- To see only critical events: `sudo journalctl -u 5reep4thy-com-backend -p warning`. Many failed sign-ins in a row, or for emails you do not know, mean someone is guessing.
- Update Arch every week or two with `sudo pacman -Syu`, since it now faces the internet. If the server fails to start afterwards, a library changed version: run `deploy/push.sh` again to rebuild.
- Use an Ethernet adapter if you can. Wi-Fi on old MacBooks often needs an extra driver that can break on kernel updates.
- An old battery that stays plugged in all day can swell. Check it now and then.

### Email alerts

The laptop can email you when something needs attention:

- **Website:** a failed or refused sign-in, an attempt to change files without signing in or to use the photo or chat switch or the admin page without being allowed to, a change to an account, and internal errors.
- **The machine:** failed SSH logins, wrong passwords for `sudo` (when none was right in the end) or at its screen, a service that crashed, a restart, running out of memory, and disk errors.

To turn it on, after deploying:

1. Turn on 2-Step Verification for the Google account that will send the alerts, then create an app password at https://myaccount.google.com/apppasswords. Anyone who has it can read and send that account's mail, so a separate Gmail account just for sending is safer. You can revoke it there at any time.
2. Enter the sending address, its app password, and the address that should get the alerts. It sends a test email before saving anything:

   ```bash
   ssh -t user@laptop sudo 5reep4thy-com-alerts-setup
   ```

The first email comes about 20 seconds after an event. After that there is at most one every 10 minutes, with everything since the last one, so an attack cannot flood your inbox. If the internet is down, it keeps trying. It cannot tell you that the laptop is off or offline until it is back.

A separate service, `5reep4thy-com-alerts`, does this by reading the system log. The password is in `/etc/5reep4thy-com-alerts.curl`, which only root can read. To turn alerts off, delete that file and run `sudo systemctl stop 5reep4thy-com-alerts`.

### SSH from anywhere

SSH from outside goes over Tailscale's private network, so nothing is opened to the internet and only devices signed in to your Tailscale account can try to connect. The server is already on it. On each computer or phone you want to connect from, install Tailscale from https://tailscale.com/download and sign in with the same account. Then, from any network:

```bash
ssh user@laptop
```

Here `laptop` is its Tailscale address, which `tailscale ip -4` on it prints.

The computer also needs an SSH key that the server knows, or the password of your account there. `deploy/push.sh` and `deploy/release.mjs --to` accept this address too. If it stops working after some months, the server's Tailscale key has probably expired: see "Disable key expiry" below.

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

This is the option in use. Put the address in `deploy/site.env` (see `deploy/site.example.env`), which Git ignores. Funnel stays on after a reboot. On the laptop:

- `tailscale funnel status` shows whether the site is public.
- `sudo tailscale funnel --https=443 off` takes it off the internet. The home network can still open it. Do not use `funnel reset`: it also removes the photo server's address.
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
```bash
node tests/google_test.mjs
```
```bash
node tests/alerts_test.mjs
```
```bash
node tests/chat_test.mjs
```
```bash
node tests/moon_test.mjs
```
```bash
node tests/moon_tasks_test.mjs
```
```bash
node tests/moon_station_test.mjs
```
```bash
node tests/moon_cave_test.mjs
```
```bash
node tests/moon_outside_test.mjs
```

The first two start a separate server on a temporary database, the second also a stand-in for Google. The third uses a stand-in log and mail server, so it sends no email. The fourth passes packets through the messenger's relay, and checks that nothing is logged or stored. The next two play the game's server side with made-up players: first who gets in and what they may do, then every task, the aliens and the station. The one after checks that every room of the station can be reached and that its walls have no holes. The next does the same for the tunnels, and then plays them with three people: signal, posts, the door and what is found. The last plays the events, tools, building, a race, a match and the far side. All of them can run at the same time. Needs Node 18 or newer and a finished build.

## Layout

- `src/` server: `server` (HTTP), `static_files`, `accounts_api`, `files_api` (the shared folder and share links), `sending` (files in parts, and zips), `releases` (published builds), `switch` (what admins turn on and off), `photos_api` (the photo server's switch), `admin_api` (the admin page), `api` (what those share), `google` (Google sign-in), `accounts` (email and password rules), `store` (SQLite), `crypto`
- `src/alerts.cpp` the separate program that emails critical events
- `src/moon.cpp` the game's world on the server, `src/moon_stats.h` the achievements
- `src/chat.cpp` the messenger's relay
- `game/` the game itself: `shared/` (the terrain and the messages, used by the server too) and `src/` (graphics, movement, network)
- `web/` homepage, with the about and contact sections; `sky.js` draws the scene in WebGL2, `phone.js` runs the sample phone
- `web/releases/` published builds
- `web/account/` sign-in and account page
- `web/admin/` the root admin's page
- `web/files/` the shared folder, `web/s/` the page a share link opens, `web/invite/` the page an invite opens
- `web/games/` the games page, and the game's page with its on-screen text, map, wrist computer, sound, radio, records and training walk
- `deploy/` files for the laptop
