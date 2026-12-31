Firmware for the LOKI card: the Olimex RP2350-PICO2-BB48R module and its ESP32-S3.

**For use on the bench.** This build does not drive the ND-100 bus pins: the devices run from LOKI's own console.

- A board that already runs LOKI with a divided flash: type `update install` on its console.
- The first time: load `loki-slots.uf2`, then `loki.uf2` over USB with picotool. See
  [New firmware for LOKI itself](https://github.com/RetroCoreLabs/LOKI/blob/main/docs/COMPANION-LINK.md#69-new-firmware-for-loki-itself).

`firmware.txt` holds the size and SHA-256 of both programs, `LICENSES.txt` the licences of the code in them.
