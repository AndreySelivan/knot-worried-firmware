# Security

## Reporting a vulnerability

Please report security problems privately through the contact form at <https://boat.selivanoff.com/contact>, with
**security** as the subject. Do not open a public GitHub issue for them. Useful to include: firmware version (Status
screen or the first serial lines), what you did, what happened, and whether it needs physical access, the local
network, or only the internet.

This is a small project maintained in spare time: reports are answered on a best-effort basis, without a promised
response time and without a bug bounty. Fixes are released as new firmware versions; please give a reasonable time
for a fix before publishing details.

## Supported versions

| Version | Fixes |
|---|---|
| latest release (3.5.10) | yes |
| older releases | no: update to the latest release (official boards can update over the network or from <https://boat.selivanoff.com/downloads>) |

## Fixed

- **Cross-site requests and DNS rebinding (fixed in 3.5.9).** Before 3.5.9 the API accepted ordinary form posts from
  any web page opened in a browser on the same network (for example a factory reset), and a host name pointing to the
  unit's address gave another site full access. Since 3.5.9 every request that changes state (all `POST` requests,
  the firmware upload, the Wi-Fi scan) is accepted only when the `Host` header is the address the request came to,
  any `Origin` header names that same address, and the page's own header `X-YM-Page: 1` is present; otherwise the unit
  answers 403. The unit never answers `OPTIONS` preflight requests with CORS headers, so other sites cannot add that
  header. Scripts that call the API need `-H 'X-YM-Page: 1'` and the unit's IP address.

## Known limitations

These are known properties of the current design, not bugs to report. Keep them in mind when you install a unit.

**Local access (access point and boat network)**

- **Open access point at first start.** Without saved Wi-Fi networks (first start, after a factory reset) the unit
  starts an open (no password) access point `YachtMonitor-XXXX`. It also stays on while the unit is not connected to a
  boat network, and a short press of BOOT turns it on. Anyone in range can join it while it is on. Set an access
  point password (WPA2, 8–63 characters) on the Wi-Fi networks screen.
- **No password on the unit's page and API by default** (there is no login at all). Anyone who can reach the unit
  (on its access point or on the boat network) can see the readings and the log, add or delete Wi-Fi networks, change
  the access point password, sensor settings and time, switch sending to the server off, clear the log, unlink the
  unit, start a factory reset and upload a signed update (from the unit's page or with a script that sends the
  page header). The confirmation words (`CLEAR`, `RESET`, `UNLINK`) only
  prevent mistakes; they are not protection.
- **Plain HTTP.** The local page has no TLS. Wi-Fi passwords typed on the page cross the network unencrypted, which
  matters most on the open access point. Set an access point password before entering network passwords, or enter them
  on a trusted boat network.
- **Reading is not protected against other web sites.** Requests that only read (status, readings, the log and its CSV,
  saved network names, the masked link e-mail) are answered whatever the `Host` header says, so a malicious web page
  using DNS rebinding could read them while a browser on the same network has it open. They cannot change anything
  (see "Fixed" below).
- **Changes only by IP address.** The unit has no mDNS or host name of its own: settings can be changed only when the
  page is opened by the unit's IP address (a name given by the router is refused).
- **Linking by e-mail from the local network.** Anyone who can reach the page can ask the server to link an unlinked
  unit to their e-mail address (the link is completed only from that mailbox; a unit already linked to another account
  is refused by the server).
- **Captive portal:** for clients of the access point the unit answers every DNS name with its own address.
- **No rate limiting.** The web server handles one request at a time; a flood of requests from the local network can
  make the page unresponsive (monitoring and logging run in other tasks).
- **USB serial console without authentication.** With a USB cable anyone can run the release serial commands,
  including `factoryreset`. Prototype builds (`YM_PROTOTYPE=1`) add many more commands (Wi-Fi, time, sensors,
  simulation) and must not be installed on a unit in service.

**Updates**

- **Updates are protected only by the signature.** A file is accepted only with a valid ECDSA P-256 signature from a
  key built into the firmware, a version higher than the installed one and a matching SHA-256 of the image. There is **no secure boot
  and no flash encryption**, and no anti-rollback in eFuses: anyone with physical (USB) access can install any firmware,
  including an older or modified one.
- Anyone with a signing key trusted by the firmware can install code on every unit that trusts it: the release key
  is kept offline and encrypted (`docs/KEYS.md`). A downgrade is possible only with a file signed with the downgrade
  flag.
- An update from the server is downloaded only over HTTPS from the same server, and still has to pass the signature
  check; the server cannot make the unit install an unsigned or differently signed file.

**Data on the unit and the server connection**

- **Secrets are stored unencrypted in flash** (separate `nvs_sec` partition, not encrypted): Wi-Fi passwords, the
  access point password and the random device key used to authenticate to the server. Someone with physical access
  can read them; a copied device key lets its holder pose as that unit to the server. A factory reset erases the
  Wi-Fi and access point passwords but keeps the device key; a full flash erase removes it.
- The server connection uses TLS with the certificate checked against the CA bundle of the Arduino-ESP32 core (any
  public certificate authority; no certificate pinning). Checking cannot be switched off.
- The unit contacts `boat.selivanoff.com` (log, heartbeat with readings, updates) and `pool.ntp.org` (time). Sending
  to the server can be switched off on the Cloud screen.
- Watchdog, self-test and automatic rollback protect availability against crashes of a new version, not against an
  attacker with local or physical access.
