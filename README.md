# AERA-Gateway

<img src="docs/icon.png" width="96" align="right" alt="AERA-Gateway icon: an Atari ST, a Raspberry Pi and the cloud, connected">

The Gateway is the Raspberry Pi side of the AERA Atari programs. It gives
an Atari (ST, STE, TT, Falcon or FireBee; TOS or MagiC; STinG, and
MiNTnet for EWeb, EPlay and EUpdate) what the modern internet asks of a
computer: mail, calendars and contacts from today's providers, FTPS and
SFTP, the web with its scripts and its Cloudflare checks, PDFs made for
the Atari's own screen, translation on the Pi itself, web radio, Claude,
and updates for the AERA programs on an ST that can't reach GitHub. One
program, `aera-gateway`, sets it all up and keeps it up to date, and a
dashboard on your Mac or PC shows what runs and, with its admin pages,
changes it.

| Service     | For                 | Port(s) on the Gateway           | What it does                                       |
|-------------|---------------------|----------------------------------|----------------------------------------------------|
| `mail`      | EMail               | 143 IMAP, 587 SMTP, 110 POP3     | your mail provider's TLS, for the Atari's plain mail |
| `dav`       | ECal and EContact   | 8180                             | CalDAV, CardDAV and calendar feeds over HTTPS, trimmed to what the Atari needs |
| `ftp`       | EFTP, EPDF          | 2121, and 30000-30099 for data; 445 for the Library's share | FTPS and SFTP servers for the Atari's plain FTP; the Library: the family's documents on the Pi, searchable, sent to the Atari optimised, and shared with the PCs and Macs at home |
| `web`       | EWeb                | 8280                             | any web site over HTTPS: pictures in the Atari's own pens, scripts compiled for EWeb, pages translated, and the Gateway's own browser for sites behind Cloudflare's check, with EWeb's logins and forms |
| `pdf`       | EConvert and EPDF   | 8380                             | PDFs converted on the Gateway as EConvert does on a Falcon: pages in the Atari's own colours (256 pens), page previews, the original pages kept on request, translated, password-protected ones too |
| `translate` | EMail, EWeb, EPDF   | 8480                             | text translated on the Pi by a local engine: nothing leaves your home |
| `radio`     | EPlay               | 8580                             | web radio (MP3, AAC, Ogg, HLS) as MP3 for the Atari, with titles, covers, logos and a station search |
| `update`    | EUpdate             | 8680                             | the AERA programs' updates for an ST: GitHub's releases and their files, over HTTPS to GitHub alone |
| `video`     | EVideo              | 8780                             | videos from YouTube and the other sites yt-dlp knows, or a plain MP4 link, sent in the Atari screen's own form |
| `backup`    | EBackup             | 8980                             | backups of the Atari's folders, kept on the Pi as versions (the store on ext4: the SD card or a USB disk) |
| `claude`    | ClaudeST            | 2323                             | Claude on the Atari, over HTTPS to claude.ai or the Anthropic API |
| `dash`      | your Mac or PC      | 8888, and 8889 for its admin pages | a dashboard: what runs, who is connected, the settings; with `--password`, each service's log and settings changed from the browser |

## Install

On a Raspberry Pi (Raspberry Pi OS bullseye or newer, or any Debian or
Ubuntu with Python 3.9 or newer), one line sets up every service for your
Atari, here with your mail provider's servers:

```
sudo apt install -y git && git clone https://github.com/whomper/AERA-Gateway ~/AERA-Gateway && ~/AERA-Gateway/update-pi.sh --allow ATARI_IP --mail imap.gmail.com smtp.gmail.com
```

Or one service at a time (`sudo aera-gateway install web`).
Then, now and then, `~/AERA-Gateway/update-pi.sh`: the latest release,
every setting kept. `aera-gateway status`, or the dashboard at
`http://GATEWAY_IP:8888/`, says what runs where.

Or in Docker, on 64-bit Linux, or on macOS and Windows with Docker Desktop:

```
curl -fsSLO https://raw.githubusercontent.com/whomper/AERA-Gateway/main/docker/compose.yml
nano compose.yml && docker compose up -d
```

The container is the same Gateway as a Pi install, an exact copy with one
exception: there is no Samba share for the Library (decided 6 Dec 2026).
- **It runs privileged**, because systemd runs inside it, as on a Pi.
  The installer's own recipes set up every service with the same units,
  timers, users and packages, and CI holds the image to a real install.
- **The Library** is the folder mounted at `/srv/library` (`./library`
  beside the compose file), with `AERA_LIBRARY: "1"`.
- **An update** means pulling a new image:
  `docker compose pull && docker compose up -d`.

