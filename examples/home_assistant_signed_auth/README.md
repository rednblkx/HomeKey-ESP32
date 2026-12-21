# Experimental signed HomeKey MQTT authentication with Home Assistant

This example connects an Apple Home Key reader to an existing Home Assistant
lock entity (for example a eufy FamiLock already controllable through Home
Assistant). It does not modify the physical lock, implement Apple Home Key
inside the lock, or require LEDs. The firmware option is off by default.

**Development preview. Do not connect to an occupied home's door unlock
automation until the complete build, hardware tests and independent security
review are complete.** A successful Wallet animation does not prove that the
physical lock moved. Always maintain a separate way to enter your home.

## Architecture

```text
iPhone / Apple Watch -> PN532 -> ESP32 HomeKey authentication
                                 | Ed25519 signature
                                MQTT (verified TLS)
                                 |
                        Home Assistant verifier
                        checks signature + freshness + allowlist
                                 |
                          local HA event
                                 |
                          optional automation -> existing lock integration
```

The base firmware publishes ordinary MQTT JSON after NFC authentication.
An MQTT message by itself does not prove the physical reader sent it. Broker
authentication and correctly enforced per-topic ACLs are important, but this
example adds a second, independent check before acting on HomeKey events.
It does not repair broker authorization, protect other MQTT-controlled devices,
or authenticate arbitrary lock-state or command messages.

### Why this feature was proposed

