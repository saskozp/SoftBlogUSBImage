# Security

This application writes physical USB devices. Device identity checks, exclusion of Windows/boot disks, exclusive volume locks, image bounds validation and explicit erasure confirmation are security boundaries. Treat bypasses of these checks as serious defects.

Do not attach private disk images or logs to public issues. Report a suspected vulnerability privately to the repository owner through GitHub private vulnerability reporting if available, or through the contact method published at https://blog.softblog.fun/. No support email address is invented or embedded.

Provide a minimal synthetic image, reproduction steps, the application version and Windows build. For antivirus false positives, retain the original binary and SHA-256 and submit them through the antivirus vendor's official review form. Do not disable antivirus protection as a workaround.
