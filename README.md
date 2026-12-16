# AERA-Gateway

<img src="docs/icon.png" width="96" align="right" alt="AERA-Gateway icon: an Atari ST, a Raspberry Pi and the cloud, connected">

**Today's internet, served to your Atari.**

The AERA Gateway is the home server behind the AERA programs. It runs on
a Raspberry Pi, or in Docker on a NAS, PC or Mac, and does the modern
work an Atari was never built for: the encryption, the scripts, the video.
Your ST, STE, TT or Falcon, the FireBee, or an accelerated machine such
as a Falcon with a CT60 or CT63 or the V4SA, reads Gmail, opens today's
web sites, plays video and backs itself up.

## Highlights

- **Your real mail:** Gmail, iCloud, Yahoo and Fastmail in EMail, even on an 8 MHz ST; the Gateway speaks their encryption for it.
- **Today's web:** EWeb opens HTTPS sites with pictures in your screen's own colours, and even sites behind Cloudflare's check, through a real browser on the Gateway that keeps your logins.
- **Every video on an Atari:** EVideo plays videos from YouTube and most video sites, your own Jellyfin films and series, with sound, each frame made for your screen.
- **Any PDF or Word file, readable:** EPDF and EConvert get them converted on the Gateway in seconds, in your screen's colours, password-protected ones too.
- **One home for the family's documents:** the Library keeps them on the Gateway, searchable from the Atari, and the same folder opens on your Macs and PCs. Drop a file in on the Mac and it is on the Atari within a minute.
- **Backups of every Atari:** EBackup keeps each machine's folders as dated versions on the Gateway or a USB disk, a file that didn't change stored only once.
- **And more:** iCloud calendars and contacts, and any calendar feed, in ECal and EContact, web radio in EPlay, Claude in ClaudeST, translation done on the Gateway so nothing leaves your home, and updates for every AERA program.
- **Set up once, wherever suits you:** one line on a Raspberry Pi, or one compose file on a NAS, PC or Mac; an update keeps every setting, and a dashboard shows what runs.

## The Dashboard

The Gateway shows what it is doing on a page of its own, for any browser at
home: `http://GATEWAY_IP:8888/`.