The Home Assistant Mosquitto broker app's [issue #5: ACL enforcement
regression](https://github.com/home-assistant/app-mosquitto/issues/5) was
reported after upgrading from 6.5.2 to 7.0.1. Follow-up reports describe
unexpected access outside configured topic permissions on 7.1.2 and 7.1.3.
As of December 21, 2026, the issue is open. This concerns the Home Assistant
broker app configuration, not all Mosquitto deployments. The issue is
particularly relevant when a raw MQTT message could actuate a door lock.

The contribution originated with [@beedub85](https://github.com/beedub85)'s
ESP32/PN532, eufy FamiLock and Home Assistant integration. Thank you to
@beedub85 for the project motivation, contribution and real hardware validation. The signed channel
is intended as defense in depth: even when topic ACLs cannot be relied on,
the example verifier requires a valid signature from the pinned reader and
a fresh, single-use challenge. It is not a workaround that restores ACL
enforcement. Continue to restrict broker access and verify that a supported
broker enforces permissions. Avoid any unsigned unlock path.

## Hardware and prerequisites

- ESP32 supported by the upstream project, PN532 in SPI mode and USB data cable.
  Follow the [upstream setup guide](../../docs/content/setup.md) and board
  manufacturer's pinout. For a classic ESP32, a typical SPI connection is
  SCK GPIO18, MISO GPIO19, MOSI GPIO23, SS GPIO5 (a strapping pin).
  Prefer a suitable non-strapping output for SS (e.g. GPIO27 on a classic
  DevKit if unused) and set the matching pin in the web UI. Disconnect power
  before wiring; match the module's voltage and logic-level requirements,
  and use a common ground. PN532 variants have different mode selectors.
- Home Assistant with an operational MQTT integration and broker, a working
  HomeKit pairing/Wallet Home Key, and an existing controllable lock entity.
- A trusted LAN, unique MQTT credentials, verified MQTT TLS, and a restricted
  reader management interface. Never expose the broker or reader web UI to
  the Internet. Prefer a separate, restricted broker account for the reader.
- Access to the reader via local serial console for trustworthy key enrollment.
- A spare ESP32 or isolated bench environment for initial evaluation.

## 1. Build the experimental firmware

### Download a GitHub Actions bench build (classic ESP32)

The [experimental build workflow](https://github.com/beedub85/HomeKey-ESP32/actions/workflows/signed-auth-esp32.yml)
runs on changes to the feature branch and tests the Python verifier before
compiling the four supported ESP32 targets with signed authentication enabled
and a classic ESP32 build with it disabled. Only the signed classic ESP32
bench artifact is published. Compile checks are not hardware validation. If Actions
is disabled on a new fork, enable it in the repository Actions tab. A
manual dispatch is only available once the workflow is on the default branch;
subsequent pushes to the feature branch trigger it automatically when Actions
is enabled.

After a successful run, download the **esp32-signed-homekey-bench-firmware**
artifact ZIP. It contains the full factory image, the application-only OTA
image, LittleFS image, commit identifier, and SHA-256 checksums. All are
**unencrypted development builds**; they are not production releases.
Use the factory image only on an isolated compatible classic ESP32
(spare board preferred), not as an OTA upload. Do not install the OTA
image over an existing release until compatibility has been verified.
The artifact is retained for 30 days. A green workflow verifies compilation
and unit tests, not real-world authorization or physical lock safety.

### Build locally

Use the upstream toolchain and matching chip target. The upstream CI at the
time of this example uses ESP-IDF 5.5.5. Install ESP-IDF and Bun as needed for
the web UI. In an ESP-IDF shell:

```sh
git clone --recursive https://github.com/beedub85/HomeKey-ESP32.git
cd HomeKey-ESP32
git checkout feature/signed-mqtt-auth-review
git submodule update --init --recursive
idf.py set-target esp32
idf.py menuconfig
```

Under **Experimental signed MQTT authentication**, enable **Sign successful
HomeKey MQTT events (Ed25519)**, save and exit. Build:

```sh
idf.py build
```

For a *spare* classic ESP32, replace the port with your actual serial port
(e.g. COM5 on Windows or /dev/ttyUSB0 on Linux):

```sh
idf.py -p COM5 flash monitor
```

This is not an OTA binary for an already deployed v0.9 device; upstream
partition layouts and configuration may differ. Do not flash the wrong
chip target or factory/OTA image. Back up existing settings and keep a
working access method before changing a deployed reader. See the upstream
[update instructions](../../docs/content/updates.md).

### Protecting the private signing key

The device stores a randomly generated 32-byte Ed25519 seed in its default
NVS namespace `hk_signed`. The public key is derived from that seed. The
seed is not published and is never printed by this feature. First provisioning
requires a connected Wi-Fi station so the ESP32 hardware RNG has an entropy
source; once provisioned, Ethernet can read the stored key. See
[ESP-IDF RNG guidance](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/system/random.html).

Unencrypted flash is suitable only for isolated development. A person
with physical access to the board may extract the signing seed and other
credentials. For a production assessment use the upstream encrypted build
variant and protected NVS, with appropriate physical tamper protection and
secure boot/OTA controls. Flash encryption alone does not establish firmware
authenticity. The upstream release encryption settings can permanently
restrict serial recovery; read upstream instructions and understand the
eFuse consequences before applying them. This feature does not enable
encryption or secure boot automatically.

If NVS cannot be read or committed, the reader does not sign. If the seed is
erased, a new key is generated on the next verified MQTT connection over
Wi-Fi. Never automatically enroll a replacement key: disable the automation,
investigate the change, then deliberately enroll the new public key through
the trusted console. Never copy the signing seed between readers.

## 2. Set up Wi-Fi, HomeKit and TLS MQTT

1. Use the reader setup portal to join your network, configure PN532 SPI pins,
   and choose a unique HomeKit setup code and AP password. Leave optional
   GPIO outputs/LEDs unused if you have no external relay or indicator.
2. Pair the reader directly in Apple Home and confirm the Home Key appears
   in Wallet. A successful local authentication is required for signing.
3. In the MQTT settings, use your actual broker hostname or IP, TLS port
   (typically 8883), and a unique reader username/password. Under SSL/TLS,
   enable TLS and upload the trusted broker CA certificate in PEM format.
   Use the hostname or IP listed in the broker certificate's SAN. Do not
   enable Skip CN validation. Client certificates are optional unless the
   broker requires mutual TLS. Store server private keys securely; do not
   upload a CA or server **private** key to the reader.
4. For a local certificate authority, create and protect a CA, issue a broker
   certificate containing its LAN DNS name or IP SAN, configure Mosquitto
   with the server certificate and its matching private key, and upload only
   the CA certificate to the ESP32. Use the broker's own documented TLS
   configuration; a TCP port test alone does not validate a certificate.
5. Verify that the reader reports MQTT connected. Check the serial monitor
   for `Signing public key (pin via trusted console): ...`. Record the 64
   lowercase hex characters from the trusted console, not from MQTT.
6. In MQTT > Topics, note the configured **HomeKey authentication topic**.
   Upstream defaults to `<CLIENT_ID>/homekey/auth`; the signed example uses
   that exact topic with `/signed` and `/signed/challenge` appended.

Use distinct topics and signing keys per reader. MQTT broker ACLs should
allow the reader to subscribe only to its challenge topic and publish to
its own signed topic (plus separate permissions needed for other upstream
features), while the verifier publishes challenges and reads signed events.
Verify ACL enforcement against a separate, unprivileged test account rather
than assuming configuration implies enforcement. TLS encrypts the transport
but does not stop an authorized broker client from publishing a forged
unsigned message.

## 3. Install the Home Assistant verifier

This is a **single-reader YAML custom integration**, not a HACS release.
Copy the entire `custom_components/homekey_signed_auth` directory here into
your Home Assistant configuration directory (on HA OS it will be
`/config/custom_components/homekey_signed_auth/`). Keep `__init__.py`,
`manifest.json` and `verifier.py` together. The verifier uses the
`cryptography` library supplied by Home Assistant Core, not a second daemon.

Add the following to `configuration.yaml` (replace every placeholder; do
not use shared public examples as real credentials):

```yaml
homekey_signed_auth:
  auth_topic: "EXAMPLE_CLIENT/homekey/auth"
  public_key: "REPLACE_WITH_64_LOWERCASE_HEX_CHARACTERS"
  reader_id: "REPLACE_WITH_16_LOWERCASE_HEX_CHARACTERS"
  authorized:
    - issuer_id: "REPLACE_WITH_16_LOWERCASE_HEX_CHARACTERS"
      endpoint_id: "REPLACE_WITH_12_LOWERCASE_HEX_CHARACTERS"
```

Reader and issuer IDs are 8 bytes and endpoint IDs 6 bytes in the tested
upstream protocol shape. Enter them in lowercase (ordinary upstream JSON
uses uppercase). Obtain these identifiers from a known local tap on the
paired reader, not from a random message or remote source. For first
enrollment on an isolated bench, use a notification-only or MQTT listener
and the trusted device logs; an existing reader's identifiers may change
after re-pairing. Add a separate issuer/endpoint pair for each authorized
device. Do not wildcard the allowlist.

Check configuration and restart Home Assistant. Review System logs for
setup errors. With the verifier running, MQTT should carry a 64-character
challenge every two seconds. The verifier rotates it after 15 seconds or
immediately after a successful verification. The reader never signs an
unsuccessful Home Key tap or ordinary NFC tag.

## 4. Test without a physical unlock

In Home Assistant, open Developer Tools > Events and listen for
`homekey_signed_auth`. Tap the reader using your enrolled iPhone or Watch.
A valid event contains the verified reader, issuer and endpoint IDs. The
local event is the only input to the example automation:

```yaml
alias: HomeKey - signed authorization bench test
triggers:
  - trigger: event
    event_type: homekey_signed_auth
actions:
  - action: persistent_notification.create
    data:
      title: HomeKey bench test
      message: Verified HomeKey authorization.
mode: single
```

Do not use discovery lock-state changes, raw MQTT messages, generic NFC
UIDs or `homekey: true` as parallel unlock triggers. Disable/remove every
old automation that can unlock from an unsigned or unverified MQTT event.

Only after the full acceptance checklist and security review, an operator
may choose to replace the notification with an explicit lock action using
their own already-tested Home Assistant lock entity (never a binary sensor).
Use Home Assistant's normal lock service permissions and retain the lock's
native auto-lock behavior if desired. During supervised testing keep the
door open and use a non-critical test lock. No automatic unlock automation is
installed by this integration.

## 5. Wire protocol v1

Given the configured base topic T:

| Topic | Direction | Payload | QoS / retain |
| --- | --- | --- | --- |
| T/signed/challenge | HA -> reader | 32 random bytes rendered as 64 lowercase hex characters | 0 / false |
| T/signed | reader -> HA | JSON envelope outlined below | 0 / false |

The Ed25519 signature is computed over this exact ASCII message (LF between
lines, no trailing LF):

```text
HomeKey-ESP32 signed-auth v1
<challenge>
<readerId>
<issuerId>
<endpointId>
```

JSON fields are exactly `challenge`, `readerId`, `issuerId`,
`endpointId`, and `signature`. The signature is a 64-byte detached Ed25519
signature represented by 128 lowercase hex characters. The signed topic
and the pinned reader-specific public key bind the envelope to the
configured verifier. The verifier rejects malformed envelopes, additional
or duplicated keys, deliveries marked retained by MQTT, expired/unknown challenges,
unauthorized issuer/endpoint pairs, wrong readers and invalid signatures.
The MQTT retain flag describes delivery, not necessarily the publishing client's
original retain setting; freshness and single-use verification remain mandatory.
A challenge is consumed before creating a local event, and a restart
generates a new random challenge; no synchronized clocks are needed.

Successful signed mode deliberately replaces the unsigned HomeKey
authentication message. If TLS, key storage or a current challenge is
unavailable, no unsigned success fallback occurs. The optional ordinary
NFC tag reporting and other MQTT paths remain as upstream.

### Limits and threat model

This is application-level origin and freshness checking, not an end-to-end
security audit. Anyone able to publish MQTT may disrupt operation by
interfering with challenges or dropping/delaying messages. A legitimate
signature intercepted and delayed may still be accepted during its
15-second outstanding challenge window if not previously consumed.
A malicious broker cannot create a new valid signature without the key,
but can deny service. A compromised reader, firmware, private key,
Home Assistant instance/admin or lock API can defeat these protections.
Home Assistant users/integrations able to fire local events must be trusted.
The example covers one reader/verifier; do not share its signing seed or
run multiple verifiers with competing challenges. It does not protect the
upstream physical GPIO/relay, web UI, HomeKit lock state, or unsigned
MQTT command paths. Disable or independently secure all such paths before
considering door control. Maintain physical fallback access.

## 6. Acceptance checklist and troubleshooting

Run the isolated Python tests from this example directory:

```sh
python -m pip install cryptography
python -m unittest discover -s tests -v
```

- [ ] Build selected ESP32 target with option enabled and disabled.
- [ ] Verify no changes to ordinary authentication when option is disabled.
- [ ] Verify key persisted across reboot; no new key on each reconnect.
- [ ] Verify TLS and CA validation, refusal with incorrect CA/hostname.
- [ ] Valid enrolled phone and watch each produce one local event on tap.
- [ ] Ordinary NFC card and failed Home Key tap produce no verified event.
- [ ] Test replay, tampered signatures, wrong key/reader/device, malformed
      and retained messages on an isolated notification-only installation.
- [ ] Restart HA and reader, reconnect MQTT, test lack of network or broker.
- [ ] Verify missing key/challenge, expired challenge, failed NVS, and no
      legacy fallback; wrong or changed enrolled key must fail closed.
- [ ] Confirm private key and credentials are never logged or published.
- [ ] Independent review of all other paths that can actuate the real lock.
- [ ] Supervised bench lock test and verification of actual lock state.

If MQTT is disconnected, check broker logs, IP/DNS, port, credentials and
CA/SAN before changing the TLS settings. If messages never arrive, check
the exact base topic, discovery is not required. If signatures arrive but
no local event is emitted, check lowercase IDs, pinned public key, expected
challenge, expiry and allowlist. If taps fail during reconnect, wait for
the next challenge. Do not disable validation or add a raw MQTT fallback.

## Status and observed hardware results

Hardware validation reported by [@beedub85](https://github.com/beedub85)
on December 20, 2026 (local time in Canada), using the unencrypted classic
ESP32 build from commit `6b7076c`, PN532 over SPI, iPhone Home Key,
Home Assistant OS and the Mosquitto broker app 7.1.3. The existing eufy
FamiLock was controlled via its Home Assistant lock entity, without any
GPIO relay or external LEDs.

| Check | Evidence / result |
| --- | --- |
| Python verifier suite | 9 tests passed in [CI run 50704128233](https://github.com/beedub85/HomeKey-ESP32/actions/runs/50704128233) |
| Classic ESP32 signed build | Compiled successfully in the same CI run |
| Firmware and LittleFS OTA from v0.9 | Booted on the tested board; not a general compatibility guarantee |
| PN532 and existing Home Key pairing | Reader detected; enrolled iPhone authenticated |
| MQTT TLS | Connected with full certificate validation and a configured CA |
| Trusted reader enrollment | Local serial public key pinned in private HA configuration |
| Real signed event | HA emitted a verified `homekey_signed_auth` event |
| Expired signed message replay | No additional verified event observed |
| Fresh tap after stale replay | A new verified event appeared |
| Physical lock | Operator confirmed the eufy FamiLock unlocked during a supervised test |

The automated tests also cover immediate duplicate rejection, expiry,
verifier restart, invalid signatures, wrong keys/identifiers, flagged
retained messages and malformed payloads. These are isolated verifier tests;
not all of these cases have yet been exercised on the live MQTT/HA path.
The original unsigned unlock automation was disabled before the supervised
physical test. The public example contains no household-specific enrollment
identifiers, keys, network addresses or HA entity IDs.

Still pending: full live negative tests, reconnect and restart validation,
results of regression builds and hardware tests on other targets, secure
key storage assessment, review of every alternate actuation path, and
independent security review. The successful test demonstrates functional
feasibility only. Do not enable unattended door control on this basis.
This is a contribution for discussion and review, not an Apple-certified
product or a replacement for a commercial certified lock.
