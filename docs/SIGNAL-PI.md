# Signal on the Pi: what `install chat --signal` puts there

For the owner's approval (decided 25 Dec 2026: the Signal service runs on the Pi; packages, port 8880, Signal's terms
and the plain-text store are still to be decided). Nothing here is released or installed: it is on the `chat-signal`
branch.

## Packages (nothing from apt; three pinned downloads, each checked against its SHA-256)

| What | Version | Download | On disk | Checked against |
|---|---|---|---|---|
| Java 25 runtime (Eclipse Temurin JRE, 64-bit ARM, glibc) | 25.0.5.1+2 | 60.5 MB | about 190 MB in `/opt/signal-cli-jre` | the sum pinned in the installer (Adoptium's published `c6161dcf...`) |
| signal-cli | 0.14.11 | 130.7 MB | about 80 MB in `/opt/signal-cli` (its libsignal jar is made smaller) | the sum pinned in the installer (`8653c5eb...`, computed from the release's file; the release's PGP `.asc` is there to check by hand) |
| libsignal's JNI library for 64-bit ARM, 0.108.8 | the version signal-cli 0.14.11 uses | none: built by the Gateway's own CI job from Signal's tagged source (b248c7c0, `cargo` with Cargo.lock held) in Debian bullseye on an arm64 runner | 33.9 MB inside signal-cli's jar | the sum the build printed (`7e22a837...f1c32` for the first build, 25 Dec 2026); it is an asset of the Gateway release that carries the installer with its pin (the pin is in `gateway/aera-gateway` as `SIGNAL_LIB`; the Release workflow's `libsignal_run` input takes the job's artifact, checks its sum and address, and attaches it); never fetched from a third party |

Total about 270 MB on the disk, and about 230 MB of downloads that are unpacked in `/var/tmp` and thrown away. No apt
package is added. **Java: why a pinned tarball** and not Debian's: signal-cli 0.14.11 needs Java 25 or newer
(`sourceCompatibility = 25`); Raspberry Pi OS bullseye has 11, bookworm 17 (trixie 21). The one tarball runs on both
bullseye and bookworm (it needs glibc 2.17 or newer). It is checked by its sum, not signed by Debian; a newer Java is
a new pin in a new Gateway release. signal-cli's own native image is x86_64 only, so the JVM build is the one used.

`install chat --signal` does nothing it can't finish: it checks the computer first (64-bit OS, 1.8 GB of memory or more
in total, 700 MB available), downloads everything into `/var/tmp`, checks the sums, and only then replaces
`/opt/signal-cli` and `/opt/signal-cli-jre` (the old ones back if anything fails). An update that changes signal-cli's
version first copies the account's data to `/var/lib/chat-signal.before-VERSION`. Later updates keep the pinned versions
current (a new version is a new Gateway release). `remove chat` leaves the programs, the keys and the messages;
`remove chat --forget` takes the keys and the messages (the programs stay).

## The library's build (our own, not a third party's)

`.github/workflows/libsignal-arm64.yml` (run by hand) builds libsignal v0.108.8 on `ubuntu-24.04-arm` inside Debian
bullseye (glibc 2.31), with Signal's own protoc 29.3, the Rust toolchain the source pins (1.98.1) and Cargo.lock held. The
first build (25 Dec 2026): 33.9 MB after stripping debug information, the newest glibc symbol it needs **GLIBC_2.30** (so it
loads on bullseye and bookworm), sha256 `7e22a83764e3561f80edacf1a81a6b382c64dd22087b80369e8b35ea6e4f1c32`. A third-party
prebuilt (exquo/signal-libs-build) needs glibc 2.34 and is not used. The job then puts it in signal-cli's jar and runs the
daemon: it loads and answers on arm64. The first build is Actions run 51753968035; its artifact (the library, its sum and the
measurements) is kept 90 days (until about 22 Mar 2027), so the library is made a release asset before then (the release number must be 2.11, which the pin names), or the job is run again (a new build is a
new sum).

## Memory


Measured, on x86_64 (a 4-core computer, Temurin 25.0.5.1 JRE and signal-cli 0.14.11 as pinned, no account linked,
45 s after the start, `VmRSS`):

| Setting | Idle daemon, no account |
|---|---|
| Java's defaults | 143 MB (23 threads) |
| the unit's tuning (`-Xmx192m -XX:+UseSerialGC -XX:TieredStopAtLevel=1 -Xss512k -XX:MaxMetaspaceSize=128m`) | 132 MB (14 threads) |

**Measured on a 64-bit ARM runner** (the job above, the unit's tuning, no account): **129 MB** idle, 14 threads, and **158 MB**
after a link request (libsignal's native code loaded, the provisioning socket opened). **Not measured:** a linked account
(its connection to Signal and its database). The unit limits it anyway: `MemoryMax=512M`, a 192 MB heap. A linked account should be some
tens of MB more; the unit's limit is what makes it safe, not the estimate. To be measured on a 64-bit ARM runner once
the libsignal is pinned.

The installer's floor is 1800 MB total (a "2 GB" Pi shows about 1.9 GB) and 700 MB available at the time of the
install; below it, `install chat --signal` stops with a clear message and changes nothing.

## What the exception to guideline 7.3 says (for Signal's pinned roots)

Guideline 7.3: the home network only, no connection back home, TLS 1.2 or newer with certificate and name checks. For
the `chat` service:

1. **The only connection the Gateway makes outward for chat is signal-cli's, to Signal's own servers** (chat, storage,
   CDN, contact discovery and secure value recovery services). chatgate itself makes none.
2. **The certificate check is Signal's, not the system's:** libsignal checks Signal's servers against Signal's own pinned
   root certificate (and the servers' keys), not Debian's CA list. That is stricter than 7.3 asks for the name it
   serves, but it is a root the Gateway can't inspect or change; a new signal-cli release may pin a different root. The
   exception stands only while the roots are Signal's, and a version that changes them is a new decision.
3. **No connection back home:** signal-cli runs as its own user with `IPAddressDeny` of the home network's ranges (only
   the name servers let through) and talks to chatgate over a Unix socket only chatgate's group reaches.
4. **What stays on the Pi, plain:** signal-cli's account keys (`/var/lib/chat-signal`, 0700) and the last 10,000
   messages (`/var/lib/chatgate/signal`, 0600, plain text), kept through updates and removes unless `--forget`; the Atari's
   side of the wire is plain TCP on the home network, as mail is, behind the pairing secret's proofs.
5. **The logs name no message, name, number, key or path.**

## What was decided (25 Dec 2026) and what is still to do

- Decided: the three packages, port 8880, a spare Signal account first for the first link and all testing (the main account
  only after the owner has seen it work), the plain store of the last 10,000 messages, and the exception to guideline 7.3 as
  the five points above.
- To do on the Pi, by the owner: his Pi OS release and `free -m`, the first link with a spare account (it also shows whether
  Signal still accepts provisioning v1), and running `install chat --signal` himself.
- To do here: the Gateway release that carries chat, Signal and the library asset together (`libsignal_run` in the Release
  workflow); nothing is released before EChat's Signal window is ready for it.
