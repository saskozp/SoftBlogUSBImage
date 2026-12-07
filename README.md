# SoftBlog USB Image

Portable Windows application for USB image backups, recovery, cloning and verification. C++17, Win32, MIT license. No installation, telemetry or automatic network requests.

[Download portable builds](downloads/README.md) | [Русское описание](README_RU.md) | [Build](BUILD.md) | [User guide](docs/USER_GUIDE_EN.txt) | [Limitations](docs/LIMITATIONS.md) | [SBU format](docs/SBU_FORMAT.md)

## Features

- Exact whole-device and partition images: IMG, IMA, RAW, BIN.
- Streaming GZIP and Zstandard image compression and restoration.
- SBU images with per-block SHA-256, structural validation and optional Zstandard compression.
- Compact backups from FAT16/FAT32, exFAT and NTFS allocation maps. Unknown or unsupported layouts are copied in full.
- Direct USB-to-USB cloning, full or allocated blocks, with optional read-back verification.
- SHA-256, SHA-512, SHA-1 and MD5; checksum sidecars and image/device comparison.
- Damaged-media reading, sector retries, zero filling, bad-range CSV maps and two-pass RAW rescue.
- Durable cancellation checkpoints and resume for full RAW/IMG backups without rescue mode.
- ISO 9660, Joliet and UDF creation using Windows IMAPI; optional BIOS El Torito boot image.
- Read-only file browsing/extraction for FAT16, FAT32 and ISO 9660/Joliet.
- Russian/English interface, light/dark/system themes, progress, pause/cancel and local logs.

## Data safety

Only USB disks are listed. The application maps the running Windows and boot volumes, rejects protected disks, rechecks the device instance/serial/capacity immediately before writing, locks all destination volumes and requires typing `ERASE`. A failed lock aborts the operation. Image files cannot reside on the device being backed up or overwritten.

A full raw image preserves all addressable sectors, including disk gaps and free space. A compact image omits free filesystem clusters and cannot recover deleted files. An ISO created from files does not preserve the USB device's partition layout or automatically preserve USB bootability.

## Run

Extract the portable ZIP and run `SoftBlogUSBImage.exe`. Keep `locales/` next to it. Inspecting files and creating an ISO do not require elevation. Use the **Administrator mode** button for direct disk access. No elevation is requested at initial launch.

Builds target Windows 7 SP1 through Windows 11, x86/x64. Actual compatibility is limited to systems listed in [the test report](docs/TEST_RESULTS.md); untested Windows versions are not certified.

## Source layout

`src/` implements disk discovery, file/device I/O, image codecs, filesystem allocation parsing, browsing, IMAPI, CLI and the native UI. `third_party/` contains the pinned compression sources and licenses. `tests/` uses generated files exclusively; it never writes physical disks. `scripts/` builds and packages the program. CI builds/tests both architectures.

Repository: https://github.com/saskozp/SoftBlogUSBImage

Portable archives and SHA-256 checksums are available in [Downloads](downloads/README.md) and [Releases](https://github.com/saskozp/SoftBlogUSBImage/releases).

![Dark theme with a synthetic demo USB device](docs/screenshots/main-dark.png)

Developer: [SoftBlog](https://blog.softblog.fun/).
