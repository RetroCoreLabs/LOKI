Firmware for the LOKI card: the Olimex RP2350-PICO2-BB48R module and its ESP32-S3.

**For use on the bench.** This build does not drive the ND-100 bus pins: the devices run from LOKI's own console.

- A board that already runs LOKI with a divided flash: type `update install` on its console.
- The first time: load `loki-slots.uf2`, then `loki.uf2` over USB with picotool. See
  [New firmware for LOKI itself](https://github.com/RetroCoreLabs/LOKI/blob/main/docs/COMPANION-LINK.md#69-new-firmware-for-loki-itself).

**New in 0.2.0**

- SFTP on port 22, and scp: the SD card over an encrypted connection, with the same users as FTP.
- `network`: the name on the network, users, passwords and HDLC lines, all from LOKI's own console.
- `link update sd`: new firmware for the ESP32-S3 from a file on the SD card.
- SINTRAN can format a floppy. The tape's ERASE wipes the whole tape.
- ND's test programs pass: FUNCTION for the SMD disc, and the card and disc tests of SCSI-TV.

`firmware.txt` holds the size and SHA-256 of both programs, `LICENSES.txt` the licences of the code in them.
