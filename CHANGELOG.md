# Changelog

## 1.9.4

- IVEC Print (Android): **Actual size (100%)** printing, so labels and forms land where they were designed instead of shrinking into the printable area (the bottom rows crept upwards). Offsets in mm, separate width and height scale, an alignment page to measure them, all saved per printer; scaling can also be chosen per print under More options (#10). Verified on a G3010: the 50 mm lines land at 50 mm after correcting the printer's own 3.2 mm sideways offset.
- **Canon Printer Control Panel** (`canon-control-panel`): default paper, media and quality, ink and maintenance cartridge levels over IPP, and the maintenance commands your model supports (by danielmagne, #6).
- Optional **print preview** before a job reaches the printer (*Preview Before Printing* / `CNPrintPreview`, `canon-print-preview`); off by default (by danielmagne, #7).
- Canon Photo Print: sRGB colour profile conversion, sharpening at 600 dpi, drag to crop, 5 mm border option, paste photos and sorted paper lists (by danielmagne, #8).
- **Fedora and Fedora Atomic** (Aurora, Bazzite, Bluefin, Silverblue, Kinoite): an `.rpm` in every release (by danielmagne, #9).

## 1.9.3

- `canonctl setup --wifi` finds the printer on the network (home Wi-Fi, LAN or the printer's own Wireless Direct) and adds it as "Canon G3010 (Wi-Fi)", so print dialogs tell it apart from the USB queue. Wi-Fi printing and maintenance verified on a G3010.
- IVEC Print (Android): **Find Wi-Fi printers** searches the network for you, and connections stay on Wi-Fi even when Android prefers mobile data (Wireless Direct has no internet). Verified on a G3010.
- IVEC Print: manual 2-sided long-edge jobs with landscape pages now ask for the bottom edge first; the top of the app is no longer hidden under the title bar.

## 1.9.2

- `canonctl setup socket://IP` sets up the open driver over Wi-Fi / LAN (raw port 9100) with the model's own profile; `canonctl status` reads ink levels over IPP on such queues. Reported working on a G650 (#5).
- IVEC Print (Android): **Wi-Fi printers**, added by their IP address. New, not yet tested on real hardware.
- Printers that only take Canon's older BJRaster3 page format (G1000, iP2700 series) are now reported as not supported yet by `canonctl` and IVEC Print, instead of jobs completing without printing (#3, #4).
- G600 series is found by its device ID (#5).
- Canon Photo Print: large photos load faster, no crash on closing with Python 3.14, and the KDE file dialog with PySide6 from pip (#5).

## 1.9.1

- Manual 2-sided printing: the picture and the instructions now say to put the stack back BOTTOM edge first. They said TOP edge first, which printed the backs upside down. The print output is unchanged.
- Builds from source on Ubuntu 26, where pkg-config cannot resolve `cups.pc` with only `libcups2-dev` installed.

## 1.9.0

- **Android app (IVEC Print)**: prints to USB-connected printers from any app's Print menu, without root (#4). Same model profiles and generic fallback as on Linux; paper sizes including borderless, colour / grayscale, paper type and print quality (in the app and under More options in the print dialog), automatic 2-sided on printers with a duplex unit and guided manual 2-sided on the others, paper-out / jam / cover-open on the job, cancel, and maintenance (nozzle check, cleaning, deep cleaning, ink flush, roller and bottom plate cleaning, head alignment). The job format is a Kotlin port of the Linux filter, checked byte for byte against it. Tested on a G3010 with Android 16.

## 1.8.0

- Older printers not in the model list (for example the G1000 / G2000 series) now get a generic profile with the V1 job framing they need; the newer generic profile sent jobs these printers silently ignored (#3). `canonctl` picks the right one from the device ID, `canonctl detect` shows the device ID, and `canonctl setup --model` forces a profile.
- `canonctl` and the helpers work on non-English systems; they parsed translated CUPS output before (#1).
- `canonctl` checks what a printer accepts before sending maintenance and explains when it has to be done on the printer, instead of reporting "Sent" for a job that does nothing (head alignment on a TS8000, #1).
- Printer notifications no longer need `ipptool`, which Debian, Mint and openSUSE package separately; `canonctl doctor` checks for `notify-send`.
- Install instructions for openSUSE (#2) and the missing steps for source installs.

## 1.7.0

- Borderless: the driver now fills the printer's borderless print area completely instead of fitting inside it (Canon's driver leaves about 0.5 mm unprinted at two edges, which showed as a white strip). `CNBorderlessCover=False` restores Canon's behaviour.
- Canon Photo Print: **Extension** setting (Small / Normal / Large: less zoom vs more tolerance), **Paper position** remembered per printer, and a one-sheet **Alignment test** that measures where the printer puts the sheet. Fixes the slight zoom of 1.6.1, which covered the full width to hide a strip.

## 1.6.1

- Canon Photo Print: borderless photos keep the exact top/bottom compensation but cover the full width again, which tolerates a sheet sitting slightly off-centre (thin white strip on one side in 1.6.0).

## 1.6.0

- Canon Photo Print: borderless photos are laid out for the part of the page that actually lands on the paper. The printer prints past the edges by a model-specific amount (G3010: 2 mm top, 2.8 mm sides, 5 mm bottom); the preview now shows the real crop and nothing important is cut off at the bottom.
- PPDs carry the borderless overhang per paper size (`*cnivecOverhang`, from each model's capability data).
- `research/pwg2png.py` decodes the PWG pages of an IVEC stream, optionally cropped to the paper.

## 1.5.0

- Canon Photo Print: **Color** panel (brightness, contrast, saturation, cyan / magenta / yellow balance) with live preview; faster preview for large photos.
- `canonctl clean|deep-clean|flush` accept `black` and `color` like the Windows tools (Canon ink groups 1 and 2).

## 1.4.0

- **Canon Photo Print** (`canon-photo-print`): photo printing app with live preview; borderless 4x6 / 5x7 / A4 and other sizes from the printer's own list, 1/2/4/6/9 photos per sheet, fill or fit, automatic rotation and EXIF orientation, photo paper and High quality by default. In the application menu, "Open With" and Dolphin's right-click "Print photos...".

## 1.3.0

- Right-click **Print / Print 2-sided / Print in grayscale** in Dolphin (KDE service menu) via `canon-ivec-print`; office documents are converted with LibreOffice first.
- Packages for every release, built by GitHub Actions: an Arch package plus a pacman repository (`Server = .../releases/latest/download`) and a Debian/Ubuntu `.deb`.
- AUR-ready recipe in `packaging/arch`.

## 1.2.0

- Print quality: standard `cupsPrintQuality` option (Draft / Normal / High), mapped from IPP `print-quality`, so every dialog shows it. Normal keeps the output identical to Canon's driver; High sends `printquality=best`; Draft sends `fast_draft` at the model's draft resolution (300 dpi on G3010 and similar) on paper types that allow it.
- Guided manual 2-sided printing on the 44 models without a duplex unit: the standard 2-sided option prints the fronts, then a window with a step-by-step drawing (`canon-ivec-flip`, Qt or GTK) shows how to put the stack back, and Continue (or `canonctl continue`) prints the backs. One instruction for long and short edge: blank side facing you, TOP edge in first. Page order and orientation verified on a G3010; `CNManualBack=Turned` adjusts printers whose paper path differs.
- Duplicate printers: `71-canon-ivec.rules` stops system-config-printer from adding a second `usb://` queue for Canon printers; `install-local.sh` removes existing duplicates.

## 1.1.0

- `canonivec` USB backend: reads the printer's status during every job, and cancelling a job now aborts it on the printer (soft reset, `CancelJob`, reset), and a job stopped with the printer's Stop button is reported as cancelled. The stock CUPS USB backend leaves Canon printers waiting until their Stop button is pressed.
- Printer status monitoring: paper out, paper jam, cover open and other errors are reported to CUPS with Canon's support code. Verified on a G3010.
- `canon-ivec-notify`: desktop notifications with Resume / Cancel job / Open queue, started at login.
- Standard `ColorModel` (Color / Grayscale) option, so Chrome, GTK and Qt dialogs offer black-and-white printing.
- Long-edge duplex rotates odd pages like Canon's driver; grayscale on "optimization" models sends 1-channel pages and auto-detects all-gray jobs.
- BJL-style maintenance on V2 models and maintenance capability details (`host_environment`) now match Canon byte for byte.
- `canonctl report`, `install-local.sh` updates existing queues, docs rewritten, CI added.

## 1.0.0

- First release of the IVEC open driver: `rastertocanonivec`, `cmdtocanonivec`, 164 model profiles plus a generic profile, `canonctl`.
- Replaces the earlier 0.1.0 prototype, whose ESC/P-style output did not work with Canon inkjets.
