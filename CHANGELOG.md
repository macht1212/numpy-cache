# Changelog

## [Unreleased]

### Added
- Windows support: the extension now builds with MSVC and works with Unicode and path-like file paths.
- Bundled LZ4 sources, removing the need for a system `liblz4` installation on any platform.
- Windows and macOS jobs in the CI test matrix.

### Changed
- The build now uses MSVC-appropriate optimization flags (`/O2`) on Windows and no longer searches the filesystem for LZ4 headers.
- The `numpy-cache` console script is declared through the standard `[project.scripts]` table.

### Fixed
- Cross-platform test helpers no longer rely on Unix-specific paths such as `/dev/null`.
- Reference handling in `load()` when NumPy steals the descriptor.

## [0.1.3] – 2026-08-22

### Added
- Extended header validation in `validate_header()` with checks for compressed size limits, ndim bounds, dtype support, and array size overflow protection.
- Comprehensive size mismatch validation ensuring `uncompressed_size` matches the expected array size derived from dtype and shape.
- Runtime warnings when `setvbuf()` buffer configuration fails during file read/write operations.

### Changed
- Fixed `#pragma pack` syntax by removing unnecessary semicolons for better compiler compatibility.
- Refactored `validate_header_size()` into a more robust `validate_header()` function that returns the NumPy descriptor or NULL with error.
- Simplified `create_array_from_header()` by adding an `empty` parameter to handle zero-size arrays more cleanly.
- Improved error handling in `cache_load` by properly decrementing descriptor references on all error paths.
- Added ndim validation to `inspect_header()` to prevent potential overflow issues with malformed headers.
- Updated `cache_load` to use the new validation flow, ensuring descriptor is available before array creation.
- Replaced manual zero-size array allocation with a unified `create_array_from_header()` call for consistency.

### Fixed
- Memory leak in `cache_load` where descriptor reference wasn't being decremented on certain error conditions.
- Potential integer overflow when calculating expected array size by adding overflow checks during validation.
- Missing ndim bounds checking in the `inspect_header()` function that could cause issues with corrupted files.

### Deprecated
- None.

### Removed
- None.

## [0.1.2] – 2026-08-22

### Added
- New `inspect()` function to read and display the header of a cache file without loading the actual data. Returns a dictionary containing magic, version, ndim, dtype, shape, and sizes.
- Supporting C helper functions: `shape_to_tuple`, `create_array_from_header`, `validate_header_size`, and `header_to_dict` for cleaner and safer header handling.
- Comprehensive test suite for the `inspect` functionality, covering valid files, empty arrays, multiple dtypes, multidimensional arrays, non‑contiguous arrays, and edge cases.
- CLI interface via Click: `numpy-cache inspect <path>` command to inspect cache files directly from the terminal.
- Console script entry point (`numpy-cache`) registered in both `pyproject.toml` and `setup.py`.

### Changed
- Refactored `cache_load` by extracting common operations into reusable helper functions, improving code readability and maintainability.
- Exposed `inspect` in the public API via `numpy_cache/__init__.py`.
- Added `click` as a dependency for CLI support.
- Reorganized `__all__` exports in `__init__.py` for better consistency.

### Fixed
- None.

### Deprecated
- None.

### Removed
- None.

## [0.1.1] – 2026-08-21

### Added
- None.

### Changed
- CI, release, setup.py

### Fixed
- Problems with PyPi publishing.

### Deprecated
- None.

### Removed
- None

## [0.1.0] – 2026-08-21

### Added
- **Configurable acceleration** – `acceleration` parameter (1–16) for LZ4 compression speed/ratio trade‑off (default 4).
- **Support for empty arrays** – zero‑size arrays are now saved and loaded correctly.
- **Packed binary header** – `#pragma pack(push, 1)` ensures portability across compilers and architectures.
- **I/O buffering** – 1 MB buffers for faster file operations (`setvbuf`).
- **Detailed error messages** – includes `errno`, `strerror`, `ferror` for easier debugging.
- **Public constants** – `MAX_DIMS`, `VERSION`, `MAGIC`, `MAX_SIZE`, `ACCELERATION_MIN`, `ACCELERATION_MAX`, `ACCELERATION_DEFAULT` exposed to Python.
- **Unit tests** – full coverage for all dtypes, shapes, empty arrays, non‑contiguous inputs, and error cases.
- **Comparative benchmarks** – against `np.save`, `np.savez`, and `np.savez_compressed`.

### Changed
- **Header format** – removed `checksum` field (LZ4’s `LZ4_decompress_safe` already validates integrity); reduced header size from 100 to 96 bytes.
- **Header field order** – rearranged for clarity; now includes `uncompressed_size` and `compressed_size` first.
- **Build system** – switched to Poetry; improved `setup.py` with automatic LZ4 include detection.
- **Error handling** – more robust; proper cleanup of resources on failures.

### Fixed
- **Memory corruption** – fixed invalid pointer issues that caused `errno=14 (Bad address)` in earlier versions.
- **Incomplete writes** – resolved problem where `fwrite` would stop prematurely; now uses chunked writing and checks `ferror`.
- **Decompression mismatch** – ensured size validation for all cases.
- **Compilation warnings** – eliminated all warnings on GCC and Clang.

### Security
- LZ4 decompression uses `LZ4_decompress_safe` to prevent buffer overflows.
- Rejects files with oversized compressed/uncompressed data (>1 GB).

### Deprecated
- None.

### Removed
- **Checksum** – removed to reduce overhead and simplify the format.

---

## [0.0.1] – 2026-08-15 *(pre‑release, internal)*

> **Note:** This version was an early prototype and is **not recommended** for production use. It is kept for historical reference only.

### Added
- Basic `save` and `load` functions.
- LZ4 compression via `LZ4_compress_default`.
- Support for C‑contiguous numeric arrays (basic dtypes).
- A `checksum` field in the header (CRC32 placeholder, never implemented).
- Simple `setup.py` for building the C extension.

### Known Issues
- **Memory corruption** – `fwrite` often failed with `errno=14 (Bad address)`.
- **No buffering** – slow I/O on large files.
- **Header not packed** – potential alignment issues on different platforms.
- **Missing acceleration control** – compression speed was fixed.
- **Empty arrays not handled** – saving/loading empty arrays crashed or produced errors.
- **Poor error messages** – often just `"Failed to write compressed data"` without details.
- **Benchmarks absent** – no performance comparisons.
