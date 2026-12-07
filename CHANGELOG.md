# Changelog

## 1.0.1

- Fixed the Create image Save As dialog: directory and filename are now passed separately; missing default folders fall back to the program folder and native dialog errors are reported.
- Fixed USB selection on the information page: update details in place without destroying the active combo box.
- Defer format, language, theme and other layout rebuilds until native control notifications and drop-down closure have completed.
- Added native dialog and repeated device-selection regression checks to the UI test.

## 1.0.0

- Initial native x86/x64 portable implementation.
- RAW imaging, recovery, cloning, compression, compact SBU, checksums and guarded physical-device access.
- FAT/exFAT/NTFS allocation maps with full-copy fallback, rescue reading and RAW resume.
- ISO creation through Windows IMAPI and read-only FAT/ISO browsing.
- Russian/English interface, light/dark/system themes, local settings, logs and progress.
- Generated-image integration tests, cancellation/rescue tests, UI rendering checks and GitHub Actions.

See `docs/LIMITATIONS.md` and `docs/TEST_RESULTS.md` for implemented scope and verification limits.
