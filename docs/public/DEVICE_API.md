# Knot Worried Device API: how a board talks to the server

This page describes the five requests a Knot Worried board sends to the server: how it registers, reports, uploads its diary, asks to be linked to an owner and downloads a new firmware. It is written for people who build their own boards from our firmware, and for the curious.

**Stability.** This is the API of our own boards. We keep it stable for them. A board that is not ours may use it, and that is fine, but we do not promise support, and we do not promise that a change made for our boards will suit yours.

## At a glance

| Request | What it is for | Who may call it |
|---|---|---|
| `POST /api/v1/device/register` | Introduce the board and its key to the server | anyone (no key yet) |
| `POST /api/v1/device/heartbeat` | "I am alive" with readings; the answer carries the link state, the time and any firmware offer | a registered board |
| `POST /api/v1/device/log` | Upload the diary: records of 32 bytes each | a registered board |
| `POST /api/v1/device/claim` | Ask the server to e-mail a link that ties the board to its owner | a registered board |
| `GET /api/v1/device/firmware/{version}` | Download a firmware file that was offered and allowed | a registered board |

Everything else on the site (the owner's panel, the sign-in pages, the administration) is for people with a browser and is not part of this API.

Limits that a board has to know:

| Limit | Value |
|---|---|
| Records per log request | 200 |
| Bytes per record | 32 |
| Request body, all requests except log | 16 KiB |
| Request body of log | 64 KiB |
| Largest firmware file | 4 MiB |
| Usual heartbeat interval of our firmware | 5 minutes |

## The life of a board

1. **First start.** The board makes its identity: an id built from its Wi-Fi MAC address, `YM-` and 12 lowercase hex digits, and a random key of 64 lowercase hex digits (32 random bytes). It keeps the key on the board; the key travels only in the headers of requests to this server, over HTTPS.
2. **Registration.** It sends `register`. The first key that the server sees for an id is the key of that id. The server stores only a hash of the key. `register` may be sent again at any time; the same key is simply answered with `known`.
3. **Normal work.** Usually every five minutes the board sends a `heartbeat`. Whenever it has unsent diary records it sends them with `log`. Nobody can see its data until the board has an owner, but the records are kept.
4. **Linking.** The owner types an e-mail address on the board's own page. The board sends `claim`. The server e-mails a one-time link; the owner opens it, presses a button, and the board belongs to that person. The next heartbeats answer `linked: true`.
5. **Updating.** Every heartbeat answer says whether a newer firmware exists and whether the owner has allowed it. Only when both are true does the board download it with `GET`, check it and install it.

## Conventions

**Address.** The server is `https://boat.selivanoff.com`. In the examples below, run these lines first and then copy the commands; the id and the key are made-up values.

```bash
SERVER=https://boat.selivanoff.com
ID=YM-000000000000
KEY=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
```

**HTTPS only, with a checked certificate.** Plain HTTP is not offered, and `https://` is required: our firmware does not accept a server address that starts with anything else. Our firmware always checks the server's certificate against a set of certificate authorities built into it. There is no certificate pinning, so a new certificate from the same kind of authority is fine, and the check cannot be switched off. A board must do the same: a board that does not check the certificate can be sent anywhere.

**Headers.** Every request except `register` carries:

| Header | Value |
|---|---|
| `X-Device-Id` | `YM-` and 12 lowercase hex digits, for example `YM-000000000000` |
| `X-Device-Key` | 64 lowercase hex digits, the key given at `register` |

Requests with a body carry `Content-Type: application/json`. Bodies and answers are JSON (UTF-8), except the firmware file. Fields the server does not know are ignored in a request. A client must ignore fields it does not know in an answer.

**Time.** Every point in time is an integer number of seconds since 1970-01-01 00:00:00 UTC (Unix time), with no time zone and no fractions. The board can learn the server's clock from `server_time_utc` in every heartbeat answer. The server does not need the board's clock to be right: a record whose time is unknown carries `utc` 0, and the heartbeat says how far the clock can be trusted (`time_trust`).

**Keys.** The key is made on the board and stays there. The server keeps only a hash of it, so it cannot tell a board its key again. A board that loses its key cannot take it back from the server.

**Versioning.** The version is in the path, `/api/v1/...`. We aim to keep `/api/v1` backward compatible. Breaking changes will be published under `/api/v2`, and boards already in the field keep working. What we count as compatible: a new optional field in a request, a new field in an answer, a new value where this document says that more may come.

## Registration: `POST /api/v1/device/register`

Introduces the board. No key header is sent, because the key is what is being introduced.

Body:

| Field | Type | Rules |
|---|---|---|
| `device_id` | string | `YM-` and 12 lowercase hex digits |
| `key` | string | 64 lowercase hex digits |
| `fw` | string | the firmware version the board runs, 1 to 32 characters, for example `3.6.4` |

Answer `200`: `{"status": "registered"}` for a board the server did not know, `{"status": "known"}` when the id is already registered with the same key.

```bash
curl -sS -i -X POST "$SERVER/api/v1/device/register" \
  -H 'Content-Type: application/json' \
  -d "{\"device_id\":\"$ID\",\"key\":\"$KEY\",\"fw\":\"3.6.4\"}"
```

```http
HTTP/1.1 200 OK
Content-Type: application/json

{"status":"registered"}
```

The same request again, with the same key:

```bash
curl -sS -i -X POST "$SERVER/api/v1/device/register" \
  -H 'Content-Type: application/json' \
  -d "{\"device_id\":\"$ID\",\"key\":\"$KEY\",\"fw\":\"3.6.4\"}"
```

```http
HTTP/1.1 200 OK
Content-Type: application/json

{"status":"known"}
```

Other answers:

- `409`: the id is already registered with a different key. The body is always `{"detail": "This device ID is already registered."}`, whatever the reason; our firmware looks only at the status code. Do not retry. The key that registered first is the key of that id.
- `422`: the body is wrong (for example an id in capital letters). Fix the body; do not resend it unchanged.
- `429`: too many tries; wait for `Retry-After` seconds.
- `503` with `Retry-After`: the server cannot take the registration now; try again after that many seconds.

## Heartbeat: `POST /api/v1/device/heartbeat`

It reports the state of the board and brings back the link state, the server time and the firmware offer. The server does not set the interval; see "What our firmware does" for when our boards send it.

Body, required fields:

| Field | Type | Rules |
|---|---|---|
| `fw` | string | firmware version, 1 to 32 characters |
| `uptime_s` | integer | seconds since the board started, 0 to 4294967295 |
| `rssi` | integer | Wi-Fi signal in dBm, -200 to 100 |
| `log_used_pct` | number | how full the board's diary is, 0 to 100 |
| `time_trust` | integer | 0 the clock is unconfirmed, 1 it was set by hand, 2 it was set from the internet |

Optional fields (leave out what the board does not have):

| Field | Type | Meaning |
|---|---|---|
| `device_utc` | integer | the board's own clock, Unix seconds, 0 to 4294967295 |
| `time_source` | integer | 0 none, 1 set by hand, 2 internet |
| `sensors` | object | the current readings, see below |
| `ota` | object | the state of the board's last firmware update, see "Updating the firmware" |
| `limits` | object | the alarm limits set on the board; anything invalid in it is dropped, the heartbeat is never refused because of it |
| `chd`, `chv`, `lh` | any | channel description, channel values and the number of the newest diary record; they are the firmware's own business, may change between firmware versions, and are ignored when the server cannot read them. A board of your own can leave them out |

`sensors` has these optional keys, each `null` or missing when the sensor is not connected:

| Key | Type | Rules |
|---|---|---|
| `water` | string | `"dry"` or `"water"` (a boolean or 0 and 1 are accepted too) |
| `pump` | string | `"off"` or `"on"` (a boolean or 0 and 1 are accepted too) |
| `current_a` | number | -1000 to 1000, amperes |
| `voltage_v` | number | -1000 to 1000, volts |
| `temp_c` | number | -300 to 1000, degrees Celsius |
| `humidity_pct` | number | 0 to 100 |

Numbers must be finite. The server keeps only the newest set of readings; a heartbeat without `sensors` clears it.

The answer, `200`:

| Field | Type | Meaning |
|---|---|---|
| `server_time_utc` | integer | the server's clock, Unix seconds |
| `linked` | boolean | the board has an owner |
| `email_masked` | string or null | the owner's address with most of it hidden, such as `o***@example.com`; null when there is no owner |
| `claim_pending` | boolean | a link e-mail was sent for this board and has not been used yet |
| `claim_email_masked` | string or null | the address that e-mail went to, hidden the same way |
| `update` | object | the firmware offer, see "Updating the firmware" |
| `ch_rev`, `ch_v` | string, integer | answers to the channel fields; a board that does not send channels ignores them |
| `ota_ack` | string | only when the request had `ota` with a `version`: that same version, sent after the report was stored |

A minimal heartbeat:

```bash
curl -sS -i -X POST "$SERVER/api/v1/device/heartbeat" \
  -H "X-Device-Id: $ID" -H "X-Device-Key: $KEY" \
  -H 'Content-Type: application/json' \
  -d '{"fw":"3.6.4","uptime_s":420,"rssi":-61,"log_used_pct":3.5,"time_trust":2}'
```

```http
HTTP/1.1 200 OK
Content-Type: application/json

{"server_time_utc":1766000100,"linked":false,"email_masked":null,"claim_pending":false,"claim_email_masked":null,"update":{"available":false},"ch_rev":"","ch_v":2}
```

A heartbeat with readings and a report about the last update:

```bash
curl -sS -i -X POST "$SERVER/api/v1/device/heartbeat" \
  -H "X-Device-Id: $ID" -H "X-Device-Key: $KEY" \
  -H 'Content-Type: application/json' \
  -d '{"fw":"3.6.4","uptime_s":86400,"rssi":-58,"log_used_pct":12.5,"time_trust":2,"device_utc":1766000100,"time_source":2,"sensors":{"water":"dry","pump":"off","voltage_v":12.7,"current_a":0.0,"temp_c":18.5,"humidity_pct":62.0},"ota":{"state":"confirmed","version":"3.6.4"}}'
```

```http
HTTP/1.1 200 OK
Content-Type: application/json

{"server_time_utc":1766000100,"linked":false,"email_masked":null,"claim_pending":false,"claim_email_masked":null,"update":{"available":false},"ch_rev":"","ch_v":2,"ota_ack":"3.6.4"}
```

The same heartbeat when a newer firmware is offered and the owner has allowed it:

```bash
curl -sS -i -X POST "$SERVER/api/v1/device/heartbeat" \
  -H "X-Device-Id: $ID" -H "X-Device-Key: $KEY" \
  -H 'Content-Type: application/json' \
  -d '{"fw":"3.6.4","uptime_s":86700,"rssi":-58,"log_used_pct":12.6,"time_trust":2}'
```

```http
HTTP/1.1 200 OK
Content-Type: application/json

{"server_time_utc":1766000400,"linked":false,"email_masked":null,"claim_pending":false,"claim_email_masked":null,"update":{"available":true,"allowed":true,"version":"9.9.9","size":1579760,"sha256":"34fc52767b1402633ddd89cecc18caa5020cc26916586755bf92f9bc25044972","url":"/api/v1/device/firmware/9.9.9"},"ch_rev":"","ch_v":2}
```

## Diary: `POST /api/v1/device/log`

Uploads diary records. The board keeps its records until the server confirms them.

Body:

| Field | Type | Rules |
|---|---|---|
| `epoch` | integer | 0 to 4294967295. A counter the board raises whenever it starts a new diary (after the diary was cleared or the board was reset); `seq` numbers are unique inside one epoch |
| `records` | string | Base64 (standard alphabet, with padding) of `N` records of exactly 32 bytes, `N` from 1 to 200 |

**A record** is 32 bytes, little-endian:

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 2 | `magic` | `0x4C59` |
| 2 | 1 | `version` | 1 |
| 3 | 1 | `type` | the kind of event; the codes are defined by the firmware's `event_types.json` |
| 4 | 4 | `seq` | record number, unique inside the epoch |
| 8 | 4 | `utc` | Unix seconds, 0 when the time was not known |
| 12 | 4 | `uptime_s` | seconds since the board started |
| 16 | 2 | `boot_id` | counts the starts of the board |
| 18 | 1 | `flags` | bit 0 is the board's own "sent" mark and means nothing to the server; bits 1-2 say how far the time can be trusted (0 unconfirmed, 1 by hand, 2 internet); the other bits are listed in `event_types.json` |
| 19 | 1 | `severity` | 0 information, 1 warning, 2 alarm |
| 20 | 4 | `source` | what the record is about (a sensor, a pump) |
| 24 | 6 | `data` | meaning depends on `type` |
| 30 | 2 | `crc16` | CRC-16/CCITT-FALSE (polynomial 0x1021, start value 0xFFFF, no reflection, no final xor) over bytes 0 to 29 |

The answer, `200`: `{"ack_seq": N}`, where `N` is the highest `seq` among the valid records of the request, or `null` when none of them was valid. The board moves its "sent" mark only after it has seen this answer.

- A record with a wrong magic, version or CRC is skipped and is not an error. Because `ack_seq` is the highest valid one, a record that was skipped is not asked for again once a later record of the same request was confirmed.
- A record that the server already has (the same `epoch` and `seq`) is skipped; the first copy stays. Sending the same batch again is safe.
- Records are kept even when the board has no owner yet.

An example with two records (a start of the board, and a pump run that lasted 95 seconds with a peak of 5.20 A):

```bash
curl -sS -i -X POST "$SERVER/api/v1/device/log" \
  -H "X-Device-Id: $ID" -H "X-Device-Key: $KEY" \
  -H 'Content-Type: application/json' \
  -d '{"epoch":1,"records":"WUwBAQEAAACABUNpAwAAAAEABAAAAAAAAQAAAAAA2P1ZTAELAgAAAN8FQ2liAAAAAQAEACEAAABfAAAACALVTg=="}'
```

```http
HTTP/1.1 200 OK
Content-Type: application/json

{"ack_seq":2}
```

Other answers:

- `422`: the body is wrong. The cases are: the `records` string is not valid Base64, its length is not a multiple of 32 bytes, there are more than 200 records, `epoch` is outside its range. Do not resend the same body.
- `413`: the body is larger than 64 KiB. Send fewer records per request.

```bash
curl -sS -i -X POST "$SERVER/api/v1/device/log" \
  -H "X-Device-Id: $ID" -H "X-Device-Key: $KEY" \
  -H 'Content-Type: application/json' \
  -d '{"epoch":1,"records":"not base64!"}'
```

```http
HTTP/1.1 422 Unprocessable Entity
Content-Type: application/json

{"detail":"records is not valid base64"}
```

## Linking to an owner: `POST /api/v1/device/claim`

Asks the server to e-mail a one-time link to the owner. Opening the link and pressing its button makes the board that person's. The board can be asked to do this at any time while it has no owner; the link does not expire, and every new request creates a new link.

Body:

| Field | Type | Rules |
|---|---|---|
| `email` | string | an e-mail address, at most 254 characters; the server removes blanks and lower-cases it |

The answer, `200`: `{"status": "email_sent"}`. The answer is the same for every address, so it tells nothing about whether that address has an account.

The server sends the mail before it answers, so this request can take several seconds. Give it a long timeout.

```bash
curl -sS -i -X POST "$SERVER/api/v1/device/claim" \
  -H "X-Device-Id: $ID" -H "X-Device-Key: $KEY" \
  -H 'Content-Type: application/json' \
  -d '{"email":"owner@example.com"}'
```

```http
HTTP/1.1 200 OK
Content-Type: application/json

{"status":"email_sent"}
```

Other answers:

- `409`: the board already has an owner. Do not retry.
- `422`: the address does not look like an e-mail address.
- `429` with `Retry-After`: too many links were requested for this board or this address in a day; wait.
- `502`: the server could not send the mail; this try did not count. Try again later.
- `503`: the server is not set up to send mail. Try again later.

Our firmware repeats `claim` after `429`, `502`, `503`, a network error or a timeout, on a schedule of its own, since version 3.6.5; see "What our firmware does".

After the owner has used the link, the next heartbeat answers `linked: true`. Until then `claim_pending` tells the board that a link is out, and `claim_email_masked` shows where it went.

## Updating the firmware

**The offer.** Every heartbeat answer has an `update` object. It is either `{"available": false}`, when nothing newer than the `fw` of the request is published, or:

| Field | Type | Meaning |
|---|---|---|
| `available` | boolean | `true`: a newer version exists |
| `allowed` | boolean | `true`: the owner has asked for this update, or has switched automatic updates on and the time is right. The board downloads only when `available` and `allowed` are both true |
| `version` | string | the version offered, `MAJOR.MINOR.PATCH` |
| `size` | integer | size of the file in bytes |
| `sha256` | string | SHA-256 of the whole file, 64 lowercase hex digits |
| `url` | string | the path to download it from, on the same server |

"Newer" is a comparison of the three numbers, as numbers. A version the owner's board once rolled back from is not offered again until a still newer one is published. A board whose `fw` is not a version number is never offered an update.

**The download: `GET /api/v1/device/firmware/{version}`.** Send the two device headers. The server answers with the file as `application/octet-stream`, with `Content-Length` and `Accept-Ranges: bytes`. The file is never compressed.

`Range` is supported for one range (`bytes=a-b`, `bytes=a-` or `bytes=-n`): the answer is `206` with `Content-Range`. A range that cannot be met is `416`. A malformed `Range` header, or one asking for several ranges, is ignored and the whole file is sent. Use `Range` to resume a download that broke off. A request without `Range`, or with a range that starts at 0, counts as a new download, and the number of new downloads per board per day is limited; resuming from a later byte does not count.

```bash
curl -sS -D - -o part.bin -X GET "$SERVER/api/v1/device/firmware/9.9.9" \
  -H "X-Device-Id: $ID" -H "X-Device-Key: $KEY" \
  -H 'Range: bytes=0-99'
```

```http
HTTP/1.1 206 Partial Content
Content-Type: application/octet-stream
Content-Range: bytes 0-99/1579760
Content-Length: 100
Accept-Ranges: bytes
Cache-Control: no-store

(100 bytes of binary data)
```

Other answers:

- `404`: the version is not a published version number.
- `403`: this version is not offered to this board, or is not allowed, or was withdrawn. Do not retry before the next heartbeat says otherwise.
- `429` with `Retry-After`: too many downloads; wait.
- `500`: the file is missing on the server; report it and try again later.

**Checking.** The file is a 160-byte header followed by the firmware image. The header is signed with an ECDSA P-256 key (the private half stays with the maker of the firmware). Before it writes anything, the board checks the signature, the project name, that the version is higher than the running one and that the size fits; when all the bytes have arrived it checks the SHA-256 of the image. The server does not check signatures and does not hold any signing key: it only stores and hands out files. So a board has to check the file itself, and must refuse a file whose hash is not the one in the offer or whose signature it does not accept.

**Reporting.** After a try the board puts `ota` into its next heartbeats, until the answer shows `ota_ack` with the same `version`:

| Field | Type | Meaning |
|---|---|---|
| `state` | string | one of `idle`, `downloading`, `applied`, `confirmed`, `rolled_back`, `rejected`, `failed` |
| `version` | string | the version the report is about, 1 to 16 characters from letters, digits and `.+-` |
| `reason` | integer | a number of the board's own for the reason (32-bit, may be negative) |

`applied` is "installed, restarting", `confirmed` is "the new firmware started and checked itself", `rolled_back` is "the new firmware did not pass its check and the board went back".

## Errors, and what to do

| Status | Body | What it means | What to do |
|---|---|---|---|
| `401` | `{"detail":"Invalid device credentials"}` | the id or the key is wrong, or unknown to the server | do not repeat at once; after a pause send `register` again, then go on |
| `403` | `{"detail":"Not available"}` or, for a firmware download, `{"detail":"Update not allowed"}` | the server refuses this board, or this version is not offered to it | wait; try again at a slow pace, not in a loop |
| `404` | `{"detail":"Unknown firmware version"}` | the address or the version does not exist | do not retry the same request |
| `409` | register: `{"detail":"This device ID is already registered."}`; claim: `{"detail":"Device is already linked to an account"}` | register: the id belongs to another key; claim: the board has an owner | do not retry |
| `413` | `{"detail": "..."}` | the body is too large | send less |
| `422` | `{"detail": ...}` | the body does not fit the rules above (the detail is a text, or a list of objects that name the field) | fix the body; never resend it unchanged |
| `429` | `{"detail":"Too many failed attempts, retry later"}` | too many requests | wait, then go on |
| `500`, `502`, `503`, `504` | any | the server or something in front of it is in trouble | retry later, with growing pauses |

**`Retry-After`.** On `429` and on some `503` answers the server sends `Retry-After`, a whole number of seconds, as a hint of when to come back. An implementation of your own should wait at least that long. Our own firmware does not read this header and keeps to its own schedule, below. Which answers it reads, and how, is described there too.

A request that fails because of the network, or a timeout, is not a server answer: treat it like `503`.

Keep what has not been confirmed. The diary stays on the board until `ack_seq` covers it; an update is not started until the file has been fully checked.

## What our firmware does

This is how our boards behave today. It may change from one firmware version to the next, and it is not a promise; an implementation of your own does not have to copy it.

- **Server address.** It is read once, when the board starts. It must begin with `https://`; anything else is replaced by the default address.
- **Heartbeat, usual rhythm.** About every 5 minutes, for a linked board with a good connection. The server does not set this interval.
- **Heartbeat, more often.** Every 30 seconds while the board is being linked (for at most 15 minutes in a row); when the owner presses "Check now" on the board's own page; and when the revision of the channel description that the server reports does not match the board's.
- **Heartbeat, less often or not at all.** When there is no Wi-Fi or no DNS answer, when the time is not confirmed, when the signal is weak, or when there are unsent diary records (they go first, with `log`).
- **After `403` with `{"detail":"Not available"}`** the board tries again after 6 hours.
- **After `401`, or `403` with any other text,** on a heartbeat or a diary upload, the board pauses and then calls `register` again. When that works it sends a heartbeat at once.
- **After `409` on `register`** the board looks only at the status code, never at the text.
- **After a network error, `429` or a `5xx`:** a pause of 60 seconds, doubled after each failure up to 30 minutes, with no random spread. The pause is shared by `register`, `log` and `heartbeat`. Any successful answer, and a restart of the board, set it back to 60 seconds.
- **`claim`, repeats (firmware 3.6.5 and newer).** After `429`, `502`, `503`, a network error or a timeout the board repeats `claim` by itself, with the same e-mail address, after 1, 2, 4, 8, 16 and then every 30 minutes (1, 2, 4, 8, 16, 30, 30, ...). This schedule is for `claim` only: the diary and the heartbeat go on as usual meanwhile. Firmware 3.6.4 does not have it: it does not repeat `claim` after `429` or `503`, and after a network error it uses the common pause described above and the `claim` request ends there.
- **`claim`, when the repeats stop or start again (firmware 3.6.5 and newer).** Any other answer (success, `409`, `400`, `422`, `403` and so on), "Unlink" on the board's page, or a restart of the board ends the repeats. Pressing "Link" sends the request at once and starts the schedule again from 1 minute.
- **`claim`, the heartbeat.** The board sends a heartbeat at once after a successful answer to `claim`. That is when the mail has been sent, not when the owner has finished the linking: the heartbeat then still answers `linked: false` with `claim_pending: true`. When a later heartbeat answers `linked: true`, the board does not send another heartbeat at once because of that.
- **What the board reads.** For an error answer to `claim` it decides by the status code alone: it reads neither the body nor `Retry-After`. For a `200` answer to `claim` it reads the body: it requires `"status":"email_sent"` and takes `email_masked` and `sent_at` from it. The present server sends only `status` in that answer (see the example above), so those two fields are not there. For `403` on any request it reads the `detail` text and compares it with `Not available`; on `claim` it also compares it with `Limit reached`, a text that older servers sent and the present server does not.

## Retries and time

- Heartbeat: about every 5 minutes. The server does not need the exact interval, but it shows a board as offline when no heartbeat comes for a longer time.
- Diary: upload when there are unsent records, in batches of up to 200, one after the other. Do not send them in a tight loop: pause a couple of seconds between batches.
- After a network error, a timeout, a `429` or a `5xx`: wait, then wait twice as long after every further failure. A schedule that works well is the one of our firmware (60 seconds, doubled up to 30 minutes). Go back to the normal rhythm after one success. If the answer has `Retry-After`, wait at least that long.
- Timeouts: most requests are answered in well under a second. Allow at least 15 seconds for a request, 30 for `claim` (it sends a mail) and more for the firmware file, which is over 1 MB on a weak Wi-Fi.
- A board without a clock must still work: records may have `utc` 0, and `time_trust` 0 tells the server so.

## Source code

The firmware of our boards is open source: <https://github.com/AndreySelivan/knot-worried-firmware>. What the record types, sources and data bytes of a diary record mean is described in [EVENT_TYPES.json](https://github.com/AndreySelivan/knot-worried-firmware/blob/main/docs/EVENT_TYPES.json) in that repository.
