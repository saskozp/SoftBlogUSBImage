# Contributing

Keep raw disk operations separate from UI code. All offset/length arithmetic must be checked before accessing an image or a device. Reject unknown structures instead of attempting unsafe repairs. Never relax system-disk protection or continue after a volume-lock failure.

Run the integration and core tests for both architectures after changing storage or image code. Add a generated fixture for a new filesystem layout, damaged-image condition or sector size. Physical-device testing must be explicitly authorised by the device owner and must start with a verified backup.

UI strings belong in both `locales/en.ini` and `locales/ru.ini`. The files are UTF-8. Preserve Russian `ё` where required. No telemetry, advertising, startup registration, automatic update requests or new drivers.

Do not commit user images, device serial numbers, logs, access tokens or test outputs. Publish only verified capabilities; document untested operating systems and boot configurations.