![The Dashboard: each service running or not, with its ports and its connections today; the Ataris that came; the settings; and the computer's memory, disk, processor and temperature](docs/dashboard.png)

- **At the top:** how many services are running, how long the Gateway has
  run, its connections, its address and its version.
- **Services:** one card per service, with the Atari programs it is for,
  its ports, whether it is running, its connections today with a small
  graph of the last hours, and where an Atari last went through it. Select
  a card to see only that service's activity.
- **Ataris:** each Atari that came, whether it is connected now, and which
  services it used. One that isn't allowed shows as refused.
- **Settings:** who may connect, the mail servers, the browser for EWeb,
  Time Machine and the automatic update. Passwords and keys never appear.
- **The computer:** memory, disk, processor load and temperature.
- **Recent activity:** each connection, from which Atari, through which
  service and to which site.

The page refreshes itself every few seconds, works with a browser's scripts
off (EWeb shows it on the Atari too), and has a dark look. It only shows:
nothing can be changed on it.

## Configure

**Configure**, at the top of the Dashboard, opens the pages where the
services are set up. They are behind a password of your own, over HTTPS,
at `https://GATEWAY_IP:8889/`. To turn them on, run this on the Gateway
once:

```
sudo aera-gateway install dash --password
```

In Docker, set `AERA_DASH_PASSWORD` in `compose.yml` instead. The browser
asks you to trust the Gateway's own certificate the first time.

![Configure: the services with their state, ports and connections today, and the automatic update](docs/configure.png)

The first page lists every service with its state, its ports and its
connections today, and sets the **automatic update**: every so many hours,
or off.

![Configure, one service: its statistics, who may connect, its log and a Restart button](docs/configure-service.png)

Select a service to see:

- **Statistics:** how long it has run, its connections, its memory and
  processor time, and its restarts.
- **Change:** who may connect, as addresses or `any` for the whole home
  network, and the service's other options. Saving reinstalls it with the
  new settings and keeps everything else.
- **Restart:** restarts the service.
- **Log:** its last 200 lines, which say who connected where, never
  contents or passwords.

You are signed out after 15 minutes unused. After five wrong passwords, an
address has to wait 15 minutes.

## Getting started

On a Raspberry Pi (Raspberry Pi OS bullseye or newer, or any Debian or
Ubuntu), one line sets up every service for your Atari:

```
sudo apt install -y git && git clone https://github.com/whomper/AERA-Gateway ~/AERA-Gateway && ~/AERA-Gateway/update-pi.sh --allow ATARI_IP --mail imap.gmail.com smtp.gmail.com
```

`~/AERA-Gateway/update-pi.sh` brings the latest release later, every
setting kept; `sudo aera-gateway auto-update --every 24` does it by itself,
every 24 hours (or any number from 1 to 168), never while an Atari is
using the Gateway, such as during a backup. The dashboard is at
`http://GATEWAY_IP:8888/`.

In Docker, on a NAS or any 64-bit Linux, or on a Mac or PC with Docker Desktop:

```
curl -fsSLO https://raw.githubusercontent.com/whomper/AERA-Gateway/main/docker/compose.yml
nano compose.yml && docker compose up -d
```

In each Atari program, give the Gateway's address and its service's port.
[gateway/README.md](gateway/README.md) sets up each service;
[docs/DOCKER.md](docs/DOCKER.md) has Docker's settings.

## What runs on it

| Service | For | Port |
|---|---|---|
| `mail` | EMail | 143, 587, 110 |
| `dav` | ECal, EContact | 8180 |
| `ftp` | EFTP, EPDF (the Library) | 2121, and 445 for the Library's share |
| `web` | EWeb | 8280 |
| `pdf` | EConvert, EPDF | 8380 |
| `translate` | EMail, EWeb, EPDF | 8480 |
| `radio` | EPlay | 8580 |
| `update` | EUpdate | 8680 |
| `video` | EVideo | 8780 |
| `backup` | EBackup | 8980 |
| `net` | NETTEST | 8799, UDP and TCP |
| `claude` | ClaudeST | 2323 |
| `dash` | your Mac or PC | 8888, 8889 |

Every service answers your home network only, or just your Atari with
`--allow`. [docs/SERVICES.md](docs/SERVICES.md) says what each one speaks.

## Building

Nothing to build by hand: the installer builds what a service needs on the
Gateway. A release: `VERSION` in `gateway/aera-gateway`, then **Actions >
Release > Run workflow** on `main`.

## Source

```
gateway/    the services, the installer (aera-gateway) and their tests
pdf/ pens/ jsc/   EPDF's converter, EWeb's pens and script compiler, built on the Gateway
docker/     the Docker image
tests/      real installs: systemd, the snap, Docker
docs/       each service's protocol, Docker, developing, testing
```

## Tests

```
pip install paramiko pyftpdlib pyopenssl pillow
python3 -m unittest discover -s gateway -p 'test_*.py'
```

The Gateway runs on a real Raspberry Pi in daily use, with a real Atari
Falcon, and each release goes out to it. Beside that, `tests/systemd.sh`,
`tests/snap.sh` and `tests/docker.sh` install for real on a spare computer,
and CI runs them all, on Raspberry Pi OS's Debian too, on every push. The
tests use traffic of a real size as well as small fixtures: a 12 MB mail, a
120-page manual, a news site's front page, a whole disk's backup.
[docs/TESTING.md](docs/TESTING.md) has what runs where.

## Licence

Copyright (C) 2026 AERA | Erez Yaary. Free software under the GNU General
Public License, version 2 or (at your option) any later version; see
[`COPYING`](COPYING). The third-party code in `pens/` and `jsc/` keeps its
own licences, which are beside it.

---

Part of **AERA** for Atari: [ECal](https://github.com/whomper/ECal) · [EContact](https://github.com/whomper/EContact) · [EMail](https://github.com/whomper/EMail) · [EFTP](https://github.com/whomper/EFTP) · [EHypView](https://github.com/whomper/EHypView) · [ClaudeST](https://github.com/whomper/ClaudeST) · [EWeb](https://github.com/whomper/EWeb) · [EUpdate](https://github.com/whomper/EUpdate) · [EPDF](https://github.com/whomper/EPDF) · [EBackup](https://github.com/whomper/EBackup) · [EPlay](https://github.com/whomper/EPlay) · [EVideo](https://github.com/whomper/EVideo) · 8-bit: [EDOS](https://github.com/whomper/EDOS) · [EFTP_XL](https://github.com/whomper/EFTP_XL) · Gateway: [AERA-Gateway](https://github.com/whomper/AERA-Gateway)
