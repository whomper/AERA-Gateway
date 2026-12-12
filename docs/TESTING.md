# How the Gateway is tested

The Gateway runs on a real Raspberry Pi in daily use, with a real Atari
Falcon on the home network, and every release goes out to that Pi. Beside
it, CI tests each change on Debian bullseye and bookworm (Raspberry Pi
OS's) on arm64, on Ubuntu, and in the Docker image, and each app tests the
services it uses against the release candidate before it goes out
(AERA-Atari guidelines 1.2 and 1.6, decided 10 Dec 2026).

## What runs

| Tests | Where | What they show |
|---|---|---|
| `gateway/test_*.py` | CI on every push (Python 3.9, 3.11, 3.12, 3.13), and on any computer | each service's protocol, its refusals and texts, and the installer, with small fixtures made for each case |
| `gateway/test_realworld.py` | the same | the services with traffic of a real size and shape (below) |
| the real aerapdf, pdftext and pdfedit | CI (Python 3.12) | PDFs through the programs this release carries, byte for byte |
| `tests/systemd.sh` | CI on Debian bullseye and bookworm on arm64, and Ubuntu | a real install, an update keeping everything, and removal |
| `tests/docker.sh` | CI | the Docker image against a real install of the same settings |
| `tests/snap.sh`, `tests/admin-browser.sh`, `tests/webgate-browser.sh` | CI | the browser, and the admin pages and webgate's extension in a real Chromium |
| the apps' own tests (`make itest`, `gateway.py`) | each app, against the candidate | the Atari's side of each protocol (the regression gate) |
| the Pi and the Falcon | at home, every release | the whole: the services on a Raspberry Pi with real Ataris |

## The real-world cases

`gateway/test_realworld.py` (AERA-Atari guidelines 1.7, decided 10 Dec
2026) adds traffic as it really comes to the small fixtures. Everything is
made by the test from fixed seeds, so no one's mail, files or documents are
in the repository, and nothing is fetched from the internet except by the
real sites' case.

| Service | Case | Its size |
|---|---|---|
| emailgate | a message as a mail client sends one, fetched over IMAPS and appended back, then sent over SMTP with STARTTLS: a dozen Received lines, a DKIM signature, text and HTML, a 7 MB PDF and a photo attached, base64 in lines of 76, CR LF, byte for byte | about 12 MB |
| pdfgate | a manual's shape: 120 pages of text, a photo on every third page (40 JPEGs), as EPDF sends it; through the real aerapdf on CI | about 20 MB |
| webgate | a news front page: 380 KB of HTML and 40 KB of CSS, gzipped, 24 photos up to 3000x2000 and a logo with alpha, each picture asked for as EWeb asks | about 25 MB of pictures, less than a tenth of it sent to the Atari |
| webgate | real sites (Wikipedia, GOV.UK, BBC News, the Guardian, python.org, Hacker News), each page whole: `AERA_REAL_SITES=1`, with the internet | as the sites are that day |
| backupgate | an Atari's C: and D:: AUTO and GEMSYS, 1,600 letters in 40 folders, 300 pictures, 60 MOD files and two big archives, backed up as EBackup does (the last version's manifest first, 32 KB pieces, the list in 32 KB parts); then a night's changes (25 changed, 3 new, 3 gone), and files restored from both versions; and the same disk as EBackup 0.9 sends it to backupgate 1.3, each file whole in one put | about 30 MB, 2,000 files |
| eftpgate's Library | 400 documents of 10 to 60 pages in 20 folders: All documents, a title as typed, a search, a folder's list, each within 3 s; and a 40 MB document stored and sent back | 400 documents, 40 MB |

Each case also has a time limit, so a change that slows the Gateway down
shows. videogate's tests (`gateway/test_videogate.py`) already use the real
ffmpeg and aeravid on real encodes.

## Running them

```
pip install paramiko pyftpdlib pyopenssl pillow
python3 -m unittest discover -s gateway -p 'test_*.py'
AERA_REAL_SITES=1 python3 -m unittest gateway/test_realworld.py      # with real sites
```
