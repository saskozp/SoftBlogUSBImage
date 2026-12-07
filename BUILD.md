# Build from source

Requirements: Windows, Visual Studio 2022/2026 or compatible MSVC with Desktop development with C++, Windows SDK, x86/x64 tools. The compiler must support C++17. Compression sources and the icon are included; the normal build works offline.

From the project directory:

```bat
scripts\build.cmd x64
scripts\build.cmd x86
```

Executables are written to `build/x64/SoftBlogUSBImage.exe` and `build/x86/SoftBlogUSBImage.exe`. The C/C++ runtime and compression libraries are linked statically. Third-party binaries and drivers are not installed. The manifest uses `asInvoker` and a Windows 7 minimum subsystem version.

## Tests

Python 3.11+ is needed for integration tests; users of the portable program do not need Python.

```bat
python tests\test_integration.py --arch x64
scripts\test_core.cmd x64
python tests\test_integration.py --arch x86
scripts\test_core.cmd x86
build\x64\SoftBlogUSBImage.exe --ui-selftest build\ui-x64
```

The UI self-test first exercises native device selection and Save As dialogs (cancelled automatically, without creating an image), then renders only this application's own off-screen test window and writes BMP files. It does not capture the desktop or other applications. Test outputs remain under `build/` and are excluded from Git.

## Package

```bat
python scripts\package.py
```

This creates portable ZIPs, a source ZIP and `dist/SHA256SUMS.txt`. It copies only an explicit list of distribution files. Build/test images and user data are excluded. The build identifier is 1.0.1.

`scripts/make_icon.py` is optional and requires Pillow. The generated `resources/app.ico` is already included. `scripts/fetch_deps.py` is an optional development convenience for fetching pinned upstream archives; it is never invoked by the application or the normal build.

The linker uses `/Brepro`; full bit-for-bit reproducibility across different MSVC/SDK versions is not promised. Use the same compiler, SDK and source snapshot to compare artifacts. The checked-in `third_party/SHA256SUMS.txt` records the vendored source contents.
