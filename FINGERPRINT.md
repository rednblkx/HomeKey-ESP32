# Fingerprint reader (GROW R503 / R307) — extension

Adds a UART fingerprint reader next to the NFC reader. A matching finger unlocks exactly like an accepted keypad code.
**Status: experimental. The firmware compiles with ESP-IDF 5.5.7 for `esp32` (the ESP32 target was built, no other target), but it has NOT been tested on hardware.** Only the pure C++ parts have host tests: `GrowProtocol.hpp` (`test_host/grow_test.cpp`) and `PeopleModel.hpp` (`test_host/people_test.cpp`). The web UI builds with bun (`cd data && bun install && bun run build`). Issues and PRs welcome.

## Wiring (UART2)
| R503 wire | Function | ESP pin (default) |
|---|---|---|
| red | VCC | 3V3 |
| black | GND | GND |
| yellow | sensor TX | `fingerprintRxPin` = GPIO35 |
| green | sensor RX | `fingerprintTxPin` = GPIO4 |
| white | touch power | 3V3 |

Check the wire colours against your module's datasheet first.

## Settings (misc config)
`fingerprintEnabled` (default false), `fingerprintTxPin`, `fingerprintRxPin`, `fingerprintEnrollPin` (default 34 = Olimex BUT1, 255 = none).
Web UI: Misc > "Keypad / Finger". The device reboots after saving.

### Suggested pins on the Olimex ESP32-POE-ISO (from the Rev. M to O board files, not tested on hardware)
| Signal | GPIO | Note |
|---|---|---|
| NFC SCK / MOSI / SS / VEN | 14 / 13 / 32 / 33 | 14 also goes to the SD slot: leave it empty |
| NFC MISO | 36 | 10k pull-up on the board |
| NFC IRQ | 39 | 47k/100k divider to 5 V, driven by the PN7161 |
| Fingerprint RX | 35 | 470k divider + 1 nF: fine for 57600 baud, **not** for SPI MISO |
| Fingerprint TX | 4 | UEXT pin 3, no pull resistors on the board |
| Enroll button | 34 | BUT1, 10k pull-up on the board |

**Board revision:** use Rev. M or newer with the WROOM module. On Rev. L a fitted 10 ohm resistor (R42) ties GPIO33 (NFC VEN) to GPIO16, and the WROVER module may use GPIO16 for its PSRAM.

PN7161 power: VDD to 3.3 V, **VANT to 5 V**. The firmware configures the module for a 5 V RF supply.
A finger only unlocks, a Home Key tap toggles. If the lock state is not fed back (for example a lock driven through Home Assistant), enable "Always Unlock", otherwise a tap after a finger may lock the door.

## Enrolling
Physical access only: **short press** the enroll button, place the finger, lift, place it again (LED purple, then blue flashing = stored, red = failed).
A finger enrolled with the button is never assigned to a person: it stays blocked until you assign it in the web UI.
One touch counts once: lift the finger before the next access.
**Hold 10 s** = delete all fingerprints (and their assignments). After 5 unknown fingers in a row scanning pauses for 30 s.

## People (web UI page "Personen")
Groups credentials by person: each person has named fingers, NFC tags and Home Key devices.
- Add, rename, block/unblock and delete people; deleting a person also deletes their fingers from the sensor.
- Enroll a finger, learn an NFC tag (hold it to the reader within 30 s) or a Home Key iPhone for a chosen person; rename or delete single entries.
- Fingers already in the sensor show up under "Nicht zugeordnet" (unassigned, blocked) until you move them to a person ("Zuordnen"). Entries deleted on the sensor are pruned automatically.
- A blocked person (or finger) no longer unlocks. NFC tags can unlock only if "Oeffnen erlauben" is set; new tags start **off** because a UID can be cloned. **Strict:** fingers, tags and Home Key devices unlock only when assigned to an enabled person. A Home Key iPhone that is not assigned is denied: after updating, assign it once ("Home Key", hold the iPhone to the reader). The learning tap does not move the lock.
- On every known credential an `EventPersonAccess` (person, method, label, allowed, opens) is published on `PEOPLE_EVENT` and logged. It is also published over MQTT to `<auth topic>/person` as `{"person","method","label","allowed","opens"}`, so Home Assistant can react per person (open a door station, unlock another lock). Open something only when `opens` is true: `allowed` is also true for a Home Key tap that locks.
- **Security:** the page works only when web authentication is enabled **and** the default password was changed; otherwise it shows nothing and changes nothing. Do this first: while web authentication is off, anyone on the network can change the device settings and could set a password of their own. Also change the OTA password: the default `homespan-ota` is public and allows new firmware over the network. Without HTTPS the login travels unencrypted. Anyone who can enroll a finger owns a key to the door.
- **Sensor swap:** the sensor only reports a slot number, so a swapped sensor could claim any slot. On first start the firmware stores a random token in the sensor's notepad and checks it on every connect and before every match counts. A different sensor is blocked until you press "Koppeln" on the page, which drops all finger assignments. This stops a plain swap, not somebody who taps the wires of the original sensor and copies the token. Protect the box against opening.
- If the sensor is missing or drops out, the firmware keeps trying to reconnect (every 10 s).
- API: `GET /people_data` (state), `POST /people_data` (`Content-Type: application/json`) with `{"action": ...}` (add_person, rename_person, set_enabled, delete_person, learn_finger, learn_tag, learn_homekey, cancel_learn, pair_sensor, rename_credential, move_credential, set_can_unlock, delete_credential, add_tag, delete_all_fingers). Data lives in NVS namespace `people`.

## Case
`hardware/case/Gehaeuse_v3.pipe` (source for the Bob modeller) and two STLs: a wall box (print in ASA, lid face down) for an Intellinet 561266 PoE extender, an Olimex ESP32-POE-ISO, an R503 and a PN7161 MINI. Outer 170 x 245 x 45 mm.
- Fingerprint bore 25.6 mm (M25 thread) centred in the lid, NFC antenna pocket to its right (1.6 mm skin), holder for the NFC board on the left.
- Two M25 cable gland holes in the bottom wall; use glands with a split seal so the RJ45 plug passes.
- Wall screws inside the box, optional bay for a Seeed XIAO.
- Checked for collisions with dummy parts only. Not weatherproof: no gasket at the lid or the sensor. Outdoors use tamper-proof screws and seal the joints; the box holds the network cable, the enroll button and the sensor wires. The PoE extender is rated -10 to 45 °C.
- Measure the sensor thread and the switch ports before printing.

## Web partition size
The 128 KB web partition (`with_ota.csv`, unchanged) is nearly full: littlefs needs whole 4 KB blocks. With the extra page the zlib output is one block too big. `data/scripts/zopfli.mjs` runs after `vite build` and repacks the `.gz` files with Zopfli (about 4% smaller, same content and features). Zopfli comes with `bun install` (`@gfx/zopfli`), nothing else to install.

## Build
`idf.py build` (ESP-IDF >= 5.5). Host tests: `cd test_host && c++ -std=c++20 -I../main/include grow_test.cpp -o grow_test && ./grow_test` (same for `people_test.cpp`).