A Raspberry Pi keeps its normal install, with `aera-gateway` and
`update-pi.sh`. The image is for other computers.
[docs/DOCKER.md](docs/DOCKER.md) has the settings.

`GATEWAY_IP` is the Gateway's address on your home network, `ATARI_IP` the
Atari's; each Atari program takes `GATEWAY_IP` and its service's port.

## The Library

The family's documents, kept on the Pi: searched, and sent to the Atari
optimised by the same converter as EPDF's. eftpgate serves it on the
FTP port, 2121 (not pdfgate's 8380), once it is turned on, after `pdf`:

```
sudo aera-gateway install pdf
sudo aera-gateway install ftp --library /srv/library [--library-password]
```

In EPDF, File > Open... shows the Library beside the drives, at the
Gateway's address from Options > Settings... > Gateway (`LIBPORT=` in
EPDF's settings for a port other than 2121). EFTP reaches it by logging
in as `library`. A JPEG in the Library opens in EPDF as a one-page PDF,
and can be inserted into another document; other pictures stay as they
are. Word files (.doc, .docx) open in EPDF too, made PDFs by LibreOffice
on the Pi, and their text is found by the Library's search; EConvert and
EPDF can send one to the Gateway to convert. `install pdf` installs
LibreOffice (about 300 MB) for them; `install pdf --no-word` leaves it
out. A document replaced by a save keeps its last 5 versions in the
Library's trash.

With `install ftp --library /srv/library --share`, the
Library's folder is also shared with the PCs and Macs at home, as
`\\GATEWAY_IP\Library` (Windows) or `smb://GATEWAY_IP/Library` (Mac), by
Samba. **The share has no password: anyone on the home network can open
and change the Library through it.** Files copied in show on the Atari
within a minute. `--no-share` takes the share off again.

A media server's folders (Jellyfin's music and videos) can be shared
the same way, to be managed from the PCs and Macs:
`sudo aera-gateway install ftp --media Music=/home/USER/Music --media Video=/home/USER/Video`.
The same rules apply: no password, the home network only. What you copy
in is the folder owner's, so the media server sees it as the rest.
`--no-media` takes them off.

## The Gateway's browser

With `install web --browser`, EWeb can open a page in the Gateway's own
Chromium (View > Through the Gateway's browser): for sites behind
Cloudflare's check, and for logging in to them. **A login made through it,
in live view or by a form sent from EWeb, stays in that
browser on the Pi** until you sign out on the site or the browser's
profile is cleared. The cookies EWeb hands it for a page are
used for that page only and never kept. The Gateway's log never names a
page's address, a form's fields or a cookie.

## Documentation

- [gateway/README.md](gateway/README.md): setting up each service, the Atari programs' settings, when something doesn't work
- [docs/SERVICES.md](docs/SERVICES.md): what each service speaks: requests, answers, refusals, limits, logs
- [docs/DOCKER.md](docs/DOCKER.md): the Gateway in Docker, and on which systems
- [docs/DEVELOPING.md](docs/DEVELOPING.md): the source, the apps' copies, releases, tests

## Building and tests

Nothing to build by hand: `install pdf` and `install web` build aerapdf,
aerapens and aerajsc on the Gateway. The tests:

```
pip install paramiko pyftpdlib pyopenssl pillow
python3 -m unittest discover -s gateway -p 'test_*.py'
```

`tests/systemd.sh`, `tests/snap.sh` and `tests/docker.sh` install for real,
on a spare computer; CI runs them all on every push.

## Licence

Copyright (C) 2026 AERA | Erez Yaary. The gateways, the installer and the notes here are free software under
the GNU General Public License, version 2 or (at your option) any later
version; see [`COPYING`](COPYING). The decoders in `pens/common/third_party/`
(libjpeg-turbo, TJpgDec, libnsgif) and QuickJS in `jsc/eweb/third_party/`
(MIT) keep their own licences, which are beside them.

---

Part of **AERA** for Atari: [ECal](https://github.com/whomper/ECal) · [EContact](https://github.com/whomper/EContact) · [EMail](https://github.com/whomper/EMail) · [EFTP](https://github.com/whomper/EFTP) · [EHypView](https://github.com/whomper/EHypView) · [ClaudeST](https://github.com/whomper/ClaudeST) · [EWeb](https://github.com/whomper/EWeb) · [EPDF](https://github.com/whomper/EPDF) · [EPlay](https://github.com/whomper/EPlay) · [EUpdate](https://github.com/whomper/EUpdate) · 8-bit: [EDOS](https://github.com/whomper/EDOS) · [EFTP_XL](https://github.com/whomper/EFTP_XL) · Gateway: [AERA-Gateway](https://github.com/whomper/AERA-Gateway)
