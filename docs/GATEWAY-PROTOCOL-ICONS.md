# Chat pictures in chatgate's Signal protocol

This is what the Gateway does for EChat's chat pictures (the proposal is EChat's `docs/PROPOSAL-GATEWAY-ICONS.md`, 27 Dec
2026). It stays inside protocol 1.0: an EChat that does not know it ignores the new fields, and an EChat that knows it,
talking to a Gateway without it, sees no picture version on any row and shows letters.

EChat's own `docs/GATEWAY-SIGNAL.md` stays the protocol's document; these notes are for whoever merges its section 2 (the
opening), section 5 (the list) and the new verb into it.

## On the wire

```
Gateway OK     1.0  4096  2000  1048576  196608  60  24576  net=signal;caps=...;gw=0.1
Gateway I      c12  U  P  1796900000  1  Ann  Dinner at 8?  3fa9c1d2e0b4
Atari   ICON   c12  64x64  24576
Gateway N      c12  3fa9c1d2e0b4  48x48  -  2310        then 2310 bytes and LF
Atari   ICON   c3   64x64  24576
Gateway N      c3   -  0x0  No picture  0                 (no block)
```

- **`OK`: the seventh number is the largest picture the Gateway sends for `ICON`** (24576). It is 0 when the Gateway has no
  Pillow (python3-pil): no pictures. **The network's own words (`net=signal;caps=...;gw=...`) moved from the eighth field
  to the ninth**, so that the number is at the place EChat reads it. Nothing in EChat reads the words; the Gateway's own
  test is the only reader that changed.
- **`I`: the last field is the picture's version**, 1 to 16 bytes of `[A-Za-z0-9_.-]`, or `-` for none. It carries no name,
  number or UUID of Signal's. What it is:
  - after a picture was fetched: the first 12 hex digits of the SHA-256 of the avatar as signal-cli gave it, so it
    changes when, and only when, the picture's bytes change;
  - before: from signal-cli's profile data in `listContacts`: `-` when the profile says it has no avatar, else `u` and
    11 hex digits of a hash of the profile's own update stamp, so it changes when the contact updates her profile;
    `u0` when signal-cli says nothing (a group, a contact it has no profile of): the Atari asks once.
  - after an answer of "no picture": `-` for an hour.
  So the first request for a chat is made on a version that the answer replaces; the answer's version is the one the Atari
  keeps the picture under, and the row says the same from then on.
- **`ICON <chat> <max WxH> <max bytes>`**: the answer is `N <chat> <version> <WxH> <why> <bytes>` and a block of that many
  bytes and LF, or `N <chat> - 0x0 <why> 0` with no block. The picture is always **made again**: a baseline JPEG, 4:2:0, with none
  of the source's metadata, shrunk (never enlarged) to fit the width and height asked, but never beyond 256 on a side, and
  at most the bytes asked, but never beyond the 24576 of `OK`. If nothing fits: `N <chat> - 0x0 the picture won't fit 0`.
- `why` for none: `No picture` (signal-cli has none for the chat, or has no way to give it) or `Signal did not answer`
  (signal-cli was too slow or is away: not remembered, the next request tries again).
- Errors: `X 404 ICON` for an id the Gateway did not give, `X 400 ICON` for a malformed request, `X 409`/`X 502` as for every verb
  when signal-cli is not signed in or not running, and `X 429 ICON` with `Z 2` when another picture is being fetched (one at
  a time, whoever asks). `STOP` does not cancel an `ICON`. Without Pillow the verb is unknown (`X 405`, once).
- A pushed `I` row carries a new version when the contact changed her profile (signal-cli's contacts sync) or when the
  Gateway looked at a picture it handed out more than 6 hours ago and the bytes differ: the Atari then asks again.

## Where the pictures come from

signal-cli's JSON-RPC `getAvatar`, **[K, unverified here: the method's name and parameters are the Gateway's reading of
signal-cli's own command]**: `{"profile": <uuid or number>}` and then `{"contact": ...}` for a person, `{"groupId": ...}` for a
group, the answer `{"data": <base64>}` (a bare base64 string is read too). signal-cli's own error for a contact with no avatar is an
answer ("no picture"); `-32601` (no such method) switches pictures off for as long as the Gateway runs (rows then say `-`).

The Gateway **never reads signal-cli's data folder**: `/var/lib/chat-signal` is 0700 and the service's own, and the pictures
come through the socket chatgate already uses. It writes nothing to disk for pictures: what it holds is in memory, the state of
at most 256 chats (a version, a time, and the JPEGs it made: up to four sizes each) and the raw avatars of the last eight
asked for; a restart or `SIGNOUT` forgets them. Nothing is fetched at the link or by `LIST`: only `ICON` fetches, and one at
a time.

## The log

Counts only, now and then: `icons: 12 sent, 3 none`. No name, chat, number, version or path.

## Privacy

The pictures of the user's contacts leave signal-cli for the Atari over the same plain LAN connection as messages and
photos (nothing after `AUTH` is encrypted). On the Atari they are kept as plain files in EChat's picture cache.

## Open items for the Gateway's owner

1. `getAvatar`'s name and parameters, and whether signal-cli 0.14.11 has it at all, are to be checked against the real
   program (no account, number or Signal server was used here). If it has none, every `ICON` is answered `No picture`
   and the rows end with `-` after the first request; nothing else breaks.
2. A group's avatar change is noticed only by the 6-hour look (signal-cli's `listGroups` says nothing of the avatar);
   a contact's by the profile's update stamp, which also changes for a new name or status (one needless request, the same
   version comes back).
