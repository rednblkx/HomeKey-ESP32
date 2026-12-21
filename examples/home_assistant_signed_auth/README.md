# Experimental signed HomeKey MQTT authentication

This optional firmware feature (disabled by default) signs successful HomeKey
events using Ed25519 and a single-use challenge. The Home Assistant example
verifies them before emitting a local event for an existing lock integration.
It addresses a risk highlighted by the Home Assistant Mosquitto broker app's
[ACL enforcement regression (#5)](https://github.com/home-assistant/app-mosquitto/issues/5),
reported on app 7.0.1 with later reports on 7.1.3. It does not fix broker ACLs.

**Development preview:** Use a notification-only bench setup until the
acceptance checks and independent security review are complete. Do not use
this as the sole means of entry or assume it secures other MQTT command paths.

## 1. Build

Follow the upstream setup instructions for ESP-IDF, Bun and your reader.
In an ESP-IDF shell, select the correct chip target and enable
**Experimental signed MQTT authentication > Sign successful HomeKey MQTT
events (Ed25519)** in `idf.py menuconfig`, then run `idf.py build`.
Use a spare board for initial testing; follow upstream flashing instructions.

The [bench CI workflow](https://github.com/beedub85/HomeKey-ESP32/actions/workflows/signed-auth-esp32.yml)
tests the verifier and attempts builds for ESP32, C3, C6 and S3 with signing
enabled, plus a classic ESP32 build with signing disabled. Successful signed
classic ESP32 builds publish a ZIP containing factory, OTA and LittleFS images,
the commit ID and SHA-256 checksums. These are unencrypted test builds.
Factory images are not OTA images. Verify partition compatibility before
flashing deployed readers.

## 2. Pair and configure MQTT

1. Configure the reader and pair with Apple Home; verify a Home Key tap.
2. Configure the broker address, TLS port (usually 8883), unique MQTT
   credentials and trusted CA certificate. Keep Skip CN validation off.
   Use an address matching the broker certificate; never upload its private
   key. Require verified TLS and restrict broker access.
3. When MQTT connects, record the 64 hexadecimal characters from
   `Signing public key (pin via trusted console): ...` on the local serial
   console. Do not enroll a key received over MQTT.
4. Note the configured HomeKey topic (default:
   `<CLIENT_ID>/homekey/auth`). Use separate topics and signing keys per reader.
   Neither derived signed topic may overlap an existing configured MQTT topic.
   A conflicting configuration prevents MQTT from starting; correct it and reboot.

The reader generates its signing seed on first provisioning while connected
to Wi-Fi and stores it in NVS (`hk_signed`). An erased seed requires deliberate
re-enrollment. Unencrypted flash permits physical key extraction: investigate
protected NVS, flash encryption, secure boot and physical tamper protection
before deployment. Do not share seeds or expose the reader management UI
to the Internet.

## 3. Install the Home Assistant verifier

This is a **single-reader YAML custom integration**, not a HACS release.
Copy the entire `custom_components/homekey_signed_auth` directory here into
your Home Assistant configuration directory (on HA OS it will be
`/config/custom_components/homekey_signed_auth/`). Keep `__init__.py`,
`manifest.json` and `verifier.py` together. The verifier uses Home Assistant's existing MQTT and Python libraries; no separate daemon or extra integration requirements are declared.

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
immediately after a successful verification. The reader signs only successful Home Key authentication events.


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

Keep physical unlock actions disabled during development. The integration
installs no automation or physical lock action.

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

## Limits

A malicious broker can disrupt challenges or delay a genuine, unused signed
message within its 15-second validity window. A compromised reader, signing
key, firmware, Home Assistant instance or lock integration can defeat the
scheme. Trust all actors allowed to fire local HA events. This example is
single-reader and does not authenticate the existing GPIO/relay, web UI,
HomeKit or MQTT lock commands. Independently secure every actuation path.

## 6. Acceptance checklist

Run the isolated Python tests from this example directory:

```sh
python -m pip install cryptography
python -m unittest discover -s tests -v
```

- [ ] Build selected ESP32 target with option enabled and disabled.
- [ ] Verify no changes to ordinary authentication when option is disabled.
- [ ] Verify distinct MQTT topics preserve normal commands; conflicting signed
      topics prevent MQTT startup without unsigned authorization fallback.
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

## Validation status

Reported by [@beedub85](https://github.com/beedub85) using classic ESP32,
PN532, iPhone Home Key, Home Assistant OS and Mosquitto broker app 7.1.3.
The tested firmware was commit `6b7076c`, not the latest review branch.

- [CI run 50704128233](https://github.com/beedub85/HomeKey-ESP32/actions/runs/50704128233):
  nine verifier tests and classic ESP32 build passed.
- Signed authentication over validated TLS produced a local HA event.
  A stale replay produced no new event; a fresh tap worked afterward.
- The user confirmed physical eufy FamiLock unlock in a supervised test.
- [Review CI run 50802159378](https://github.com/beedub85/HomeKey-ESP32/actions/runs/50802159378):
  verifier tests passed; classic, C3 and S3 compiled but the workflow's
  post-build check failed. The signed C6 image exceeded the application
  partition by 2,016 bytes. A subsequent size reduction requires a successful
  C6 build before claiming compatibility.

Hardware validation on other targets, the complete live negative-test
checklist, secure key storage assessment and independent review are pending.
No production security or compatibility claim is made.
