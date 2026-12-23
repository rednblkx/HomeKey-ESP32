# Fingerprint reader (GROW R503 / R307) — extension

Adds a UART fingerprint reader next to the NFC reader. A matching finger unlocks exactly like an accepted keypad code.
**Status: experimental. The firmware compiles with ESP-IDF 5.5.7 for `esp32` (the ESP32 target was built, no other target), but it has NOT been tested on hardware.** Only the pure C++ parts have host tests: `GrowProtocol.hpp` (`test_host/grow_test.cpp`), `PeopleModel.hpp` (`test_host/people_test.cpp`) and `SameOrigin.hpp` (`test_host/origin_test.cpp`). The web UI builds with bun (`cd data && bun install && bun run build`). Issues and PRs welcome.

## Wiring on the Olimex ESP32-POE-ISO
Pin numbers come from the board files of Rev. M to O and the module makers' documents. **Not tested on hardware yet:** check every wire before you switch on.

**Board:** Rev. M or newer with the WROOM module. On Rev. L a fitted 10 ohm resistor (R42) ties GPIO33 (NFC VEN) to GPIO16, and the WROVER module may use GPIO16 for its PSRAM.
The rows **EXT1 and EXT2 come without pin headers**: solder two 10-pin headers (2.54 mm) first.
Look at the component side with the network socket at the bottom: EXT1 is on the left, EXT2 on the right (the side of BUT1). **Pin 1 is the upper end, farthest from the network socket**, with a square pad; "+5V" is printed next to EXT1 pin 1. Never plug or unplug wires while the board has power.

### NFC reader (PN7161 MINI, SPI version)
| Module pin | Board pin | GPIO | Field in the web UI |
|---|---|---|---|
| VDD | EXT1 pin 2 (3.3 V) | | |
| VANT | EXT1 pin 1 (5 V) | | |
| GND | EXT1 pin 3 | | |
| SS / NSS | EXT2 pin 6 | 32 | SS Pin |
| SCK | EXT2 pin 9 | 14 | SCK Pin |
| MISO | **EXT2 pin 2** | 36 | MISO Pin |
| MOSI | EXT2 pin 10 | 13 | MOSI Pin |
| IRQ | EXT2 pin 1 | 39 | IRQ Pin |
| VEN | EXT2 pin 5 | 33 | VEN Pin |

- **VDD never gets 5 V**, that destroys the module. **VANT needs 5 V**: the firmware configures a 5 V RF supply.
- **Do not take MISO from the UEXT connector.** UEXT pin 4 is also labelled GPIO36 (U1RXD), but it sits behind a diode, which is too slow for the 4 MHz SPI clock.
- Leave the SD card slot empty, it shares GPIO14. Leave DWL unconnected.
- The general table in `docs/content/setup.md` (GPIO18, 19, 23) does **not** fit this board: those pins belong to Ethernet.

### Fingerprint sensor (R503)
| Sensor pin (usual wire) | Function | Board pin | GPIO | Field in the web UI |
|---|---|---|---|---|
| 1 (red) | VCC | UEXT pin 1 (3.3 V) | | |
| 6 (white) | touch power | UEXT pin 1 (3.3 V) | | |
| 2 (black) | GND | UEXT pin 2 | | |
| 3 (yellow) | sensor TX | EXT2 pin 3 | 35 | ESP RX Pin |
| 4 (green) | sensor RX | UEXT pin 3 | 4 | ESP TX Pin |
| 5 (blue) | touch signal | not connected | | |

The pin numbers come from the R503 manual. Wire colours differ between suppliers: go by the pin numbers. The enroll button is BUT1 on the board (GPIO34).
GPIO35 has a 470k divider and 1 nF on the board: fine for this sensor, **not** for SPI.

