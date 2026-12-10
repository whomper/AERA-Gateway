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

## Getting started

On a Raspberry Pi (Raspberry Pi OS bullseye or newer, or any Debian or
Ubuntu), one line sets up every service for your Atari:

```
sudo apt install -y git && git clone https://github.com/whomper/AERA-Gateway ~/AERA-Gateway && ~/AERA-Gateway/update-pi.sh --allow ATARI_IP --mail imap.gmail.com smtp.gmail.com
```

`~/AERA-Gateway/update-pi.sh` brings the latest release later, every
setting kept; `sudo aera-gateway auto-update --every 24` does it by itself,
every 24 hours (or any number from 1 to 168). The dashboard is at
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
