# The Gateway's services

This is the reference for every service the Gateway runs: what each is for,
how it is installed, how an Atari program talks to it, what it answers, what
it refuses (with the exact words the Atari gets), its limits, and what it
logs. It is written from the code as of AERA-Gateway 1.36. For setting the
Gateway up, see the [README](../README.md) and
[gateway/README.md](../gateway/README.md).

The protocols are the apps': each app's session decides its service's
requests and words, and AERA-Gateway carries them out (CLAUDE.md, "Who
decides what"). Where an app keeps the full description itself, the section
links to it.

In the examples, `GATEWAY_IP` is the Gateway's address on your home network,
`ATARI_IP` the Atari's, and `example.org` stands for any server.

## Contents

- [The rules every service keeps](#the-rules-every-service-keeps)
- [The installer](#the-installer)
- [mail: EMail](#mail-email)
- [dav: ECal and EContact](#dav-ecal-and-econtact)
- [ftp: EFTP](#ftp-eftp)
- [web: EWeb](#web-eweb)
- [pdf: EConvert and EPDF](#pdf-econvert-and-epdf)
- [translate: translation for the apps](#translate-translation-for-the-apps)
- [radio: EPlay](#radio-eplay)
- [update: EUpdate](#update-eupdate)
- [video: EVideo](#video-evideo)
- [net: NETTEST's partner](#net-nettests-partner)
- [chat: EChat's Signal gateway](#chat-echats-signal-gateway)
- [claude: ClaudeST](#claude-claudest)
- [dash: the dashboard](#dash-the-dashboard)

| Service     | For                       | Port(s)                          | Onwards                                         |
|-------------|---------------------------|----------------------------------|-------------------------------------------------|
| `mail`      | EMail                     | 143 IMAP, 587 SMTP, 110 POP3     | TLS to the mail provider                        |
| `dav`       | ECal, EContact            | 8180                             | HTTPS to CalDAV, CardDAV and calendar feeds     |
| `ftp`       | EFTP                      | 2121; 30000-30099 for data       | FTPS or SFTP to the server                      |
| `web`       | EWeb                      | 8280 (8281 on 127.0.0.1 only)    | HTTP and HTTPS to any web site                  |
| `pdf`       | EConvert, EPDF            | 8380                             | nothing: converts on the Gateway                |
| `translate` | EMail, EWeb, EPDF         | 8480; a local socket             | nothing: a local engine translates              |
| `radio`     | EPlay                     | 8580                             | HTTP and HTTPS to radio stations; radio-browser.info for logos |
| `update`    | EUpdate                   | 8680                             | HTTPS to GitHub alone                           |
| `video`     | EVideo                    | 8780 (and 8780/udp out)          | HTTP and HTTPS to video sites, through yt-dlp   |
| `backup`    | EBackup                   | 8980                             | nothing: keeps the backups on the Gateway            |
| `net`       | NETTEST                   | 8799, UDP and TCP                | nothing: answers the Atari's tests              |
| `chat`      | EChat                     | 8880 (decided 25 Dec 2026)       | signal-cli to Signal's servers, a unit of its own |
| `claude`    | ClaudeST                  | 2323                             | HTTPS to claude.ai or the Anthropic API         |
| `dash`      | a browser on the home network | 8888; a local socket         | nothing: it shows the others                    |

A port never moves without the owning app's OK: the Ataris have them in
their settings.

## The rules every service keeps

These come from `gateway/aeragate.py` (guideline 7.3), and every section
below says where a service differs.

- **Who may connect.** Without `--allow`, any address on the home network:
  10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16, the Gateway itself (127.0.0.0/8),
  169.254.0.0/16, and IPv6 fc00::/7 and fe80::/10. With `--allow ATARI_IP`,
  only the addresses named.
- **Where it may connect onwards.** Not back into the home network (nor to
  the Gateway itself) unless the service is installed with `--allow-local`;
  and only to the address that was checked, so a second name look-up can't
  lead home. (`mail` connects only to the servers named at install, and the
  check doesn't apply to it.)
- **TLS.** TLS 1.2 or newer, with the server's certificate and name checked
  against the system's root certificates (or `--cafile`, where a service has
  it).
- **The log** (the systemd journal: `journalctl -u NAME`) says who connected
  where and how much, never paths, contents, file names or passwords.
- **Standard Python 3 only** (3.9 or newer), plus what a section names under
  *Needs*.

Each service runs as a systemd unit, as its own system user, with
`NoNewPrivileges`, `ProtectSystem=strict`, `ProtectHome` and `PrivateTmp`,
from `/opt/aera-gateway/`.

## The installer

```
sudo aera-gateway install SERVICE [options]     one service (again: change some of its settings)
sudo aera-gateway install all --allow ATARI_IP [--mail IMAP SMTP[:587] [POP3]] [--browser]
sudo aera-gateway update                        every installed service, from this copy
sudo aera-gateway remove SERVICE
aera-gateway status                             what runs, on which ports, with which settings
sudo aera-gateway set-key                       a new claude.ai session key for ClaudeST
~/AERA-Gateway/update-pi.sh [--allow ATARI_IP ...]    the latest release, then update (with options: install all)
```

- Every service takes `--allow ATARI_IP` (repeat it, or `IP1,IP2`; `any`
  goes back to the whole home network). `install SERVICE --help` lists a
  service's own options.
- Running `install` again changes only the options you name.
- **An update keeps** the settings (read back from the unit's `ExecStart`),
  the unit's `Environment=` and `EnvironmentFile=` lines, drop-ins and the
  service's user and state. A new version replaces the old one only once it
  answers on its ports; otherwise the old one comes back.
- If ufw is active, the installer opens each service's ports for the
  `--allow` addresses, or for the home networks.
- `install all` installs every service; it skips `mail` without `--mail`
  (unless installed already), `pdf` in an app's copy of `gateway/`, and
  `translate` on a 32-bit system or a machine with less than 4 GB, saying
  why. One that fails doesn't stop the others.
- Service names: `mail` (also `email`), `dav` (`cal`, `ecal`, `econtact`,
  `contacts`), `ftp` (`eftp`), `web` (`eweb`), `pdf` (`epdf`, `econvert`),
  `translate` (`translation`), `radio` (`eplay`), `claude` (`claudest`);
  each program's own name works too (`emailgate`, `webgate`...).

---

## mail: EMail

Plain IMAP, SMTP and POP3 from the Atari, passed on to the mail provider over
TLS, so that an Atari can use a provider that takes encrypted connections only.

- **Program:** `gateway/emailgate.py`. EMail's session owns the protocol
  (the STARTTLS handling and the "emailgate:" lines).
- **Ports:** 143 IMAP, 587 SMTP, 110 POP3 (POP3 only when a POP3 server is
  given). Onwards: IMAP 993, SMTP 465, POP3 995, all TLS; or `SERVER:587` for
  SMTP with STARTTLS. Any server may be given as `HOST:PORT`.

### Install

```
sudo aera-gateway install mail IMAP_SERVER SMTP_SERVER[:587] [POP3_SERVER] [--allow ATARI_IP]
```

| Option | What it does |
|---|---|
| `IMAP SMTP [POP3]` | the provider's servers; needed the first time |
| `--ports IMAP,SMTP,POP3` | other ports on the Gateway (two or three numbers) |
| `--allow ATARI_IP` | only this Atari |

The unit always logs connections (`-v`). It takes over EMail 1.x's stunnel
set-up (`/etc/stunnel/atari-mail.conf`), servers and ports included.

Command line: `emailgate.py [--ports 143,587,110] [--bind 0.0.0.0] [--allow IP] [-v] IMAP SMTP[:587] [POP3]`.

### How the Atari talks to it

EMail speaks plain IMAP, SMTP and POP3 to `GATEWAY_IP:143/587/110` as it would
to the provider, logins included (IMAP LOGIN, POP3 USER/PASS, SMTP AUTH,
with the provider's own user name and app password). The bytes pass both
ways unchanged.

With an SMTP server given as `:587`, the Gateway reads the server's
greeting, says `EHLO emailgate` and `STARTTLS` itself, starts TLS, and then
hands the Atari the server's greeting as if it had come straight from the
server; everything after that goes over TLS.

### Refusals

One line in the protocol's own form: IMAP `* BYE emailgate: WHY`, POP3
`-ERR emailgate: WHY`, SMTP `421 emailgate: WHY`.

| WHY | When |
|---|---|
| `this address may not use the gateway` | the Atari isn't allowed |
| `HOST's certificate doesn't check out (REASON)` | the provider's certificate or name check fails |
| `can't reach HOST:PORT (REASON)` | anything else on the way: not found, refused, a server that isn't SMTP, no STARTTLS offered or refused |

Once the relay runs, a failure closes the connection without words.

### Limits, log, needs

- 60 s to connect and for each send; a connection silent both ways for
  30 minutes is closed.
- **Log:** each connection, `PROTO ATARI_IP:PORT -> HOST:PORT, TLSv1.3`, and
  how it ended; never what was said, nor the passwords.
- **Needs:** standard Python 3 and ca-certificates.
- **State:** none.

---

## dav: ECal and EContact

The Atari's HTTP requests in proxy form, made onwards over HTTPS, with
calendar feeds trimmed to what the Atari shows. For CalDAV, CardDAV and
`.ics` subscriptions. Falcon mode doesn't use it.

- **Program:** `gateway/ecalgate.py`. ECal's session owns the protocol (the
  feed trimming and the texts).
- **Port:** 8180.

### Install

```
sudo aera-gateway install dav [--allow ATARI_IP]
```

| Option | What it does |
|---|---|
| `--port N` | another port (8180 by default) |
| `--allow-local` / `--no-allow-local` | also reach servers on the home network (a Radicale or Nextcloud at home) |
| `-v` / `--no-verbose` | log every request (the server, never the path) |

Command line: `ecalgate.py [--port 8180] [--bind 0.0.0.0] [--allow IP] [--allow-local] [-v]`.

### How the Atari talks to it

Plain HTTP/1.1 with the whole address on the request line; any method
(GET, PUT, DELETE, PROPFIND, REPORT, MKCALENDAR...):

```
PROPFIND https://caldav.example.org/calendars/ HTTP/1.1
Host: caldav.example.org
Authorization: Basic ...
Depth: 1
Content-Length: 211
```

- `https://` and `http://` addresses are taken; the body by its
  `Content-Length`. `Authorization` and the other headers pass on, less the
  hop-by-hop ones; `Host` is set from the address.
- **Feeds trimmed:** with `X-Calendar-Window: YYYYMMDD-YYYYMMDD` on a request
  whose answer is a calendar (200, a Content-Type with "calendar" or a body
  starting `BEGIN:VCALENDAR`), only the events in the window (two days wider
  each side) come back, with every repeating event that still repeats, the
  overrides of those, and the time zones; to-dos, journals, free/busy and
  bulky fields (HTML descriptions, attached files, Apple's structured
  locations) are left out. A CalDAV 207 is never trimmed; a badly formed
  window leaves the feed as it is.
- `GET http://GATEWAY_IP:8180/` from a browser answers
  `ecalgate 1.1 is running. Point ECal's gateway setting here.`

### Answers

The server's status and headers (less hop-by-hop ones, `Content-Encoding`
and `Set-Cookie`), with the body always unpacked and in one block with a
`Content-Length`. One HTTPS connection to each server is kept open for each
Atari connection.

### Refusals

| Status | Text | When |
|---|---|---|
| 403 | `ecalgate: this address may not use the gateway` | the Atari isn't allowed |
| 400 | `ecalgate: expected a request like GET https://host/path` | not an http or https address with a host |
| 403 | `ecalgate: won't connect to the local network (HOST)` | the server is on the home network, without `--allow-local` |
| 502 | `ecalgate: HOST has an untrusted certificate (REASON)` | the certificate or name check fails |
| 502 | `ecalgate: can't find HOST` | the name isn't found |
| 502 | `ecalgate: HOST closed the connection` | the server closed it twice running |
| 504 | `ecalgate: can't reach HOST (REASON)` | the server took over 60 s |
| 502 | `ecalgate: can't reach HOST (REASON)` | any other failure on the way |
| 502 | `ecalgate: HOST sent a broken compressed answer` | gzip or deflate that won't unpack |
| 502 | `ecalgate: HOST sent an answer compressed as X, which it can't unpack` | a packing other than gzip, x-gzip, deflate or identity |

### Limits, log, needs

- 60 s for each step with the server; answers are held whole in memory.
- **Log** (`-v`): `ATARI_IP METHOD https://host:443 -> STATUS, N bytes`, and
  `(trimmed from M)` for a feed. Never the path: a private feed's address is
  its password.
- **Needs:** standard Python 3 and ca-certificates. **State:** none.

---

## ftp: EFTP

Plain FTP from the Atari; FTPS or SFTP from the Gateway to the real server.
To the Atari it is an ordinary FTP server.

- **Program:** `gateway/eftpgate.py`. EFTP's session owns the protocol (the
  FTP server, FTPS session reuse, SFTP and known_hosts).
- **Ports:** 2121 for control; 30000-30099 for passive data. Falcon mode
  doesn't need it for FTPS.

### Install

```
sudo aera-gateway install ftp [--allow ATARI_IP]
```

| Option | What it does |
|---|---|
| `--port N` | another control port (2121 by default) |
| `--allow-local` / `--no-allow-local` | also reach servers on the home network (a NAS) |
| `--cafile CA.PEM` / `--no-cafile` | check FTPS servers against this CA instead of the system's roots |
| `-v` / `--no-verbose` | log every command (never the passwords) |

It installs `python3-paramiko` for SFTP if it is missing. An update and a
remove keep `/var/lib/eftpgate/known_hosts`.

Command line: `eftpgate.py [--port 2121] [--bind 0.0.0.0] [--allow IP] [--allow-local] [--state DIR] [--cafile PEM] [--pasv-ports LO-HI] [-v]`.

### How the Atari talks to it

The Atari names the server in its login, the way FTP proxies always have:

```
USER sftp:demo@my.server.example:22        (sftp, port 22 by default)
USER ftps:demo@ftp.example.org             (explicit FTPS, AUTH TLS, port 21)
USER ftps-implicit:demo@ftp.example.org    (implicit FTPS, port 990)
PASS the server's own password
```

- `ftpes` is another name for `ftps`. The user name runs to the last `@`, so it
  may contain one; an IPv6 host goes in `[...]`.
- Before login: `USER`, `PASS`, `QUIT`, `FEAT`, `SYST`, `NOOP`, `OPTS`.
- After login: `PWD`, `CWD`, `CDUP`, `MKD`, `RMD`, `DELE`, `RNFR`/`RNTO`,
  `SITE CHMOD`, `SIZE`, `MDTM`, `MFMT`, `MLST`, `MLSD`, `LIST`, `NLST`, `RETR`,
  `STOR`, `APPE`, `REST` (resume, both ways), `ABOR`, `TYPE A|I`, `MODE S`,
  `STRU F`, `PASV`, `EPSV`.
- Passive mode only, on the Gateway's ports 30000-30099. Listings are
  `MLSD` with exact sizes and UTC times; names are UTF-8.
- `TYPE A` to an SFTP server: the Gateway converts the line ends both ways.

### Answers

FTP's own replies, for example `220 eftpgate 1.1: log in as sftp:user@host,
ftps:user@host or ftps-implicit:user@host`, `230 logged in to HOST: SFTP to
HOST, CIPHER`, `213 SIZE`, `226 sent`.

### Refusals

| Code | Text | When |
|---|---|---|
| 421 | `eftpgate answers only the home network` | the Atari isn't allowed |
| 530 | `log in first` | a command before login |
| 530 | `log in as sftp:user@host[:port], ftps:user@host or ftps-implicit:user@host` | a USER that doesn't read |
| 503 | `USER first` | PASS without USER |
| 530 | `can't find HOST` | the name isn't found |
| 530 | `HOST is on the home network: start eftpgate with --allow-local to reach it` | without `--allow-local` |
| 530 | `SFTP needs paramiko on the Gateway: sudo apt install python3-paramiko` | no paramiko |
| 530 | `can't reach HOST:PORT: REASON` | SFTP can't connect |
| 530 | `HOST:PORT doesn't speak SSH: REASON` | the SSH handshake fails |
| 530 | `HOST's SSH key has changed: if that is right, remove it from known_hosts on the Gateway` | a remembered key differs, or the server offers only another kind of key |
| 530 | `The Gateway can't read its known_hosts: remove it there and connect again` | `/var/lib/eftpgate/known_hosts` is there but can't be read whole |
| 530 | `HOST wants another kind of login (TYPES)` | no password login offered |
| 530 | `login incorrect` | the password is refused |
| 530 | `HOST's certificate didn't check out: REASON` | the FTPS certificate check fails |
| 530 | `can't connect to HOST:PORT: REASON` | FTPS can't connect |
| 502 | `CMD isn't something eftpgate does` | an unknown command |
| 502 | `passive mode only (PASV, EPSV)` | PORT or EPRT |
| 504 | `no TLS here: eftpgate does it for you, towards the server` | AUTH from the Atari |
| 504 | `TYPE A or I` / `stream mode` / `file structure` / `SITE CHMOD only` | another TYPE, MODE, STRU or SITE |
| 550 | `PATH: no such folder` / `PATH is a folder` / `no size for PATH` / `PATH: not there` / `no such file or folder` / `permission denied` | as they say |
| 503 | `RNFR first` | RNTO without RNFR |
| 501 | `REST needs a number` | |
| 425 | `no free port for the data connection` / `PASV or EPSV first` / `the data connection didn't come` / `the data connection came from somewhere else` | data connection problems |
| 426 | `the transfer stopped` | the data connection failed mid-way |
| 451 | the server's own text, or `the server went wrong: REASON` | the server failed |

### Limits, security, log, needs

- Command lines up to 4096 bytes; an idle control connection closes after
  15 minutes; SFTP connects in 20 s (keepalive every 60 s), FTPS in 30 s; a
  data connection must come within 30 s.
- **SSH host keys:** remembered the first time in
  `/var/lib/eftpgate/known_hosts` (`[host]:port` for another port) and checked
  every time after; a known server is held to the kinds of key it is known by. **FTPS** data connections reuse the control connection's
  TLS session and always use `PROT P`.
- **Log:** logins (`logged in to HOST (SFTP to HOST, CIPHER)`) and logouts;
  with `-v`, every command and reply, `PASS` shown as `****`. Never passwords
  or file contents.
- **Needs:** standard Python 3; paramiko for SFTP.
- **State:** `/var/lib/eftpgate/known_hosts`.


### The Library

The family's Document Repository (decided 1 Dec 2026): documents kept on
the Gateway, opened and saved from the Atari through the family's file dialog;
EPDF uses it first. eftpgate serves it as a site of its own, on the same
ports: `USER library` (any case). Its protocol is EPDF's
[docs/LIBRARY.md](https://github.com/whomper/EPDF/blob/main/docs/LIBRARY.md),
reviewed by EFTP, eftpgate's owner. A relayed login works as before.

```
sudo aera-gateway install pdf                       (the converter and its tools, first)
sudo aera-gateway install ftp --library /srv/library [--library-password]
sudo aera-gateway install ftp --library /srv/library --share     (also shared with the PCs and Macs at home)
sudo aera-gateway install ftp --no-library
```

- **The share** (`--share`, decided 2 Dec 2026; `--no-share` takes it off,
  as does `remove ftp`; an update keeps it): Samba shares the folder as
  `Library` with the PCs and Macs at home, **without a password: anyone on
  the home network can open and change it**. Guests only, read and write;
  the home network's addresses only (not `--allow`, which names the
  Atari; `hosts allow`, and the firewall where there is ufw), SMB2 or
  newer, port 445; no
  other share (no home folders, no printers); `.aera` never through it.
  While shared, the folder belongs to the user `aera-library` (the share's
  guest), eftpgate is in its group, and each can change what the other
  made. Samba's own settings, if it had any, are kept in
  `/etc/samba/smb.conf.before-aera` and come back with `--no-share`.
  A restart needs no step by hand (decided 4 Dec 2026; before, smbd bound
  to the home interface alone could start before Wi-Fi had its address,
  and listened nowhere until restarted): smbd listens on every address of
  the Gateway's, so one that comes late is served at once, starts after the
  network and is started again should it fail
  (`/etc/systemd/system/smbd.service.d/aera-library.conf`, gone with the
  share).
- **Media folders** (`--media NAME=DIR`, repeated for each, decided 7 Dec
  2026: a media server's folders, Jellyfin's, managed from the PCs and
  Macs; `--no-media` takes them off): each folder is shared as `NAME` by
  the same Samba, with the same rules (guests only, read and write, the
  home network, SMB2 or newer), with or without the Library. Each run
  names exactly the shares there are; an update keeps them. The folder
  stays as it is, and what is written there is its owner's, readable by
  all (files 0644, folders 0755), so the media server reads it as it reads
  the rest. A folder of a user's, not root's, not a whole home folder,
  not the system's. The Gateway never installs, changes or removes the
  media server itself (Jellyfin, decided 6 Dec 2026).

  ```
  sudo aera-gateway install ftp --media Music=/home/USER/Music --media Video=/home/USER/Video
  ```
- **Time Machine** (`--timemachine DIR [--timemachine-size GB]`, decided 10 Dec 2026): a share named `TimeMachine` in the same Samba, for the Macs at home.
  - Unlike the other shares, it is behind a password: the Samba user `timemachine`, whose password is asked when it is turned on, or with `--timemachine-password`. Guests are refused.
  - The folder is the `timemachine` user's alone (0700). It must take extended attributes (ext4); a disk that doesn't is refused before anything changes.
  - While it is on, Samba's Apple extension is on for every share, because a Mac asks for it on the first share it opens: `vfs objects = catia fruit streams_xattr` and `fruit:metadata = stream` in `[global]`, and `fruit:time machine = yes` on the share.
  - `--timemachine-size` gives `fruit:time machine max size`.
  - An update keeps it and asks nothing. `--no-timemachine` takes the share off and keeps the backups.
  - Samba's Apple extension comes with `samba-vfs-modules`, which is installed with Samba where it is missing.
  - Bonjour (decided 10 Dec 2026): avahi-daemon is installed with it and announces Time Machine's share alone, from `/etc/avahi/services/aera-timemachine.service` (`_smb._tcp` and `_adisk._tcp`, `dk0=adVN=TimeMachine`). Samba's own announcements are off (`multicast dns register = no`). `--no-timemachine` removes the file, and stops avahi-daemon if it came for this.
- **The folder** is a folder of the Gateway's own, outside `/home` and the
  system's. eftpgate may write there and nowhere else (`ReadWritePaths`);
  the install makes it eftpgate's. Files and folders copied in by other
  means are added within seconds (Linux's inotify; every 50 s where there
  is none), and at eftpgate's start for anything missed: a file still
  being copied once its size and time have held still for 5 s; one moved
  or renamed keeps its id when its contents are the same. What a PC or a
  Mac leaves behind (names starting with a dot, `Thumbs.db`,
  `desktop.ini`) is neither listed nor indexed (decided 2 Dec 2026).
- **Names** (decided 2 Dec 2026): up to 127 characters of UTF-8, Hebrew
  included, kept as given by STOR, MKD and RNTO; `\ / : * ? " < > |` and
  control characters are refused (`553 a name can't have ...`, `553 a name
  of 127 characters at most`), so that a PC or a Mac can take every name;
  so is a name the Library wouldn't list (`553 a name can't start with a
  dot`, `553 that name is the system's` for `Thumbs.db` and `desktop.ini`). A NAS or USB share is a
  separate decision (packages on the Gateway).
- **The password**, if any, is asked (twice at a terminal; a script gives
  it on stdin), 8 characters or more. It is kept only as a salted
  PBKDF2-SHA256 hash in `/etc/aera-gateway/library-password` (root's;
  eftpgate's group may read it), never on the command line. Without it,
  any password is taken, from the home network or `--allow` only.
- **The index** is `/var/lib/eftpgate/library.db`, SQLite with FTS5:
  each document's id (the same through renames and moves), version (one
  up at each store), pages, title and kind, and each page's text, read by
  pdftext. Searches cover the titles and the full text.
- **Variants:** the Atari is sent an optimized copy made by aerapdf for
  its options (pdfgate's names and checks), kept in
  `FOLDER/.aera/variants/` (1 GB by default), and made again when the
  master changes. aerapdf has pdfgate's memory and time limits. An
  optimized master (one without its original pages) is sent as it is.
- **Storing:** a store lands in `.aera/incoming` and is renamed into
  place only when whole, after checking the version it was based on
  (`450 changed elsewhere N`). SITE EDIT builds the new master from the
  listed pages with pdfedit; to a name with no document and `SITE BASE 0`,
  it builds a new one from the listed masters' pages (an edit saved under a
  new name, decided 2 Dec 2026: never from the Atari's variant), the
  originals unchanged. Deleted documents and folders go to
  `.aera/trash`, and so does a master a STOR or SITE EDIT replaces: the
  document's last 5 replaced versions are kept there, older ones removed
  for good (decided 3 Dec 2026). A file that isn't a PDF is kept as a plain file
  (decided 1 Dec 2026): listed as any file, without the AERA facts, never
  indexed, searched or made into variants. `--library-other refuse`
  refuses it instead (`553 the Library keeps PDFs`).
- **A password-protected PDF** (decided 1 Dec 2026) is stored as it is and
  indexed by its name alone (pdftext's exit 5): its text can't be read
  without the password, and the Gateway never keeps one. MLSD marks it
  `AERA.locked=1`. Its variant is made only when the Atari gives the
  password, `SITE VARIANT password=BASE64` as the variant's last lines
  (pieces of 480 characters at most, joined), for the next PREPARE alone,
  dropped at RESET and at the session's end; without it or with a wrong one,
  `450 the PDF needs a password`. aerapdf has it as pdfgate gives it, and
  eftpgate logs the command word alone. With EPDF 2.61's aerapdf
  (`--keep-password`), the variant is written under that password
  (AES-256) and cached as any, so it opens again at once, without the
  password and without being made again, and MLSD gives it
  `AERA.state=ready`; EPDF asks for the password to open it. An older
  aerapdf writes it without the password, and then it isn't kept: it is
  sent once and removed (or removed when the session ends).
- **A JPEG** (`.jpg` or `.jpeg` with a JPEG's bytes; decided 3 Dec 2026)
  is a document of its own, whatever `--library-other` says: MLSD gives it
  `AERA.kind=picture;AERA.pages=1`, it is indexed by its name alone, and a
  RETR without a variant sends it as it is. With a variant, PREPARE has
  aerapdf make it a one-page PDF (the photo's shape, its longer side 842
  pt, turned upright by its EXIF orientation), cached as any variant. A
  STOR or SITE EDIT over it is refused before the data,
  `553 a picture: save it under another name`, so a photo is never
  replaced by a PDF: EPDF asks for another name. Named by `L ID` in an
  edit's page list (EPDF's Insert PDF...), its page comes from aerapdf
  with `--keep-original`, the JPEG kept in it as it is. Other pictures (PNG, GIF)
  stay plain files.
- **A Word file** (`.doc` with OLE's bytes, or `.docx` that is a zip with
  `word/document.xml`; decided 3 Dec 2026) is a document of its own where
  aera-word is installed (`install pdf` without `--no-word`), whatever
  `--library-other` says; without it, a plain file. It is stored as it
  came, and no PDF is kept from it on its own (decided 19 Dec 2026): its
  PDF is made only when EPDF asks (PREPARE). It is searchable all the same:
  a .docx's words are read by the Library itself (its paragraphs, notes
  included), and an old .doc is read once in the background by aera-word
  (one at a time, lowest priority; the PDF it makes is thrown away); one
  that fails is marked and tried again when asked, or when it changes.
  MLSD gives it `AERA.kind=word`, and `AERA.pages=N` once its PDF has been
  made (a .docx: the count Word wrote, its words on page 1, until then). A
  RETR without a variant sends it as it is; with one, PREPARE takes its PDF
  from the cache (`.aera/variants/ID-VER-word.pdf`, gone with its variants
  when it changes) or has it made at once, with 112 lines meanwhile; aerapdf
  then makes the variant as for any PDF. When it can't:
  `451 no LibreOffice on the Gateway`, `451 LibreOffice couldn't read it`,
  `451 the Word file took too long`. A STOR or SITE EDIT over it is refused
  before the data, `553 a Word file: save it under another name`; named by
  `L ID` in an edit's page list, its pages are its PDF's.
- **The Library window** (EPDF's LIBRARY.md, option B; its screens
  decided 3 Dec 2026). MLSD gives each document `AERA.added` (when its id
  first came in, UTC) and `AERA.state` for the session's variant:
  `ready` (it opens at once), `making` (being prepared) or `locked`, left
  out otherwise. `SITE SORT` takes `pages`, `added` and `state` too.
  `SITE FIND TITLE FROM COUNT [words]` lists the documents here and below
  whose names hold every word, the last a prefix, case and accents
  ignored (no words: all of them), as MLSD lines with the path from here,
  and answers `226 found N ready M`; `SITE FIND RECENT FROM COUNT` the
  last 50 opened (a RETR), newest first. SITE SEARCH's sixth field is a
  snippet, about 12 words around the best page's match, each matched word
  between STX and ETX. `SITE PREPARE LATER PATH` answers `200 queued` at
  once and has the variant made in the background, one at a time
  (`450 protected: the password comes with PREPARE` for a protected one).
  `SITE TRASH LIST FROM COUNT` lists the trash, newest first (its name,
  id, version, when, pages, size and the path it had); `SITE TRASH
  RESTORE NAME` puts one back as a new version of its id (`226 restored
  ID VER PATH`; "NAME 2" when its name is another's, at the top when its
  folder is gone); `SITE TRASH EMPTY` removes it all for good, and what has been there over 90
  days goes by itself, looked at once a day (decided 19 Dec 2026); and
  `RETR /.aera/trash/NAME` sends one as it is. Each list sends 50 lines a
  request at most.
- **Log (7.3):** who logged in and what was done (stored, prepared,
  searched, moved to the trash, a Word file made a PDF and how long it
  took), never a path, a name or the words
  searched for.
- **Needs:** standard Python 3 and SQLite's FTS5 (both Python's own);
  `install pdf`'s aerapdf, pdftext and pdfedit in `/opt/aera-gateway-pdf`.

---

## web: EWeb

EWeb's HTTP and HTTPS gateway. It makes the Atari's requests over TLS 1.2 or
1.3, and on request makes pictures smaller or turns them into the Atari's
pens, compiles scripts, translates pages, and opens pages in the Gateway's
own browser.

- **Program:** `gateway/webgate.py`, its browser extension `gateway/webgate-ext/`,
  aerapens (built from `pens/`: AERA-Atari's `common/`) and aerajsc (built from
  `jsc/`: EWeb's QuickJS). EWeb's session owns all of their protocols.
- **Ports:** 8280 for the Atari; 8281 on 127.0.0.1 only, for the extension
  (with `--browser`).

### Install

```
sudo aera-gateway install web [--allow ATARI_IP] [--browser]
```

| Option | What it does |
|---|---|
| `--port N` | another port (8280 by default) |
| `--allow-local` / `--no-allow-local` | also reach servers on the home network (a router's or a NAS's pages) |
| `--cafile CA.PEM` / `--no-cafile` | check servers against this CA instead of the system's roots |
| `-v` / `--no-verbose` | log every request |
| `--browser` / `--no-browser` | the Gateway's browser, for snapshots, live view and Cloudflare's check: Chromium, Xvfb and xdotool, on a machine with 2 GB or more |

It installs Pillow (`python3-pil`), and gcc and make to build aerapens and
aerajsc; each runs on a socket of its own (`/run/webgate-pens.sock`,
`/run/webgate-js.sock`), started by systemd for each request with little
memory and time. Without them webgate still works: pictures come as JPEG or
PNG and scripts as they came. An update keeps the browser's profile (your
logins there).

Command line: `webgate.py [--port 8280] [--bind 0.0.0.0] [--allow IP] [--allow-local] [--cafile F] [--browser] [--browser-port 8281] [--pens-socket P] [--js-socket P] [-v]`.

### How the Atari talks to it

Every request goes to `GATEWAY_IP:8280` in plain HTTP/1.1, in proxy form
(GET, HEAD and POST). The host name `webgate` is webgate's own:
`http://webgate/...` addresses are answered by webgate itself.

#### Pages and everything else

```
GET https://example.org/path?q=1 HTTP/1.1
Accept-Encoding: gzip
```

- The request goes on with the Atari's headers (cookies, Referer, User-Agent
  as they are), less the hop-by-hop ones; `Host` from the address. Only the
  compression the Atari asked for (gzip, deflate) is asked of the server.
- The answer comes back as it came, a piece at a time: status, headers,
  cookies, redirects and error pages (EWeb follows redirects and keeps cookies
  itself), the server's compression as it was. A server's own `X-Gateway-`
  headers never pass: only webgate says those.
- **`X-Gateway-TLS`** on each answer from an https server says how the Gateway
  reached it: `TLS 1.3, TLS_AES_128_GCM_SHA256`.
- `GET / HTTP/1.1` (not proxy form) answers
  `webgate 1.0 is running. Put this address in EWeb's gateway setting.`

#### Pictures

```
GET https://example.org/photo.webp HTTP/1.1
X-Gateway-Picture: fit=608
```

- `fit=WIDTH` (16-4096): a picture wider than that, or of a kind the Atari
  can't read (WebP and the like), comes as a JPEG (quality 80) or, when it
  has transparency or few colors, a 256-color PNG, no wider than WIDTH and
  turned upright. A JPEG, PNG or GIF that already fits comes as it was.
- `deep=1` (with fit): a true-color Atari; no color reduction, JPEG quality 90.
- **Pens:** `fit=608;size=400x300;pens=16;pal=1a2b3c4d[;ed=lj|tj]` gives the
  picture as the Atari's own pens, made by aerapens
  (`Content-Type: application/x-aera-pens`). The colors go first, once:
  `POST http://webgate/palette` with 2-256 colors as R G B bytes answers 204
  with `X-Gateway-Palette: CRC`; a picture asked with colors webgate hasn't
  got answers 409 `webgate: send the colors first` with
  `X-Gateway-Palette: need`. `;soft=N` (1-15, last) makes the pens with the
  softer colors, the dither passing on N sixteenths of each pixel's error
  (the Falcon's DSP and the accelerated machines), and the answer then says
  `X-Gateway-Soft: N`; without it, the whole dither.
- The answer says what was done: `X-Gateway-Picture: WEBP 1200x800 to JPEG 608x405`
  (and `X-Gateway-Pens: aerapens COMMON BUILD` for pens). Its other headers
  (ETag, Cache-Control) are the server's.

#### Pictures made ahead

```
POST http://webgate/prefetch HTTP/1.1

Referer: https://example.org/page
https://example.org/a.jpg<TAB>fit=608;pens=16;pal=1a2b3c4d<TAB>sid=x
https://example.org/b.png<TAB>fit=608
```

A page's pictures, one a line (`URL<TAB>X-Gateway-Picture<TAB>Cookie`, up to
100, after optional `Referer:` and `Accept:` lines). webgate makes four at a
time and answers 204 with `X-Gateway-Prefetch: N` (409 if a line names
unknown colors). The Atari then asks for each as usual (the same address and
X-Gateway-Picture, without If-None-Match or If-Modified-Since) and gets the
one made, once. What isn't asked for in 3 minutes goes; 48 MB at most are
kept; the Atari's next list drops what of its last hasn't begun.

#### Scripts compiled

```
GET http://webgate/scripts HTTP/1.1        ->  200 "aerajsc TAG" (or 404 "webgate: no aerajsc")
GET https://example.org/app.js HTTP/1.1
X-Gateway-Script: TAG
```

A script of 4 MB or less, whose tag matches aerajsc's, comes compiled to
EWeb's QuickJS bytecode: `Content-Type: application/x-eweb-qjs` with
`X-Gateway-Script: TAG` (the server's ETag and dates kept). Otherwise, or if
it doesn't compile in 8 s, it comes as it came.

#### Pages translated

```
GET http://webgate/ HTTP/1.1               ->  200 "webgate 1.0", X-Gateway-Translate: 1
GET https://example.org/ HTTP/1.1
X-Gateway-Translate: to=en
```

EWeb sends the header only to a webgate that says `X-Gateway-Translate: 1`.
A 200 answer that is text/html, application/xhtml+xml or text/plain comes
translated into CODE by translategate on the Gateway (its local socket: the
text goes nowhere else). The header goes no further than webgate; the
server is asked for the page whole and unpacked.

- **Translated:** the text shown, `<title>`, and the `alt`, `placeholder`,
  `title` and `aria-label` attributes, and the label (`value`) of submit,
  button and reset inputs. Each piece of text between tags is translated on
  its own, so that links and markup stay.
- **Kept as they are:** tags, links, forms, URLs, numbers, comments; script,
  style, textarea, pre, code, kbd, samp, var, svg, math and template; and any
  element marked `translate="no"`, with all that is inside it.
- `<html lang="CODE" dir="rtl|ltr">` is set (rtl for he, ar, fa, ur, yi, ps
  and dv), and a `<meta charset>` becomes utf-8.
- **Answer:** `Content-Type: text/html; charset=utf-8`,
  `X-Translate-From: LANG` (what the page was in), `Cache-Control: no-store`;
  the server's ETag, Last-Modified, Expires and Content-Language go.
- **Already in CODE:** the page as it came, with `X-Translate-From` and
  `X-Translate-Same: 1`.
- **At most the first 64 KB of text, in 90 s:** the rest as it was, and
  `X-Translate-Partial: 64K`, or the KB done (`12K`) when the time ran out
  first.
- **Refused:** the page as it came, with `X-Translate-Refused: STATUS why`:
  translategate's own (`422 translategate: that pair of languages isn't installed`, a 503 or 504),
  or webgate's: `503 webgate: the translation service isn't running`,
  `504 webgate: the translation took over 90 s`, `413 webgate: the page is over 4 MB`,
  `400 webgate: X-Gateway-Translate: VALUE?`.
- Pages through the browser (snapshots, visits) aren't translated.

#### Snapshots (`--browser`)

```
GET https://example.org/ HTTP/1.1
X-Gateway-Snapshot: 1
```

The page is opened in Chromium on the Gateway (its own profile: logins made
there stay there). Once it has settled after its scripts ran, the extension
sends it back as plain HTML: no scripts, each canvas as a picture, the
fields as filled (never passwords), and a `<base>` so that EWeb fetches its
stylesheets and pictures through webgate as usual. The answer is always 200
`text/html; charset=utf-8`, with `X-Gateway-Snapshot-URL: WHERE_IT_ENDED_UP`.
One page at a time, 60 s at most.

A `Cookie` header on the request (EWeb's cookies for that address) goes to
the browser with it: the extension sets each pair for the page's host
before it opens it, so a site EWeb is logged in to is logged in there too
(decided 2 Dec 2026). They are session cookies, never written to the
browser's profile, and once the snapshot is sent they are taken out again.
One by the name of a cookie the browser already has for that address is
left out: the browser's own is never replaced. Cloudflare's own cookies
(`cf_clearance`, `__cf_bm`, `__cflb`, `cf_chl_*`) are left out: the
browser passes the check itself. Nothing of the browser's cookies comes
back to EWeb, and webgate logs no cookie.

A form goes through the browser too (decided 2 Dec 2026):

```
POST https://example.org/login HTTP/1.1
X-Gateway-Snapshot: 1
Content-Type: application/x-www-form-urlencoded
Referer: https://example.org/forum/
```

The browser opens the page the form is on (the `Referer`) if it isn't the
one shown, sends the fields from it as a form of that page would (so the
site's own checks see its page), and the page after it comes back as a
snapshot, as above. The cookies the site sets then (a login) stay in the
browser, and none come back to EWeb. Any other POST (multipart, or one
without a `Referer`) goes the plain way. The log says "a form, through the
browser" and the site, never the fields.

#### Cloudflare's check (`--browser`)

The Gateway's browser is used only when EWeb asks for it with
`X-Gateway-Snapshot: 1` (decided 29 Nov 2026: View > Through the Gateway's
browser, checked). Without it, Cloudflare's check ("Just a moment...", a
403 or 503 with `cf-mitigated: challenge`) comes to EWeb as it came, its
`cf-mitigated` kept, and EWeb says how to go through the browser. With it,
the page is a snapshot, the browser passing the check by itself. A check
that wants a click comes as a 403 with the browser's page,
`cf-mitigated: challenge` and `X-Gateway-Check: click` (live view clicks it);
a browser that didn't get through in time, as a 504 with
`X-Gateway-Check: failed`. Nothing of the browser's pass (cookie,
User-Agent) leaves it, and no site stays on the browser for the pages
asked without the header.

A picture the check keeps from webgate (a forum's avatars, 12 Dec 2026),
asked for as a picture (`X-Gateway-Picture`, or an `Accept` of `image/`)
on the host the browser's tab is showing, is fetched by the tab's page
itself, same-origin, so the pass stays in the browser: only a picture
(8 MB at most) comes back, made as any picture. Anything else, or the
tab on another host, and the check comes as it came.

#### Live view (`--browser`)

`http://webgate/live?w=W&h=H[&url=ADDRESS]` is a page with a picture of the
browser's screen as a picture button, a field to type into and buttons for
keys: for what a snapshot can't do (a CAPTCHA, a login made by scripts).

| Address | What it does |
|---|---|
| `/live?w=W&h=H&url=ADDRESS` | the page; `w`/`h` EWeb's page size (the view is then 1:1, three screens tall); `url` opened first (`https://` added if it has none) |
| `/live?...&pic=1` | the page made with its picture (kept for `shot.jpg`): the browser's links as an image map over it (a click on one is a click at its middle), and `<meta name="aera-live" content="typing">` when a field there has the keyboard (EWeb 1.24) |
| `/live/shot.jpg` | the screen, as a JPEG, or as pens when X-Gateway-Picture asks for them |
| `/live/click?at.x=X&at.y=Y` | a real click on the screen |
| `/live/type?t=TEXT[&enter=1]` | real typing, then Return |
| `/live/key?k=enter\|tab\|backspace\|esc\|up\|down\|back\|reload` | a key |
| `/live/page` | "As a page": a snapshot of what is shown |

Click, type and key answer 303 back to `/live` with `pic=1`.

### Refusals

| Status | Text | When |
|---|---|---|
| 403 | `webgate: this address may not use the gateway` | the Atari isn't allowed |
| 400 | `webgate: expected a request like GET https://host/path` | not an http or https address with a host |
| 403 | `webgate: won't connect to the local network (HOST)` | the server is on the home network, without `--allow-local` |
| 502 | `webgate: HOST has an untrusted certificate (REASON)` | the certificate or name check fails |
| 502 | `webgate: can't find HOST` | the name isn't found |
| 502 | `webgate: HOST closed the connection` | the server went away |
| 504 | `webgate: can't reach HOST (REASON)` | the server took over 60 s |
| 502 | `webgate: can't reach HOST (REASON)` | any other failure on the way |
| 502 | `webgate: the picture from HOST is too big` | a picture over 40 MB |
| 409 | `webgate: send the colors first` (and `X-Gateway-Palette: need`) | pens with unknown colors |
| 400 | `webgate: the colors are 2 to 256 of R G B bytes` | a bad `/palette` |
| 400 | `webgate: the pictures to make ahead are a POST of lines` | a bad `/prefetch` |
| 404 | `webgate: no aerajsc` | `/scripts` with no aerajsc |
| 501 | `webgate: snapshots need the Gateway's browser (webgate --browser)` | a snapshot without `--browser` |
| 501 | `webgate: live view needs the Gateway's browser (webgate --browser)` | live view without `--browser` |
| 504 | `webgate: the browser didn't finish HOST in 60 s` | a snapshot too slow |
| 504 | `webgate: the browser's screen didn't come: REASON` / `webgate: the browser's page didn't come: REASON` | live view too slow |
| 504 | `webgate: the Gateway's browser isn't listening (webgate-ext last asked N s ago); on the Raspberry Pi: sudo systemctl restart webgate-browser` | the browser's extension isn't there |

### Limits

| What | Limit |
|---|---|
| a picture taken in to make smaller | 40 MB, 40 megapixels |
| aerapens | 6 s; 64 MB of memory, 2 s of CPU |
| a script compiled | 4 MB; 8 s; 512 MB of memory |
| pictures made ahead | 4 at a time, 100 a list, kept 3 minutes, 48 MB in all |
| palettes kept | the last 16 |
| a page translated | 4 MB; its first 64 KB of text; 90 s |
| a server | 60 s for each step |
| a snapshot | 60 s; live view's screen 20 s |

### Security, log, needs

- **The browser** runs as webgate's user and goes out only through webgate,
  which checks every address: it resolves no names itself, QUIC and direct
  WebRTC are off, and its extension blocks home-network addresses and names
  (unless `--allow-local`). Pages can't reach port 8281.
- **Log** (`-v`): `ATARI_IP METHOD https://host:443 -> STATUS, N bytes` and
  what was done (`(WEBP 1200x800 to JPEG 608x405)`, `(made ahead)`,
  `(compiled, X KB to Y KB)`, `(translated fr>en in 3.2 s)`, `(a snapshot)`).
  Never the path, contents, cookies, form data or passwords.
- **Needs:** standard Python 3; Pillow; gcc and make (to build aerapens and
  aerajsc); Chromium, Xvfb and xdotool with `--browser`; `translate` for
  translation.
- **State:** the browser's profile in `/var/lib/webgate`; palettes, pictures
  made ahead and visits in memory only.

---

## pdf: EConvert and EPDF

PDFs converted on the Gateway for the Atari: the same file, byte for byte, that
EConvert writes on a Falcon with the same settings, because aerapdf is
EConvert's own converter built for the Gateway. Optionally with each page's
text translated.

- **Program:** `gateway/pdfgate.py`, running aerapdf, built from `pdf/`
  (EPDF's source at the commit in `pdf/EPDF`, copied by `tools/sync-pdf.sh`).
  The protocol is EPDF's: its `docs/PI-GATEWAY.md` has the full description,
  and `docs/CONVERTED-PDF.md` the converted PDF.
- **Port:** 8380.

### Install

```
sudo aera-gateway install pdf [--allow ATARI_IP]
```

| Option | What it does |
|---|---|
| `--port N` | another port (8380 by default) |
| `--no-word` / `--word` | no LibreOffice: Word files aren't taken, nor shown in the Library (on by default; kept on update) |
| `-v` / `--no-verbose` | log every request (never its query, which names the file) |

It installs gcc and make if missing and builds aerapdf (a few minutes on a
Raspberry Pi), with its fonts, in `/opt/aera-gateway-pdf`; an update builds
it again only when `pdf/` has changed. Only from AERA-Gateway itself (an
app's copy of `gateway/` has no `pdf/`).

**Word files (decided 3 Dec 2026).** Unless `--no-word`, it also installs
LibreOffice's Writer without its desktop (`libreoffice-writer-nogui`, with
`--no-install-recommends`; about 300 MB with the fonts and what they need: 287 MB on bookworm, 323 MB on bullseye) and the fonts Word's documents are
laid out in: `fonts-crosextra-carlito` and `fonts-crosextra-caladea`
(Calibri's and Cambria's widths) and `fonts-liberation2` (Arial's, Times'
and Courier's). LibreOffice (MPL 2.0) is only run, as a program, by
**aera-word**: `wordconv.py` started by systemd for one connection on
`/run/aera-word.sock` (a document someone waits for) or
`/run/aera-word-bg.sock` (the Library's background work, `Nice=19`,
`IOSchedulingClass=idle`), sockets for the group `aera-word-users`
(pdfgate and eftpgate). Each conversion runs as a user of its own
(`DynamicUser`), with no network (`PrivateNetwork`), nothing of the Gateway's to
write but its state (its LibreOffice profile, made once and copied for
each), 768 MB and 120 s; the document comes in on the socket and the PDF
goes back on it, so it never sees the Library. LibreOffice's macro
security stays at its default: an unsigned macro never runs. Remove pdf
takes aera-word's units; LibreOffice and the fonts stay installed.

Command line: `pdfgate.py [--port 8380] [--bind 0.0.0.0] [--allow IP] [--max-mb 64] [--time 600] [--memory-mb 768] [--jobs 1] [--tmp DIR] [--no-word] [-v]`.

### How the Atari talks to it

```
POST /convert?pages=mono&photos=indexed&pictures=screen&page_width=640&picture_width=640&double=1&name=REPORT.PDF HTTP/1.1
Content-Length: N

(the PDF's bytes)
```

Every option is optional, and each may be given once:

| Option | Values |
|---|---|
| `pages` | `none`, `mono`, `colour`, `colouronly` (colour only on the pages that have colour; EPDF 2.8) |
| `thumbs` | `1`: each page carries a preview (`/Thumb`); without it, none (EPDF 2.33) |
| `keep` | `1`: each page's original is kept in the result (`/AERA /Original`), which makes it about the original's size bigger; without it, none (EPDF 2.50; decided 29 Nov 2026) |
| `pens` | the Atari screen's pens, 2 to 256, 6 lower-case hex digits each, register 0 first: each picture also comes as a copy in those pens, at the size EPDF shows it (Faster display, EPDF 2.41); with 4 to 256 pens, `pages=colour` and `colouronly` make every page's `/Colour` in those pens, as the Atari draws it (EPDF 2.60; decided 8 Dec 2026) |
| `truecolour` | `1`: a true-colour screen's pages (15, 16, 24 or 32 bits): every page's `/Colour` in `/DeviceRGB`, 8 bits a component (EPDF 2.60; decided 8 Dec 2026). The Library's `SITE VARIANT` takes it too, as a variant of its own |
| `column` | 64-4096: EPDF's text column in pixels, for those copies (EPDF 2.41) |
| `aspect` | 4-64: a pixel's height to its width × 16, for those copies (EPDF 2.41) |
| `photos` | `indexed`, `jpeg` |
| `pictures` | `page`, `screen` |
| `page_width` | 160-4096 |
| `picture_width` | 64-4096 |
| `double` | `0` (normal pages) or `1` |
| `name` | the PDF's own name, as the result records it: letters, digits, `_ . -` and spaces, up to 64 |
| `translate` | a language, two lower-case letters (`en`, `he`): each page's text also translated, by translategate on the Gateway |

While it waits its turn and while aerapdf works, the Atari gets

```
HTTP/1.1 102 Processing
X-Progress: DONE/TOTAL
```

every few seconds (`0/1000` while waiting), and then the answer.

`GET /version` answers `aerapdf EPDF_COMMIT`: which converter answers.

A password-protected PDF (decided 1 Dec 2026; EPDF's
[docs/PI-GATEWAY.md](https://github.com/whomper/EPDF/blob/main/docs/PI-GATEWAY.md)):
its password comes as `X-PDF-Password: BASE64` (its UTF-8 bytes), never
in the query. pdfgate hands it to aerapdf through an inherited pipe
(`--password-fd N`), never on its command line or in its environment, wipes
its copy once aerapdf has it and again at the request's end, and never logs
it or anything about it. The converted copy has no password. It needs an
aerapdf with `--password-fd` (EPDF's next release).

### Answers

200 `application/pdf` with the converted PDF. With `translate`, also
`X-Translate-From: LANG` (the language most pages were in) and
`X-Translate-Same: 1` when every page was in that language already. A page
the conversion's time didn't reach comes untranslated.

### Refusals

| Status | Text | When |
|---|---|---|
| 403 | `pdfgate: not from this computer` | the Atari isn't allowed |
| 404 | `pdfgate: no such page` | another address |
| 400 | `pdfgate: no option K` | an unknown or repeated option |
| 400 | `pdfgate: K V?` / `pdfgate: name?` / `pdfgate: translate=V` | a value it doesn't take |
| 411 | `pdfgate: no length` | no Content-Length |
| 413 | `pdfgate: the PDF is over 64 MB` | too big |
| 415 | `pdfgate: not a PDF` | it doesn't start `%PDF-`, and isn't a Word file |
| 503 | `pdfgate: no LibreOffice on the Gateway` | a Word file, with `--no-word` or without aera-word |
| 422 | `pdfgate: LibreOffice couldn't read it` | a Word file LibreOffice can't make a PDF |
| 504 | `pdfgate: the Word file took too long` | LibreOffice took over 120 s |
| 400 | `pdfgate: the password isn't Base64` | `X-PDF-Password` isn't Base64 |
| 401 | `pdfgate: the PDF needs a password` | a protected PDF without its password, or with a wrong one |
| 503 | `pdfgate: no aerapdf` | the converter isn't there |
| 504 | `pdfgate: the PDF took over 600 s` | too long |
| 422 | `pdfgate: no translation from LANG into CODE` | that pair of languages isn't installed |
| 503 | `pdfgate: the translation service is busy` | translategate is loading, or not there |
| 504 | `pdfgate: the translation took too long` | a page's translation took too long |
| 422 | `pdfgate: WHY` | aerapdf couldn't convert it, in its own words (the Gateway's paths taken out) |

### Limits, log, needs

- A PDF up to 64 MB; one conversion at a time; 600 s and 768 MB each;
  translation 60 s a page, ending a minute before the conversion's own time.
- The PDF and the result are on the Gateway's disk only while it converts.
- **Log:** `ATARI_IP STATUS, N bytes in, M out in T s`. Never the file's name,
  nor aerapdf's words (they may quote the PDF), nor a word of the text.
- **Needs:** standard Python 3; gcc and make at install; `translate` for
  `translate=`.
- **State:** `/opt/aera-gateway-pdf` (aerapdf, fonts, the EPDF commit).

---

## translate: translation for the apps

Text translated on the Gateway by a local engine: no text leaves the home
network, and none is kept. The full protocol is AERA-Atari's
`standards/TRANSLATION-SERVICE.md`; the apps' client is AERA-Atari's
`common/src/translate.c`.

- **Programs:** `gateway/translategate.py` (the service),
  `gateway/translatelangs.py` (the Languages job), `gateway/translateclient.py`
  (for webgate and pdfgate), `gateway/translate-languages.tsv` (the
  languages and their sizes), `gateway/translate-phrases.tsv` (greetings and
  closings).
- **Port:** 8480 for the Ataris; `/run/translategate/local.sock` for webgate and
  pdfgate on the Gateway itself.

### Install

```
sudo aera-gateway install translate [--allow ATARI_IP] [--languages en,de]
```

| Option | What it does |
|---|---|
| `--port N` | another port (8480 by default) |
| `--languages CODES` | exactly these languages (English and German by default); others are removed |
| `--engine argos\|stand-in` | Argos Translate (the default), or a stand-in without models (for tests) |
| `-v` / `--no-verbose` | log the status pages too |

The engine needs a 64-bit system (aarch64 or x86_64) and 4 GB of memory.
`install translate` puts CTranslate2 and SentencePiece in a venv of their own
(`/opt/translategate/venv`; python3-venv if missing), downloads Argos
Translate's models (each language to and from English, the others through
English; English and German are about 290 MB), and refuses languages that
wouldn't fit in 1108 MB. translategate may take 1.5 GB of memory. An update
keeps the engine and the models.

Command line: `translategate.py [--port 8480] [--bind 0.0.0.0] [--allow IP] [--engine argos|stand-in] [--models DIR] [--state DIR] [--workers 2] [--time 60] [--local PATH] [-v]`.

### How the Atari talks to it

HTTP/1.0, one request a connection, all text UTF-8.

| Request | Answer |
|---|---|
| `GET /status` | `translategate 1`, `engine argos VERSION`, `ready` (or `loading`, or `failed: WHY` when it couldn't load) |
| `GET /languages` | one `CODE<TAB>NAME` line for each language installed |
| `GET /languages?all=1` | `cap_mb 1108`, `used_mb N`, then `CODE<TAB>NAME<TAB>MB<TAB>installed\|available` for each language there is |
| `POST /translate?to=CODE[&from=CODE]` | the translation, with `X-Translate-From: CODE` |
| `POST /languages` (body `he,de`) | `202 job N` (and `X-Translate-Job: N`), or `200 job 0 done` when nothing changes |
| `GET /job` | `job N`, then `running` and `bytes D of T`, `done`, `failed: WHY` or `none` |

```
POST /translate?to=en HTTP/1.0
Content-Type: text/plain; charset=utf-8
Content-Length: 19

שלום, מה שלומך?
```

- Without `from`, the language is detected. A text already in CODE answers
  200 with `X-Translate-Same: 1` and an empty body: the app keeps its own.
- **The text is shaped the same for every app:** paragraphs (blank lines)
  come back exactly; the lines of a paragraph are joined and translated as
  sentences and come back as one line, unless they are all short (under 40
  characters: an address, a list), when each line is kept; quote markers
  (`>`) are kept. Web and e-mail addresses, amounts and numbers with units
  pass the engine untouched.
- **Languages from the Atari:** the apps' Languages page sends the wanted set
  only when it closes with OK (decided 7 Nov 2026); a job downloads what is
  missing and removes what isn't wanted, and translategate starts again with
  the new models. Only from the Ataris allowed.
- A closed connection stops the work.
- **The local socket** takes `GET /status`, `GET /languages` and
  `POST /translate` only (up to 256 KB and 600 s), from the `aera-translate`
  group: webgate and pdfgate.

### Refusals

The body is one line, `translategate: WHY`.

| Status | WHY | When |
|---|---|---|
| 403 | `not from this computer` | the Atari isn't allowed |
| 404 | `no such page` | another address |
| 400 | `no such option` / `a language code isn't right` / `no Content-Length` / `the text isn't UTF-8` / `too long` | a request it can't read |
| 413 | `the text is over 8 KB` | too long (the apps send 2 KB at a time) |
| 422 | `that pair of languages isn't installed` (with `X-Translate-From`) | install it: Settings > Languages |
| 422 | `the translation came out too long` | the engine's answer was over 4 times the text |
| 422 | `those languages take N MB; 1108 MB fit` | a Languages request too big |
| 503 | `the engine is loading` | just started |
| 503 | `WHY: see journalctl -u translategate` | it couldn't load (no languages installed, or its packages broken) |
| 503 | `a languages job is running` / `can't start the job (REASON)` | a Languages request while one runs |
| 504 | `it took over 60 s` | too long, waiting for the engine included |
| 500 | `the engine failed` | |

A languages job that fails says why in `GET /job`: for example
`failed: the Gateway's disk has N MB free; M MB are needed`, or
`failed: Argos Translate has no model for a>b`.

### Limits, log, needs

- A text up to 8 KB (256 KB on the local socket); 60 s (600 s); two at once,
  one of them kept for short texts (a subject).
- **Log:** `ATARI_IP he>en 200, N bytes in, M out, T s`; never a word of the
  text, in the log or in an error.
- **Needs:** standard Python 3; CTranslate2 and SentencePiece in their venv.
  Only the Languages job connects anywhere: to Argos Translate's index and
  downloads, over HTTPS.
- **State:** `/opt/translategate` (the venv and the models),
  `/var/lib/translategate` (the Languages job's request and progress).

---

## radio: EPlay

Web radio for EPlay. A station may send MP3, AAC, Ogg or HLS; the Atari
always gets MP3, with the songs' titles, and can ask for a song's cover or a
station's logo.

- **Program:** `gateway/radiogate.py`, EPlay's own (its `radio/`), copied by
  `tools/sync-radio.sh` at the EPlay commit in `gateway/EPLAY`. EPlay owns
  the protocol.
- **Port:** 8580.

### Install

```
sudo aera-gateway install radio [--allow ATARI_IP]
```

| Option | What it does |
|---|---|
| `--port N` | another port (8580 by default) |
| `--allow-local` / `--no-allow-local` | also play stations on the home network |
| `-v` / `--no-verbose` | log every request |

It installs ffmpeg if it is missing (decided 8 Nov 2026). radiogate may take
768 MB of memory.

Command line: `radiogate.py [--port 8580] [--bind 0.0.0.0] [--allow IP] [--allow-local] [--cafile F] [--ffmpeg PATH] [--jobs 2] [--memory-mb 256] [--timeout 20] [-v]`.

### How the Atari talks to it

HTTP/1.0.

```
GET /stream?url=https%3A%2F%2Fradio.example.org%2Flive.aac HTTP/1.0
Icy-MetaData: 1
```

| What the station sends | What the Atari gets |
|---|---|
| MP3 | the MP3 as it comes, over HTTP or HTTPS |
| AAC, Ogg, or any other sound | MP3 made by ffmpeg: 128 kbit/s, 44.1 kHz, stereo |
| HLS (`.m3u8`; MPEG-TS or AAC pieces) | MP3 made by ffmpeg; the variant at 160 kbit/s or less (else the lowest) |
| a station list (`.pls`, `.m3u`) | its first station, as above |
| HLS in fragmented MP4 | refused |

- Redirects are followed, five at most.
- With `Icy-MetaData: 1`, the songs' titles come in the stream every 8192
  bytes (Icecast's way), with the station's `StreamUrl` (often a cover) when it
  sends one.

| Request | Answer |
|---|---|
| `GET /stream?url=STATION` | `200`, `Content-Type: audio/mpeg`, `icy-name`, `icy-br`, `icy-metaint: 8192` (when asked), then the stream until the Atari closes it |
| `GET /art?url=PICTURE` | the picture (a cover: JPEG, PNG, GIF, WebP...) as a 64x64 baseline JPEG of its middle square |
| `GET /logo?station=STATION&name=NAME` | the station's logo from radio-browser.info, as a 64x64 JPEG; 404 when it has none |
| `GET /search?q=WORDS&tag=GENRE&country=CODE&language=NAME&sort=votes\|clicks\|name&n=1-100` | radio-browser.info's stations that match, `text/plain` UTF-8, one a line: `name<TAB>country<TAB>codec<TAB>kbit/s<TAB>URL`; broken ones left out, most votes first by default, 50 unless `n` says |
| `GET /version` | `radiogate 1.3, ffmpeg VERSION` |

`/logo` looks the station up in radio-browser.info, a public directory of
stations: by its address, then by its exact name, then by its name's first
words (taken only from a station on the same domain). So the Gateway sends
that directory the station's address and name (decided 8 Nov 2026).
`/search` sends it the words, genre, country and language asked for (EPlay's
Find station; decided 9 Nov 2026); the log gives only how many stations came.

### Refusals

The body is one line, `radiogate: WHY`. Once a stream has begun, a failure
only ends it.

| Status | WHY | When |
|---|---|---|
| 403 | `not from this computer` | the Atari isn't allowed |
| 404 | `no such page` | another address |
| 400 | `not a station's address` | not an http or https address, or one it won't take |
| 403 | `that station is on the home network` | without `--allow-local` |
| 503 | `too many stations at once` | two stations play already |
| 503 | `too many pictures at once` | two pictures are being made |
| 502 | `the station doesn't answer` / `the station closed the connection` / `the station answered N` / `the station fell silent` | the station |
| 502 | `the station's answer isn't one this reads` / `the station sent more than this takes` / `the station sent this from one address to another too often` | an answer it can't take |
| 502 | `the station list holds no station` | an empty `.pls` or `.m3u` |
| 502 | `this station needs ffmpeg on the Gateway` / `pictures need ffmpeg on the Gateway` | no ffmpeg |
| 502 | `the station's sound couldn't be converted` | ffmpeg couldn't read it |
| 502 | `the station's HLS has no stream` / `this station's HLS (fragmented MP4) isn't taken yet` | HLS it can't play |
| 502 | `not a picture this reads` | `/art` of something that isn't a picture |
| 400 | `too long a search` | `/search`: a field over 100 characters |
| 502 | `the station directory doesn't answer` | `/logo` or `/search`: radio-browser.info didn't answer |
| 404 | `no logo for this station` | `/logo`: none found |

### Limits, log, needs

- Two stations at once (`--jobs`); two pictures at once; 20 s for a station to
  answer or before it counts as silent.
- A station list or playlist up to 64 KB, an HLS piece 16 MB, a picture 4 MB.
- ffmpeg runs on one thread, at a low priority, with 256 MB, reading only
  what radiogate gives it.
- The last 64 covers and 256 logos are kept in memory; a station without a
  logo is asked about again after a day.
- **Log:** `ATARI_IP listened to HOST for N s, K KB (why it ended)`. Never the
  station's path or the titles.
- **Needs:** standard Python 3; ffmpeg.
- **State:** none on disk.


Spotify (`spotify`, spotgate, port 8581, in 1.61 and 1.62) was removed
(decided 28 Nov 2026). An install or update takes it off a Gateway that has
it: its two units, its player in /opt/spotgate, its pipe in /run/aera, its
Spotify sign-in in
/var/lib/spotgate, the user spotgate and its firewall rules for 8581.

---

## update: EUpdate

GitHub for EUpdate on an Atari without a Direct connection (an ST): its
releases, their notes and their files. The Atari asks in plain HTTP on the
home network; updategate makes the HTTPS request to GitHub and hands the
answer back as it came.

- **Program:** `gateway/updategate.py`, EUpdate's own (its `gate/`), copied by
  `tools/sync-update.sh` at the EUpdate commit in `gateway/EUPDATE`. EUpdate
  owns the protocol.
- **Port:** 8680 (decided 29 Nov 2026).

### Install

```
sudo aera-gateway install update [--allow ATARI_IP]
```

| Option | What it does |
|---|---|
| `--port N` | another port (8680 by default) |
| `--host H` | also go to this host: a GitHub Enterprise server (may repeat) |
| `--allow-local` / `--no-allow-local` | a `--host` may be on the home network (still over HTTPS) |
| `-v` / `--no-verbose` | log every request (the host, never the path) |

Standard Python only; nothing else is installed.

Command line: `updategate.py [--port 8680] [--bind 0.0.0.0] [--allow IP] [--host H[:PORT]] [--allow-local] [--cafile F] [-v]`.

### How the Atari talks to it

HTTP/1.1, kept open, in proxy form (GET and HEAD only):

```
GET https://api.github.com/repos/whomper/ECal/releases/latest HTTP/1.1
Host: api.github.com
User-Agent: EUpdate/2.17 (Atari)
Accept-Encoding: gzip
```

- It goes only to `api.github.com`, `github.com`, `codeload.github.com`,
  `objects.githubusercontent.com` and `release-assets.githubusercontent.com`
  on 443 (and `--host` on its own port), always over HTTPS with the
  certificate and name checked: the token never crosses the internet in
  clear (guideline 7.3). Anything else answers `403`:
  `updategate: goes to GitHub only, not to HOST`, `updategate: https only,
  not http://HOST`, or `updategate: GitHub on its own port only (443)`.
- The answer comes as it came: status, headers (the rate limit's too),
  redirects not followed (EUpdate follows them itself, so its token goes no
  further than the API), compression as the server sent it. The body comes
  a piece at a time, with its `Content-Length`, or chunked when the server
  gave none: a release file of many megabytes is never held whole.
- The Atari's headers go on (`Authorization` to the API), less the hop's own
  (`Proxy-Authorization`, `Connection`...). A refused request's body is not
  read: the connection closes after the answer.
- Its own answers are `text/plain`, one line starting `updategate: `, which
  EUpdate shows as "The Gateway: ...": `403` (this address may not use it, not
  GitHub, the home network), `405` (not GET or HEAD), `400` (not proxy form),
  `502` (an untrusted certificate, a name not found, a connection lost), `504`
  (no answer in 60 s).
- `GET / HTTP/1.1` (not proxy form) answers
  `updategate 1.1 is running. Put this address in EUpdate's Gateway setting.`

## video: EVideo

Videos for EVideo, any Atari: a video's address (YouTube, any site yt-dlp
knows, or a plain MP4 link) in, its picture out in the Atari screen's own
form, ready to copy.

- **Program:** `gateway/videogate.py` and its encoder `gateway/aeravid.c`,
  EVideo's own (its `video/`), copied by `tools/sync-video.sh` at the EVideo
  commit in `gateway/EVIDEO`, with EVideo's test, `gateway/test_videogate.py`
  (CI runs it with real ffmpeg and aeravid built from the source). EVideo
  owns the protocol: its `docs/DESIGN.md`, section 3, and videogate's
  docstring.
- **Port:** 8780 (decided 5 Dec 2026). From videogate 1.6, a request with
  `udp=PORT` gets its stream as datagrams sent from UDP port 8780 to the
  Atari that asked, at the port it gave (8780/udp, decided 12 Dec 2026). Nothing
  listens on UDP and nothing is read from it: the Atari answers over its TCP
  connection, so a firewall needs no new rule. In Docker without host
  networking, publish 8780/udp too (`compose.desktop.yml` does).

### Install

```
sudo aera-gateway install video [--allow ATARI_IP]
```

| Option | What it does |
|---|---|
| `--port N` | another port (8780 by default) |
| `--allow-local` / `--no-allow-local` | also play videos on the home network |
| `-v` / `--no-verbose` | log every request |

What it puts on the Gateway (decided 5 Dec 2026):

- **ffmpeg**, if it is missing, to decode the videos.
- **aeravid**, built here from `aeravid.c` with the C compiler (gcc,
  installed if missing), in `/opt/videogate/bin`; an update builds it again
  only when `aeravid.c` has changed.
- **yt-dlp**, its makers' standalone build for the Gateway's machine (`yt-dlp_linux_aarch64`,
  `yt-dlp_linux_armv7l` on a 32-bit system), and **Deno**, the JavaScript
  yt-dlp needs for YouTube (none is made for a 32-bit ARM system: there some
  YouTube videos may not play), both in `/opt/videogate/bin`, each taken only
  when its SHA-256 is the one its makers publish beside it.
- **Their daily update:** `videogate-update.timer` runs `yt-dlp -U` and
  `deno upgrade` once a day, as the user `videogate-update`, who may write
  `/opt/videogate/bin` and nothing else; a failed update keeps the file that
  was there. YouTube changes break old yt-dlp versions within weeks, so this
  needs no Gateway release.
- **YouTube's "confirm you're not a bot":** videogate 1.16 asks the Gateway, on
  `/run/aera-gateway/shared.sock`, for a site's cookies (`cookies youtube.com`); the Gateway
  asks EWeb, who owns the web cookies, and only for a site the owner allowed this service. An
  answer is kept for one yt-dlp run in a 0600 file in the service's own runtime folder (tmpfs)
  and never logged; without one yt-dlp runs without cookies (decided 2 Jan 2027).

videogate runs as its own user with `/var/lib/videogate` for yt-dlp's and
Deno's caches, the tools' folder first on its `PATH`, and 1 GB of memory at
most. `remove video` takes the service, the timer, `/opt/videogate` and the
updater's user; ffmpeg and gcc stay.

Command line: `videogate.py [--port 8780] [--bind 0.0.0.0] [--allow IP] [--allow-local] [--yt-dlp PATH] [--cookie-socket PATH] [--ffmpeg PATH] [--aeravid PATH] [--jobs 2] [--memory-mb 512] [--timeout 30] [--jellyfin-port 8096] [-v]`.

### How the Atari talks to it

HTTP/1.0, as EVideo's `docs/DESIGN.md` section 3 says:

| Request | Answer |
|---|---|
| `GET /version` | `videogate 1.0, ffmpeg VERSION, yt-dlp VERSION` |
| `GET /info?url=URL` | `text/plain` UTF-8, `key<TAB>value` a line: title, channel, duration, width, height, fps, live |
| `GET /play?url=URL&fmt=F&w=W&h=H&fps=R&snd=S&at=S&ahead=S&kbs=K&par=P&col=C&pal=PENS` | `200`, `application/x-aera-video`, then packets (head, working, pens, frames, sound, end) |
| `/info` and `/play` with `jf=ITEM&key=TOKEN` instead of `url=` | the same, for an item in Jellyfin on the Gateway's own computer |

- **Sound:** `snd=s8m`, `s8s`, `s16s`, `u8m`, `m8m` or `m8s` (G.711
  u-law), or `p12m` or `p12s` (12-bit, two samples in three bytes)
  `@RATE` (6000-50066 Hz), or `none`. The head says the form and rate, and `A` packets carry it; a
  video without sound gives silence.
- **Pacing:** `ahead=` seconds sent ahead (1-120, 2 by default). A send
  held 1 s or more stops the clock, so a paused Atari gets no stale frames.
- **One video per Atari:** a new `/play` from the same address stops that
  Atari's earlier one (waiting up to 10 s for its place).
- **Jellyfin** (decided 6 Dec 2026) is the owner's, not the Gateway's: the
  installer never installs, updates or removes it. videogate reaches it on
  127.0.0.1 only (`--jellyfin-port`, 8096), never through a proxy. The
  token goes in the MediaBrowser header, never in an address, a command
  line or the log.

Errors before the stream are a status and one line `videogate: why`: 400 a
parameter, 403 not from the home network or an address on it, 404 no such
page or video, 502 the site or yt-dlp failed, 503 too many at once.

### Limits, security, log

- The home network only, or `--allow`. The video's host and its media's
  host are checked by aeragate: never on the home network without
  `--allow-local`. yt-dlp and ffmpeg reach the web only through a proxy of
  videogate's own on the Gateway's loopback, which checks every host they ask
  for the same way, a redirect's and each HLS piece's included, and dials
  only the address it checked (CONNECT for https: their TLS stays theirs,
  certificates checked); a refused host gets 403 and a log line naming
  the host. They start without `no_proxy` or `*_proxy` in their
  environment, so nothing goes round it.
- yt-dlp runs with `--no-config --no-playlist`, the address after `--`;
  ffmpeg reads only http, https, TLS and HLS
  (`-protocol_whitelist http,https,tls,tcp,crypto,hls,httpproxy`).
- `--jobs` videos at once (2), a third refused with 503; each runs one
  ffmpeg (two threads, `--memory-mb`, at nice 10) and one aeravid (nice 10).
- **Log (7.3):** who watched a video on which host, for how long and how
  much, and how it ended; never the address's path or the title.

## backup: EBackup

Backups for EBackup, any Atari (an ST, STE, TT, Falcon or FireBee, under
TOS, MiNT or MagiC): each backup set's versions kept on the Gateway, a file that
didn't change shared with the version before by a hard link, so a version
costs only what changed.

- **Program:** `gateway/backupgate.py`, EBackup's own (its `gate/`),
  copied by `tools/sync-backup.sh` at the EBackup commit in
  `gateway/EBACKUP`, with EBackup's test, `gateway/test_backupgate.py`.
  EBackup owns the protocol: backupgate's docstring.
- **Port:** 8980 (decided 8 Dec 2026).

### Install

```
sudo aera-gateway install backup [--allow ATARI_IP] [--store DIR]
```

| Option | What it does |
|---|---|
| `--store DIR` | the folder the backups are kept in (`/var/lib/backupgate` by default), such as a USB disk's `/mnt/disk/backups` |
| `--port N` | another port (8980 by default) |
| `-v` / `--no-verbose` | log every request |

- **The store needs a Linux file system (ext4)** (decided 8 Dec 2026):
  the versions share files by hard links, which FAT, exFAT and APFS don't
  have. The installer tries a hard link in the store before anything
  changes and refuses a store without them, saying so; backupgate checks
  again each time it starts.
- The store is made if missing and given to the user `backupgate` (0700);
  it is the only folder the service may write (`ReadWritePaths=`,
  `ProtectSystem=strict`). A store in a home folder leaves the homes
  read-only and the store writable.
- backupgate leaves `--reserve` MB free on the store's disk (1024 by
  default; set by hand on the unit's line, an update keeps it).
- An update keeps the store and the settings. `remove backup` takes the
  service and keeps the backups where they are.

In EBackup on the Atari: Options > Settings > Gateway, the Gateway's address
and port 8980. From a browser on the home network, `http://PI_IP:8980/v1/`
says it is running and how much room is left.

### Limits, security, log

- The home network only, or `--allow`; backupgate connects nowhere.
- The Atari's names and paths are checked before they touch the disk: no
  `.` or `..`, nothing empty, no slash, no control character.
- **Log (7.3):** which Atari backed up, how many files were sent and kept, and how many
  old versions were removed; never a path or a file's contents.

## chat: EChat's Signal gateway

**Not released yet** (the work is on the `chat-signal` branch; port 8880, the packages and the exception to guideline 7.3
were decided on 25 Dec 2026, and the install is the owner's own). `chatgate` is the Gateway's end of EChat's protocol 1.0 (EChat's
`docs/GATEWAY-PROTOCOL.md`): the Atari reaches Signal through it, as a device linked to the user's phone by QR code. It
serves Signal only; Telegram comes later, through a protocol version with TLS.

### Install

```
sudo ./aera-gateway install chat [--allow ATARI_IP]
sudo ./aera-gateway install chat --new-secret        # a new pairing secret (ends every paired connection)
sudo ./aera-gateway remove chat [--forget]           # --forget wipes the secret, messages and signal-cli's keys
```

The install makes the **pairing secret** (`XXXX-XXXX-XXXX-XXXX`) and shows it once; type it into EChat once. It is kept in
`/var/lib/chatgate/secret` (0600, the service's own folder, 0700). `install all` leaves `chat` out unless it is
installed. An update keeps the secret, the messages and signal-cli's keys; a remove keeps them too, unless `--forget`.
It adds Pillow (`python3-pil`, as web does) for the pictures; pictures as the screen's pens (an ST) use web's
`aerapens` behind a socket of chatgate's own, so they need `web` installed.

signal-cli is **not installed by the Gateway** (it needs a Java 25 runtime and a native libsignal for the Pi: the
owner's decision). Where `/opt/signal-cli/bin/signal-cli` exists, the install writes `chat-signal.service` for it: its
own user, `MemoryMax=512M`, no way into the home network except the name servers, and a socket only chatgate reaches.

### How the Atari talks to it

Plain TCP on 8880, lines of TAB-separated UTF-8 fields (4096 bytes at most, escapes `\\ \t \n \r`). The Atari opens
with `HELLO 1 signal APPVER CNONCE CAPS`; the Gateway answers `C` with a proof that it knows the secret, the Atari answers
`AUTH` with its own (HMAC-SHA256 over the network's name and both nonces; the secret never crosses the wire).
**Nothing after that is encrypted**: messages cross the home network as mail does with `mail`. Then `LINK`/`SIGNOUT`,
`LIST`, `OPEN`/`NEXT`/`CLOSE`, `SEND`, `READ`, `PAL`/`PIC` (a baseline JPEG, or pens for an ST), `PUT` (the user's JPEG
or PNG, 1 MB), `STOP`, `PING`, `BYE`. The wire is the protocol's document; this page only says what the Gateway keeps.

### Limits, security, log

- **History starts at the link**: signal-cli keeps none for a linked device, so the Gateway keeps its own store
  (SQLite in `/var/lib/chatgate/signal`, the last 10,000 messages, plain text, 0600). It holds the numbers and names
  signal-cli needs; none of them is an id on the wire.
- Pictures: a JPEG fits the size and bytes asked; pens keep the picture's shape inside the box and stay under the byte limit
  (smaller until they fit, else `P 0x0` with a reason). Pens need web's aerapens: without it the reason is "pictures for
  this screen are not available: install web". A `PUT` caption over 2000 bytes is refused with `X 413 PUT:<tag>` (the file
  is read first, so the connection stays in step).
  A `PUT` over the limit (1 MB) or malformed is answered `X 413`/`X 400` and the connection then ends, since the block can't be
  skipped: the Gateway finishes its side, reads what is still sent for a moment (up to 2 s, 4 MB) and closes, so the `X` line is
  heard rather than lost to a reset.
- Chat pictures (`ICON`, `N`; the version at the end of `I`, the pictures' number in `OK`): a profile's or a group's avatar from
  signal-cli, made again as a baseline JPEG of at most 64 x 64 (never beyond 256) and 24576 bytes, fetched only when asked
  for, one at a time, kept in memory only. Without Pillow there are none. The log counts them. See
  `docs/GATEWAY-PROTOCOL-ICONS.md`.
- Signal's own events reach the Atari: `A OUT unlinked` (or `expired` after 30 days of the phone's absence) when the device is
  removed on the phone, `H degraded` and `H ok` as Signal becomes unreachable and reachable again.
- Three connections at once, 30 lines per 10 s, a wrong proof five times in 60 s locks that address out for 300 s,
  a connection silent for 90 s is closed.
- The log names an address and counts. Never a secret, proof, nonce, number, name, message or path.

## claude: ClaudeST

ClaudeST's bridge, connecting an Atari running `CLAUDEST.PRG` to claude.ai or
the Anthropic API. It came here from ClaudeST on 9 Nov 2026 and is
released with AERA-Gateway; ClaudeST still owns its protocol (see ClaudeST's
`PROTOCOL.md`) and reviews its changes. The Gateway sets it up as ClaudeST's
`pi/install.sh` did (`tests/systemd.sh` checks that).

- **Program:** `gateway/claude-st/bridge/claude_bridge.py` (with `backends.py`
  and `atari_text.py`; `gateway/claude-st/CLAUDEST` names the ClaudeST commit
  it came from), installed in `/opt/claude-st` and run as `claude-st.service`
  (`gateway/claude-st/claude-st.service`).
- **Port:** 2323. ClaudeST reaches it through STinG; the serial cable went with ClaudeST 2.3 (decided 9 Nov 2026).

### Install

```
sudo aera-gateway install claude --network --atari ATARI_IP
sudo aera-gateway set-key        a new claude.ai session key
```

| Option | What it does |
|---|---|
| `--atari ATARI_IP[,IP2]` / `any` | the Atari's address (asked for when not given) |
| `--listen-port N` | another port (2323 by default) |
| `--backend claudeai\|api\|demo` | claude.ai with a session key (the default), the Anthropic API with a key, or a demo |
| `--from DIR` | the bridge from a ClaudeST copy (`bridge/` and `pi/`) instead |
| `--set-key` | paste a new claude.ai session key |

It installs python3 and python3-venv, and the bridge's packages (requests,
anthropic, and curl_cffi where there is one) in `/opt/claude-st/venv`:
ClaudeST's own set, beside the Gateway's standard-Python rule.

A Gateway set up for the serial cable before ClaudeST 2.3 keeps its old
bridge, on its cable, for the ClaudeST it has: `update` leaves it as it is
and says so, and `install claude --network --atari ATARI_IP` moves it to the
network (ClaudeST 2.3 or later on the Atari), its key and chats kept.
`--serial` and `--baud` are refused with the same words.

### How the Atari talks to it

Lines of TAB-separated fields in the Atari's character set; the bridge
converts to and from Unicode. On the network, ClaudeST connects to
`GATEWAY_IP:2323` (Options > Settings... > Gateway); one Atari at a time.
The requests (`HELLO`, `LIST`, `OPEN`, `NEW`, `SEND`, `ATTACH`...) and the
one-letter answers are in ClaudeST's `PROTOCOL.md`.

### Limits, log, state

- Attachments up to 500 MB; the last 40 messages of a chat are shown.
- Only the Ataris named with `--atari` (or any home-network address with
  `any`) may connect.
- **Log:** who connected, attachments' names and sizes, the model; with the
  bridge's `-v`, every line both ways.
- **State:** `/etc/claude-st/claude-st.env` (the settings and the session or
  API key; root and claude-st only) and `/var/lib/claude-st` (chats kept by the
  API backend). An update and a remove keep both.

---

## net: NETTEST's partner

- **What:** netgate, the Pi's side of NETTEST, the Atari's network test,
  always listening (decided 16 Dec 2026). The protocol is AERA-Atari
  common's `netbench.py` (version 5), copied here by
  `tools/sync-netbench.sh` at the commit in `gateway/NETBENCH`; netgate
  adds the allow rule, the runs and the log.
- **Port:** 8799, UDP and TCP (NETTEST's own, decided 16 Dec 2026). The
  installer opens both in ufw when it is on.
- **The protocol:** netbench's: UDP HELLO, SINK/SINKEND, SOURCE, ECHO/ECHOEND,
  TCPSTAT, SRCSTAT and REPORT; TCP SINK and SOURCE. Each Atari has its own
  state; a UDP SOURCE goes only to an address that said HELLO in the last
  five minutes, at most 4096 KB/s for 30 s, one at a time. Only the home
  network or `--allow` gets an answer.
- **A run:** an Atari's tests until 60 s with nothing from it. Its figures go
  to `/var/lib/netgate/runs.jsonl` (the last 500): the time, the Atari's
  address, per test the bytes, ms and KB/s each way, the datagrams, Linux's
  segments sent again, longest wait, RTO and cwnd, and REPORT's keys
  (netbench's list only: driver, its version, STinG's MSS, window and Delay,
  the card's counts, NETTEST's verdict codes). Never contents or paths.
- **The dashboard** reads the runs: its Network section shows each Atari's
  last run, a chart of its last 30, NETTEST's report and advice, and each
  app's speeds of the last day, which the services tell it
  (`aeragate.tell_rate`: the Atari, the way, bytes and ms, nothing else).
- **Log:** one line a run: "netgate: ATARI_IP ran NETTEST: TCP in N KB/s, ...".

```
sudo aera-gateway install net [--allow ATARI_IP] [--port N] [-v]
```

---

## dash: the dashboard

dashgate (`gateway/dashgate.py`, the Gateway's own; decided 10 Nov 2026): one
read-only page for a browser on the Mac or PC, at `http://GATEWAY_IP:8888/`.
It shows each service running or not and since when, its ports and what it
speaks; the connections today and this run, with the last eight hours as a
line; the Ataris that came, what they used and any that were refused; the
recent connections (time, Atari, service, the server it went to, connected
or refused); the settings (who may connect, servers at home, the mail
servers, the browser, translate's languages, ClaudeST's backend; never a
password or a key); and the computer's memory, disk, processor load and
temperature. Each card has its service's version beside its name, as the running process itself reports it
(aeragate tells the dashboard "v SCRIPT VERSION" every minute, from the VERSION of the program that was
started, so no gateway needs changing), against the one the Gateway installed; red, with the reason on hover,
when it differs, when the unit runs a program of its own outside the Gateway's folder, or when a running gateway
never says (it has not restarted since its update). The Version tile names the services that differ (decided
19 Dec 2026). A card whose service is moving data shows its speed now, KB/s
with an arrow each way, ↓ to the Atari and ↑ from it (decided 16 Dec 2026):
from the Pi's own counts, every two seconds while the page is open, so
nothing more goes over the network or to the Atari. Below the Network section is **Storage**
(decided 19 Dec 2026, after a Pi's disk filled): each disk's free space (the whole disk's, headed by its mount point
and the folders the Gateway keeps on it, for example `/srv/data: Backup, Time Machine, Music, Library`; decided 2 Jan 2027)
with a warning from 85% full (red from 95%), then each service's folders, what they use and whether it cleans itself (the backup store keeps the Versions number EBackup
sets for each set, 5 by default, and stops at its `--reserve`; the Library's cache is capped at 1 GB and its trash is emptied after 90
days; the browser's cache is capped and swept at every start; journald is capped at 200 MB by the Gateway).
Measured with `du` at the lowest CPU and disk priority, one folder at a time, at most once an hour and only
while the page is looked at; sizes and paths only. A browser that failed (5 crashes in 5 minutes) or is restarting
says so on the web card. A **Health** line above Storage (decided 19 Dec 2026, after a failing SD card damaged a
Pi's programs) says what the computer itself reports: the kernel's SD-card stalls and file-system or disk errors of
the last 7 days, the Pi's under-voltage flags, each disk's own SMART verdict (`smartmontools`, installed with
`install dash`), and any service that keeps restarting. They come from `healthcheck.py`, run every half hour as
root by the `aera-health` timer because the kernel's log and the disks need it and dashgate stays an ordinary
user; it writes counts and words only, never a path or a line of the log, to `/var/lib/dashgate/health.json`. Each TCP connection to
the service's port is counted by the kernel (`ss`); video's and net's UDP
by systemd (`IPAccounting=yes` in their units). It follows the computer's light or dark look, and loads nothing
from the internet. The page comes filled in, so it reads the same with a
browser's scripts off (EWeb's default for a site not in its list; decided
10 Nov 2026) and then refreshes itself every 30 s. With scripts it refreshes
every 4 s, picks out one service's activity, and has a light/dark button.

### Install

```
sudo aera-gateway install dash [--allow IP] [--port N] [-v] [--password [--admin-port N] | --no-admin]
```

`install all` includes it, for the home network: `--allow` there names the
Ataris, and the Mac or PC isn't one. In Docker it is on by default
(`AERA_DASH_ALLOW` for `--allow`). An `update` doesn't add it to a Gateway that
hasn't got it: `sudo aera-gateway install dash` once.

### Requests

| Request | Answer |
|---|---|
| `GET /` | the page (`/dash.css`, `/dash.js` with it) |
| `GET /status.json` | what the page shows: `gateway` (version, address, systemd or container, model, since), `services` (key, state, since, ports, today, total, trend, live, last), `ataris`, `events` (the last 50), `settings`, `computer` |

Every answer has `Cache-Control: no-store` and a Content-Security-Policy
that lets the page run only its own script and ask only the Gateway.

### Where the numbers come from

- **The gateways tell it.** `aeragate.client_ok()` (an Atari connects) and
  `aeragate.lookup()` (it goes to a server) each send one datagram to
  `/run/aera-dash/events.sock`: `c ATARI_IP ok`, `c ATARI_IP no` or
  `t ATARI_IP HOST`. They never wait for it and never fail when it isn't
  there. dashgate knows which gateway sent each by the sender's user, which
  the kernel gives it (`SO_PASSCRED`): another user's are dropped. No app's
  code changed for it.
- **ClaudeST's bridge** doesn't use aeragate: its connections are counted
  from the kernel's list of connections (`/proc/net/tcp`), as are the
  connections open now on every service's port.
- **The services' states and settings:** from systemd and the units'
  command lines, on a Raspberry Pi and in Docker alike. In Docker,
  `where` is `container` (from systemd's own `/run/systemd/container`).
- **The counts start again** when dashgate starts (decided 10 Nov 2026).

### Shared with services (decided 2 Jan 2027)

One Gateway service can ask the Gateway for what another owns; the Gateway decides, and asks the owner.
The first is a site's cookies, owned by EWeb (webgate), for videogate and YouTube's "confirm you're not a bot"
(`sharegate.py`, inside dashgate):

- **Asking:** a service connects to `/run/aera-gateway/shared.sock` (any user on the Pi may connect) and sends
  `cookies SITE` (SITE a lowercase host name such as `youtube.com`). The kernel says which user is asking
  (SO_PEERCRED); a program that is no Gateway service is refused. The answer is `ok LEN` and LEN bytes of
  `cookies.txt` text (1 MB at most), `none` (allowed, but EWeb holds none, or did not answer within 2 seconds), or
  `refused`. One request to a connection.
- **The owner's list** (`/etc/aera-gateway/shared.json`, `root:aera-share` mode 0640) says which service may ask
  for which site, and starts empty: nothing is allowed until the admin pages' "Shared with services" card says so.
  The site must be the one listed (no subdomains). Only then does the Gateway ask EWeb.
- **EWeb holds the cookies**, not the Gateway: webgate answers on its own `/run/webgate/share.sock` (owner
  `webgate`, group `aera-share`, mode 0660) from what EWeb sent it, in memory only. The Gateway stores no
  cookie and forwards what it got. The card also shows what webgate holds (site, how many cookies, how long
  ago, from which Atari, never a value) with a Delete button.
- **The log** names the service and the site and what came of it, never a cookie.
- **The group** `aera-share` is made by the web and the dash recipes, so neither needs the other.

**webgate's part:** a request EWeb makes through webgate over https to a listed site (or under it) carries its
`Cookie` header; webgate keeps the last non-empty one for that site, in memory only (replaced, never merged, never
written or logged, dropped after 24 hours without a new request, at a restart, and on Delete). Other sites are not
looked at. On `/run/webgate/share.sock` it answers the broker's `cookies SITE`, `held` (site, how many cookies, seconds
ago, Atari; no value) and `forget SITE`. The cookies travel from the Atari to webgate as they always did, in plain
HTTP on the home network; no sign-in is typed on the Pi for this.

### Refusals

| Status | Body | When |
|---|---|---|
| 403 | `dashgate: not from this computer` | the browser's computer isn't allowed |
| 404 | `dashgate: no such page` | another address |

### The admin pages

Decided 28 Nov 2026: for each service, its statistics, its settings and
its log, and its settings changed or the service restarted, from the
browser, behind a password. The first page also sets the Gateway's
automatic update (decided 9 Dec 2026): every 1 to 168 hours, or off, as
`aera-gateway auto-update` does. The dashboard itself shows it among its
settings. In Docker it is left out: a release there is a new image.

The ftp page also has a field for the Time Machine share's size in GB (decided 2 Jan 2027), where Time
Machine is on: saving runs `aera-gateway install ftp --timemachine-size N`, which changes nothing else, and
raising it takes effect at once, so the size need not be typed into the whole install line again.

```
sudo aera-gateway install dash --password [--admin-port N]
sudo aera-gateway install dash --no-admin
```

`--password` asks for the password (8 characters or more), twice at a
terminal; a script gives it on stdin. Then the admin pages are at
`https://GATEWAY_IP:8889/`, over HTTPS with the Gateway's own certificate,
made at install for its names and addresses (ten years). The browser asks
you to trust it the first time. The overview stays at
`http://GATEWAY_IP:8888/`, open to the home network, with a Configure button that opens them in a window of their own (it says how to turn them on when they are off).
An update keeps the password, the certificate and the port; `--password`
again sets a new password; `--no-admin` turns the pages off and deletes
the password.

| Page | What it has |
|---|---|
| `/` | sign in; then every service, its state, ports and today's connections |
| `/s/SERVICE` | its state and since when, connections today, this run and now, its memory, processor time and restarts; its settings (the unit's command line, and only the names of its `Environment=` settings, never their values); its log, the last 200 lines; Restart; and a form to change it |

The form changes who may connect (addresses, or `any`), and, where the
service has them, servers at home (`--allow-local`) and every request
logged (`-v`). Ports aren't in it: each Atari app has its port in its own
settings. ClaudeST's bridge has Restart and its log only; its settings are
its own recipe's. Saving the dashboard's own settings restarts it, so you
sign in again.

How it is kept safe (guideline 7.3):

- **The password** is kept only as a salted PBKDF2-SHA256 hash, in
  `/etc/aera-gateway/dash-admin` (root's; dashgate's group may read it).
  It is never in a unit, on a command line or in the log.
- **Signing in:** the form's origin is checked (a browser that holds it
  back sends `null`, and the form's token decides); a session cookie (`HttpOnly`, `Secure`,
  `SameSite=Strict`) that ends after 15 minutes unused, or when it comes
  from another address. Five wrong passwords from an address make it wait
  15 minutes; twenty from all addresses together make everyone wait.
- **Every form that changes something** carries the session's token, and
  a request from another site's page (its `Origin`) is refused.
- **Who may open them:** the home network, or `--allow`'s addresses, as
  the overview; TLS 1.2 or newer.
- **Changes** are never made by dashgate, which doesn't run as root. It
  writes one request, `/var/lib/dashgate/admin/request.json`. systemd
  runs `dashadmin.py` as root for it (`dashgate-admin.path`), which checks
  it again and runs one command: `journalctl -u UNIT -n 200` for the log,
  `systemctl restart UNIT`, or `aera-gateway install SERVICE --allow ...`
  for a change. So a change passes the installer's own checks, keeps what
  an update keeps, and puts the settings before back if the service
  doesn't answer. The answer is `/var/lib/dashgate-admin/result.json`
  (root's; dashgate's group may read it).
- **The log** is shown as the service keeps it (who connected where,
  never contents or passwords), so the page shows nothing the log doesn't
  hold.
- **In Docker** the admin pages are there as on a Pi, with
  `AERA_DASH_PASSWORD` for `--password`. A change made there lasts until
  the container is made again from its compose file.

dashgate's log gains: `IP signed in to the admin pages`, `IP: a wrong
admin password`, `IP changed the settings of SERVICE: done` (or `it
didn't work`), `IP restarted SERVICE: done`.

### Limits, log, needs

- The last 200 connections are kept in memory, the last 50 shown.
- **Who may see it:** the home network, or only `--allow`'s addresses. It
  shows the Ataris' addresses and the servers they went to, as the log does.
- **Log:** that it listens; with `-v`, every request; the admin pages'
  sign-ins and changes.
- **Needs:** standard Python 3; for the admin pages, openssl (Raspberry Pi
  OS has it) to make their certificate. Its own user, `dashgate`; its
  socket in `/run/aera-dash`, gone when it stops.
- **State:** with the admin pages, their certificate in `/var/lib/dashgate`
  and their password's hash; nothing else on disk.
