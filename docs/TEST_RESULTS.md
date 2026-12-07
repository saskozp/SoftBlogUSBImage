# Test results / Результаты проверки

Latest release: **1.0.1**. Initial test baseline: **1.0.0**, 2026-12-07.

Host: Windows 10 Pro 22H2, x64, build **19045.7807**. Toolchain: MSVC **14.51.36231**, Windows SDK **10.0.26100.0**, static C/C++ runtime. Both x64 and x86 executables ran on this x64 host.

## 1.0.1 UI regression verification

Both x64 and x86 passed the following tests in normal runs without a debugger:

- 512 native keyboard selection changes between two synthetic USB devices on the information page. The selector window remains the same, and the device summary and partition details update after every change.
- Format, language and theme selection notifications finish before the UI is rebuilt.
- The actual Windows Save As dialog opens and cancels for all six image format choices, including the original default folder with a trailing separator.
- A missing default folder falls back to the program folder and still opens the native Save As dialog.
- All 32 language/theme/page rendering cases pass on each architecture.
- The 24 image integration tests pass again on each architecture. The storage engine is unchanged; the 10 core-engine tests below retain their 1.0.0 baseline.

The original save-dialog failure was reproduced separately: a doubled separator in the initial full filename returned `FNERR_INVALIDFILENAME` (0x3002), while a leaf filename opened normally. Directory and filename are now supplied separately. The Windows application log also recorded the reported 1.0.0 failures in COMCTL32; changing device selection no longer destroys the active selector during its native callback.

Native dialog tests use only the application's own off-screen test windows and cancel without selecting or creating an image. Their output directory is absolute, and dialog calls preserve the process working directory.

## Automated baseline results

| Suite | x64 | x86 |
|---|---:|---:|
| Generated-image integration tests | 24/24 passed | 24/24 passed |
| Cancellation, resume, rescue and bounds tests | 10/10 passed | 10/10 passed |
| UI render cases: 8 pages × 2 languages × 2 themes | 32/32 passed | 32/32 passed |

The final integration runs took approximately 37 seconds per architecture while running concurrently. Actual checks use `tests/test_integration.py`, `tests/core_tests.cpp` and `--ui-selftest`. Detailed machine-readable reports remain under `build/`, outside the public source package.

### Image operations

- Exact IMG/IMA/RAW/BIN creation and restoration, with byte comparisons.
- GZIP, Zstandard and full SBU round trips; standard-library GZIP interoperability.
- Compact FAT16/FAT32, exFAT and NTFS allocation maps. Nonzero free source clusters were omitted and restored as zero bytes; allocated data and metadata were retained.
- Full-copy fallback for unknown layouts, mismatched FAT copies and dirty FAT/NTFS metadata.
- GPT with 512-byte and 4096-byte logical sectors, two partitions, restoration to a larger generated disk file, relocation of backup metadata and CRC validation.
- All four checksum algorithms against Python hashlib; checksum mismatch detection.
- Truncated/corrupt compressed and SBU inputs, unknown SBU versions and deliberately invalid SBU index ranges.
- Refusal of smaller destinations, existing-file overwrite and Windows device namespaces in file-only commands.
- FAT16/FAT32 file listing and extraction with Cyrillic names, including `ё`.
- Actual Windows IMAPI ISO creation with Joliet/Cyrillic names, nested folders, file extraction and UDF descriptors.
- Byte-comparison mismatch reporting at the expected exact offset.

The filesystem fixtures are minimal synthetic structures designed to exercise parsers and extent retention. They are not boot-certified installations or a replacement for mounting and checking real restored filesystems.

### Copy engine

- Cancellation leaves a durable RAW checkpoint.
- Resume validates device identity and the saved prefix against both its checksum and the source.
- Changed identities and damaged saved data are refused.
- Simulated unreadable sectors are zero-filled, counted and recorded in a damage map; RAW verification recognises the map.
- Two-pass rescue, incomplete SBU metadata and cancellation while paused.
- Checked integer overflow and reads beyond EOF.
- 64-bit seek/read/write near the end of a **3 TB sparse test file**. This verifies addressing beyond 4 GB/2 TB; it is not a full multi-terabyte imaging performance or hardware test.

### Interface

Russian/English text, light/dark palettes, checkbox state across redraws, mode controls, form/action geometry and rendered pixels were checked at the host's **120 DPI**. Main/settings renderings were visually inspected. The UI test uses an explicitly labelled **synthetic demo device**, renders only the application's own off-screen window and captures no desktop or third-party application. Standard Windows file dialogs were not separately exercised on every Windows/theme version.

## Physical device status

USB enumeration correctly identified the user-designated I: device as a Kingston DataTraveler 2.0, NTFS, approximately 3.76 GB, and discovered its physical device/partition mapping. An attempted read-backup stopped when Windows denied opening the volume for an exclusive lock (**access denied, error 5**, non-administrator account). No image restoration, formatting or other raw write was performed on I: or on any other physical disk.

Physical restore/clone tests, hardware write protection, real device removal during I/O, faulty-controller behaviour, Windows/Linux boot media, Ventoy and BIOS/UEFI booting remain **unverified**. Administrative raw access is required to complete those tests. No antivirus-vendor file upload was performed.

## Compatibility and network scope

Only Windows 10 x64 is confirmed by execution. An x86 executable passing on x64 Windows does not certify native 32-bit Windows. Windows 7 SP1, 8/8.1 and 11 still require testing.

The normal build uses vendored sources and performs no dependency download. Tested image operations require no Internet connection. The application's own source has no HTTP/socket code, telemetry or update polling; links are opened only by explicit user actions. No packet-capture-based network audit was performed. See `LIMITATIONS.md` for the remaining scope limits.
