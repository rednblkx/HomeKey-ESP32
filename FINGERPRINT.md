# Fingerprint reader (GROW R503 / R307) — extension

Adds a UART fingerprint reader next to the NFC reader. A matching finger unlocks exactly like an accepted keypad code.
**Status: experimental. The firmware changes were NOT compiled with ESP-IDF and NOT tested on hardware.** Only the pure C++ parts have host tests: `GrowProtocol.hpp` (`test_host/grow_test.cpp`) and `PeopleModel.hpp` (`test_host/people_test.cpp`). The web UI builds with bun (`cd data && bun install && bun run build`). Expect compile fixes on first build; issues and PRs welcome.

## Wiring (UART2)
| R503 wire | Function | ESP pin (default) |
|---|---|---|
| red | VCC | 3V3 |
| black | GND | GND |
| yellow | sensor TX | `fingerprintRxPin` = GPIO39 |
| green | sensor RX | `fingerprintTxPin` = GPIO16 |
| white | touch power | 3V3 |

Check the wire colours against your module's datasheet first.

## Settings (misc config)
`fingerprintEnabled` (default false), `fingerprintTxPin`, `fingerprintRxPin`, `fingerprintEnrollPin` (default 34 = Olimex BUT1, 255 = none).
GPIO16 is on the firmware's strapping list: enable "Override strapping pins restriction" or pick another pin.
There is no WebUI page for these fields yet; set them through the config API / JSON.

## Enrolling
Physical access only: **short press** the enroll button, place the finger, lift, place it again (LED purple, then blue flashing = stored, red = failed).
**Hold 10 s** = delete all fingerprints. After 5 unknown fingers in a row scanning pauses for 30 s.

## People (web UI page "Personen")
Groups credentials by person: each person has named fingers, NFC tags and Home Key devices.
- Add, rename, block/unblock and delete people; deleting a person also deletes their fingers from the sensor.
- Enroll a finger, learn an NFC tag (hold it to the reader within 30 s) or a Home Key iPhone for a chosen person; rename or delete single entries.
- Fingers already in the sensor show up under "Nicht zugeordnet" (unassigned) and keep working. Entries deleted on the sensor are pruned automatically.
- A blocked person (or finger) no longer unlocks. NFC tags can unlock only if "Oeffnen erlauben" is set; new tags start **off** because a UID can be cloned. Home Key assignment is attribution only; revoke Home Key access in Apple Home.
- On every known credential an `EventPersonAccess` (person, method, label, allowed) is published on `PEOPLE_EVENT` and logged.
- **Security:** enrolling/deleting through the web UI works only when web authentication is enabled (misc config `webAuthEnabled`); otherwise the page is read-only. Anyone who can enroll a finger owns a key to the door. The physical enroll button stays as emergency path.
- API: `GET /people` (state), `POST /people` with `{"action": ...}` (add_person, rename_person, set_enabled, delete_person, learn_finger, learn_tag, learn_homekey, cancel_learn, rename_credential, set_can_unlock, delete_credential, add_tag, delete_all_fingers). Data lives in NVS namespace `people`.

## Case
`hardware/case/` has a parametric Fusion 360 build script and STLs for a wall box holding an Intellinet 561266 PoE extender, an Olimex ESP32-POE-ISO, an R503 and a PN7161 antenna (outer 152 x 192 x 45 mm). Dimensions of the R503 and the Olimex height are assumptions: measure your parts before printing.

## Build
`idf.py build` (ESP-IDF >= 5.5). Host tests: `cd test_host && c++ -std=c++20 -I../main/include grow_test.cpp -o grow_test && ./grow_test` (same for `people_test.cpp`).
