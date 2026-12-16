# The Gateway in Docker

The Gateway can run in one Docker container instead of on a Raspberry Pi
(decided 9 Nov 2026). The container is the Gateway itself (decided 6 Dec
2026):
- systemd runs in it, as on a Pi;
- every service in it was installed by `aera-gateway install all`, the
  installer's own recipes;
- CI checks it against a real install with the same settings
  (`tests/docker.sh`).

The image comes with every AERA-Gateway release from GitHub Packages:

| Image | What it is |
|---|---|
| `ghcr.io/whomper/aera-gateway:latest` | every service |
| `ghcr.io/whomper/aera-gateway:latest-browser` | the same, with the Gateway's browser for EWeb's snapshots, live view and Cloudflare's check (Chromium; about 400 MB more) |
| `ghcr.io/whomper/aera-gateway:1.75`, `:1.75-browser` | one release |

What each service does and speaks is in [SERVICES.md](SERVICES.md).

## Which systems

| System | Image | What works |
|---|---|---|
| **Raspberry Pi OS 64-bit** (bookworm, trixie) on a Raspberry Pi 4 or 5 | arm64 | everything; translate needs 4 GB of memory |
| **Debian 12 or newer, Ubuntu 22.04 or newer**, any 64-bit Linux with Docker 24 or newer (a PC, a NAS, a server) | amd64 or arm64 | everything |
| **macOS 13 or newer** (Apple silicon or Intel) with Docker Desktop | arm64 or amd64 | everything except one thing: `AERA_ALLOW` can't single out your Atari |
| **Windows 10 or 11** with Docker Desktop (WSL 2) | amd64 | the same as macOS |

Not supported:
- **32-bit systems**, such as 32-bit Raspberry Pi OS. There is no 32-bit image, because translate's engine has no 32-bit build. Install with `aera-gateway` there instead.
- **A computer that already runs the services** installed with `aera-gateway`. Both use the same ports, so use one or the other.

On Linux the container uses the host's network. The Ataris reach each
service on the computer's own address, and each service sees the Atari's
own address. So `AERA_ALLOW` and the home-network rules work as on a
Raspberry Pi.

Docker Desktop on macOS and Windows runs containers in a virtual machine.
It publishes the ports on the computer's address, but every Atari arrives
with Docker's own address. Leave `AERA_ALLOW` empty there: the home
network may use the Gateway, as without `--allow`.

The container is privileged, because systemd runs in it.

The machine needs about 2 GB of memory for every service, and 4 GB with
translate. On disk it needs 3 GB for the image (3.5 GB with the browser),
and 300 MB to 1.1 GB for translate's languages.

## Starting it

On Linux, install Docker and its compose plugin first. On Raspberry Pi OS:
`curl -fsSL https://get.docker.com | sh`. Then:

```
mkdir ~/aera-gateway && cd ~/aera-gateway
curl -fsSLO https://raw.githubusercontent.com/whomper/AERA-Gateway/main/docker/compose.yml
nano compose.yml          # your Atari's address, your mail provider's servers
docker compose up -d
docker compose logs -f    # what the services say
```

On macOS or Windows with Docker Desktop, do the same with
`compose.desktop.yml`, and start it with
`docker compose -f compose.desktop.yml up -d`.

The settings are in the compose file's `environment:`. When a container
starts for the first time, or the settings have changed, it gives them to
`aera-gateway install`, service by service. The first time, it also
downloads translate's languages, which takes a few minutes.

| Setting | What it does |
|---|---|
| `AERA_ALLOW` | your Atari's address (several: `IP1,IP2`); empty: the home network (Linux only) |
| `AERA_MAIL` | EMail's servers: `"imap.example.com smtp.example.com[:587] [pop.example.com]"`; empty: no mail |
| `AERA_SERVICES` | `all`, or some of `mail dav ftp web pdf translate radio update video backup net claude dash` |
| `AERA_LIBRARY` | `1`: the Library, in the compose file's `./library` folder (change it in `volumes:`) |
| `AERA_LIBRARY_PASSWORD` | the Library behind this password (8 characters or more) |
| `AERA_DASH_ALLOW` | who may see the dashboard (`IP1,IP2`); empty: the home network |
| `AERA_DASH_PASSWORD` | the dashboard's admin pages, behind this password, at `https://THIS_COMPUTER:8889/` |
| `AERA_LANGUAGES` | translate's languages, downloaded at the first start (`en,de`; then from the apps' Languages page) |
| `AERA_BROWSER` | `1` with the `-browser` image: the Gateway's browser for EWeb |
| `AERA_ALLOW_LOCAL` | `1`: dav, ftp, web, radio and video may reach servers, stations and videos on the home network |
| `AERA_VERBOSE` | `1`: every service logs every request |
| `AERA_ARGS_PDF`, `AERA_ARGS_WEB`... | more of `aera-gateway install`'s options for one service, e.g. `AERA_ARGS_PDF: "--no-word"` |
| `CLAUDE_BACKEND` | ClaudeST's: `claudeai` (default), `api` or `demo` |
| `CLAUDE_SESSION_KEY`, `ANTHROPIC_API_KEY` | ClaudeST's key (or set it later, below) |

The passwords and keys go to the installer or to ClaudeST's settings file.
They never appear on a command line or in the log.

In each Atari program, the Gateway is the computer's address, with the
ports in the [README](../README.md). The dashboard is at
`http://THIS_COMPUTER:8888/` (on Docker Desktop also at
`http://localhost:8888/`). There, every Atari shows as Docker's own
address.

## Keeping it up to date

```
docker compose pull && docker compose up -d
```

This makes the container again from the new image, and gives it the
settings again. What is kept is in the `aera-gateway` volume (`/data` in
the container), where a new container finds it:
- FTP's SSH host keys;
- translate's languages;
- ClaudeST's settings, key and chats;
- the browser's profile, with its logins;
- the admin pages' and the Library's passwords, and the admin pages' certificate;
- EBackup's backups (on a disk of their own: mount its folder, on ext4,
  at `/data/backupgate` in `volumes:`).

The Library's documents are in the folder mounted at `/srv/library`.

The Gateway's own commands work in the container too:

```
docker exec -it aera-gateway aera-gateway status
docker exec -it aera-gateway aera-gateway set-key        # a new claude.ai session key
docker exec -it aera-gateway journalctl -u webgate -f   # one service's log
```

A setting changed this way, or on the admin pages, lasts until the
container is made again. To keep it, put it in the compose file.

## How it differs from a Raspberry Pi install

- **There is no Samba share for the Library** (`install ftp --share`).
  Docker has its own ways to share a host's folder, so the compose file
  mounts the Library from a folder on the computer instead. `tests/docker.sh`
  records this as the one difference.
- **The settings are in the compose file.** A new image replaces
  `update-pi.sh`.
- **The journal is also the container's output** (`docker logs`).

## Building it yourself

From the repository's root:

```
docker build -f docker/Dockerfile -t aera-gateway .
docker build -f docker/Dockerfile --build-arg BROWSER=1 -t aera-gateway:browser .
```

`tests/docker.sh` runs it for real, and CI runs it on every push. It
checks:
- every service on its port, each as its own user;
- the Library and the admin pages;
- what `/data` keeps;
- a service started again;
- no key or password in the log.

Then it installs the same settings for real with `aera-gateway`, on a
Debian of the same release, and compares the two
(`tests/manifest.py`): every unit line by line, what runs, the ports,
the users and their groups, the programs, and what each service says it
is.