## First setup
There is no ready-made download with the fingerprint reader yet. The releases linked in `docs/content/setup.md` are the original project **without** it, so build the image yourself.
1. **Build** (needs [ESP-IDF 5.5](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32/get-started/) and [bun](https://bun.sh)): `git clone --recursive`, then `idf.py build` and `idf.py merge-bin` in the project folder. The result is `build/merged-binary.bin`: firmware and web interface in one file.
2. **Flash** that file to address `0x0` over USB (`docs/content/setup.md`, chapter 3), with the network cable unplugged. This is for a new board: it also overwrites the settings.
3. **Join the Wi-Fi** `HK_xxxxxxxx` (password `HomeKey$123$`) and open `http://192.168.4.1`. Write down the eight characters after `HK_`, you need them in step 5.
4. On the setup page, before you save:
   - Tab "WiFi & HomeKit": leave the Wi-Fi network empty. Enter your own **"AP New Password"** (8 to 63 characters) and your own HomeKit setup code. The password `HomeKey$123$` is public, and the normal web interface has no field to change it later.
   - Tab "Hardware": reader type PN7161 and the six NFC pins from the table. Enable Ethernet, preset "Olimex ESP32-POE".
   - Save. "No IP address" is normal here, the network cable is not plugged in yet. The device restarts.
5. **Unplug USB, plug in the network cable** and open `http://HK-xxxxxxxx.local` with the characters from step 3 (now with a hyphen). If that does not work, look for the device in the list of your router and open its IP address.
6. **System > Security:** enable web authentication with **your own password** and save. The device restarts. Keep the password: there is no reset. Without it only a new flash over USB helps, and that deletes people, settings and the HomeKit pairing.
7. **System > Hardware:** change the **OTA password** (`homespan-ota` is public and allows new firmware over the network).
8. **System > "Keypad / Finger":** enable the fingerprint reader. The default pins 4 / 35 / 34 match the table. The device restarts.
9. **Page "Personen":** add a person, then enrol a finger, a tag and the iPhone. Test each one with the door open.
10. If the lock state is not fed back (for example a lock driven through Home Assistant), enable "Always Unlock on HomeKey" under System > HomeKit: a finger only unlocks, a Home Key tap toggles and could lock instead.

**The setup Wi-Fi is not a fallback for a network failure.** It starts only while neither Ethernet nor Wi-Fi is set up, or when you start it from the web interface. Its page asks for no login, so its password protects the device.
**Power:** the board supplies about 2 W in total for itself and both modules. Over PoE, watch the log for restarts while you hold an iPhone to the reader.
**Updates:** always update firmware and web interface together.
**Reverse proxy:** pass on the original `Host` header including the port, otherwise the device refuses to save (403).

**Always keep a mechanical key.** When the door opens through Home Assistant, a missing network, MQTT broker or Home Assistant means it does not open, although the sensor lights blue. Messages are not repeated later, so the door never opens late.

Setting names (misc config): `fingerprintEnabled` (default false), `fingerprintTxPin`, `fingerprintRxPin`, `fingerprintEnrollPin` (255 = none).

## Enrolling
Physical access only: **short press** the enroll button, place the finger, lift, place it again (LED purple, then blue flashing = stored, red = failed).
A finger enrolled with the button is never assigned to a person: it stays blocked until you assign it in the web UI.
One touch counts once: lift the finger before the next access. A finger that stays on after enrolling does not open.
Names have at most 31 characters (umlauts count twice).
**Hold 10 s** = delete all fingerprints (and their assignments). After 5 unknown fingers in a row scanning pauses for 30 s.

## People (web UI page "Personen")
Groups credentials by person: each person has named fingers, NFC tags and Home Key devices.
- Add, rename, block/unblock and delete people; deleting a person also deletes their fingers from the sensor.
- Enroll a finger, learn an NFC tag (hold it to the reader within 30 s) or a Home Key iPhone for a chosen person; rename or delete single entries.
- Fingers already in the sensor show up under "Nicht zugeordnet" (unassigned, blocked) until you move them to a person ("Zuordnen"). Entries deleted on the sensor are pruned automatically.
- A blocked person (or finger) no longer unlocks. NFC tags can unlock only if "Oeffnen erlauben" is set; new tags start **off** because a UID can be cloned. **Strict:** fingers, tags and Home Key devices unlock only when assigned to an enabled person. A Home Key iPhone that is not assigned is denied: after updating, assign it once ("Home Key", hold the iPhone to the reader). The learning tap does not move the lock: take the iPhone away, it opens 15 s later at the earliest.
- On every known credential an `EventPersonAccess` (person, method, label, allowed, opens) is published on `PEOPLE_EVENT` and logged. It is also published over MQTT to `<auth topic>/person` as `{"person","method","label","allowed","opens"}`, so Home Assistant can react per person (open a door station, unlock another lock). Open something only when `opens` is true: `allowed` is also true for a Home Key tap that locks.
- **Security:** the page works only when web authentication is enabled **and** the default password was changed; otherwise it shows nothing and changes nothing. Do this first: while web authentication is off, anyone on the network can change the device settings and could set a password of their own. Without HTTPS the login travels unencrypted. Anyone who can enroll a finger owns a key to the door.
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
`idf.py build` (ESP-IDF >= 5.5, builds the web interface too), `idf.py merge-bin` for a single file to flash. Host tests: `cd test_host && c++ -std=c++20 -I../main/include grow_test.cpp -o grow_test && ./grow_test` (same for `people_test.cpp` and `origin_test.cpp`).
